#include "GeometryPass.h"
#include "Scene/GpuSkinning.h"

static_assert(offsetof(hz::RenderInstance, current) == 32 && offsetof(hz::RenderInstance, previous) == 96);

GeometryBuffers ReadGeometry(hz::FrameGraphPass Pass, const GeometryInputs& In, hz::DrawListID List)
{
    Pass.Read(In.DrawCommands.Counts, RESOURCE_STATE_INDIRECT_ARGUMENT);
    Pass.Read(In.DrawCommands.Lists[List.index], RESOURCE_STATE_INDIRECT_ARGUMENT);
    for (const hz::GpuSkinnedVertices& Vertices : In.Skinned)
    {
        Pass.Read(&Vertices.Positions);
        Pass.Read(&Vertices.Normals);
        Pass.Read(&Vertices.Texcoords);
    }
    const hz::GpuSceneBuffers& Gpu = In.View.GpuScene.GetBuffers();
    Pass.Read(In.Frame.Buffer);
    return { .FrameSrv = In.Frame.Index,
             .Instances = Pass.Read(&Gpu.instances),
             .Materials = Pass.Read(&Gpu.materials),
             .Textures = Pass.Read(&Gpu.textures),
             .Draws = Pass.Read(&In.Draws.GetDrawData()) };
}

GeometryConstants GeometryBuffers::GetConstants(const hz::PassResources& Resources, const hz::GPUSampler& Sampler) const
{
    static_assert(GeometryBindingSlot + offsetof(GeometryConstants, DrawsSrv) / sizeof(uint32_t) == GeometryDrawSlot);
    return { .FrameDataSrv = FrameSrv,
             .InstancesSrv = Resources.GetSrv(Instances),
             .MaterialsSrv = Resources.GetSrv(Materials),
             .TexturesSrv = Resources.GetSrv(Textures),
             .MaterialSampler = Sampler.GetIndex(),
             .DrawsSrv = Resources.GetSrv(Draws) };
}
