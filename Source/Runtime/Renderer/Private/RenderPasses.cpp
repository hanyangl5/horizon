#include "RenderPasses.h"
#include "Core/ICVar.h"
#include "RendererConstants.h"
#include "HybridReflections.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "Core/ILog.h"
#include "Profiler/IProfiler.h"
#include "Scene/MeshAsset.h"
#include "Scene/TextureAsset.h"
#include "Core/IMemory.h"

constexpr hz::Format DepthFormat = hz::Format::D24_UNORM_S8_UINT;
constexpr hz::Format GBufferFormats[] = {
    hz::Format::B10G11R11_UFLOAT,
    hz::Format::R10G10B10A2_UNORM,
    hz::Format::R8G8B8A8_UNORM,
    hz::Format::R8G8B8A8_UNORM,
};
constexpr const char* GBufferNames[] = {
    "Renderer.GBuffer.Emissive",
    "Renderer.GBuffer.NormalMaterial",
    "Renderer.GBuffer.BaseColorMetallic",
    "Renderer.GBuffer.MotionMaterialId",
};

static_assert(offsetof(hz::RenderInstance, current) == 32 && offsetof(hz::RenderInstance, previous) == 96);

struct GeometryBindingConstants
{
    uint32_t FrameDataSrv;
    uint32_t InstancesSrv;
    uint32_t MaterialsSrv;
    uint32_t TexturesSrv;
    uint32_t MaterialSampler;
};
static_assert(sizeof(GeometryBindingConstants) == 5 * sizeof(uint32_t));

static hz::CVar GMeshlets("r.Meshlets", true, "Draw cooked static meshes using GPU-culled meshlets.");
static hz::CVar GMeshletConeCulling("r.Meshlets.ConeCulling", false, "Cull back-facing meshlets on single-sided materials.");
static hz::CVar GClusteredLighting("r.ClusteredLighting", true, "0 uses the full light loop, 1 enables light culling.");
static hz::CVar GTemporalAA("r.TAA", false, "Temporal antialiasing.");
static hz::CVar GTransparency("r.Transparency", true, "Blended transparent surfaces.");
static hz::CVar GGTAO("r.GTAO", true, "Screen-space ambient occlusion when ray-traced AO is off.");

