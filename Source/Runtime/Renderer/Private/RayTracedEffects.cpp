#include "RayTracedEffects.h"
#include "Profiler/IProfiler.h"
#include "RayTracingScene.h"
#include "HybridReflections.h"
#include "ScreenSpaceDenoise.h"
#include "Scene/GpuSkinning.h"

// Mirrors the RootConstant0 block of RTShadowAO.slang field for field.
struct RTConstants
{
    uint32_t FrameDataSrv;
    uint32_t LightingFrameSrv;
    uint32_t DrawsSrv;
    uint32_t MaterialsSrv;
    uint32_t TexturesSrv;
    uint32_t MaterialSampler;
    uint32_t TlasSrv;
    uint32_t NormalSrv;
    uint32_t DepthSrv;
    uint32_t OutputUav;
    uint32_t BlueNoiseSrv;
    uint32_t EnvironmentSrv;
    uint32_t IrradianceSrv;
    uint32_t BrdfLutSrv;
    uint32_t EnvironmentSampler;
    uint32_t ShadowsEnabled;
    uint32_t AoEnabled;
    uint32_t AoSamples;
    uint32_t FrameNumber;
    uint32_t AlphaTestMethod;
    uint32_t RetraceMaxDepth;
    float    AoRadius;
    float    ShadowRadius;
};
static_assert(sizeof(RTConstants) == 23 * sizeof(uint32_t));
hz::CVar        GRTShadows("r.RayTracing.Shadows", true, "Ray-traced shadows.");
hz::CVar        GRTAO("r.RayTracing.AO", true, "Ray-traced AO takes precedence over GTAO.");
hz::CVar        GRTReflections("r.RayTracing.Reflections", false, "Ray-traced reflections.");
static hz::CVar GRTAORadius("r.RayTracing.AO.Radius", 2.0f, 0.0001f, "Maximum occlusion ray distance in meters.");

void RayTracedEffects::SetAvailable(bool Supported)
{
    GHybridReflections.SetAvailable(Supported);
    GRTShadows.SetAvailable(Supported);
    GRTAO.SetAvailable(Supported);
    GRTReflections.SetAvailable(Supported);
    GRTAORadius.SetAvailable(Supported);
}

RayTracedEffects::RayTracedEffects(hz::RenderContext& Context, RayTracingScene& Scene, const hz::GPUTexture& Noise):
    RenderPass(Context, "Ray Tracing"), RayScene(Scene), BlueNoise(Noise)
{
    ASSERT(Context.SupportsRayTracing());
    MaterialSampler = Context.CreateSampler();
    ShadowPipeline = CreateComputePipeline("Renderer.RT.ShadowAO", "RayTracing/RTShadowAO.slang", "main");
    Denoiser = hz::MakeUnique<ScreenSpaceDenoise>(Context);
    ReflectionPipeline = Context.CreateRayTracingPipeline({
        .pFileName = "RayTracing/RTReflection.slang",
        .pRayGeneration = "rayGenMain",
        .missShaders = { "missMain" },
        .hitGroups = { { .Name = "ReflectionHit", .pClosestHit = "closestHitMain", .pAnyHit = "anyHitFoliage" } },
        .payloadSize = 16,
        .maxRecursionDepth = 2,
        .Name = "Renderer.RT.Reflection",
    });
    ASSERT(MaterialSampler.IsValid() && ShadowPipeline.IsValid() && ReflectionPipeline.IsValid());
}

RayTracedEffects::~RayTracedEffects() = default;

void RayTracedEffects::MarkDirty() { MarkedDirty = true; }

