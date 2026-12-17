// Adapted from Cookbook lighting.frag.slang; see ../Cookbook-LICENSE.txt.
#include "DeferredLighting.h"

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

DeferredLighting::DeferredLighting(hz::RenderContext& Context): RenderPass(Context, "DeferredLighting")
{
    Pipeline = CreateFullscreenPipeline("Renderer.DeferredLighting", "Lighting/DeferredLighting.slang", ColorFormat);
    ASSERT(Pipeline.IsValid());
}

void LightingResources::ReadLightBuffers(hz::FrameGraphPass Pass) const
{
    Pass.Read(LocalLights);
    Pass.Read(ActiveLocalLights);
    Pass.Read(TileLightBitMasks);
}

void DeferredLighting::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    Out.Color = FG.CreateTexture({ .Name = "Renderer.SceneColor", .Format = ColorFormat, .Usage = hz::GraphTextureUsage::Color });
    hz::FrameGraphPass Pass = FG.AddPass(GetName());
    Pass.Write(Out.Color, RESOURCE_STATE_RENDER_TARGET);
    In.Lighting.ReadLightBuffers(Pass);
    Pass.Read(In.Frame.Buffer);
    Pass.Read(In.Lighting.LightingFrame.Buffer);
    Pass.Read(In.Geometry.Emissive);
    Pass.Read(In.Geometry.NormalMaterial);
    Pass.Read(In.Geometry.BaseColorMetallic);
    Pass.Read(In.Geometry.Depth);
    Pass.Read(In.Lighting.ShadowMap);
    const hz::FrameGraphTexture Environment = Pass.Read(In.Lighting.Environment);
    const hz::FrameGraphTexture Irradiance = Pass.Read(In.Lighting.Irradiance);
    const hz::FrameGraphTexture BrdfLut = Pass.Read(In.Lighting.BRDFLut);
    Pass.Read(In.RTShadowAO);
    Pass.Read(In.RTReflection);
    Pass.Read(In.Occlusion);
    Pass.Execute(
        [this, In, Out, Environment, Irradiance, BrdfLut](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const hz::GPUTexture&           Color = *Resources.GetTexture(Out.Color);
            const DeferredLightingConstants Params = {
                .FrameDataSrv = In.Frame.Index,
                .LightingFrameSrv = In.Lighting.LightingFrame.Index,
                .EmissiveSrv = Resources.GetSrv(In.Geometry.Emissive),
                .NormalMaterialSrv = Resources.GetSrv(In.Geometry.NormalMaterial),
                .BaseColorMetallicSrv = Resources.GetSrv(In.Geometry.BaseColorMetallic),
                .DepthSrv = Resources.GetSrv(In.Geometry.Depth),
                .ShadowMapSrv = Resources.GetSrv(In.Lighting.ShadowMap),
                .ShadowComparisonSampler = GetSamplerBinding(In.Lighting.ShadowComparisonSampler),
                .EnvironmentSrv = Resources.GetSrv(Environment),
                .IrradianceSrv = Resources.GetSrv(Irradiance),
                .BrdfLutSrv = Resources.GetSrv(BrdfLut),
                .EnvironmentSampler = GetSamplerBinding(In.Lighting.EnvironmentSampler),
                .RtShadowAOSrv = Resources.GetSrv(In.RTShadowAO),
                .RtReflectionSrv = Resources.GetSrv(In.RTReflection),
                .GTAOSrv = Resources.GetSrv(In.Occlusion),
            };
            Cmd.SetPipeline(Pipeline);
            Cmd.BeginRendering(
                { .colorAttachments = { { .pTexture = &Color, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } });
            Cmd.SetViewport(0, 0, float(Color.GetWidth()), float(Color.GetHeight()));
            Cmd.SetScissor(0, 0, Color.GetWidth(), Color.GetHeight());
            Cmd.SetRootConstants(Params);
            Cmd.Draw(3);
            Cmd.EndRendering();
        });
}
