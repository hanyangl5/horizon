#include "FrustumCulling.h"
#include "Profiler/IProfiler.h"

// Mirrors the RootConstant0 block of FrustumCulling.slang field for field.
struct CullingConstants
{
    uint32_t FrameDataSrv;
    uint32_t DrawsSrv;
    uint32_t InstancesSrv;
    uint32_t MaterialsSrv;
    uint32_t FiltersSrv;
    uint32_t FilterCount;
    uint32_t DrawCount;
    uint32_t CullingEnabled;
};
static_assert(sizeof(CullingConstants) == 8 * sizeof(uint32_t));

FrustumCulling::FrustumCulling(hz::RenderContext& Context)
{
    Pipeline = Context.CreateComputePipeline(
        { .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain", .Name = "Renderer.FrustumCull" } },
                          .pFileName = "Geometry/FrustumCulling.slang" },
          .Name = "Renderer.FrustumCull" });
    ASSERT(Pipeline.IsValid());
}

void FrustumCulling::Execute(hz::CommandList& Commands, hz::BufferSrv Frame, const hz::SceneView& View, const hz::GpuDrawList& Draws,
                             bool Culling)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("FrustumCulling::Execute");
    const uint32_t Count = Draws.GetCount();
    if (!Count)
    {
        return;
    }
    const hz::GpuSceneBuffers& Gpu = View.GpuScene.GetBuffers();
    const hz::GPUBuffer&       DrawData = Draws.GetDrawData();
    const hz::GPUBuffer&       Filters = Draws.GetFilters();
    const uint32_t             ListCount = Draws.GetListCount();
    Commands.BeginGpuTimestamp("GPU Frustum Culling");
    Commands.SetPipeline(Pipeline);
    const CullingConstants Binding = { .FrameDataSrv = Frame.Index,
                                       .DrawsSrv = DrawData.GetSrvIndex(),
                                       .InstancesSrv = Gpu.instances.GetSrvIndex(),
                                       .MaterialsSrv = Gpu.materials.GetSrvIndex(),
                                       .FiltersSrv = Filters.GetSrvIndex(),
                                       .FilterCount = ListCount,
                                       .DrawCount = Count,
                                       .CullingEnabled = Culling ? 1u : 0u };
    Commands.SetRootConstants(Binding);
    const hz::GPUBuffer* Outputs[hz::GpuDrawList::MaxLists];
    for (uint32_t List = 0; List < ListCount; ++List)
    {
        Outputs[List] = &Draws.GetCommands({ List });
    }
    Commands.Dispatch(
        (Count + 63) / 64, 1, 1,
        { .buffers = { Frame.Buffer, &DrawData, &Gpu.instances, &Gpu.materials, &Filters }, .storageBuffers = { Outputs, ListCount } });
    Commands.EndGpuTimestamp();
}
