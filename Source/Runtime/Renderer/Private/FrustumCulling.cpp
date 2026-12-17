#include "FrustumCulling.h"
#include "RendererConstants.h"
#include "Profiler/IProfiler.h"

static constexpr uint32_t MaxGroupsX = 65535;

CullingFrustum BuildFrustum(const Matrix4& ViewProjection, const Matrix4& InverseViewProjection)
{
    CullingFrustum Result = {};
    // D3D clip space keeps x/y in [-w,w] and z in [0,w], so the near plane is row2 alone.
    Result.Planes[0] = ViewProjection.getRow(3) + ViewProjection.getRow(0); // left
    Result.Planes[1] = ViewProjection.getRow(3) - ViewProjection.getRow(0); // right
    Result.Planes[2] = ViewProjection.getRow(3) + ViewProjection.getRow(1); // bottom
    Result.Planes[3] = ViewProjection.getRow(3) - ViewProjection.getRow(1); // top
    Result.Planes[4] = ViewProjection.getRow(2);                            // near
    Result.Planes[5] = ViewProjection.getRow(3) - ViewProjection.getRow(2); // far

    for (uint32_t Index = 0; Index < 8; ++Index)
    {
        const Vector4 Clip((Index & 1) ? 1.0f : -1.0f, (Index & 2) ? 1.0f : -1.0f, (Index & 4) ? 1.0f : 0.0f, 1.0f);
        const Vector4 World = InverseViewProjection * Clip;
        Result.Corners[Index] = Vector4(World.getXYZ() / World.getW(), 1.0f);
    }
    return Result;
}

FrustumCulling::FrustumCulling(hz::RenderContext& Context)
{
    Pipeline = Context.CreateComputePipeline(
        { .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain", .Name = "Renderer.FrustumCull" } },
                          .pFileName = "Geometry/FrustumCulling.slang" },
          .Name = "Renderer.FrustumCull" });
    ASSERT(Pipeline.IsValid());
}

void FrustumCulling::Execute(hz::CommandList& Commands, const FrameData& Camera, const hz::SceneView& View, const hz::GpuDrawList& Draws,
                             bool Culling)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("FrustumCulling::Execute");
    const uint32_t InstanceCount = View.Scene.GetInstances().Count;
    const uint32_t GroupCount = hz::GpuDrawList::VisibilityMaskCount(InstanceCount);
    Commands.BeginGpuTimestamp("GPU Frustum Culling");
    Commands.SetPipeline(Pipeline);
    const CullingConstants Binding = { .InstancesSrv = Commands.Read(View.GpuScene.GetBuffers().instances),
                                       .InstanceCount = InstanceCount,
                                       .PrimitiveVisibilityUav = Commands.Write(Draws.GetPrimitiveVisibility()),
                                       .DrawCountsUav = Commands.Write(Draws.GetDrawCounts()),
                                       .DrawListCount = Draws.GetListCount(),
                                       .CullingEnabled = Culling ? 1u : 0u,
                                       .GroupsX = TF_MIN(GroupCount, MaxGroupsX),
                                       .MeshletWorkUav = Draws.HasMeshlets() ? Commands.Write(Draws.GetMeshletWork()) : UINT32_MAX,
                                       .ViewFrustum = BuildFrustum(Camera.ViewProjection, Camera.InverseViewProjection) };
    Commands.SetRootConstants(Binding);
    // Even an empty view must reset the list counters.
    static_assert(hz::GpuDrawList::MaxLists <= hz::GpuDrawList::InstancesPerMask);
    Commands.Dispatch(Binding.GroupsX, (GroupCount + MaxGroupsX - 1) / MaxGroupsX);
    Commands.EndGpuTimestamp();
}

BuildDrawCommands::BuildDrawCommands(hz::RenderContext& Context)
{
    Pipeline = Context.CreateComputePipeline(
        { .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain", .Name = "Renderer.BuildDrawCommands" } },
                          .pFileName = "Geometry/BuildDrawCommands.slang" },
          .Name = "Renderer.BuildDrawCommands" });
    MeshletPipeline = Context.CreateComputePipeline(
        { .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain", .Name = "Renderer.MeshletCulling" } },
                          .pFileName = "Geometry/MeshletCulling.slang" },
          .Name = "Renderer.MeshletCulling" });
    ASSERT(Pipeline.IsValid() && MeshletPipeline.IsValid());
}

struct MeshletCullConstants
{
    uint32_t DrawsSrv;
    uint32_t InstancesSrv;
    uint32_t MaterialsSrv;
    uint32_t FrameSrv;
    uint32_t MeshletWorkSrv;
    uint32_t DrawListsSrv;
    uint32_t DrawCountsUav;
    uint32_t DrawListCount;
};

void BuildDrawCommands::Execute(hz::CommandList& Commands, const hz::SceneView& View, const hz::GpuDrawList& Draws, hz::BufferSrv Frame,
                                bool ConeCulling)
{
    if (!Draws.GetCount())
    {
        return;
    }
    Commands.BeginGpuTimestamp("Build Draw Commands");
    Commands.SetPipeline(Pipeline);
    const uint32_t           GroupCount = (Draws.GetCount() + 63) / 64;
    const BuildDrawConstants Binding = { .DrawsSrv = Commands.Read(Draws.GetDrawData()),
                                         .PrimitiveVisibilitySrv = Commands.Read(Draws.GetPrimitiveVisibility()),
                                         .DrawListsSrv = Commands.Read(Draws.GetDrawLists()),
                                         .DrawCountsUav = Commands.Write(Draws.GetDrawCounts()),
                                         .DrawCount = Draws.GetCount(),
                                         .DrawListCount = Draws.GetListCount(),
                                         .GroupsX = TF_MIN(GroupCount, MaxGroupsX),
                                         .MeshletWorkUav = Draws.HasMeshlets() ? Commands.Write(Draws.GetMeshletWork()) : UINT32_MAX };
    Commands.SetRootConstants(Binding);
    for (uint32_t List = 0; List < Draws.GetListCount(); ++List)
    {
        Commands.Write(Draws.GetCommands({ List }));
    }
    Commands.Dispatch(Binding.GroupsX, (GroupCount + MaxGroupsX - 1) / MaxGroupsX);
    Commands.EndGpuTimestamp();

    if (!Draws.HasMeshlets())
    {
        return;
    }
    ASSERT(Frame.IsValid());
    Commands.BeginGpuTimestamp("Meshlet Culling");
    Commands.SetPipeline(MeshletPipeline);
    const hz::GpuSceneBuffers& Gpu = View.GpuScene.GetBuffers();
    // Both dispatches append to disjoint command ranges. Only the counters need a UAV barrier between them.
    const MeshletCullConstants Meshlets = { .DrawsSrv = Binding.DrawsSrv,
                                            .InstancesSrv = Commands.Read(Gpu.instances),
                                            .MaterialsSrv = ConeCulling ? Commands.Read(Gpu.materials) : UINT32_MAX,
                                            .FrameSrv = Commands.Read(Frame),
                                            .MeshletWorkSrv = Commands.Read(Draws.GetMeshletWork()),
                                            .DrawListsSrv = Binding.DrawListsSrv,
                                            .DrawCountsUav = Commands.Write(Draws.GetDrawCounts()),
                                            .DrawListCount = Binding.DrawListCount };
    Commands.SetRootConstants(Meshlets);
    Commands.DispatchIndirect(Draws.GetMeshletWork(), 0);
    Commands.EndGpuTimestamp();
}
