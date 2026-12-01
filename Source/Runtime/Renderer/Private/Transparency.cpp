// Adapted from Cookbook OITPass / transparent.frag.slang / oit.frag.slang; see ../Cookbook-LICENSE.txt.
#include "Transparency.h"
#include "Profiler/IProfiler.h"
#include "Core/ITime.h"

// Mirrors the RootConstant0 block shared by the Transparency.slang entry points.
struct TransparencyConstants
{
    uint32_t InstanceIndex = 0;
    uint32_t MaterialIndex = 0;
    uint32_t MaterialId = 0;
    uint32_t FrameDataSrv = UINT32_MAX;
    uint32_t InstancesSrv = UINT32_MAX;
    uint32_t MaterialsSrv = UINT32_MAX;
    uint32_t TexturesSrv = UINT32_MAX;
    uint32_t MaterialSampler = UINT32_MAX;
    uint32_t PositionsSrv = UINT32_MAX;
    uint32_t NormalsSrv = UINT32_MAX;
    uint32_t TexcoordsSrv = UINT32_MAX;
    uint32_t DrawsSrv = UINT32_MAX;
    // Heads and nodes are UAVs during gather, SRVs during resolve.
    uint32_t OitHeadsView = UINT32_MAX;
    uint32_t OitCounterUav = UINT32_MAX;
    uint32_t OitNodesView = UINT32_MAX;
    uint32_t OitMaxNodes = 0;
    uint32_t LightingFrameSrv = UINT32_MAX;
    uint32_t ShadowMapSrv = UINT32_MAX;
    uint32_t ShadowComparisonSampler = UINT32_MAX;
    uint32_t EnvironmentSrv = UINT32_MAX;
    uint32_t IrradianceSrv = UINT32_MAX;
    uint32_t BrdfLutSrv = UINT32_MAX;
    uint32_t EnvironmentSampler = UINT32_MAX;
    uint32_t OitOpaqueSrv = UINT32_MAX;
    float    OitOpacityBoost = 0;
    uint32_t OitShowHeatmap = 0;
    uint32_t OitOutputUav = UINT32_MAX;
    float    OitTime = 0;
};
static_assert(sizeof(TransparencyConstants) == 28 * sizeof(uint32_t));

Transparency::Transparency(hz::RenderContext& Context, hz::Format DepthFormat)
{
    ClearPipeline =
        Context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "ClearMain" } },
                                                        .pFileName = "Geometry/Transparency.slang" },
                                        .Name = "Renderer.OIT.Clear" });
    GatherPipeline =
        Context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSIndirect" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSTransparent" } },
                                                         .pFileName = "Geometry/Transparency.slang" },
                                         .Depth = { .depthTest = true, .depthWrite = false, .depthFunc = CMP_LEQUAL },
                                         .depthStencilFormat = DepthFormat,
                                         .indirectDrawId = true,
                                         .Name = "Renderer.OIT.Gather" });
    ResolvePipeline =
        Context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "ResolveMain" } },
                                                        .pFileName = "Geometry/Transparency.slang" },
                                        .Name = "Renderer.OIT.Resolve" });
    SurfaceSampler = Context.CreateSampler();
    ASSERT(ClearPipeline.IsValid() && GatherPipeline.IsValid() && ResolvePipeline.IsValid() && SurfaceSampler.IsValid());
}

