#include "Core/ICVar.h"
#include "PostEffects.h"
#include "Core/ILog.h"

#include <math.h>

// Mirrors the RootConstant0 block of PostProcess/LuminanceHistogram.slang.
struct LuminanceHistogramConstants
{
    uint32_t SceneColorSrv;
    uint32_t HistogramUav;
    float    InversePreExposure;
};
static_assert(sizeof(LuminanceHistogramConstants) == 3 * sizeof(uint32_t));

struct PostBloomDownsampleConstants
{
    uint32_t InputSrv;
    uint32_t OutputUav;
    uint32_t LinearSampler;
    uint32_t AdaptedLuminanceSrv;
    uint32_t Threshold;
    uint32_t AutoExposure;
    float    Exposure;
};

struct PostBloomUpsampleConstants
{
    uint32_t DownSrv;
    uint32_t InputSrv;
    uint32_t OutputUav;
    uint32_t LinearSampler;
};

// Mirrors the RootConstant0 block that every PostProcess/Luminance.slang entry point shares.
struct PostLuminanceConstants
{
    uint32_t HistogramSrv;
    uint32_t OutputUav;
    uint32_t PreviousLuminanceSrv = 0;
    float    DeltaSeconds = 0.0f;
    uint32_t ExposureScaleUav;
    float    ExposureCompensation;
};
static_assert(sizeof(PostLuminanceConstants) == 6 * sizeof(uint32_t));

struct PostToneConstants
{
    uint32_t SceneColorSrv;
    uint32_t AdaptedLuminanceSrv;
    uint32_t BloomSrv;
    uint32_t LinearSampler;
    uint32_t ToneMapping;
    float    Exposure;
    float    BloomStrength;
    float    MaxWhite;
    float    P;
    float    A;
    float    M;
    float    L;
    float    C;
    float    B;
    float    StartCompression;
    float    Desaturation;
    uint32_t OutputMode;
    uint32_t EncodeSRGB;
    float    PaperWhiteNits;
    float    PeakNits;
};

static hz::CVar GExposure("r.Exposure", 1.0f, 0.0f, "Linear exposure compensation multiplier (2 = +1 EV).");
static hz::CVar GBloom("r.Bloom", true, "Bloom post effect.");
static hz::CVar GBloomStrength("r.Bloom.Strength", 0.01f, 0.0f, "Bloom contribution to the final color.");
static hz::CVar GAdaptationSpeed("r.Exposure.AdaptationSpeed", 9.0f, 0.0f,
                                 "Brightening-scene adaptation in EV/s; darkening uses one third of this speed.");

PostEffects::PostEffects(hz::RenderContext& Context, const hz::FrameResources& Resources):
    RenderPass(Context, "PostEffects"), Resources(Resources)
{
    Sampler = Context.CreateSampler(
        { .AddressU = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressV = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressW = ADDRESS_MODE_CLAMP_TO_EDGE });
    LuminanceHistogramPipeline = CreateComputePipeline("Renderer.HDR.LuminanceHistogram", "PostProcess/LuminanceHistogram.slang");
    AdaptationPipeline = CreateComputePipeline("Renderer.HDR.Adaptation", "PostProcess/Luminance.slang", "CSAdapt");
    BloomDownsamplePipeline = CreateComputePipeline("Renderer.HDR.BloomDownsample", "PostProcess/BloomDownsample.slang");
    BloomUpsamplePipeline = CreateComputePipeline("Renderer.HDR.BloomUpsample", "PostProcess/BloomUpsample.slang");
    ASSERT(Sampler.IsValid() && LuminanceHistogramPipeline.IsValid() && AdaptationPipeline.IsValid() && BloomDownsamplePipeline.IsValid() &&
           BloomUpsamplePipeline.IsValid());
}

float PostEffects::GetPreExposure(bool HistoryValid) const
{
    if (Settings.ToneMapping == ToneMappingMode::None)
    {
        const float Exposure = GExposure.GetFloat();
        return Exposure > 0.0f ? Exposure : 1.0f;
    }
    if (HistoryValid)
    {
        const Readback* Latest = Resources.GetLastCompleted(ExposureReadback);
        if (Latest && Latest->Generation == HistoryGeneration && Latest->Buffer.IsValid())
        {
            const float Exposure = *static_cast<const float*>(Latest->Buffer.Get()->pCpuMappedAddress);
            return isfinite(Exposure) && Exposure > 0.0f ? Exposure : 1.0f;
        }
    }
    return 1.0f;
}

void PostEffects::Resize(hz::Format OutputFormat)
{
    if (!ToneMapPipeline.IsValid() || ColorFormat != OutputFormat)
    {
        ColorFormat = OutputFormat;
        ToneMapPipeline = CreateFullscreenPipeline("Renderer.HDR.ToneMap", "PostProcess/ToneMap.slang", OutputFormat);
    }
    ASSERT(ToneMapPipeline.IsValid());
}

