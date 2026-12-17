#include "FrustumCulling.h"
#include "RendererConstants.h"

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

FrustumCulling::FrustumCulling(hz::RenderContext& Context): RenderPass(Context, "GPU Frustum Culling")
{
    Pipeline = CreateComputePipeline("Renderer.FrustumCull", "Geometry/FrustumCulling.slang");
    ASSERT(Pipeline.IsValid());
}

void FrustumCulling::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    const uint32_t InstanceCount = In.View.Scene.GetInstances().Count;
    const uint32_t GroupCount = hz::GpuDrawList::VisibilityMaskCount(InstanceCount);
    // Even an empty view must reset the list counters.
    static_assert(hz::GpuDrawList::MaxLists <= hz::GpuDrawList::InstancesPerMask);
    const hz::DispatchGroups   Groups = { .X = TF_MIN(GroupCount, MaxGroupsX), .Y = (GroupCount + MaxGroupsX - 1) / MaxGroupsX };
    hz::FrameGraphPass         Pass = FG.AddPass(GetName());
    const hz::FrameGraphBuffer Instances = Pass.Read(&In.View.GpuScene.GetBuffers().instances);
    Out = { .PrimitiveVisibility = FG.Import(In.Draws.GetPrimitiveVisibility()), .Counts = FG.Import(In.Draws.GetDrawCounts()) };
    Pass.Write(Out.PrimitiveVisibility);
    Pass.Write(Out.Counts);
    if (In.Draws.HasMeshlets())
    {
        Out.MeshletWork = FG.Import(In.Draws.GetMeshletWork());
        Pass.Write(Out.MeshletWork);
    }
    Pass.Execute(
        [this, Groups, Instances, InstanceCount, Out, ListCount = In.Draws.GetListCount(), Enabled = In.Culling,
         &Camera = In.Camera](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const CullingConstants Params = {
                .InstancesSrv = Resources.GetSrv(Instances),
                .InstanceCount = InstanceCount,
                .PrimitiveVisibilityUav = Resources.GetUav(Out.PrimitiveVisibility),
                .DrawCountsUav = Resources.GetUav(Out.Counts),
                .DrawListCount = ListCount,
                .CullingEnabled = uint32_t(Enabled),
                .GroupsX = Groups.X,
                .MeshletWorkUav = Resources.GetUav(Out.MeshletWork),
                .ViewFrustum = BuildFrustum(Camera.ViewProjection, Camera.InverseViewProjection),
            };
            Cmd.SetPipeline(Pipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(Groups.X, Groups.Y);
        });
}

BuildDrawCommands::BuildDrawCommands(hz::RenderContext& Context): RenderPass(Context, "Build Draw Commands")
{
    Pipeline = CreateComputePipeline("Renderer.BuildDrawCommands", "Geometry/BuildDrawCommands.slang");
    MeshletPipeline = CreateComputePipeline("Renderer.MeshletCulling", "Geometry/MeshletCulling.slang");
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

void BuildDrawCommands::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    const hz::GpuDrawList& Draws = In.Draws;
    Out = { .Counts = In.Culling.Counts };
    if (!Draws.GetCount())
    {
        return;
    }

    const uint32_t                GroupCount = (Draws.GetCount() + 63) / 64;
    const hz::DispatchGroups      Groups = { .X = TF_MIN(GroupCount, MaxGroupsX), .Y = (GroupCount + MaxGroupsX - 1) / MaxGroupsX };
    hz::FrameGraphPass            Build = FG.AddPass(GetName());
    const hz::FrameGraphBuffer    DrawData = Build.Read(&Draws.GetDrawData());
    const hz::FrameGraphBuffer    DrawLists = Build.Read(&Draws.GetDrawLists());
    const FrustumCulling::Outputs Culling = In.Culling;
    Build.Read(Culling.PrimitiveVisibility);
    Build.Modify(Culling.Counts);
    for (uint32_t List = 0; List < Draws.GetListCount(); ++List)
    {
        const hz::GPUBuffer& Commands = Draws.GetCommands({ .index = List });
        if (Commands.IsValid())
        {
            Out.Lists[List] = FG.Import(Commands);
            Build.Write(Out.Lists[List]);
        }
    }
    if (Culling.MeshletWork.IsValid())
    {
        Build.Modify(Culling.MeshletWork);
    }
    Build.Execute(
        [this, Groups, DrawData, DrawLists, Culling, Count = Draws.GetCount(),
         ListCount = Draws.GetListCount()](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const BuildDrawConstants Params = {
                .DrawsSrv = Resources.GetSrv(DrawData),
                .PrimitiveVisibilitySrv = Resources.GetSrv(Culling.PrimitiveVisibility),
                .DrawListsSrv = Resources.GetSrv(DrawLists),
                .DrawCountsUav = Resources.GetUav(Culling.Counts),
                .DrawCount = Count,
                .DrawListCount = ListCount,
                .GroupsX = Groups.X,
                .MeshletWorkUav = Resources.GetUav(Culling.MeshletWork),
            };
            Cmd.SetPipeline(Pipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(Groups.X, Groups.Y);
        });
    if (!Culling.MeshletWork.IsValid())
    {
        return;
    }
    ASSERT(In.Frame.IsValid());
    hz::FrameGraphPass         Cull = FG.AddPass("Meshlet Culling");
    const hz::GpuSceneBuffers& Gpu = In.View.GpuScene.GetBuffers();
    const hz::FrameGraphBuffer Instances = Cull.Read(&Gpu.instances);
    const hz::FrameGraphBuffer Materials = Cull.Read(In.ConeCulling ? &Gpu.materials : nullptr);
    Cull.Read(DrawData);
    Cull.Read(In.Frame.Buffer);
    Cull.Read(Culling.MeshletWork, RESOURCE_STATE_SHADER_RESOURCE | RESOURCE_STATE_INDIRECT_ARGUMENT);
    Cull.Read(DrawLists);
    Cull.Modify(Culling.Counts);
    for (hz::FrameGraphBuffer List : Out.Lists)
    {
        if (List.IsValid())
        {
            Cull.Modify(List);
        }
    }
    Cull.Execute(
        [this, DrawData, DrawLists, Instances, Materials, Frame = In.Frame.Index, Culling,
         ListCount = Draws.GetListCount()](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const MeshletCullConstants Params = {
                .DrawsSrv = Resources.GetSrv(DrawData),
                .InstancesSrv = Resources.GetSrv(Instances),
                .MaterialsSrv = Resources.GetSrv(Materials),
                .FrameSrv = Frame,
                .MeshletWorkSrv = Resources.GetSrv(Culling.MeshletWork),
                .DrawListsSrv = Resources.GetSrv(DrawLists),
                .DrawCountsUav = Resources.GetUav(Culling.Counts),
                .DrawListCount = ListCount,
            };
            Cmd.SetPipeline(MeshletPipeline);
            Cmd.SetRootConstants(Params);
            Cmd.DispatchIndirect(*Resources.GetBuffer(Culling.MeshletWork), 0);
        });
}
