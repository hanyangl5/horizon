#pragma once

#include "Graphics/FrameResources.h"
#include "Graphics/RenderContext.h"

enum class ToneMappingMode : uint32_t
{
    None,
    Reinhard,
    Uchimura,
    KhronosPBR,
};

struct PostEffectsSettings
{
    ToneMappingMode ToneMapping = ToneMappingMode::KhronosPBR;
    float           MaxWhite = 1.0f;
    float           UchimuraP = 1.0f;
    float           UchimuraA = 1.05f;
    float           UchimuraM = 0.1f;
    float           UchimuraL = 0.8f;
    float           UchimuraC = 3.0f;
    float           UchimuraB = 0.0f;
    float           StartCompression = 0.8f;
    float           Desaturation = 0.15f;
    float           PaperWhiteNits = 203.0f;
};

struct PostEffectsTargets
{
    static constexpr uint32_t HistogramBins = 64;
    static constexpr uint32_t HistogramRows = 256;
    static constexpr uint32_t BloomLevels = 6;

    const hz::GPUTexture* Histogram = nullptr;
    // Downsamples from half the viewport; Up accumulates back, so the smallest level only needs its downsample.
    const hz::GPUTexture* BloomDown[BloomLevels] = {};
    const hz::GPUTexture* BloomUp[BloomLevels - 1] = {};
    // 1x1 exposure: Previous is last frame's adapted value, Adapted receives this frame's.
    const hz::GPUTexture* PreviousAdapted = nullptr;
    const hz::GPUTexture* Adapted = nullptr;
    // Start directly at the metered luminance when history is invalid.
    bool                  AdaptedValid = false;
    float                 InversePreExposure = 1.0f;
};

class PostEffects
{
public:
    static constexpr hz::Format AdaptedFormat = hz::Format::R32_SFLOAT;
    static constexpr hz::Format BloomFormat = hz::Format::B10G11R11_UFLOAT;

    PostEffects(hz::RenderContext& Context, const hz::FrameResources& Resources);
    float GetPreExposure(bool HistoryValid) const;
    // Rebuilds the tone map pipeline when the output format changes.
    void Resize(hz::Format OutputFormat);
    void Execute(hz::CommandList& Commands, const hz::GPUTexture& SceneColor, const hz::GPUTexture& RenderTarget, float DeltaSeconds,
                 const PostEffectsTargets& Targets, bool WindowEncoding);

    PostEffectsSettings Settings;

private:
    void RunBloom(hz::CommandList& Commands, const hz::GPUTexture& SceneColor, const PostEffectsTargets& Targets);
    void RunAdaptation(hz::CommandList& Commands, float DeltaSeconds, const PostEffectsTargets& Targets);
    void ToneMap(hz::CommandList& Commands, const hz::GPUTexture& SceneColor, const hz::GPUTexture& RenderTarget,
                 const PostEffectsTargets& Targets, bool WindowEncoding);

    hz::RenderContext& Context;
    hz::GPUBuffer      ExposureScaleBuffer;
    struct Readback
    {
        hz::GPUBuffer Buffer;
        uint64_t      Generation = 0;
    };
    const hz::FrameResources&   Resources;
    hz::FrameResource<Readback> ExposureReadback;
    uint64_t                    HistoryGeneration = 0;
    hz::GPUSampler     Sampler;
    hz::GPUPipeline             LuminanceHistogramPipeline;
    hz::GPUPipeline    AdaptationPipeline;
    hz::GPUPipeline    BloomDownsamplePipeline;
    hz::GPUPipeline    BloomUpsamplePipeline;
    hz::GPUPipeline    ToneMapPipeline;
    hz::Format         ColorFormat = {};
};
