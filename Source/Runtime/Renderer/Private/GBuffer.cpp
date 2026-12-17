#include "GBuffer.h"
#include "Core/ILog.h"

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

GBuffer::GBuffer(hz::RenderContext& Context): RenderPass(Context, "Geometry")
{
    Pipeline = Context.CreateGraphicsPipeline(
        { .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSIndirect", .Name = "Renderer.GeometryVS" },
                                      { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain", .Name = "Renderer.GeometryPS" } },
                          .pFileName = "Geometry/Geometry.slang" },
          .Depth = { .depthTest = true, .depthWrite = true, .depthFunc = CMP_LEQUAL },
          .colorTargets = { { .Format = GBufferFormats[0] },
                            { .Format = GBufferFormats[1] },
                            { .Format = GBufferFormats[2] },
                            { .Format = GBufferFormats[3] } },
          .depthStencilFormat = DepthFormat,
          .IndirectConstantCount = hz::IndirectDrawCommand::ConstantCount,
          .Name = "Renderer.GeometryPipeline" });

    Sampler = Context.CreateSampler();
    ASSERT(Pipeline.IsValid() && Sampler.IsValid());
}

void GBuffer::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    hz::FrameGraphPass    Pass = FG.AddPass(GetName());
    hz::FrameGraphTexture Colors[TF_ARRAY_COUNT(GBufferFormats)];
    for (uint32_t I = 0; I < TF_ARRAY_COUNT(Colors); ++I)
    {
        Colors[I] = FG.CreateTexture({ .Name = GBufferNames[I], .Format = GBufferFormats[I], .Usage = hz::GraphTextureUsage::Color });
        Pass.Write(Colors[I], RESOURCE_STATE_RENDER_TARGET);
    }
    const hz::FrameGraphTexture Depth =
        FG.CreateTexture({ .Name = "Renderer.Depth", .Format = DepthFormat, .Usage = hz::GraphTextureUsage::Depth });
    Pass.Write(Depth, RESOURCE_STATE_DEPTH_WRITE);
    const GeometryBuffers Geometry = ReadGeometry(Pass, In, In.Draws.GetOpaqueList());
    Pass.Execute(
        [this, Colors, Depth, Geometry, &Draws = In.Draws](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            hz::ColorAttachment Targets[TF_ARRAY_COUNT(Colors)];
            for (uint32_t I = 0; I < TF_ARRAY_COUNT(Colors); ++I)
            {
                Targets[I] = { .pTexture = Resources.GetTexture(Colors[I]),
                               .loadAction = LOAD_ACTION_CLEAR,
                               .storeAction = STORE_ACTION_STORE };
            }
            const hz::GPUTexture& Target = *Resources.GetTexture(Depth);
            Cmd.SetPipeline(Pipeline);
            Cmd.BeginRendering({ .colorAttachments = Targets,
                                 .depthAttachment = { .pTexture = &Target,
                                                      .loadAction = LOAD_ACTION_CLEAR,
                                                      .storeAction = STORE_ACTION_STORE,
                                                      .ClearValue = { .Depth = 1.0f } } });
            Cmd.SetViewport(0, 0, float(Target.GetWidth()), float(Target.GetHeight()));
            Cmd.SetScissor(0, 0, Target.GetWidth(), Target.GetHeight());
            Cmd.SetRootConstants(Geometry.GetConstants(Resources, Sampler), GeometryBindingSlot);
            Draws.DrawIndirect(Cmd, Draws.GetOpaqueList());
            Cmd.EndRendering();
        });
    Out = { .Emissive = Colors[0], .NormalMaterial = Colors[1], .BaseColorMetallic = Colors[2], .Motion = Colors[3], .Depth = Depth };
}