GBuffer::GBuffer(hz::RenderContext& Context)
{
    Pipeline = Context.CreateGraphicsPipeline({
    .shaderDesc = {
        .stages = {
            { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSIndirect", .Name = "Renderer.GeometryVS" },
            { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain", .Name = "Renderer.GeometryPS" },
        },
        .pFileName = "Geometry/Geometry.slang",
    },
    .Depth = { .depthTest = true, .depthWrite = true, .depthFunc = CMP_LEQUAL },
    .colorTargets = {
        { .Format = GBufferFormats[0] },
        { .Format = GBufferFormats[1] },
        { .Format = GBufferFormats[2] },
        { .Format = GBufferFormats[3] },
    },
    .depthStencilFormat = DepthFormat,
    .IndirectConstantCount = hz::IndirectDrawCommand::ConstantCount,
    .Name = "Renderer.GeometryPipeline",
});

    Sampler = Context.CreateSampler();
    ASSERT(Pipeline.IsValid() && Sampler.IsValid());
}

void GBuffer::Execute(hz::CommandList& Cmd, hz::BufferSrv Frame, const hz::SceneView& View, const hz::GpuDrawList& Draws,
                      const hz::GPUTexture* const (&Textures)[TextureCount], const hz::GPUTexture& Depth)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("GBuffer::execute");
    const hz::GpuSceneBuffers& Gpu = View.GpuScene.GetBuffers();
    const ClearValue           Black = {};
    const uint32_t             Width = Depth.GetWidth();
    const uint32_t             Height = Depth.GetHeight();
    Cmd.BeginGpuTimestamp("Geometry");
    Cmd.BeginRendering({
        .colorAttachments =  {
            { .pTexture = Textures[0], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE, .ClearValue = Black },
            { .pTexture = Textures[1], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE, .ClearValue = Black },
            { .pTexture = Textures[2], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE, .ClearValue = Black },
            { .pTexture = Textures[3], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE, .ClearValue = Black },
        } ,
        .depthAttachment = { .pTexture = &Depth,
                             .loadAction = LOAD_ACTION_CLEAR,
                             .storeAction = STORE_ACTION_STORE,
                             .ClearValue = { .Depth = 1.0f } },
    });
    Cmd.SetViewport(0, 0, (float)Width, (float)Height);
    Cmd.SetScissor(0, 0, Width, Height);
    Cmd.SetPipeline(Pipeline);
    const GeometryBindingConstants Binding = {
        .FrameDataSrv = Cmd.Read(Frame),
        .InstancesSrv = Cmd.Read(Gpu.instances),
        .MaterialsSrv = Cmd.Read(Gpu.materials),
        .TexturesSrv = Cmd.Read(Gpu.textures),
        .MaterialSampler = Sampler.GetIndex(),
    };
    Cmd.SetRootConstants(Binding, GeometryBindingSlot);

    Cmd.SetRootConstant({ Cmd.Read(Draws.GetDrawData()) }, GeometryDrawSlot);
    Draws.DrawIndirect(Cmd, Draws.GetOpaqueList());
    Cmd.EndRendering();
    Cmd.EndGpuTimestamp();
}

// Per-frame inputs the frame graph passes read; graph-owned textures are looked up through Targets.
struct FrameInputs
{
    hz::GpuDrawList&     Draws;
    hz::BufferSrv        Frame;
    const FrameData&     Camera;
    const Matrix4&       Pose;
    hz::FrameUploadBuffer& Upload;
    uint32_t             FrameNumber;
    bool                 WindowEncoding;
    bool                 FirstView;
    bool                 Hybrid;
    const hz::SceneView& View;
    hz::GPUSampler&      LinearSampler;
    const RenderTargets& Targets;
    LightingResources    Lighting = {};
    float                DeltaSeconds = 0.0f;
    float                EnvironmentIntensity = 0.0f;
    Vector4              EnvironmentTint = Vector4(1.0f);
    float2               SkyRotation = float2(0, 1);
    bool                 RayTracedShadows = false;
    bool                 RayTracedReflection = false;
    bool                 TemporalAAEnabled = false;
    TemporalJitter       Jitter;
    TemporalJitter       PreviousJitter;
};

template<typename T>
struct PassData
{
    T*           Module;
    FrameInputs* PendingFrame = nullptr;
};

static const FrameInputs& Inputs(const hz::FrameGraphContext& Context) { return *(const FrameInputs*)Context.FrameData; }

static DeferredGBuffer GetGBuffer(const hz::FrameGraphContext& Context)
{
    const RenderTargets& Targets = Inputs(Context).Targets;
    return { .Emissive = hz::GetFrameGraphTexture(Context, Targets.GBuffer[0]),
             .NormalMaterial = hz::GetFrameGraphTexture(Context, Targets.GBuffer[1]),
             .BaseColorMetallic = hz::GetFrameGraphTexture(Context, Targets.GBuffer[2]),
             .Depth = hz::GetFrameGraphTexture(Context, Targets.Depth) };
}

static void ExecuteDeferredLighting(const hz::FrameGraphContext& Pass, void* UserData)
{
    const FrameInputs&   Frame = Inputs(Pass);
    const RenderTargets& Targets = Frame.Targets;
    LightingResources    Lighting = Frame.Lighting;
    Lighting.ShadowMap = hz::GetFrameGraphTexture(Pass, Targets.ShadowMap);
    Lighting.GTAO = hz::GetFrameGraphTexture(Pass, Targets.Occlusion);
    Lighting.RTShadowAO = Frame.RayTracedShadows ? hz::GetFrameGraphTexture(Pass, Targets.RTResult) : nullptr;
    Lighting.RTReflection = Frame.Hybrid                ? hz::GetFrameGraphTexture(Pass, Targets.HybridReflection)
                            : Frame.RayTracedReflection ? hz::GetFrameGraphTexture(Pass, Targets.RTReflection)
                                                        : nullptr;
    static_cast<DeferredLighting*>(UserData)->Execute(Pass.Commands, Frame.Frame, GetGBuffer(Pass), Lighting,
                                                      *hz::GetFrameGraphTexture(Pass, Targets.SceneColor));
}

static hz::FrameGraphTexture ViewportTexture(hz::FrameGraph* Graph, hz::Format Format, const char* Name, bool RenderTarget,
                                             uint32_t SizeShift = 0, bool History = false)
{
    const DescriptorType Storage = (DescriptorType)(DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE);
    return hz::AddFrameGraphTexture(
        Graph, { .Texture = { .Format = Format,
                              .StartState = RenderTarget ? RESOURCE_STATE_RENDER_TARGET : RESOURCE_STATE_UNORDERED_ACCESS,
                              .Descriptors = RenderTarget ? DESCRIPTOR_TYPE_TEXTURE : Storage,
                              .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                              .GetRenderTarget = RenderTarget,
                              .Name = Name },
                 .SizeShift = SizeShift,
                 .History = History });
}

void hz::SceneRenderer::BuildGraph(RenderViewState& State)
{
    using Use = hz::FrameGraphTextureUse;
    constexpr hz::FrameGraphAccess Read = hz::FrameGraphAccessRead;
    constexpr hz::FrameGraphAccess Optional = hz::FrameGraphAccessReadOptional;
    constexpr hz::FrameGraphAccess History = hz::FrameGraphAccessReadHistory;
    constexpr hz::FrameGraphAccess Write = hz::FrameGraphAccessWrite;
    constexpr hz::FrameGraphAccess Modify = hz::FrameGraphAccessModify;
    hz::FrameGraph*                G = State.Graph;
    RenderTargets&                 T = State.Targets;
    for (uint32_t Index = 0; Index < GBuffer::TextureCount; ++Index)
    {
        T.GBuffer[Index] = ViewportTexture(G, GBufferFormats[Index], GBufferNames[Index], true);
    }
    T.Depth = hz::AddFrameGraphTexture(G, { .Texture = { .Format = DepthFormat,
                                                         .StartState = RESOURCE_STATE_DEPTH_WRITE,
                                                         .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                                         .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                                         .GetRenderTarget = true,
                                                         .Name = "Renderer.Depth" } });
    T.ShadowMap = hz::AddFrameGraphTexture(G, { .Texture = { .Width = ShadowMap::Resolution,
                                                             .Height = ShadowMap::Resolution,
                                                             .Format = ShadowMap::DepthFormat,
                                                             .StartState = RESOURCE_STATE_DEPTH_WRITE,
                                                             .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                                             .GetRenderTarget = true,
                                                             .Name = "Renderer.ShadowMap" } });
    T.Occlusion = ViewportTexture(G, GTAO::TargetFormat, "Renderer.GTAO", false);
    T.OcclusionScratch = ViewportTexture(G, GTAO::TargetFormat, "Renderer.GTAO.Half", false, 1);
    T.RTResult = ViewportTexture(G, RayTracedEffects::ResultFormat, "Renderer.RT.ShadowAO", false, RayTracedEffects::ResolutionShift);
    T.RTScratch =
        ViewportTexture(G, RayTracedEffects::ScratchFormat, "Renderer.RT.DenoiseScratch", false, RayTracedEffects::ResolutionShift);
    T.HybridReflection = ViewportTexture(G, HybridReflections::ResultFormat, "HSR.Result", true);
    T.RTReflection =
        ViewportTexture(G, RayTracedEffects::ReflectionFormat, "Renderer.RT.Reflection", false, RayTracedEffects::ResolutionShift);
    T.RTReflectionHistory = ViewportTexture(G, RayTracedEffects::ReflectionFormat, "Renderer.RT.ReflectionHistory", false,
                                            RayTracedEffects::ResolutionShift, true);
    T.RTHistory =
        ViewportTexture(G, RayTracedEffects::HistoryFormat, "Renderer.RT.History", false, RayTracedEffects::ResolutionShift, true);
    T.RTPreviousDepth =
        ViewportTexture(G, RayTracedEffects::DepthFormat, "Renderer.RT.PreviousDepth", false, RayTracedEffects::ResolutionShift, true);
    T.SceneColor = ViewportTexture(G, DeferredLighting::ColorFormat, "Renderer.DeferredLighting.Color", true);
    T.OITHeads = ViewportTexture(G, Transparency::HeadsFormat, "Renderer.OIT.Heads", false);
    T.TransparentColor = ViewportTexture(G, Transparency::ColorFormat, "Renderer.OIT.Resolved", false);
    T.TemporalColor = ViewportTexture(G, TemporalAA::HistoryFormat, "Renderer.TAA.History", false, 0, true);
    const DescriptorType RawStorage = (DescriptorType)(DESCRIPTOR_TYPE_BUFFER_RAW | DESCRIPTOR_TYPE_RW_BUFFER_RAW);
    // One fragment per pixel on average, as before.
    T.OITNodes = hz::AddFrameGraphBuffer(G, { .Buffer = { .StructStride = 4,
                                                          .Name = "Renderer.OIT.Nodes",
                                                          .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                          .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                          .Descriptors = RawStorage },
                                              .BytesPerPixel = Transparency::NodeBytes });
    T.OITCounters = hz::AddFrameGraphBuffer(G, { .Buffer = { .Size = 16,
                                                             .ElementCount = 4,
                                                             .Name = "Renderer.OIT.Counters",
                                                             .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                             .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                             .Descriptors = RawStorage } });
    const DescriptorType Storage = (DescriptorType)(DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE);
    T.Histogram = hz::AddFrameGraphTexture(G, { .Texture = { .Width = PostEffectsTargets::HistogramBins,
                                                             .Height = PostEffectsTargets::HistogramRows,
                                                             .Format = hz::Format::R32_UINT,
                                                             .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                             .Descriptors = Storage,
                                                             .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                                             .Name = "Renderer.HDR.Histogram" } });
    // Bloom follows the render size so the glare keeps its screen-space radius; level 0 is half the viewport.
    for (uint32_t Level = 0; Level < PostEffectsTargets::BloomLevels; ++Level)
    {
        T.BloomDown[Level] = ViewportTexture(G, PostEffects::BloomFormat, "Renderer.HDR.BloomDown", false, Level + 1);
        if (Level + 1 < PostEffectsTargets::BloomLevels)
        {
            T.BloomUp[Level] = ViewportTexture(G, PostEffects::BloomFormat, "Renderer.HDR.BloomUp", false, Level + 1);
        }
    }
    T.AdaptedLuminance = hz::AddFrameGraphTexture(G, { .Texture = { .Width = 1,
                                                                    .Height = 1,
                                                                    .Format = PostEffects::AdaptedFormat,
                                                                    .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                                    .Descriptors = Storage,
                                                                    .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                                                    .Name = "Renderer.HDR.AdaptedLuminance" },
                                                       .History = true });
    T.Output = hz::ImportFrameGraphTexture(G, { .Name = "View output", .Output = true });
    T.PrimitiveVisibility = hz::ImportFrameGraphBuffer(G, { .Name = "PrimitiveVisibility" });
    T.DrawLists = hz::ImportFrameGraphBuffer(G, { .Name = "DrawLists" });

    // Culling resets the list counters. BuildDrawCommands appends to them.
    const hz::FrameGraphBufferUse WriteVisibility[] = { { T.PrimitiveVisibility, Write }, { T.DrawLists, Write } };
    const hz::FrameGraphBufferUse BuildLists[] = { { T.PrimitiveVisibility, Read }, { T.DrawLists, Modify } };
    T.SkinnedVertices = hz::ImportFrameGraphBuffer(G, { .Name = "SkinnedVertices" });
    const hz::FrameGraphBufferUse WriteSkinned[] = { { T.SkinnedVertices, hz::FrameGraphAccessWrite } };
    const hz::FrameGraphBufferUse ReadSkinned[] = { { T.SkinnedVertices, hz::FrameGraphAccessRead } };
    const hz::FrameGraphBufferUse ReadLists[] = { { T.DrawLists, hz::FrameGraphAccessRead },
                                                  { T.SkinnedVertices, hz::FrameGraphAccessRead } };
    State.SkinningGraphPass = hz::AddFrameGraphPass(G,
                                                    {
                                                        .Name = "Skinning",
                                                        .Execute =
                                                            [](const hz::FrameGraphContext& Pass, void* UserData)
                                                        {
                                                            const FrameInputs& Frame = Inputs(Pass);
                                                            static_cast<SkinningPass*>(UserData)->Execute(Pass.Commands,
                                                                                                          *Frame.View.Skinning);
                                                        },
                                                        .UserData = SkinningCompute.Get(),
                                                        .Buffers = WriteSkinned,
                                                    });
    hz::AddFrameGraphPass(G,
                          {
                              .Name = "Culling",
                              .Execute =
                                  [](const hz::FrameGraphContext& Pass, void* UserData)
                              {
                                  const FrameInputs& Frame = Inputs(Pass);
                                  static_cast<FrustumCulling*>(UserData)->Execute(Pass.Commands, Frame.Camera, Frame.View, Frame.Draws);
                              },
                              .UserData = Culling.Get(),
                              .Buffers = WriteVisibility,
                          });
    hz::AddFrameGraphPass(G,
                          {
                              .Name = "BuildDrawCommands",
                              .Execute =
                                  [](const hz::FrameGraphContext& Pass, void* UserData)
                              {
                                  const FrameInputs& Frame = Inputs(Pass);
                                  static_cast<BuildDrawCommands*>(UserData)->Execute(Pass.Commands, Frame.View, Frame.Draws, Frame.Frame,
                                                                                     GMeshletConeCulling.GetBool());
                              },
                              .UserData = DrawCommandBuilder.Get(),
                              .Buffers = BuildLists,
                          });
    T.TileLightBitMasks = hz::AddFrameGraphBuffer(G, ClusteredLighting::GetTileMaskDesc());
    const hz::FrameGraphBufferUse WriteMasks[] = { { T.TileLightBitMasks, Write } };
    const hz::FrameGraphBufferUse ReadMasks[] = { { T.TileLightBitMasks, Optional } };
    State.LightMaskPass =
        hz::AddFrameGraphPass(G,
                              {
                                  .Name = "BuildLightTileMasks",
                                  .Execute =
                                      [](const hz::FrameGraphContext& Pass, void* UserData)
                                  {
                                      const FrameInputs& Frame = Inputs(Pass);
                                      if (Frame.Lighting.TileLightBitMasks)
                                      {
                                          static_cast<ClusteredLighting*>(UserData)->BuildLightTileMasks(
                                              Pass.Commands, Frame.Camera, *Frame.Lighting.TileLightBitMasks, *Frame.Lighting.LocalLights,
                                              *Frame.Lighting.ActiveLocalLights, Frame.View.GpuScene.GetActiveLocalLightCount());
                                      }
                                  },
                                  .UserData = Clusters.Get(),
                                  .Buffers = WriteMasks,
                              });
    const Use ShadowUses[] = { { T.ShadowMap, Write } };
    hz::AddFrameGraphPass(G,
                          {
                              .Name = "Shadows",
                              .Execute =
                                  [](const hz::FrameGraphContext& Pass, void* UserData)
                              {
                                  const FrameInputs& Frame = Inputs(Pass);
                                  static_cast<ShadowMap*>(UserData)->Execute(Pass.Commands, Frame.View, Frame.Draws,
                                                                             *hz::GetFrameGraphTexture(Pass, Frame.Targets.ShadowMap));
                              },
                              .UserData = Shadows.Get(),
                              .Textures = ShadowUses,
                              .Buffers = ReadLists,
                          });
    const Use GBufferUses[] = { { T.GBuffer[0], Write },
                                { T.GBuffer[1], Write },
                                { T.GBuffer[2], Write },
                                { T.GBuffer[3], Write },
                                { T.Depth, Write } };
    hz::AddFrameGraphPass(G,
                          {
                              .Name = "GBuffer",
                              .Execute =
                                  [](const hz::FrameGraphContext& Pass, void* UserData)
                              {
                                  const FrameInputs&    Frame = Inputs(Pass);
                                  const hz::GPUTexture* Textures[GBuffer::TextureCount];
                                  for (uint32_t Index = 0; Index < GBuffer::TextureCount; ++Index)
                                  {
                                      Textures[Index] = hz::GetFrameGraphTexture(Pass, Frame.Targets.GBuffer[Index]);
                                  }
                                  static_cast<GBuffer*>(UserData)->Execute(Pass.Commands, Frame.Frame, Frame.View, Frame.Draws, Textures,
                                                                           *hz::GetFrameGraphTexture(Pass, Frame.Targets.Depth));
                              },
                              .UserData = GBufferPass.Get(),
                              .Textures = GBufferUses,
                              .Buffers = ReadLists,
                          });
    const Use GTAOUses[] = { { T.Depth, Read }, { T.GBuffer[1], Read }, { T.Occlusion, Write }, { T.OcclusionScratch, Write } };
    State.GTAOGraphPass = hz::AddFrameGraphPass(
        G,
        {
            .Name = "GTAO",
            .Execute =
                [](const hz::FrameGraphContext& Pass, void* UserData)
            {
                const FrameInputs& Frame = Inputs(Pass);
                static_cast<GTAO*>(UserData)->Execute(Pass.Commands, Frame.Frame, *hz::GetFrameGraphTexture(Pass, Frame.Targets.Depth),
                                                      *hz::GetFrameGraphTexture(Pass, Frame.Targets.GBuffer[1]),
                                                      *hz::GetFrameGraphTexture(Pass, Frame.Targets.Occlusion),
                                                      *hz::GetFrameGraphTexture(Pass, Frame.Targets.OcclusionScratch));
            },
            .UserData = GroundTruthAO.Get(),
            .Textures = GTAOUses,
        });
    const Use RTUses[] = { { T.GBuffer[1], Read },
                           { T.GBuffer[3], Read },
                           { T.Depth, Read },
                           { T.RTResult, Write },
                           { T.RTScratch, Write },
                           { T.RTReflection, Write },
                           { T.RTHistory, History },
                           { T.RTHistory, Write },
                           { T.RTPreviousDepth, History },
                           { T.RTReflectionHistory, History },
                           { T.RTReflectionHistory, Write },
                           { T.RTPreviousDepth, Write } };
    State.RayTracingPass =
        hz::AddFrameGraphPass(G,
                              {
                                  .Name = "Ray Tracing",
                                  .Execute =
                                      [](const hz::FrameGraphContext& Pass, void* UserData)
                                  {
                                      const FrameInputs&            Frame = Inputs(Pass);
                                      const RenderTargets&          Targets = Frame.Targets;
                                      LightingResources             Lighting = Frame.Lighting;
                                      const RayTracedEffectsTargets RTTargets = {
                                          .Result = hz::GetFrameGraphTexture(Pass, Targets.RTResult),
                                          .Scratch = hz::GetFrameGraphTexture(Pass, Targets.RTScratch),
                                          .Reflection = hz::GetFrameGraphTexture(Pass, Targets.RTReflection),
                                          .History = hz::GetFrameGraphTexture(Pass, Targets.RTHistory),
                                          .PreviousHistory = hz::GetFrameGraphHistory(Pass, Targets.RTHistory),
                                          .PreviousDepth = hz::GetFrameGraphTexture(Pass, Targets.RTPreviousDepth),
                                          .PreviousFrameDepth = hz::GetFrameGraphHistory(Pass, Targets.RTPreviousDepth),
                                          .ReflectionHistory = hz::GetFrameGraphTexture(Pass, Targets.RTReflectionHistory),
                                          .PreviousReflectionHistory = hz::GetFrameGraphHistory(Pass, Targets.RTReflectionHistory),
                                          .HistoryValid = hz::IsFrameGraphHistoryValid(Pass, Targets.RTHistory) &&
                                                          hz::IsFrameGraphHistoryValid(Pass, Targets.RTPreviousDepth),
                                          .ReflectionHistoryValid = hz::IsFrameGraphHistoryValid(Pass, Targets.RTReflectionHistory),
                                      };
                                      static_cast<RayTracedEffects*>(UserData)->Execute(
                                          Pass.Commands, Frame.Frame,
                                          { .NormalMaterial = hz::GetFrameGraphTexture(Pass, Targets.GBuffer[1]),
                                            .Depth = hz::GetFrameGraphTexture(Pass, Targets.Depth),
                                            .Motion = hz::GetFrameGraphTexture(Pass, Targets.GBuffer[3]) },
                                          Frame.View, Frame.Draws, Lighting, RTTargets, Frame.Hybrid, Frame.FirstView);
                                  },
                                  .UserData = &State.RayTracing,
                                  .Textures = RTUses,
                                  .Buffers = ReadSkinned,
                              });
    State.HybridPass =
        hz::AddFrameGraphPass(G,
                              { .Name = "Hybrid Reflections",
                                .Execute =
                                    [](const hz::FrameGraphContext& Pass, void* UserData)
                                {
                                    const FrameInputs&   Frame = Inputs(Pass);
                                    const RenderTargets& T = Frame.Targets;
                                    DeferredGBuffer      GBuffer = GetGBuffer(Pass);
                                    GBuffer.Motion = hz::GetFrameGraphTexture(Pass, T.GBuffer[3]);
                                    LightingResources Light = Frame.Lighting;
                                    Light.ShadowMap = hz::GetFrameGraphTexture(Pass, T.ShadowMap);
                                    const HybridReflectionView View = { .Upload = Frame.Upload,
                                                                        .Camera = Frame.Camera,
                                                                        .Pose = Frame.Pose,
                                                                        .Output = *hz::GetFrameGraphTexture(Pass, T.HybridReflection),
                                                                        .EnvironmentIntensity = Frame.EnvironmentIntensity,
                                                                        .FrameNumber = Frame.FrameNumber };
                                    static_cast<RayTracedEffects*>(UserData)->ExecuteHybrid(Pass.Commands, GBuffer, Frame.View, Frame.Draws,
                                                                                            Light, View);
                                },
                                .UserData = &State.RayTracing,
                                .Buffers = ReadSkinned },
                              { { Read, { T.GBuffer[0], T.GBuffer[1], T.GBuffer[2], T.GBuffer[3], T.Depth, T.ShadowMap, T.RTResult } },
                                { Write, { T.HybridReflection } } });
    hz::AddFrameGraphPass(G, { .Name = "Lighting", .Execute = ExecuteDeferredLighting, .UserData = Lighting.Get(), .Buffers = ReadMasks },
                          { { Read, { T.GBuffer[0], T.GBuffer[1], T.GBuffer[2], T.Depth, T.ShadowMap } },
                            { Optional, { T.Occlusion, T.RTResult, T.RTReflection, T.HybridReflection } },
                            { Write, { T.SceneColor } } });
    const Use EnvironmentUses[] = { { T.SceneColor, Modify }, { T.Depth, Read } };
    hz::AddFrameGraphPass(G,
                          {
                              .Name = "Environment",
                              .Execute =
                                  [](const hz::FrameGraphContext& Pass, void* UserData)
                              {
                                  const FrameInputs& Frame = Inputs(Pass);
                                  static_cast<EnvironmentPass*>(UserData)->Execute(
                                      Pass.Commands, Frame.Frame, *hz::GetFrameGraphTexture(Pass, Frame.Targets.SceneColor),
                                      *hz::GetFrameGraphTexture(Pass, Frame.Targets.Depth), Frame.EnvironmentIntensity,
                                      Frame.EnvironmentTint, *Frame.Lighting.Environment, Frame.SkyRotation);
                              },
                              .UserData = Environment.Get(),
                              .Textures = EnvironmentUses,
                          });
    State.HybridHistoryPass =
        hz::AddFrameGraphPass(G,
                              { .Name = "Hybrid Reflections Color History",
                                .Execute =
                                    [](const hz::FrameGraphContext& Pass, void* UserData)
                                {
                                    static_cast<RayTracedEffects*>(UserData)->StoreHybridSceneColor(
                                        Pass.Commands, *hz::GetFrameGraphTexture(Pass, Inputs(Pass).Targets.SceneColor));
                                },
                                .UserData = &State.RayTracing,
                                .SideEffects = true },
                              { { Read, { T.SceneColor } } });
    const Use                     TransparencyUses[] = { { T.Depth, Read },
                                                         { T.ShadowMap, Read },
                                                         { T.SceneColor, Read },
                                                         { T.OITHeads, Write },
                                                         { T.TransparentColor, Write } };
    const hz::FrameGraphBufferUse TransparencyBuffers[] = { { T.OITNodes, Write }, { T.OITCounters, Write } };
    const hz::FrameGraphBufferUse TransparencyAllBuffers[] = { TransparencyBuffers[0], TransparencyBuffers[1], ReadLists[0], ReadLists[1],
                                                               ReadMasks[0] };
    State.TransparencyPass = hz::AddFrameGraphPass(
        G,
        {
            .Name = "Transparency",
            .Execute =
                [](const hz::FrameGraphContext& Pass, void* UserData)
            {
                const FrameInputs&   Frame = Inputs(Pass);
                const RenderTargets& Targets = Frame.Targets;
                LightingResources    Lighting = Frame.Lighting;
                Lighting.ShadowMap = hz::GetFrameGraphTexture(Pass, Targets.ShadowMap);
                const TransparencyTargets OITTargets = { .Heads = hz::GetFrameGraphTexture(Pass, Targets.OITHeads),
                                                         .Color = hz::GetFrameGraphTexture(Pass, Targets.TransparentColor),
                                                         .Nodes = hz::GetFrameGraphBuffer(Pass, Targets.OITNodes),
                                                         .Counters = hz::GetFrameGraphBuffer(Pass, Targets.OITCounters) };
                static_cast<::Transparency*>(UserData)->Execute(Pass.Commands, Frame.Frame, *hz::GetFrameGraphTexture(Pass, Targets.Depth),
                                                                Frame.View, Frame.Draws, Lighting,
                                                                *hz::GetFrameGraphTexture(Pass, Targets.SceneColor), OITTargets);
            },
            .UserData = Transparency.Get(),
            .Textures = TransparencyUses,
            .Buffers = TransparencyAllBuffers,
        });
    const Use TemporalUses[] = { { T.SceneColor, Read }, { T.TransparentColor, Optional }, { T.Depth, Read },
                                 { T.GBuffer[3], Read }, { T.TemporalColor, History },     { T.TemporalColor, Write } };
    State.TemporalAAPass = hz::AddFrameGraphPass(
        G,
        {
            .Name = "Temporal AA",
            .Execute =
                [](const hz::FrameGraphContext& Pass, void* UserData)
            {
                const FrameInputs&     Frame = Inputs(Pass);
                const RenderTargets&   Targets = Frame.Targets;
                const hz::GPUTexture*  Opaque = hz::GetFrameGraphTexture(Pass, Targets.SceneColor);
                const hz::GPUTexture*  Transparent = hz::GetFrameGraphTexture(Pass, Targets.TransparentColor);
                const hz::GPUTexture*  History = hz::IsFrameGraphHistoryValid(Pass, Targets.TemporalColor)
                                                     ? hz::GetFrameGraphHistory(Pass, Targets.TemporalColor)
                                                     : nullptr;
                const hz::GPUTexture&  Output = *hz::GetFrameGraphTexture(Pass, Targets.TemporalColor);
                const TemporalAAInputs ResolveInputs = {
                    .Color = Transparent ? Transparent : Opaque,
                    .Opaque = Transparent ? Opaque : nullptr,
                    .Depth = hz::GetFrameGraphTexture(Pass, Targets.Depth),
                    .Motion = hz::GetFrameGraphTexture(Pass, Targets.GBuffer[3]),
                    .History = History,
                };
                static_cast<TemporalAA*>(UserData)->Execute(Pass.Commands, Frame.Frame, Frame.LinearSampler, ResolveInputs, Output,
                                                            Frame.Jitter, Frame.PreviousJitter);
            },
            .UserData = Antialiasing.Get(),
            .Textures = TemporalUses,
        });
    Use      PostUses[5 + 2 * PostEffectsTargets::BloomLevels - 1 + 2];
    uint32_t PostUseCount = 0;
    PostUses[PostUseCount++] = { T.SceneColor, Read };
    PostUses[PostUseCount++] = { T.TransparentColor, Optional };
    PostUses[PostUseCount++] = { T.TemporalColor, Optional };
    PostUses[PostUseCount++] = { T.Output, Write };
    PostUses[PostUseCount++] = { T.Histogram, Write };
    for (hz::FrameGraphTexture Texture : T.BloomDown)
    {
        PostUses[PostUseCount++] = { Texture, Write };
    }
    for (hz::FrameGraphTexture Texture : T.BloomUp)
    {
        PostUses[PostUseCount++] = { Texture, Write };
    }
    PostUses[PostUseCount++] = { T.AdaptedLuminance, History };
    PostUses[PostUseCount++] = { T.AdaptedLuminance, Write };
    ASSERT(PostUseCount == TF_ARRAY_COUNT(PostUses));
    hz::AddFrameGraphPass(
        G,
        {
            .Name = "Post",
            .Execute =
                [](const hz::FrameGraphContext& Pass, void* UserData)
            {
                const FrameInputs&   Frame = Inputs(Pass);
                const RenderTargets& Targets = Frame.Targets;
                PostEffectsTargets   PostTargets = { .Histogram = hz::GetFrameGraphTexture(Pass, Targets.Histogram),
                                                     .PreviousAdapted = hz::GetFrameGraphHistory(Pass, Targets.AdaptedLuminance),
                                                     .Adapted = hz::GetFrameGraphTexture(Pass, Targets.AdaptedLuminance),
                                                     .AdaptedValid = hz::IsFrameGraphHistoryValid(Pass, Targets.AdaptedLuminance),
                                                     .InversePreExposure = 1.0f / Frame.Camera.PreExposure };
                for (uint32_t Level = 0; Level < PostEffectsTargets::BloomLevels; ++Level)
                {
                    PostTargets.BloomDown[Level] = hz::GetFrameGraphTexture(Pass, Targets.BloomDown[Level]);
                }
                for (uint32_t Level = 0; Level + 1 < PostEffectsTargets::BloomLevels; ++Level)
                {
                    PostTargets.BloomUp[Level] = hz::GetFrameGraphTexture(Pass, Targets.BloomUp[Level]);
                }
                const hz::GPUTexture* Temporal = Frame.TemporalAAEnabled ? hz::GetFrameGraphTexture(Pass, Targets.TemporalColor) : nullptr;
                const hz::GPUTexture* Transparent = hz::GetFrameGraphTexture(Pass, Targets.TransparentColor);
                const hz::GPUTexture& SceneColor = Temporal      ? *Temporal
                                                   : Transparent ? *Transparent
                                                                 : *hz::GetFrameGraphTexture(Pass, Targets.SceneColor);
                static_cast<PostEffects*>(UserData)->Execute(Pass.Commands, SceneColor, *hz::GetFrameGraphTexture(Pass, Targets.Output),
                                                             Frame.DeltaSeconds, PostTargets, Frame.WindowEncoding);
            },
            .UserData = &State.PostProcessing,
            .Textures = PostUses,
        });
}

hz::SceneRenderer::SceneRenderer(RenderContext& RenderContext, RenderScene& RenderScene, AssetManager& AssetManager):
    Context(RenderContext), Scene(RenderScene), Assets(AssetManager), Draws(Context), GpuSceneData(Scene, Assets, Context),
    Skinning(Scene, Assets, Context), RayScene(Context)
{
    ASSERT(Context.IsValid());
    Culling = hz::MakeUnique<FrustumCulling>(Context);
    DrawCommandBuilder = hz::MakeUnique<BuildDrawCommands>(Context);
    SkinningCompute = hz::MakeUnique<SkinningPass>(Context);
    GBufferPass = hz::MakeUnique<GBuffer>(Context);
    Lighting = hz::MakeUnique<DeferredLighting>(Context);
    Clusters = hz::MakeUnique<ClusteredLighting>(Context);
    GroundTruthAO = hz::MakeUnique<GTAO>(Context);
    Environment = hz::MakeUnique<EnvironmentPass>(Context, DeferredLighting::ColorFormat);
    Shadows = hz::MakeUnique<ShadowMap>(Context);
    Transparency = hz::MakeUnique<::Transparency>(Context);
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
    Views.PushBack(MakeUnique<RenderViewState>(Context, RayScene, Noise, GpuSceneData.GetFrameResources()));
    BuildGraph(*Views[0]);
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

void hz::SceneRenderer::Record(RenderViewState& State, const GPUTexture& Target, CommandList& Commands, const SceneView& View,
                               float DeltaSeconds, bool FirstView, bool WindowEncoding, const RenderOverlay* Overlay)
{
    FrameUploadBuffer&      Upload = State.Upload;
    FrameGraph*          Graph = State.Graph;
    const RenderTargets& Targets = State.Targets;
    const float             PreExposure = State.PostProcessing.GetPreExposure(IsFrameGraphHistoryValid(*Graph, Targets.AdaptedLuminance));
    const hz::RenderCamera* Camera = Scene.GetCamera(State.CameraId);
    ASSERT(Camera);
    const hz::RenderCamera& CameraState = *Camera;
    const float             AspectInverse = (float)Target.GetHeight() / (float)Target.GetWidth();
    const TemporalJitter    Jitter =
        GTemporalAA.GetBool() ? TemporalAA::GetJitter(FrameNumber, Target.GetWidth(), Target.GetHeight()) : TemporalJitter{};
    if (GTemporalAA.GetBool() && !State.TemporalAAWasEnabled)
    {
        hz::InvalidateFrameGraphHistory(Graph, Targets.TemporalColor);
    }
    const Matrix4        Current = CameraViewProjection(CameraState.current, CameraState.lens, AspectInverse, Jitter);
    const FrameData      FrameValues = { .ViewProjection = Current,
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
    const hz::BufferSrv  Frame = Upload.UploadStructured(&FrameValues, sizeof(FrameValues));
    ASSERT(Frame.IsValid());
    // Frame shape the passes depend on.
    const bool                 RayTracingReady = State.RayTracing.IsSupported();
    LightingFrameData          LightingData = { .RTShadowEnabled = 0,
                                                .RTAOEnabled = RayTracingReady && GRTAO.GetBool() ? 1u : 0u,
                                                .EnvironmentMipCount = Environment->GetPrefilteredMipCount(),
                                                .RTAOPower = State.RayTracing.Settings.AOPower };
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
            LightingData.RTShadowEnabled = Light.CastShadows && RayTracingReady &&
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
    LightingData.ShadowViewProjection = Shadows->Prepare(View, LightingData.LightDirection.getXYZ(), Upload);
    const hz::GPUBuffer& TileMasks = hz::GetAllocatedFrameGraphBuffer(*Graph, Targets.TileLightBitMasks);
    const bool           Clustered = GClusteredLighting.GetBool() && LightingData.LocalLightCount &&
                           Clusters->Prepare(LightingData, Upload, TileMasks, Scene.GetLights(), ActiveLights, FrameValues);
    LightingData.HybridReflectionsEnabled = RayTracingReady && GHybridReflections.GetBool();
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
    const hz::GPUBuffer* Masks = LightingData.ClusterLightingTileLightBitMasksSrv != UINT32_MAX ? &TileMasks : nullptr;
    hz::SetFrameGraphPassEnabled(Graph, State.LightMaskPass, Masks != nullptr);
    // Ray traced AO replaces the screen space term.
    hz::SetFrameGraphPassEnabled(Graph, State.GTAOGraphPass, GGTAO.GetBool() && !LightingData.RTAOEnabled);
    hz::SetFrameGraphPassEnabled(
        Graph, State.RayTracingPass,
        RayTracingReady && (LightingData.RTShadowEnabled || GRTAO.GetBool() || GRTReflections.GetBool() || GHybridReflections.GetBool()));
    hz::SetFrameGraphPassEnabled(Graph, State.HybridHistoryPass, RayTracingReady && GHybridReflections.GetBool());
    hz::SetFrameGraphPassEnabled(Graph, State.HybridPass, RayTracingReady && GHybridReflections.GetBool());
    hz::SetFrameGraphPassEnabled(Graph, State.TransparencyPass, GTransparency.GetBool());
    hz::SetFrameGraphPassEnabled(Graph, State.TemporalAAPass, GTemporalAA.GetBool());
    hz::SetFrameGraphTextureImport(Graph, Targets.Output, &Target);
    hz::SetFrameGraphBufferImport(Graph, Targets.PrimitiveVisibility, &Draws.GetPrimitiveVisibility());
    hz::SetFrameGraphBufferImport(Graph, Targets.DrawLists, &Draws.GetDrawCounts());
    // Stands for every skinned stream; the passes fetch the streams through the draw list.
    hz::SetFrameGraphBufferImport(Graph, Targets.SkinnedVertices, Frame.Buffer);
    hz::SetFrameGraphPassEnabled(Graph, State.SkinningGraphPass, FirstView && Skinning.GetJobCount() > 0);
    FrameInputs Inputs = { .Draws = Draws,
                           .Frame = Frame,
                           .Camera = FrameValues,
                           .Pose = CameraState.current,
                           .Upload = Upload,
                           .FrameNumber = FrameNumber,
                           .WindowEncoding = WindowEncoding,
                           .FirstView = FirstView,
                           .Hybrid = RayTracingReady && GHybridReflections.GetBool(),
                           .View = View,
                           .LinearSampler = LinearSampler,
                           .Targets = Targets,
                           .Lighting = { .LightingFrame = LightFrame,
                                         .TraceShadows = LightingData.RTShadowEnabled != 0,
                                         .ShadowConeRadius = ShadowConeRadius,
                                         .ShadowComparisonSampler = &Shadows->GetShadowComparisonSampler(),
                                         .Environment = SkyEnvironment,
                                         .Irradiance = SkyIrradiance,
                                         .BRDFLut = &Environment->GetBrdfLut(),
                                         .EnvironmentSampler = &Environment->GetSampler(),
                                         .LocalLights = LightingData.LocalLightCount ? &SceneBuffers.localLights : nullptr,
                                         .ActiveLocalLights = LightingData.LocalLightCount ? &SceneBuffers.activeLocalLights : nullptr,
                                         .TileLightBitMasks = Masks },
                           .DeltaSeconds = DeltaSeconds,
                           .EnvironmentIntensity = LightingData.EnvironmentIntensity,
                           .EnvironmentTint = LightingData.EnvironmentTint,
                           .SkyRotation = SkyRotation,
                           .RayTracedShadows = RayTracingReady && (LightingData.RTShadowEnabled || GRTAO.GetBool()),
                           .RayTracedReflection = RayTracingReady && GRTReflections.GetBool(),
                           .TemporalAAEnabled = GTemporalAA.GetBool(),
                           .Jitter = Jitter,
                           .PreviousJitter = State.PreviousJitter };
    hz::ExecuteFrameGraph(Graph, Commands, &Inputs);

    if (Overlay && Overlay->Record)
    {
        Overlay->Record(Overlay->UserData, Context, Commands, Target, Frame, View, Draws, GBufferPass->Sampler, GTransparency.GetBool(),
                        Jitter.X, Jitter.Y);
    }
    State.PreviousJitter = Jitter;
    State.PreviousPreExposure = PreExposure;
    State.TemporalAAWasEnabled = GTemporalAA.GetBool();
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
    if (!ResizeFrameGraph(State.Graph, Target.GetWidth(), Target.GetHeight()))
    {
        return false;
    }
    State.PostProcessing.Resize(Target.GetFormat());
    if (State.CameraId != View.Camera)
    {
        for (FrameGraphTexture History : { State.Targets.TemporalColor, State.Targets.RTHistory, State.Targets.RTReflectionHistory,
                                           State.Targets.RTPreviousDepth, State.Targets.AdaptedLuminance })
        {
            InvalidateFrameGraphHistory(State.Graph, History);
        }
        State.CameraId = View.Camera;
        State.RayTracing.MarkDirty();
        State.PreviousJitter = {};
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
            Views.PushBack(MakeUnique<RenderViewState>(Context, RayScene, Noise, GpuSceneData.GetFrameResources()));
            BuildGraph(*Views[I]);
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
        Record(*Views[I], Target, Commands, SceneFrame, DeltaSeconds, I == 0, !View.Target || View.PresentToWindow,
               I + 1 == Requested.Count ? &Overlay : nullptr);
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
