#include "RenderPasses.h"
#include "Core/ICVar.h"
#include "RendererConstants.h"
#include "HybridReflections.h"

#include <math.h>

#include "Core/ILog.h"
#include "Scene/TextureAsset.h"
#include "Core/IMemory.h"

static hz::CVar GFrameGraphAliasing("r.FrameGraph.Aliasing", false, "Share heaps between disjoint transient buffers or storage textures.");
static hz::CVar GFrameGraphAsyncCompute("r.FrameGraph.AsyncCompute", false, "Overlap an independent compute dispatch with graphics.");
static hz::CVar GFrameGraphDump("r.FrameGraph.Dump", false, "Write the next view's compiled graph to FrameGraph.html.");
static hz::CVar GMeshlets("r.Meshlets", true, "Draw cooked static meshes using GPU-culled meshlets.");
static hz::CVar GMeshletConeCulling("r.Meshlets.ConeCulling", false, "Cull back-facing meshlets on single-sided materials.");
static hz::CVar GClusteredLighting("r.ClusteredLighting", true, "0 uses the full light loop, 1 enables light culling.");
static hz::CVar GTemporalAA("r.TAA", false, "Temporal antialiasing.");
static hz::CVar GTransparency("r.Transparency", true, "Blended transparent surfaces.");
static hz::CVar GGTAO("r.GTAO", true, "Screen-space ambient occlusion when ray-traced AO is off.");

hz::SceneRenderer::SceneRenderer(RenderContext& RenderContext, RenderScene& RenderScene, AssetManager& AssetManager):
    Context(RenderContext), Scene(RenderScene), Assets(AssetManager), Draws(Context), GpuSceneData(Scene, Assets, Context),
    Skinning(Scene, Assets, Context), RayScene(Context)
{
    ASSERT(Context.IsValid());
    RayTracedEffects::SetAvailable(Context.SupportsRayTracing());
    Culling = hz::MakeUnique<FrustumCulling>(Context);
    DrawCommandBuilder = hz::MakeUnique<BuildDrawCommands>(Context);
    SkinningCompute = hz::MakeUnique<SkinningPass>(Context);
    GBufferPass = hz::MakeUnique<GBuffer>(Context);
    Lighting = hz::MakeUnique<DeferredLighting>(Context);
    Clusters = hz::MakeUnique<ClusteredLighting>(Context);
    GroundTruthAO = hz::MakeUnique<GTAO>(Context);
    Environment = hz::MakeUnique<EnvironmentPass>(Context, DeferredLighting::ColorFormat, GBuffer::DepthFormat);
    Shadows = hz::MakeUnique<ShadowMap>(Context);
    Transparency = hz::MakeUnique<::Transparency>(Context, GBuffer::DepthFormat);
    Antialiasing = hz::MakeUnique<TemporalAA>(Context);

    LinearSampler = Context.CreateSampler({ .AddressU = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressV = ADDRESS_MODE_CLAMP_TO_EDGE });
}

hz::SceneRenderer::~SceneRenderer() { Views.Clear(); }

bool hz::SceneRenderer::Load(const RendererAssets& Files)
{
    if (Context.SupportsRayTracing())
    {
        if (Files.BlueNoise)
        {
            Noise = Context.LoadTexture(Files.Directory, Files.BlueNoise);
        }
        if (!Noise.IsValid() || Noise.GetWidth() != 128 || Noise.GetHeight() != 8192)
        {
            LOGF(Error, "Renderer requires a 128 x 8192 blue noise texture");
            return false;
        }
    }
    if (!Environment->Load(
            { .Directory = Files.Directory, .Prefiltered = Files.Prefiltered, .Irradiance = Files.Irradiance, .BrdfLut = Files.BrdfLut }))
    {
        return false;
    }
    Views.PushBack(MakeUnique<RenderViewState>(Context, GpuSceneData.GetFrameResources()));
    return true;
}