void Transparency::Execute(hz::CommandList& Commands, hz::BufferSrv Frame, const hz::GPUTexture& Depth, const hz::SceneView& View,
                           const hz::GpuDrawList& Draws, const LightingResources& Lighting, const hz::GPUTexture& OpaqueColor,
                           const TransparencyTargets& Targets)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("Transparency::execute");
    ASSERT(Targets.Heads && Targets.Color && Targets.Nodes && Targets.Counters && Lighting.LightingFrame.IsValid() &&
           Lighting.EnvironmentSampler);
    const hz::GPUTexture& Heads = *Targets.Heads;
    const hz::GPUTexture& Color = *Targets.Color;
    const hz::GPUBuffer&  Nodes = *Targets.Nodes;
    const hz::GPUBuffer&  Counters = *Targets.Counters;
    const uint32_t        Width = Color.GetWidth();
    const uint32_t        Height = Color.GetHeight();
    const uint32_t        MaxNodes = (uint32_t)(Nodes.GetSize() / NodeBytes);
    TransparencyConstants Constants = { .FrameDataSrv = Frame.Index,
                                        .OitHeadsView = Commands.Write(Heads),
                                        .OitCounterUav = Commands.Write(Counters),
                                        .OitNodesView = Nodes.GetUavIndex(),
                                        .OitMaxNodes = MaxNodes,
                                        .LightingFrameSrv = Lighting.LightingFrame.Index };
    Commands.BeginGpuTimestamp("OIT");
    Commands.SetPipeline(ClearPipeline);
    Commands.SetRootConstants(Constants);
    Commands.Dispatch((Width + 15) / 16, (Height + 15) / 16, 1);
    if (Draws.GetCount())
    {
        const hz::GPUBuffer& Indirect = Draws.GetCommands(Draws.GetTransparentList());
        Commands.Read(Frame);
        Commands.Indirect(Indirect);
        Commands.Read(Lighting.LightingFrame);
        Commands.Read({ Lighting.TileLightBitMasks, Lighting.LocalLights, Lighting.ActiveLocalLights });
        Commands.Write(Heads);
        Commands.Write({ &Counters, &Nodes });
        const hz::GpuSceneBuffers& Gpu = View.GpuScene.GetBuffers();
        Constants.InstancesSrv = Commands.Read(Gpu.instances);
        Constants.MaterialsSrv = Commands.Read(Gpu.materials);
        Constants.TexturesSrv = Commands.Read(Gpu.textures);
        Constants.MaterialSampler = SurfaceSampler.GetIndex();
        Constants.DrawsSrv = Commands.Read(Draws.GetDrawData());
        Constants.ShadowMapSrv = Commands.Read(Lighting.ShadowMap);
        Constants.ShadowComparisonSampler = Lighting.ShadowComparisonSampler ? Lighting.ShadowComparisonSampler->GetIndex() : UINT32_MAX;
        Constants.EnvironmentSrv = Commands.Read(Lighting.Environment);
        Constants.IrradianceSrv = Commands.Read(Lighting.Irradiance);
        Constants.BrdfLutSrv = Commands.Read(Lighting.BRDFLut);
        Constants.EnvironmentSampler = Lighting.EnvironmentSampler->GetIndex();
        Commands.BeginRendering(
            { .depthAttachment = { .pTexture = &Depth, .loadAction = LOAD_ACTION_LOAD, .storeAction = STORE_ACTION_STORE } });
        Commands.SetViewport(0, 0, (float)Width, (float)Height);
        Commands.SetScissor(0, 0, Width, Height);
        Commands.SetPipeline(GatherPipeline);
        Commands.SetRootConstants(Constants);
        Commands.DrawIndirect(Indirect, 0, Draws.GetCount());
        Commands.EndRendering();
    }
    Constants.OitHeadsView = Commands.Read(Heads);
    Constants.OitNodesView = Commands.Read(Nodes);
    Constants.OitOpaqueSrv = Commands.Read(OpaqueColor);
    Constants.OitOpacityBoost = OpacityBoost;
    Constants.OitShowHeatmap = ShowHeatmap ? 1u : 0u;
    Constants.OitOutputUav = Commands.Write(Color);
    Constants.OitTime = float(double(GetUSec(true)) * 1e-6);
    Commands.SetPipeline(ResolvePipeline);
    Commands.SetRootConstants(Constants);
    Commands.Read(Frame);
    Commands.Write(Counters);
    Commands.Dispatch((Width + 7) / 8, (Height + 7) / 8, 1);
    Commands.EndGpuTimestamp();
}
