#include "RenderPass.h"

hz::GPUPipeline RenderPass::CreateComputePipeline(const char* Label, const char* File, const char* Entry) const
{
    return Context.CreateComputePipeline(
        { .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = Entry, .Name = Label } }, .pFileName = File },
          .Name = Label });
}

hz::GPUPipeline RenderPass::CreateFullscreenPipeline(const char* Label, const char* File, hz::Format Format) const
{
    return Context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                                                        { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                                                            .pFileName = File },
                                            .colorTargets = { { .Format = Format } },
                                            .Name = Label });
}