static Matrix4 CameraViewProjection(const Matrix4& Pose, const hz::Camera& Lens, float AspectInverse, TemporalJitter Jitter)
{
    const float   HorizontalFov = 2.0f * atanf(tanf(Lens.verticalFov * 0.5f) / AspectInverse);
    Matrix4       Projection = Matrix4::perspectiveRH(HorizontalFov, AspectInverse, Lens.nearPlane, Lens.farPlane);
    const Vector4 ClipW = Projection.getRow(3);
    Projection.setRow(0, Projection.getRow(0) + ClipW * (2.0f * Jitter.X));
    Projection.setRow(1, Projection.getRow(1) - ClipW * (2.0f * Jitter.Y));
    return Projection * inverse(Pose);
}

bool hz::SceneRenderer::Record(RenderViewState& State, const GPUTexture& Target, CommandList& Commands, const SceneView& View,
                               float DeltaSeconds, bool FirstView, bool WindowEncoding, const RenderOverlay* Overlay)
{
    FrameUploadBuffer&      Upload = State.Upload;
    FrameGraph&             FG = State.Graph;
    const FrameGraphTexture Exposure = State.PostProcessing.CreateExposure(FG);
    const float             PreExposure = State.PostProcessing.GetPreExposure(FG.HasHistory(Exposure));
    const hz::RenderCamera* Camera = Scene.GetCamera(State.CameraId);
    ASSERT(Camera);
    const hz::RenderCamera& CameraState = *Camera;
    const float             AspectInverse = (float)Target.GetHeight() / (float)Target.GetWidth();
    const TemporalJitter    Jitter =
        GTemporalAA.GetBool() ? TemporalAA::GetJitter(FrameNumber, Target.GetWidth(), Target.GetHeight()) : TemporalJitter{};
    const Matrix4       Current = CameraViewProjection(CameraState.current, CameraState.lens, AspectInverse, Jitter);
    const FrameData     FrameValues = { .ViewProjection = Current,
                                        .PreviousViewProjection = CameraViewProjection(CameraState.previous, CameraState.previousLens,
                                                                                       AspectInverse, State.PreviousJitter),
                                        .InverseViewProjection = inverse(Current),
                                        .Eye = CameraState.current.getCol3(),
                                        .Near = CameraState.lens.nearPlane,
                                        .Far = CameraState.lens.farPlane,
                                        .Width = Target.GetWidth(),
                                        .Height = Target.GetHeight(),
                                        .PreExposure = PreExposure,
                                        .InvPreviousPreExposure = 1.0f / State.PreviousPreExposure };
    const hz::BufferSrv Frame = Upload.UploadStructured(&FrameValues, sizeof(FrameValues));
    ASSERT(Frame.IsValid());
    const bool        RayTracingSupported = Context.SupportsRayTracing();
    LightingFrameData LightingData = {
        .RTAOEnabled = RayTracingSupported && GRTAO.GetBool() ? 1u : 0u,
        .EnvironmentMipCount = Environment->GetPrefilteredMipCount(),
        .HybridReflectionsEnabled = RayTracingSupported && GHybridReflections.GetBool() ? 1u : 0u,
    };
    const hz::GpuSceneBuffers& SceneBuffers = GpuSceneData.GetBuffers();
    const hz::Span<uint32_t>   ActiveLights = Scene.GetActiveLights();
    LightingData.LocalLightCount = GpuSceneData.GetActiveLocalLightCount();
    LightingData.LocalLightsSrv = LightingData.LocalLightCount ? SceneBuffers.localLights.GetSrvIndex() : UINT32_MAX;
    LightingData.ActiveLocalLightsSrv = LightingData.LocalLightCount ? SceneBuffers.activeLocalLights.GetSrvIndex() : UINT32_MAX;
    const hz::GPUTexture* SkyEnvironment = &Environment->GetPrefiltered();
    const hz::GPUTexture* SkyIrradiance = &Environment->GetIrradiance();
    float                 ShadowConeRadius = 0.0f;
    float2                SkyRotation(0, 1);
    bool                  HasSky = false;
    bool                  HasDirectionalLight = false;
    for (uint32_t LightIndex : ActiveLights)
    {
        const hz::RenderLight& Light = Scene.GetLights().Data[LightIndex];
        if (!Light.ready)
        {
            continue;
        }
        if (!HasDirectionalLight && Light.Type == hz::LightType::Directional)
        {
            HasDirectionalLight = true;
            LightingData.LightDirection = Vector4(-normalize(Light.transform.getCol2().getXYZ()), Light.intensity);
            LightingData.LightColor = Vector4(hz::ResolveLightColor(Light), 1.0f);
            LightingData.ShadowEnabled = Light.CastShadows;
            LightingData.RTShadowEnabled = Light.CastShadows && RayTracingSupported &&
                                           Light.CastRaytracedShadow != hz::RayTracedShadow::Disabled &&
                                           (GRTShadows.GetBool() || Light.CastRaytracedShadow == hz::RayTracedShadow::Enabled);
            LightingData.MainDiffuseScale = Light.DiffuseScale;
            LightingData.MainSpecularScale = Light.SpecularScale;
            LightingData.MainExcludedPasses = (Light.AffectTranslucency ? 0u : 1u) | (Light.AffectReflection ? 0u : 2u);
            ShadowConeRadius = Light.ShadowConeRadius;
        }
        if (!HasSky && Light.Type == hz::LightType::Sky)
        {
            if (Light.texture.IsValid())
            {
                const hz::TextureAsset* Asset = Assets.GetTexture({ .index = Light.texture.index, .generation = Light.texture.generation });
                if (!Asset || !Asset->GetTexture().IsCube() || Asset->GetTexture().GetArraySize() != 6)
                {
                    continue;
                }
                SkyEnvironment = &Asset->GetTexture();
                SkyIrradiance = nullptr;
                LightingData.EnvironmentMipCount = SkyEnvironment->GetMipLevels();
            }
            SkyRotation = float2(sinf(Light.SkyAngle), cosf(Light.SkyAngle));
            LightingData.EnvironmentIntensity = Light.intensity;
            LightingData.EnvironmentTint = Vector4(hz::ResolveLightColor(Light), 1.0f);
            HasSky = true;
        }
        if (HasSky && HasDirectionalLight)
        {
            break;
        }
    }
    BufferSrv ShadowCamera;
    LightingData.ShadowViewProjection = Shadows->Prepare(View, LightingData.LightDirection.getXYZ(), Upload, ShadowCamera);
    bool Clustered = false;
    if (GClusteredLighting.GetBool() && LightingData.LocalLightCount)
    {
        // The mask SRV is embedded in the uploaded lighting block, before the graph is compiled.
        const BufferDesc Desc = ClusteredLighting::GetTileMaskDesc().Resolve(FrameValues.Width, FrameValues.Height);
        if (!State.TileMasks.IsValid() || State.TileMasks.GetSize() < Desc.Size)
        {
            State.TileMasks = Context.CreateBuffer(Desc);
        }
        Clustered = Clusters->Prepare(LightingData, Upload, State.TileMasks, Scene.GetLights(), ActiveLights, FrameValues);
    }
    const bool TraceRays = LightingData.RTShadowEnabled || LightingData.RTAOEnabled || LightingData.HybridReflectionsEnabled ||
                           (RayTracingSupported && GRTReflections.GetBool());
    if (TraceRays)
    {
        if (!State.RayTracing)
        {
            State.RayTracing = MakeUnique<RayTracedEffects>(Context, RayScene, Noise);
        }
        LightingData.RTAOPower = State.RayTracing->Settings.AOPower;
    }
    const hz::BufferSrv LightFrame = Upload.UploadStructured(&LightingData, sizeof(LightingData));
    ASSERT(LightFrame.IsValid());
    const Span<uint32_t> Indices = Clustered ? Clusters->GetLightIndices() : Span<uint32_t>{};
    if (FirstView)
    {
        GpuSceneData.Upload(Commands, Indices);
    }
    else if (Indices.Count)
    {
        uint32_t       Offset;
        const uint32_t Bytes = Indices.Count * sizeof(uint32_t);
        const bool     Written = Upload.Upload(Indices.Data, Bytes, Offset);
        ASSERT(Written);
        Commands.CopyBuffer(SceneBuffers.activeLocalLights, uint64_t(LightingData.LocalLightCount) * sizeof(uint32_t), Upload.GetBuffer(),
                            Offset, Bytes);
    }

    SkinningPass::Outputs Skinned;
    SkinningCompute->AddPass(FG, { .Skinning = Skinning, .FirstView = FirstView }, Skinned);
    FrustumCulling::Outputs Visibility;
    Culling->AddPass(FG, { .Camera = FrameValues, .View = View, .Draws = Draws }, Visibility);
    BuildDrawCommands::Outputs DrawCommands;
    DrawCommandBuilder->AddPass(
        FG, { .View = View, .Draws = Draws, .Frame = Frame, .Culling = Visibility, .ConeCulling = GMeshletConeCulling.GetBool() },
        DrawCommands);

    ClusteredLighting::Outputs LightMasks;
    if (LightingData.ClusterLightingTileLightBitMasksSrv != UINT32_MAX)
    {
        Clusters->AddPass(FG,
                          { .Camera = FrameValues,
                            .TileLightBitMasks = State.TileMasks,
                            .Lights = SceneBuffers.localLights,
                            .ActiveLights = SceneBuffers.activeLocalLights,
                            .ActiveLocalLightCount = LightingData.LocalLightCount },
                          LightMasks);
    }

    ShadowMap::Outputs Shadow;
    Shadows->AddPass(FG, { .Frame = ShadowCamera, .View = View, .Draws = Draws, .DrawCommands = DrawCommands, .Skinned = Skinned.Streams },
                     Shadow);
    const GeometryInputs GeometryIn = { .Frame = Frame,
                                        .View = View,
                                        .Draws = Draws,
                                        .DrawCommands = DrawCommands,
                                        .Skinned = Skinned.Streams };
    GBuffer::Outputs     Geometry;
    GBufferPass->AddPass(FG, GeometryIn, Geometry);

    const LightingResources Light = { .LightingFrame = LightFrame,
                                      .TraceShadows = LightingData.RTShadowEnabled != 0,
                                      .ShadowConeRadius = ShadowConeRadius,
                                      .ShadowMap = Shadow.Depth,
                                      .ShadowComparisonSampler = &Shadows->GetShadowComparisonSampler(),
                                      .Environment = SkyEnvironment,
                                      .Irradiance = SkyIrradiance,
                                      .BRDFLut = &Environment->GetBrdfLut(),
                                      .EnvironmentSampler = &Environment->GetSampler(),
                                      .LocalLights = LightingData.LocalLightCount ? &SceneBuffers.localLights : nullptr,
                                      .ActiveLocalLights = LightingData.LocalLightCount ? &SceneBuffers.activeLocalLights : nullptr,
                                      .TileLightBitMasks = LightMasks.TileLightBitMasks };
    GTAO::Outputs           AO;
    if (GGTAO.GetBool() && !LightingData.RTAOEnabled)
    {
        GroundTruthAO->AddPass(FG, { .Frame = Frame, .Depth = Geometry.Depth, .Normal = Geometry.NormalMaterial }, AO);
    }
    RayTracedEffects::Outputs RT;
    if (TraceRays)
    {
        State.RayTracing->AddPass(FG,
                                  { .Geometry = Geometry,
                                    .Lighting = Light,
                                    .View = View,
                                    .Draws = Draws,
                                    .Frame = Frame,
                                    .Upload = Upload,
                                    .Camera = FrameValues,
                                    .Pose = CameraState.current,
                                    .EnvironmentIntensity = LightingData.EnvironmentIntensity,
                                    .FrameNumber = FrameNumber,
                                    .FirstView = FirstView },
                                  RT);
    }
    else if (State.RayTracing)
    {
        State.RayTracing->MarkDirty();
    }

    RenderPass::ColorOutput SceneColor;
    Lighting->AddPass(FG,
                      { .Frame = Frame,
                        .Geometry = Geometry,
                        .Lighting = Light,
                        .Occlusion = AO.Occlusion,
                        .RTShadowAO = RT.ShadowAO,
                        .RTReflection = RT.Reflection },
                      SceneColor);
    Environment->AddPass(FG,
                         { .Frame = Frame,
                           .Color = SceneColor.Color,
                           .Depth = Geometry.Depth,
                           .Intensity = LightingData.EnvironmentIntensity,
                           .Tint = LightingData.EnvironmentTint,
                           .Sky = *SkyEnvironment,
                           .Rotation = SkyRotation },
                         SceneColor);
    if (LightingData.HybridReflectionsEnabled)
    {
        State.RayTracing->StoreHybridSceneColor(FG, SceneColor.Color);
    }
    FrameGraphTexture Opaque;
    if (GTransparency.GetBool() && Draws.GetCount())
    {
        Opaque = SceneColor.Color;
        Transparency->AddPass(FG, { .Geometry = GeometryIn, .Lighting = Light, .Depth = Geometry.Depth, .OpaqueColor = Opaque },
                              SceneColor);
    }
    if (GTemporalAA.GetBool())
    {
        Antialiasing->AddPass(FG,
                              { .Frame = Frame,
                                .Sampler = LinearSampler,
                                .Color = SceneColor.Color,
                                .Opaque = Opaque,
                                .Depth = Geometry.Depth,
                                .Motion = Geometry.Motion,
                                .Jitter = Jitter,
                                .PreviousJitter = State.PreviousJitter },
                              SceneColor);
    }
    State.PostProcessing.AddPass(FG,
                                 { .Color = SceneColor.Color,
                                   .Exposure = Exposure,
                                   .Target = Target,
                                   .DeltaSeconds = DeltaSeconds,
                                   .InversePreExposure = 1.0f / PreExposure,
                                   .WindowEncoding = WindowEncoding },
                                 SceneColor);
    if (GFrameGraphDump.GetBool())
    {
        if (!FG.Compile())
        {
            return false;
        }
        if (FG.Dump("FrameGraph.html"))
        {
            LOGF(Info, "Saved FrameGraph.html");
        }
        GFrameGraphDump.Set(false);
    }
    if (!FG.Execute(Commands))
    {
        return false;
    }

    if (Overlay && Overlay->Record)
    {
        Overlay->Record(Overlay->UserData, Context, Commands, Target, Frame, View, Draws, GBufferPass->GetSampler(),
                        GTransparency.GetBool(), Jitter.X, Jitter.Y);
    }
    State.PreviousJitter = Jitter;
    State.PreviousPreExposure = PreExposure;
    return true;
}

