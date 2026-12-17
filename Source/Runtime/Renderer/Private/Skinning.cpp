#include "Skinning.h"
#include "Scene/GpuSkinning.h"

// Mirrors the RootConstant0 block of Skinning.slang field for field.
struct SkinningConstants
{
    uint32_t JobsSrv;
    uint32_t PaletteSrv;
};

SkinningPass::SkinningPass(hz::RenderContext& Context): RenderPass(Context, "Skinning")
{
    Pipeline = CreateComputePipeline("Renderer.Skinning", "Geometry/Skinning.slang", "main");
    ASSERT(Pipeline.IsValid());
}

void SkinningPass::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    Out.Streams = In.Skinning.GetSkinnedVertices();
    if (!In.FirstView || !In.Skinning.GetJobCount())
    {
        return;
    }
    hz::FrameGraphPass         Pass = FG.AddPass(GetName());
    const hz::FrameGraphBuffer Jobs = Pass.Read(&In.Skinning.GetJobs());
    const hz::FrameGraphBuffer Palette = Pass.Read(&In.Skinning.GetPalette());
    for (const hz::GpuSkinnedVertices& Vertices : Out.Streams)
    {
        Pass.Write(FG.Import(Vertices.Positions));
        Pass.Write(FG.Import(Vertices.Normals));
        Pass.Write(FG.Import(Vertices.Texcoords));
    }
    Pass.Execute(
        [this, Jobs, Palette, GroupsX = (In.Skinning.GetMaxVertexCount() + 63) / 64,
         JobCount = In.Skinning.GetJobCount()](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const SkinningConstants Params = { .JobsSrv = Resources.GetSrv(Jobs), .PaletteSrv = Resources.GetSrv(Palette) };
            Cmd.SetPipeline(Pipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(GroupsX, JobCount);
        });
}
