// Adapted from Cookbook lighting.frag.slang; see ../Cookbook-LICENSE.txt.
#include "DeferredLighting.h"
#include "Profiler/IProfiler.h"

static uint32_t GetSamplerBinding(const hz::GPUSampler* Sampler)
{
    return Sampler && Sampler->IsValid() ? Sampler->GetIndex() : UINT32_MAX;
}

// Mirrors the RootConstant0 block of DeferredLighting.slang field for field.
struct DeferredLightingConstants
{
    uint32_t FrameDataSrv;
    uint32_t LightingFrameSrv;
    uint32_t EmissiveSrv;
    uint32_t NormalMaterialSrv;
    uint32_t BaseColorMetallicSrv;
    uint32_t DepthSrv;
    uint32_t ShadowMapSrv;
    uint32_t ShadowComparisonSampler;
    uint32_t EnvironmentSrv;
    uint32_t IrradianceSrv;
    uint32_t BrdfLutSrv;
    uint32_t EnvironmentSampler;
    uint32_t RtShadowAOSrv;
    uint32_t RtReflectionSrv;
    uint32_t GTAOSrv;
};
static_assert(sizeof(DeferredLightingConstants) == 15 * sizeof(uint32_t));

DeferredLighting::DeferredLighting(hz::RenderContext& Context)
{
    Pipeline = Context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                                                            { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                                                                .pFileName = "Lighting/DeferredLighting.slang" },
                                                .colorTargets = { { .Format = ColorFormat } },
                                                .Name = "Renderer.DeferredLighting" });
    ASSERT(Pipeline.IsValid());
}
void DeferredLighting::Execute(hz::CommandList& Commands, hz::BufferSrv Frame, const DeferredGBuffer& GBuffer,
                               const LightingResources& Resources, const hz::GPUTexture& Color)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("DeferredLighting::Execute");
    ASSERT(Color.IsValid() && Resources.LightingFrame.IsValid());
    ASSERT(GBuffer.Emissive && GBuffer.NormalMaterial && GBuffer.BaseColorMetallic && GBuffer.Depth);
    ASSERT(Resources.Environment && Resources.BRDFLut && Resources.EnvironmentSampler);
    hz::DependencyList Dependencies;
    Dependencies.Read(Resources.LocalLights);
    Dependencies.Read(Resources.ActiveLocalLights);
    Dependencies.Read(Resources.TileLightBitMasks);
    const DeferredLightingConstants Constants = {
        .FrameDataSrv = Dependencies.Read(Frame),
        .LightingFrameSrv = Dependencies.Read(Resources.LightingFrame),
        .EmissiveSrv = Dependencies.Sample(GBuffer.Emissive),
        .NormalMaterialSrv = Dependencies.Sample(GBuffer.NormalMaterial),
        .BaseColorMetallicSrv = Dependencies.Sample(GBuffer.BaseColorMetallic),
        .DepthSrv = Dependencies.Sample(GBuffer.Depth),
        .ShadowMapSrv = Dependencies.Sample(Resources.ShadowMap),
        .ShadowComparisonSampler = GetSamplerBinding(Resources.ShadowComparisonSampler),
        .EnvironmentSrv = Dependencies.Sample(Resources.Environment),
        .IrradianceSrv = Dependencies.Sample(Resources.Irradiance),
        .BrdfLutSrv = Dependencies.Sample(Resources.BRDFLut),
        .EnvironmentSampler = GetSamplerBinding(Resources.EnvironmentSampler),
        .RtShadowAOSrv = Dependencies.Sample(Resources.RTShadowAO),
        .RtReflectionSrv = Dependencies.Sample(Resources.RTReflection),
        .GTAOSrv = Dependencies.Sample(Resources.GTAO),
    };
    Commands.BeginGpuTimestamp("DeferredLighting");
    // Keep graphics state active during GBV attachment-transition checks after DXR.
    Commands.SetPipeline(Pipeline);
    Commands.BeginRendering(
        { .colorAttachments = { { .pTexture = &Color, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } },
        Dependencies.Get());
    Commands.SetViewport(0, 0, (float)Color.GetWidth(), (float)Color.GetHeight());
    Commands.SetScissor(0, 0, Color.GetWidth(), Color.GetHeight());
    Commands.SetRootConstants(Constants);
    Commands.Draw(3);
    Commands.EndRendering();
    Commands.EndGpuTimestamp();
}
