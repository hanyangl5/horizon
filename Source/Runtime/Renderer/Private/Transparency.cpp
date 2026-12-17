// Adapted from Cookbook OITPass / transparent.frag.slang / oit.frag.slang; see ../Cookbook-LICENSE.txt.
#include "Transparency.h"
#include "Core/ITime.h"

// Mirrors the RootConstant0 block shared by the Transparency.slang entry points.
struct TransparencyConstants
{
    uint32_t DrawKey[2] = {};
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

Transparency::Transparency(hz::RenderContext& Context, hz::Format DepthFormat): RenderPass(Context, "OIT")
{
    ClearPipeline = CreateComputePipeline("Renderer.OIT.Clear", "Geometry/Transparency.slang", "ClearMain");
    GatherPipeline =
        Context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSIndirect" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSTransparent" } },
                                                         .pFileName = "Geometry/Transparency.slang" },
                                         .Depth = { .depthTest = true, .depthWrite = false, .depthFunc = CMP_LEQUAL },
                                         .depthStencilFormat = DepthFormat,
                                         .IndirectConstantCount = hz::IndirectDrawCommand::ConstantCount,
                                         .Name = "Renderer.OIT.Gather" });
    ResolvePipeline = CreateComputePipeline("Renderer.OIT.Resolve", "Geometry/Transparency.slang", "ResolveMain");
    SurfaceSampler = Context.CreateSampler();
    ASSERT(ClearPipeline.IsValid() && GatherPipeline.IsValid() && ResolvePipeline.IsValid() && SurfaceSampler.IsValid());
}

