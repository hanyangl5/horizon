#include "Core/ICVar.h"
#include "PostEffects.h"
#include "Core/ILog.h"
#include "Profiler/IProfiler.h"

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

static uint32_t BloomLevelSize(uint32_t Size, uint32_t Level)
{
    const uint32_t Shifted = Size >> Level;
    return Shifted ? Shifted : 1;
}

static hz::CVar GExposure("r.Exposure", 1.0f, 0.0f, "Linear exposure compensation multiplier (2 = +1 EV).");
static hz::CVar GBloom("r.Bloom", true, "Bloom post effect.");
static hz::CVar GBloomStrength("r.Bloom.Strength", 0.01f, 0.0f, "Bloom contribution to the final color.");
static hz::CVar GAdaptationSpeed("r.Exposure.AdaptationSpeed", 9.0f, 0.0f,
                                 "Brightening-scene adaptation in EV/s; darkening uses one third of this speed.");

PostEffects::PostEffects(hz::RenderContext& Context, const hz::FrameResources& Resources): Context(Context), Resources(Resources)
{
    ExposureScaleBuffer = Context.CreateBuffer({ .Size = sizeof(float),
                                                 .ElementCount = 1,
                                                 .StructStride = sizeof(float),
                                                 .Name = "Renderer.HDR.ExposureScale",
                                                 .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                 .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                 .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    ASSERT(ExposureScaleBuffer.IsValid());
    Sampler = Context.CreateSampler(
        { .AddressU = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressV = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressW = ADDRESS_MODE_CLAMP_TO_EDGE });
    LuminanceHistogramPipeline = Context.CreateComputePipeline({
        .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                        .pFileName = "PostProcess/LuminanceHistogram.slang" },
        .Name = "Renderer.HDR.LuminanceHistogram",
    });
    AdaptationPipeline = Context.CreateComputePipeline({
        .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSAdapt" } },
                        .pFileName = "PostProcess/Luminance.slang" },
        .Name = "Renderer.HDR.Adaptation",
    });
    BloomDownsamplePipeline = Context.CreateComputePipeline({
        .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                        .pFileName = "PostProcess/BloomDownsample.slang" },
        .Name = "Renderer.HDR.BloomDownsample",
    });
    BloomUpsamplePipeline = Context.CreateComputePipeline({
        .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                        .pFileName = "PostProcess/BloomUpsample.slang" },
        .Name = "Renderer.HDR.BloomUpsample",
    });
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
        ToneMapPipeline = Context.CreateGraphicsPipeline({
            .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                        { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                            .pFileName = "PostProcess/ToneMap.slang" },
            .colorTargets = { { .Format = OutputFormat } },
            .Name = "Renderer.HDR.ToneMap",
        });
    }
    ASSERT(ToneMapPipeline.IsValid());
}

void PostEffects::Execute(hz::CommandList& Commands, const hz::GPUTexture& SceneColor, const hz::GPUTexture& RenderTarget,
                          float DeltaSeconds, const PostEffectsTargets& Targets, bool WindowEncoding)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("PostEffects::execute");
    ASSERT(SceneColor.IsValid() && RenderTarget.IsValid() && Targets.Adapted && Targets.PreviousAdapted);
    Commands.BeginGpuTimestamp("HDR");
    hz::DependencyList                HistogramDependencies;
    const LuminanceHistogramConstants HistogramConstants = { .SceneColorSrv = HistogramDependencies.Sample(&SceneColor),
                                                             .HistogramUav = HistogramDependencies.Store(Targets.Histogram),
                                                             .InversePreExposure = Targets.InversePreExposure };
    Commands.SetPipeline(LuminanceHistogramPipeline);
    Commands.SetRootConstants(HistogramConstants);
    Commands.Dispatch(PostEffectsTargets::HistogramRows, 1, 1, HistogramDependencies.Get());
    RunAdaptation(Commands, DeltaSeconds, Targets);
    RunBloom(Commands, SceneColor, Targets);
    ToneMap(Commands, SceneColor, RenderTarget, Targets, WindowEncoding);
    Commands.EndGpuTimestamp();
}