hz::SceneRenderer* hz::InitSceneRenderer(RenderContext& Context, RenderScene& Scene, AssetManager& Assets, const RendererAssets& Files)
{
    SceneRenderer* Renderer = MemNew(SceneRenderer, Context, Scene, Assets);
    if (!Renderer->Load(Files))
    {
        MemDelete(Renderer);
        return nullptr;
    }
    return Renderer;
}

void hz::ExitSceneRenderer(SceneRenderer* Renderer)
{
    if (Renderer)
    {
        MemDelete(Renderer);
    }
}

bool hz::RenderSceneView(SceneRenderer& Renderer, const RenderView& View, float DeltaSeconds, const RenderOverlay& Overlay)
{
    return Renderer.Render({ &View, 1 }, DeltaSeconds, Overlay);
}

bool hz::RenderSceneViews(SceneRenderer& Renderer, Span<const RenderView> Views, float DeltaSeconds, const RenderOverlay& Overlay)
{
    return Renderer.Render(Views, DeltaSeconds, Overlay);
}

bool hz::SceneRenderer::Prepare(RenderViewState& State, const RenderView& View, const GPUTexture& Target)
{
    if (View.PresentToWindow && View.Target)
    {
        if (Target.GetFormat() != Context.GetColorFormat() || Target.GetSrvIndex() == UINT32_MAX)
        {
            return false;
        }
        if (!PresentPipeline.IsValid() || PresentFormat != Context.GetColorFormat())
        {
            PresentFormat = Context.GetColorFormat();
            PresentPipeline =
                Context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                                                             { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                                                                 .pFileName = "PostProcess/Present.slang" },
                                                 .colorTargets = { { .Format = PresentFormat } },
                                                 .Name = "Renderer.Present" });
            if (!PresentPipeline.IsValid())
            {
                return false;
            }
        }
    }
    const bool CameraCut = State.CameraId != View.Camera;
    if (!State.Graph.Begin(Target.GetWidth(), Target.GetHeight(), CameraCut,
                           { .Aliasing = GFrameGraphAliasing.GetBool(), .AsyncCompute = GFrameGraphAsyncCompute.GetBool() }))
    {
        return false;
    }
    State.PostProcessing.Resize(Target.GetFormat());
    if (CameraCut)
    {
        State.CameraId = View.Camera;
        State.PreviousJitter = {};
        State.PreviousPreExposure = 1.0f;
        if (State.RayTracing)
        {
            State.RayTracing->MarkDirty();
        }
    }
    return true;
}