void RayTracedEffects::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    Out = {};
    const bool                 UseHybrid = GHybridReflections.GetBool();
    const bool                 ShadowAO = In.Lighting.TraceShadows || GRTAO.GetBool();
    const bool                 Reflections = !UseHybrid && GRTReflections.GetBool();
    hz::FrameGraphPass         Trace = FG.AddPass(GetName());
    const hz::GpuSceneBuffers& Buffers = In.View.GpuScene.GetBuffers();
    if (In.View.Skinning)
    {
        for (const hz::GpuSkinnedVertices& Vertices : In.View.Skinning->GetSkinnedVertices())
        {
            Trace.Read(&Vertices.Positions);
            Trace.Read(&Vertices.Normals);
            Trace.Read(&Vertices.Texcoords);
        }
    }
    hz::FrameGraphTexture Depth, PreviousDepth, Scratch, History, PreviousHistory, ReflectionHistory, PreviousReflection;
    if (ShadowAO || Reflections)
    {
        Trace.Read(In.Frame.Buffer);
        Trace.Read(In.Lighting.LightingFrame.Buffer);
        Trace.Read(&In.Draws.GetDrawData());
        Trace.Read(&Buffers.materials);
        Trace.Read(&Buffers.textures);
        Trace.Read(&BlueNoise);
        Trace.Read(In.Geometry.NormalMaterial);
        Trace.Read(In.Geometry.Motion);
        Trace.Read(In.Geometry.Depth);
        Depth = FG.CreateHistory({ .Name = "Renderer.RT.PreviousDepth", .Format = DepthFormat, .SizeShift = ResolutionShift });
        PreviousDepth = FG.Previous(Depth);
        Trace.Write(Depth, RESOURCE_STATE_UNDEFINED);
        Trace.Read(PreviousDepth);
    }
    // The denoiser switches these textures between SRV and UAV within this pass.
    if (ShadowAO)
    {
        Out.ShadowAO = FG.CreateTexture({ .Name = "Renderer.RT.ShadowAO", .Format = ResultFormat, .SizeShift = ResolutionShift });
        Scratch = FG.CreateTexture({ .Name = "Renderer.RT.DenoiseScratch", .Format = ScratchFormat, .SizeShift = ResolutionShift });
        History = FG.CreateHistory({ .Name = "Renderer.RT.History", .Format = HistoryFormat, .SizeShift = ResolutionShift });
        PreviousHistory = FG.Previous(History);
        Trace.Write(Out.ShadowAO, RESOURCE_STATE_UNDEFINED);
        Trace.Write(Scratch, RESOURCE_STATE_UNDEFINED);
        Trace.Write(History, RESOURCE_STATE_UNDEFINED);
        Trace.Read(PreviousHistory);
    }
    if (Reflections)
    {
        Out.Reflection = FG.CreateTexture({ .Name = "Renderer.RT.Reflection", .Format = ReflectionFormat, .SizeShift = ResolutionShift });
        ReflectionHistory =
            FG.CreateHistory({ .Name = "Renderer.RT.ReflectionHistory", .Format = ReflectionFormat, .SizeShift = ResolutionShift });
        PreviousReflection = FG.Previous(ReflectionHistory);
        Trace.Read(In.Lighting.Environment);
        Trace.Read(In.Lighting.Irradiance);
        Trace.Read(In.Lighting.BRDFLut);
        Trace.Write(Out.Reflection, RESOURCE_STATE_UNDEFINED);
        Trace.Write(ReflectionHistory, RESOURCE_STATE_UNDEFINED);
        Trace.Read(PreviousReflection);
    }
    const bool DepthValid = Depth.IsValid() && FG.HasHistory(Depth);
    Trace.Execute(
        [this, In, Out, UseHybrid, Scratch, History, PreviousHistory, Depth, PreviousDepth, ReflectionHistory, PreviousReflection,
         HistoryValid = ShadowAO && DepthValid && FG.HasHistory(History),
         ReflectionHistoryValid = Reflections && DepthValid && FG.HasHistory(ReflectionHistory)](hz::CommandList&         Cmd,
                                                                                                 const hz::PassResources& Resources)
        {
            DeferredGBuffer Geometry;
            if (Depth.IsValid())
            {
                Geometry.NormalMaterial = Resources.GetTexture(In.Geometry.NormalMaterial);
                Geometry.Depth = Resources.GetTexture(In.Geometry.Depth);
                Geometry.Motion = Resources.GetTexture(In.Geometry.Motion);
            }
            const RayTracedEffectsTargets Targets = {
                .Result = Resources.GetTexture(Out.ShadowAO),
                .Scratch = Resources.GetTexture(Scratch),
                .Reflection = Resources.GetTexture(Out.Reflection),
                .History = Resources.GetTexture(History),
                .PreviousHistory = Resources.GetTexture(PreviousHistory),
                .PreviousDepth = Resources.GetTexture(Depth),
                .PreviousFrameDepth = Resources.GetTexture(PreviousDepth),
                .ReflectionHistory = Resources.GetTexture(ReflectionHistory),
                .PreviousReflectionHistory = Resources.GetTexture(PreviousReflection),
                .HistoryValid = HistoryValid,
                .ReflectionHistoryValid = ReflectionHistoryValid,
            };
            Execute(Cmd, In.Frame, Geometry, In.View, In.Draws, In.Lighting, Targets, UseHybrid, In.FirstView);
        });

    if (!UseHybrid)
    {
        return;
    }
    Out.Reflection =
        FG.CreateTexture({ .Name = "HSR.Result", .Format = HybridReflections::ResultFormat, .Usage = hz::GraphTextureUsage::Color });
    hz::FrameGraphPass Reflect = FG.AddPass("Hybrid Reflections");
    Reflect.After(Trace); // The trace callback builds the TLAS.
    Reflect.Read(&In.Draws.GetDrawData());
    Reflect.Read(&Buffers.materials);
    Reflect.Read(In.Lighting.LightingFrame.Buffer);
    Reflect.Read(In.Lighting.LocalLights);
    Reflect.Read(In.Lighting.ActiveLocalLights);
    Reflect.Read(In.Lighting.Environment);
    Reflect.Read(In.Lighting.Irradiance);
    Reflect.Read(In.Lighting.BRDFLut);
    Reflect.Read(In.Geometry.BaseColorMetallic);
    Reflect.Read(In.Geometry.NormalMaterial);
    Reflect.Read(In.Geometry.Motion);
    Reflect.Read(In.Geometry.Depth);
    Reflect.Read(In.Lighting.ShadowMap);
    Reflect.Write(Out.Reflection, RESOURCE_STATE_UNDEFINED);
    Reflect.Execute(
        [this, In, Output = Out.Reflection](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const DeferredGBuffer Geometry = {
                .NormalMaterial = Resources.GetTexture(In.Geometry.NormalMaterial),
                .BaseColorMetallic = Resources.GetTexture(In.Geometry.BaseColorMetallic),
                .Depth = Resources.GetTexture(In.Geometry.Depth),
                .Motion = Resources.GetTexture(In.Geometry.Motion),
            };
            ExecuteHybrid(Cmd, Geometry, In.View, In.Draws, In.Lighting,
                          { .Upload = In.Upload,
                            .Camera = In.Camera,
                            .Pose = In.Pose,
                            .Output = *Resources.GetTexture(Output),
                            .ShadowMap = Resources.GetTexture(In.Lighting.ShadowMap),
                            .EnvironmentIntensity = In.EnvironmentIntensity,
                            .FrameNumber = In.FrameNumber });
        });
}