void PostEffects::RunBloom(hz::CommandList& Commands, const hz::GPUTexture& SceneColor, const PostEffectsTargets& Targets)
{
    if (!GBloom.GetBool() || !Targets.BloomDown[0])
    {
        return;
    }
    const hz::GPUTexture* const* BloomDown = Targets.BloomDown;
    const hz::GPUTexture* const* BloomUp = Targets.BloomUp;
    const hz::GPUTexture&        Adapted = *Targets.Adapted;
    const uint32_t               BloomWidth = BloomDown[0]->GetWidth();
    const uint32_t               BloomHeight = BloomDown[0]->GetHeight();
    constexpr uint32_t           BloomLevels = PostEffectsTargets::BloomLevels;
    Commands.BeginGpuTimestamp("Bloom");
    Commands.SetPipeline(BloomDownsamplePipeline);
    PostBloomDownsampleConstants Downsample = {
        .InputSrv = SceneColor.GetSrvIndex(),
        .OutputUav = BloomDown[0]->GetUavIndex(),
        .LinearSampler = Sampler.GetIndex(),
        .AdaptedLuminanceSrv = Adapted.GetSrvIndex(),
        .Threshold = 1,
        .AutoExposure = Settings.ToneMapping != ToneMappingMode::None ? 1u : 0u,
        .Exposure = GExposure.GetFloat() * Targets.InversePreExposure,
    };
    Commands.SetRootConstants(Downsample);
    Commands.Dispatch((BloomWidth + 15) / 16, (BloomHeight + 15) / 16, 1,
                      { .sampledTextures = { &SceneColor, &Adapted }, .storageTextures = { BloomDown[0] } });
    // Only the scene downsample is thresholded; the mip levels already carry bright values.
    Downsample.Threshold = 0;
    for (uint32_t Level = 1; Level < BloomLevels; ++Level)
    {
        Downsample.InputSrv = BloomDown[Level - 1]->GetSrvIndex();
        Downsample.OutputUav = BloomDown[Level]->GetUavIndex();
        Commands.SetRootConstants(Downsample);
        const uint32_t Size = BloomLevelSize(BloomWidth, Level);
        Commands.Dispatch((Size + 15) / 16, (BloomLevelSize(BloomHeight, Level) + 15) / 16, 1,
                          { .sampledTextures = { BloomDown[Level - 1] }, .storageTextures = { BloomDown[Level] } });
    }
    // up[level] = down[level] + tent(up[level + 1]); the smallest downsample seeds the accumulation.
    Commands.SetPipeline(BloomUpsamplePipeline);
    const hz::GPUTexture* Input = BloomDown[BloomLevels - 1];
    for (uint32_t Level = BloomLevels - 1; Level > 0;)
    {
        --Level;
        const PostBloomUpsampleConstants Upsample = { .DownSrv = BloomDown[Level]->GetSrvIndex(),
                                                      .InputSrv = Input->GetSrvIndex(),
                                                      .OutputUav = BloomUp[Level]->GetUavIndex(),
                                                      .LinearSampler = Sampler.GetIndex() };
        Commands.SetRootConstants(Upsample);
        const uint32_t Size = BloomLevelSize(BloomWidth, Level);
        Commands.Dispatch((Size + 15) / 16, (BloomLevelSize(BloomHeight, Level) + 15) / 16, 1,
                          { .sampledTextures = { BloomDown[Level], Input }, .storageTextures = { BloomUp[Level] } });
        Input = BloomUp[Level];
    }
    Commands.EndGpuTimestamp();
}

void PostEffects::RunAdaptation(hz::CommandList& Commands, float DeltaSeconds, const PostEffectsTargets& Targets)
{
    hz::DependencyList           Dependencies;
    const PostLuminanceConstants Constants = {
        .HistogramSrv = Dependencies.Sample(Targets.Histogram),
        .OutputUav = Dependencies.Store(Targets.Adapted),
        .PreviousLuminanceSrv = Dependencies.Sample(Targets.AdaptedValid ? Targets.PreviousAdapted : nullptr),
        .DeltaSeconds = fmaxf(DeltaSeconds, 0.0f) * (GAdaptationSpeed.GetFloat() / 3.0f),
        .ExposureScaleUav = Dependencies.Write(ExposureScaleBuffer),
        .ExposureCompensation = GExposure.GetFloat(),
    };
    Commands.SetPipeline(AdaptationPipeline);
    Commands.SetRootConstants(Constants);
    Commands.Dispatch(1, 1, 1, Dependencies.Get());
    Readback& Current = Resources.Get(ExposureReadback);
    if (!Current.Buffer.IsValid())
    {
        Current.Buffer = Context.CreateBuffer({ .Size = sizeof(float),
                                                .Name = "Renderer.HDR.ExposureReadback",
                                                .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                .StartState = RESOURCE_STATE_COPY_DEST,
                                                .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    }
    if (!Targets.AdaptedValid)
    {
        ++HistoryGeneration;
    }
    Current.Generation = HistoryGeneration;
    Commands.CopyBuffer(Current.Buffer, 0, ExposureScaleBuffer, 0, sizeof(float));
}

void PostEffects::ToneMap(hz::CommandList& Commands, const hz::GPUTexture& SceneColor, const hz::GPUTexture& RenderTarget,
                          const PostEffectsTargets& Targets, bool WindowEncoding)
{
    const uint32_t          Width = RenderTarget.GetWidth();
    const uint32_t          Height = RenderTarget.GetHeight();
    const hz::Format        OutputFormat = RenderTarget.GetFormat();
    const hz::OutputMode    OutputMode = WindowEncoding ? Context.GetOutputMode() : hz::OUTPUT_MODE_SDR;
    const bool              SrgbTarget = OutputFormat == hz::Format::R8G8B8A8_SRGB || OutputFormat == hz::Format::B8G8R8A8_SRGB;
    hz::DependencyList      Dependencies;
    const hz::GPUTexture*   Bloom = GBloom.GetBool() ? Targets.BloomUp[0] : nullptr;
    const PostToneConstants Constants = {
        .SceneColorSrv = Dependencies.Sample(&SceneColor),
        .AdaptedLuminanceSrv = Dependencies.Sample(Targets.Adapted),
        .BloomSrv = Dependencies.Sample(Bloom),
        .LinearSampler = Sampler.GetIndex(),
        .ToneMapping = (uint32_t)Settings.ToneMapping,
        .Exposure = GExposure.GetFloat() * Targets.InversePreExposure,
        .BloomStrength = GBloom.GetBool() && Bloom ? GBloomStrength.GetFloat() : 0.0f,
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
    Commands.BeginRendering(
        { .colorAttachments = { { .pTexture = &RenderTarget, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } },
        Dependencies.Get());
    Commands.SetViewport(0, 0, (float)Width, (float)Height);
    Commands.SetScissor(0, 0, Width, Height);
    Commands.SetPipeline(ToneMapPipeline);
    Commands.SetRootConstants(Constants);
    Commands.Draw(3);
    Commands.EndRendering();
}