bool hz::SceneRenderer::Render(Span<const RenderView> Requested, float DeltaSeconds, const RenderOverlay& Overlay)
{
    if (!Requested.Count)
    {
        return true;
    }
    const RenderView& Last = Requested.Data[Requested.Count - 1];
    const bool        Present = !Last.Target || Last.PresentToWindow;
    if (Present && Context.IsSuspended())
    {
        return true;
    }
    for (uint32_t I = 0; I < Requested.Count; ++I)
    {
        const RenderView& View = Requested.Data[I];
        if (!View.Camera.IsValid() || (View.Target && (!View.Target->IsValid() || !View.Target->GetRenderTarget())) ||
            (I + 1 != Requested.Count && (!View.Target || View.PresentToWindow)))
        {
            return false;
        }
    }
    if (!GpuSceneData.BeginFrame(GClusteredLighting.GetBool(), true))
    {
        return false;
    }
    for (uint32_t I = 0; I < Requested.Count; ++I)
    {
        if (!Scene.GetCamera(Requested.Data[I].Camera))
        {
            GpuSceneData.CancelFrame();
            return false;
        }
    }
    const GPUTexture* Backbuffer = Present ? &Context.GetCurrentBackbuffer() : nullptr;
    while (Views.Size() > Requested.Count)
    {
        Views.PopBack();
    }
    for (uint32_t I = 0; I < Requested.Count; ++I)
    {
        if (I == Views.Size())
        {
            Views.PushBack(MakeUnique<RenderViewState>(Context, GpuSceneData.GetFrameResources()));
        }
        const RenderView& View = Requested.Data[I];
        if (!Prepare(*Views[I], View, View.Target ? *View.Target : *Backbuffer))
        {
            GpuSceneData.CancelFrame();
            return false;
        }
    }
    CommandList&    Commands = Context.AcquireCommandList();
    const SceneView SceneFrame = { .Scene = Scene, .GpuScene = GpuSceneData, .Assets = Assets, .Skinning = &Skinning };
    Skinning.Prepare(GpuSceneData.GetFrameResources());
    Draws.Prepare(SceneFrame, GMeshlets.GetBool());
    ++FrameNumber;
    for (uint32_t I = 0; I < Requested.Count; ++I)
    {
        const RenderView& View = Requested.Data[I];
        const GPUTexture& Target = View.Target ? *View.Target : *Backbuffer;
        if (!Record(*Views[I], Target, Commands, SceneFrame, DeltaSeconds, I == 0, !View.Target || View.PresentToWindow,
                    I + 1 == Requested.Count ? &Overlay : nullptr))
        {
            GpuSceneData.EndFrame(Context.Submit(Commands, Backbuffer));
            return false;
        }
    }
    const GPUTexture& Target = Last.Target ? *Last.Target : *Backbuffer;
    if (Backbuffer && Backbuffer != &Target)
    {
        Commands.Read(Target);
        Commands.BeginRendering(
            { .colorAttachments = { { .pTexture = Backbuffer, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } });
        Commands.SetViewport(0, 0, (float)Backbuffer->GetWidth(), (float)Backbuffer->GetHeight());
        Commands.SetScissor(0, 0, Backbuffer->GetWidth(), Backbuffer->GetHeight());
        Commands.SetPipeline(PresentPipeline);
        Commands.SetRootConstant({ Target.GetSrvIndex(), LinearSampler.GetIndex() });
        Commands.Draw(3);
        Commands.EndRendering();
    }
    const SubmitHandle Submission = Context.Submit(Commands, Backbuffer);
    GpuSceneData.EndFrame(Submission);
    if (Overlay.Submitted)
    {
        Overlay.Submitted(Overlay.UserData, Submission);
    }
    return true;
}