void RayTracedEffects::StoreHybridSceneColor(hz::FrameGraph& FG, hz::FrameGraphTexture Color)
{
    hz::FrameGraphPass Pass = FG.AddPass("Hybrid Reflections Color History");
    Pass.Read(Color, RESOURCE_STATE_COPY_SOURCE);
    Pass.SideEffect();
    Pass.Execute(
        [this, Color](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            if (Hybrid)
            {
                Hybrid->StoreSceneColor(Cmd, *Resources.GetTexture(Color));
            }
        });
}

void RayTracedEffects::Execute(hz::CommandList& Commands, hz::BufferSrv Frame, const DeferredGBuffer& GBuffer, const hz::SceneView& View,
                               const hz::GpuDrawList& Draws, const LightingResources& Lighting, const RayTracedEffectsTargets& Targets,
                               bool HybridEnabled, bool UpdateScene)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("RayTracedEffects::execute");
    const HistorySettings Current = { .Parameters = Settings,
                                      .Shadows = Lighting.TraceShadows,
                                      .AO = GRTAO.GetBool(),
                                      .Reflections = GRTReflections.GetBool(),
                                      .AORadius = GRTAORadius.GetFloat(),
                                      .Hybrid = HybridEnabled };
    if (!(Current == PreviousSettings))
    {
        MarkDirty();
    }
    PreviousSettings = Current;
    if (AssetRevision != View.GpuScene.GetAssetTables().revision)
    {
        MarkDirty();
    }
    AssetRevision = View.GpuScene.GetAssetTables().revision;
    if (UpdateScene)
    {
        Commands.BeginGpuTimestamp("RT Acceleration Structures");
        RayScene.Update(Commands, View, Draws);
        Commands.EndGpuTimestamp();
    }
    const bool UseHistory = !MarkedDirty;
    HybridDirty = MarkedDirty;
    MarkedDirty = false;
    if (!Targets.Result && !Targets.Reflection)
    {
        return;
    }
    const hz::GpuSceneBuffers& Buffers = View.GpuScene.GetBuffers();
    RTConstants                Constants = {
                       .FrameDataSrv = Commands.Read(Frame),
                       .LightingFrameSrv = Commands.Read(Lighting.LightingFrame),
                       .DrawsSrv = Commands.Read(Draws.GetDrawData()),
                       .MaterialsSrv = Commands.Read(Buffers.materials),
                       .TexturesSrv = Commands.Read(Buffers.textures),
                       .MaterialSampler = MaterialSampler.GetIndex(),
                       .TlasSrv = Commands.Read(RayScene.GetSceneTLAS()),
                       .NormalSrv = Commands.Read(GBuffer.NormalMaterial),
                       .DepthSrv = Commands.Read(GBuffer.Depth),
                       .OutputUav = Commands.Write(Targets.Result),
                       .BlueNoiseSrv = Commands.Read(BlueNoise),
                       .EnvironmentSrv = UINT32_MAX,
                       .IrradianceSrv = UINT32_MAX,
                       .BrdfLutSrv = UINT32_MAX,
                       .EnvironmentSampler = UINT32_MAX,
                       .ShadowsEnabled = Current.Shadows,
                       .AoEnabled = Current.AO,
                       .AoSamples = TF_MAX(Settings.AOSamples, 1u),
                       .FrameNumber = FrameIndex++,
                       .AlphaTestMethod = Settings.ShadowAlphaTestMethod,
                       .RetraceMaxDepth = Settings.RetraceMaxDepth,
                       .AoRadius = Current.AORadius,
                       .ShadowRadius = Lighting.ShadowConeRadius,
    };
    if (Targets.Result)
    {
        Commands.BeginGpuTimestamp("RT Shadow AO");
        Commands.SetPipeline(ShadowPipeline);
        Commands.SetRootConstants(Constants);
        Commands.Dispatch((Targets.Result->GetWidth() + 15) / 16, (Targets.Result->GetHeight() + 15) / 16);
        Commands.EndGpuTimestamp();
        Denoiser->DenoiseShadowAO(Commands, Frame, GBuffer, Settings, Targets, UseHistory);
    }
    Denoiser->StoreDepthHistory(Commands, Frame, *GBuffer.Depth, *Targets.PreviousDepth);
    if (!Targets.Reflection)
    {
        return;
    }
    Commands.BeginGpuTimestamp("RT Reflection");
    Constants.OutputUav = Commands.Write(Targets.Reflection);
    Constants.EnvironmentSrv = Commands.Read(Lighting.Environment);
    Constants.IrradianceSrv = Commands.Read(Lighting.Irradiance);
    Constants.BrdfLutSrv = Commands.Read(Lighting.BRDFLut);
    Constants.EnvironmentSampler = Lighting.EnvironmentSampler ? Lighting.EnvironmentSampler->GetIndex() : UINT32_MAX;
    Commands.SetPipeline(ReflectionPipeline);
    Commands.SetRootConstants(Constants);
    Commands.TraceRays(ReflectionPipeline, Targets.Reflection->GetWidth(), Targets.Reflection->GetHeight());
    Commands.EndGpuTimestamp();
    Denoiser->DenoiseReflections(Commands, Frame, GBuffer, Settings, Targets, UseHistory);
}

void RayTracedEffects::ExecuteHybrid(hz::CommandList& Commands, const DeferredGBuffer& GBuffer, const hz::SceneView& View,
                                     const hz::GpuDrawList& Draws, const LightingResources& Lighting,
                                     const HybridReflectionView& HybridView)
{
    if (!Hybrid)
    {
        Hybrid = hz::MakeUnique<HybridReflections>(Context);
    }
    Hybrid->Execute(Commands, HybridView, GBuffer, Lighting, Draws.GetDrawData(), View.GpuScene.GetBuffers().materials,
                    Commands.Read(RayScene.GetSceneTLAS()), HybridDirty);
}
