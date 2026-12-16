#include "FrustumCulling.h"
#include "RendererConstants.h"
#include "Profiler/IProfiler.h"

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
    const uint32_t Count = Draws.GetCount();
    if (!Count)
    {
        return;
    }
    const hz::GpuSceneBuffers& Gpu = View.GpuScene.GetBuffers();
    const hz::GPUBuffer&       DrawData = Draws.GetDrawData();
    const hz::GPUBuffer&       DrawLists = Draws.GetDrawLists();
    const uint32_t             ListCount = Draws.GetListCount();
    Commands.BeginGpuTimestamp("GPU Frustum Culling");
    Commands.SetPipeline(Pipeline);
    const CullingConstants Binding = { .DrawsSrv = Commands.Read(DrawData),
                                       .InstancesSrv = Commands.Read(Gpu.instances),
                                       .DrawListsSrv = Commands.Read(DrawLists),
                                       .DrawListCount = ListCount,
                                       .DrawCount = Count,
                                       .CullingEnabled = Culling ? 1u : 0u,
                                       .ViewFrustum = BuildFrustum(Camera.ViewProjection, Camera.InverseViewProjection) };
    Commands.SetRootConstants(Binding);
    for (uint32_t List = 0; List < ListCount; ++List)
    {
        Commands.Write(Draws.GetCommands({ List }));
    }

    Commands.Dispatch((Count + 63) / 64, 1, 1);
    Commands.EndGpuTimestamp();
}