hz::FrameGraphTexture PostEffects::CreateExposure(hz::FrameGraph& FG) const
{
    return FG.CreateHistory({ .Name = "Renderer.HDR.AdaptedLuminance", .Format = AdaptedFormat, .Width = 1, .Height = 1 });
}

void PostEffects::AddAdaptation(hz::FrameGraph& FG, hz::FrameGraphTexture SceneColor, hz::FrameGraphTexture Exposure, float DeltaSeconds,
                                float InversePreExposure)
{
    constexpr uint32_t          HistogramRows = 256;
    const hz::FrameGraphTexture Histogram =
        FG.CreateTexture({ .Name = "Renderer.HDR.Histogram", .Format = hz::Format::R32_UINT, .Width = 64, .Height = HistogramRows });
    hz::FrameGraphPass Measure = FG.AddPass("LuminanceHistogram");
    Measure.Read(SceneColor);
    Measure.Write(Histogram);
    Measure.Execute(
        [this, SceneColor, Histogram, InversePreExposure](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const LuminanceHistogramConstants Params = {
                .SceneColorSrv = Resources.GetSrv(SceneColor),
                .HistogramUav = Resources.GetUav(Histogram),
                .InversePreExposure = InversePreExposure,
            };
            Cmd.SetPipeline(LuminanceHistogramPipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(HistogramRows);
        });

    const hz::FrameGraphBuffer  Scale = FG.CreateBuffer({ .Buffer = { .Size = sizeof(float),
                                                                      .ElementCount = 1,
                                                                      .StructStride = sizeof(float),
                                                                      .Name = "Renderer.HDR.ExposureScale",
                                                                      .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                                      .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                                      .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER } });
    hz::FrameGraphPass          Adapt = FG.AddPass("EyeAdaptation");
    const hz::FrameGraphTexture Previous = FG.Previous(Exposure);
    Adapt.Read(Histogram);
    Adapt.Read(Previous);
    Adapt.Write(Exposure);
    Adapt.Write(Scale);
    const float Delta = fmaxf(DeltaSeconds, 0.0f) * (GAdaptationSpeed.GetFloat() / 3.0f);
    Adapt.Execute(
        [this, Histogram, Exposure, Previous, Scale, Delta, Compensation = GExposure.GetFloat()](hz::CommandList&         Cmd,
                                                                                                 const hz::PassResources& Resources)
        {
            const PostLuminanceConstants Params = {
                .HistogramSrv = Resources.GetSrv(Histogram),
                .OutputUav = Resources.GetUav(Exposure),
                .PreviousLuminanceSrv = Resources.GetSrv(Previous),
                .DeltaSeconds = Delta,
                .ExposureScaleUav = Resources.GetUav(Scale),
                .ExposureCompensation = Compensation,
            };
            Cmd.SetPipeline(AdaptationPipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(1);
        });

    Readback& Current = Resources.Get(ExposureReadback);
    if (!Current.Buffer.IsValid())
    {
        Current.Buffer = Context.CreateBuffer({ .Size = sizeof(float),
                                                .Name = "Renderer.HDR.ExposureReadback",
                                                .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                .StartState = RESOURCE_STATE_COPY_DEST,
                                                .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    }
    if (!FG.HasHistory(Exposure))
    {
        ++HistoryGeneration;
    }
    Current.Generation = HistoryGeneration;
    const hz::FrameGraphBuffer Destination = FG.Import(Current.Buffer, true);
    hz::FrameGraphPass         Copy = FG.AddPass("ExposureReadback");
    Copy.Read(Scale, RESOURCE_STATE_COPY_SOURCE);
    Copy.Write(Destination, RESOURCE_STATE_COPY_DEST);
    Copy.Execute([Scale, Destination](hz::CommandList& Cmd, const hz::PassResources& Resources)
                 { Cmd.CopyBuffer(*Resources.GetBuffer(Destination), 0, *Resources.GetBuffer(Scale), 0, sizeof(float)); });
}

hz::FrameGraphTexture PostEffects::AddBloom(hz::FrameGraph& FG, hz::FrameGraphTexture SceneColor, hz::FrameGraphTexture Exposure,
                                            float Scale)
{
    constexpr uint32_t    Levels = 6;
    hz::FrameGraphTexture Down[Levels];
    hz::FrameGraphTexture Input = SceneColor;
    for (uint32_t Level = 0; Level < Levels; ++Level)
    {
        Down[Level] = FG.CreateTexture({ .Name = "Renderer.HDR.BloomDown", .Format = BloomFormat, .SizeShift = Level + 1 });
        hz::FrameGraphPass Pass = FG.AddPass("Bloom.Downsample");
        Pass.Read(Input);
        Pass.Read(Exposure);
        Pass.Write(Down[Level]);
        Pass.Execute(
            [this, Input, Exposure, Scale, Output = Down[Level], Threshold = Level == 0,
             Groups = FG.GetDispatchGroups(Down[Level], 16, 16)](hz::CommandList& Cmd, const hz::PassResources& Resources)
            {
                const PostBloomDownsampleConstants Params = {
                    .InputSrv = Resources.GetSrv(Input),
                    .OutputUav = Resources.GetUav(Output),
                    .LinearSampler = Sampler.GetIndex(),
                    .AdaptedLuminanceSrv = Resources.GetSrv(Exposure),
                    .Threshold = uint32_t(Threshold),
                    .AutoExposure = uint32_t(Settings.ToneMapping != ToneMappingMode::None),
                    .Exposure = Scale,
                };
                Cmd.SetPipeline(BloomDownsamplePipeline);
                Cmd.SetRootConstants(Params);
                Cmd.Dispatch(Groups.X, Groups.Y);
            });
        Input = Down[Level];
    }
    for (uint32_t Level = Levels - 1; Level > 0; --Level)
    {
        const hz::FrameGraphTexture Up = FG.CreateTexture({ .Name = "Renderer.HDR.BloomUp", .Format = BloomFormat, .SizeShift = Level });
        hz::FrameGraphPass          Pass = FG.AddPass("Bloom.Upsample");
        Pass.Read(Down[Level - 1]);
        Pass.Read(Input);
        Pass.Write(Up);
        Pass.Execute(
            [this, Input, Up, Source = Down[Level - 1], Groups = FG.GetDispatchGroups(Up, 16, 16)](hz::CommandList&         Cmd,
                                                                                                   const hz::PassResources& Resources)
            {
                const PostBloomUpsampleConstants Params = {
                    .DownSrv = Resources.GetSrv(Source),
                    .InputSrv = Resources.GetSrv(Input),
                    .OutputUav = Resources.GetUav(Up),
                    .LinearSampler = Sampler.GetIndex(),
                };
                Cmd.SetPipeline(BloomUpsamplePipeline);
                Cmd.SetRootConstants(Params);
                Cmd.Dispatch(Groups.X, Groups.Y);
            });
        Input = Up;
    }
    return Input;
}

void PostEffects::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    AddAdaptation(FG, In.Color, In.Exposure, In.DeltaSeconds, In.InversePreExposure);
    const float                 Scale = GExposure.GetFloat() * In.InversePreExposure;
    const hz::FrameGraphTexture Bloom = GBloom.GetBool() ? AddBloom(FG, In.Color, In.Exposure, Scale) : hz::FrameGraphTexture{};

    Out.Color = FG.Import(In.Target, true);
    const hz::OutputMode OutputMode = In.WindowEncoding ? Context.GetOutputMode() : hz::OUTPUT_MODE_SDR;
    const bool           SrgbTarget = ColorFormat == hz::Format::R8G8B8A8_SRGB || ColorFormat == hz::Format::B8G8R8A8_SRGB;
    hz::FrameGraphPass   Pass = FG.AddPass("ToneMap");
    Pass.Write(Out.Color, RESOURCE_STATE_RENDER_TARGET);
    Pass.Read(In.Color);
    Pass.Read(In.Exposure);
    Pass.Read(Bloom);
    Pass.Execute(
        [this, SceneColor = In.Color, Exposure = In.Exposure, Out, Bloom, Scale, OutputMode, SrgbTarget,
         Strength = GBloomStrength.GetFloat()](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const hz::GPUTexture&   Color = *Resources.GetTexture(Out.Color);
            const PostToneConstants Params = {
                .SceneColorSrv = Resources.GetSrv(SceneColor),
                .AdaptedLuminanceSrv = Resources.GetSrv(Exposure),
                .BloomSrv = Resources.GetSrv(Bloom),
                .LinearSampler = Sampler.GetIndex(),
                .ToneMapping = (uint32_t)Settings.ToneMapping,
                .Exposure = Scale,
                .BloomStrength = Bloom.IsValid() ? Strength : 0.0f,
                .MaxWhite = Settings.MaxWhite,
                .P = Settings.UchimuraP,
                .A = Settings.UchimuraA,
                .M = Settings.UchimuraM,
                .L = Settings.UchimuraL,
                .C = Settings.UchimuraC,
                .B = Settings.UchimuraB,
                .StartCompression = Settings.StartCompression,
                .Desaturation = Settings.Desaturation,
                .OutputMode = (uint32_t)OutputMode,
                .EncodeSRGB = OutputMode == hz::OUTPUT_MODE_SDR && !SrgbTarget ? 1u : 0u,
                .PaperWhiteNits = fmaxf(Settings.PaperWhiteNits, 1.0f),
                .PeakNits = Context.IsHDREnabled() ? Context.GetHDRMetadata().maxContentLightLevel : 100.0f,
            };
            Cmd.SetPipeline(ToneMapPipeline);
            Cmd.BeginRendering(
                { .colorAttachments = { { .pTexture = &Color, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } });
            Cmd.SetViewport(0, 0, float(Color.GetWidth()), float(Color.GetHeight()));
            Cmd.SetScissor(0, 0, Color.GetWidth(), Color.GetHeight());
            Cmd.SetRootConstants(Params);
            Cmd.Draw(3);
            Cmd.EndRendering();
        });
}