void Transparency::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    const LightingResources&    Lighting = In.Lighting;
    const hz::GpuDrawList&      Draws = In.Geometry.Draws;
    const hz::FrameGraphTexture Heads = FG.CreateTexture({ .Name = "Renderer.OIT.Heads", .Format = HeadsFormat });
    const DescriptorType        RawStorage = DescriptorType(DESCRIPTOR_TYPE_BUFFER_RAW | DESCRIPTOR_TYPE_RW_BUFFER_RAW);
    // One fragment per pixel on average.
    const hz::FrameGraphBuffer  Nodes = FG.CreateBuffer({ .Buffer = { .StructStride = 4,
                                                                      .Name = "Renderer.OIT.Nodes",
                                                                      .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                                      .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                                      .Descriptors = RawStorage },
                                                          .BytesPerPixel = NodeBytes });
    const hz::FrameGraphBuffer  Counters = FG.CreateBuffer({ .Buffer = { .Size = 16,
                                                                         .ElementCount = 4,
                                                                         .Name = "Renderer.OIT.Counters",
                                                                         .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                                         .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                                         .Descriptors = RawStorage } });
    hz::FrameGraphPass          Clear = FG.AddPass("OIT.Clear");
    Clear.Write(Heads);
    Clear.Write(Counters);
    Clear.Execute(
        [this, Heads, Counters, Groups = FG.GetDispatchGroups(Heads, 16, 16)](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const TransparencyConstants Params = {
                .OitHeadsView = Resources.GetUav(Heads),
                .OitCounterUav = Resources.GetUav(Counters),
            };
            Cmd.SetPipeline(ClearPipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(Groups.X, Groups.Y);
        });

    hz::FrameGraphPass Gather = FG.AddPass("OIT.Gather");
    Gather.Read(In.Depth, RESOURCE_STATE_DEPTH_READ);
    const GeometryBuffers Geometry = ReadGeometry(Gather, In.Geometry, Draws.GetTransparentList());
    Lighting.ReadLightBuffers(Gather);
    Gather.Modify(Heads);
    Gather.Modify(Counters);
    Gather.Write(Nodes);
    Gather.Read(Lighting.LightingFrame.Buffer);
    Gather.Read(Lighting.ShadowMap);
    const hz::FrameGraphTexture Environment = Gather.Read(Lighting.Environment);
    const hz::FrameGraphTexture Irradiance = Gather.Read(Lighting.Irradiance);
    const hz::FrameGraphTexture BrdfLut = Gather.Read(Lighting.BRDFLut);
    const uint32_t              MaxNodes = uint32_t(FG.GetBufferSize(Nodes) / NodeBytes);
    Gather.Execute(
        [this, Geometry, &Draws, &Lighting, Depth = In.Depth, Heads, Counters, Nodes, MaxNodes, Environment, Irradiance,
         BrdfLut](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const hz::GPUTexture&       Target = *Resources.GetTexture(Depth);
            const TransparencyConstants Params = {
                .FrameDataSrv = Geometry.FrameSrv,
                .InstancesSrv = Resources.GetSrv(Geometry.Instances),
                .MaterialsSrv = Resources.GetSrv(Geometry.Materials),
                .TexturesSrv = Resources.GetSrv(Geometry.Textures),
                .MaterialSampler = SurfaceSampler.GetIndex(),
                .DrawsSrv = Resources.GetSrv(Geometry.Draws),
                .OitHeadsView = Resources.GetUav(Heads),
                .OitCounterUav = Resources.GetUav(Counters),
                .OitNodesView = Resources.GetUav(Nodes),
                .OitMaxNodes = MaxNodes,
                .LightingFrameSrv = Lighting.LightingFrame.Index,
                .ShadowMapSrv = Resources.GetSrv(Lighting.ShadowMap),
                .ShadowComparisonSampler = Lighting.ShadowComparisonSampler->GetIndex(),
                .EnvironmentSrv = Resources.GetSrv(Environment),
                .IrradianceSrv = Resources.GetSrv(Irradiance),
                .BrdfLutSrv = Resources.GetSrv(BrdfLut),
                .EnvironmentSampler = Lighting.EnvironmentSampler->GetIndex(),
            };
            Cmd.SetPipeline(GatherPipeline);
            Cmd.BeginRendering({ .depthAttachment = { .pTexture = &Target,
                                                      .loadAction = LOAD_ACTION_LOAD,
                                                      .storeAction = STORE_ACTION_STORE,
                                                      .ReadOnly = true } });
            Cmd.SetViewport(0, 0, float(Target.GetWidth()), float(Target.GetHeight()));
            Cmd.SetScissor(0, 0, Target.GetWidth(), Target.GetHeight());
            Cmd.SetRootConstants(Params);
            Draws.DrawIndirect(Cmd, Draws.GetTransparentList());
            Cmd.EndRendering();
        });

    Out.Color = FG.CreateTexture({ .Name = "Renderer.OIT.Resolved", .Format = ColorFormat });
    hz::FrameGraphPass Resolve = FG.AddPass("OIT.Resolve");
    Resolve.Read(In.Geometry.Frame.Buffer);
    Resolve.Read(Heads);
    Resolve.Read(Nodes);
    Resolve.Read(In.OpaqueColor);
    Resolve.Modify(Counters);
    Resolve.Write(Out.Color);
    Resolve.Execute(
        [this, Frame = In.Geometry.Frame.Index, Opaque = In.OpaqueColor, Out, Heads, Counters, Nodes, MaxNodes,
         Groups = FG.GetDispatchGroups(Out.Color, 8, 8)](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const TransparencyConstants Params = {
                .FrameDataSrv = Frame,
                .OitHeadsView = Resources.GetSrv(Heads),
                .OitCounterUav = Resources.GetUav(Counters),
                .OitNodesView = Resources.GetSrv(Nodes),
                .OitMaxNodes = MaxNodes,
                .OitOpaqueSrv = Resources.GetSrv(Opaque),
                .OitOpacityBoost = OpacityBoost,
                .OitShowHeatmap = uint32_t(ShowHeatmap),
                .OitOutputUav = Resources.GetUav(Out.Color),
                .OitTime = float(double(GetUSec(true)) * 1e-6),
            };
            Cmd.SetPipeline(ResolvePipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(Groups.X, Groups.Y);
        });
}
