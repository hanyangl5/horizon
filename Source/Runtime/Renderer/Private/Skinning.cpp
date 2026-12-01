#include "Skinning.h"
#include "Profiler/IProfiler.h"
#include "Scene/GpuSkinning.h"

// Mirrors the RootConstant0 block of Skinning.slang field for field.
struct SkinningConstants
{
    uint32_t JobsSrv;
    uint32_t PaletteSrv;
};

SkinningPass::SkinningPass(hz::RenderContext& Context)
{
    Pipeline = Context.CreateComputePipeline({
        .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "main" } }, .pFileName = "Geometry/Skinning.slang" },
        .Name = "Renderer.Skinning",
    });
    ASSERT(Pipeline.IsValid());
}

void SkinningPass::Execute(hz::CommandList& Commands, const hz::GpuSkinning& Skinning)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("SkinningPass::Execute");
    if (!Skinning.GetJobCount())
    {
        return;
    }
    const SkinningConstants Constants = { .JobsSrv = Commands.Read(Skinning.GetJobs()),
                                          .PaletteSrv = Commands.Read(Skinning.GetPalette()) };
    Commands.BeginGpuTimestamp("Skinning");
    Commands.SetPipeline(Pipeline);
    Commands.SetRootConstants(Constants);
    const hz::Span<hz::GpuSkinnedVertices> Streams = Skinning.GetSkinnedVertices();
    for (const hz::GpuSkinnedVertices& Vertices : Streams)
    {
        Commands.Write({ &Vertices.Positions, &Vertices.Normals, &Vertices.Texcoords });
    }
    Commands.Dispatch((Skinning.GetMaxVertexCount() + 63) / 64, Skinning.GetJobCount(), 1);
    // Draws and BLAS builds access these streams indirectly through the GPU scene.
    for (const hz::GpuSkinnedVertices& Vertices : Streams)
    {
        Commands.Read({ &Vertices.Positions, &Vertices.Normals, &Vertices.Texcoords });
    }
    Commands.EndGpuTimestamp();
}
