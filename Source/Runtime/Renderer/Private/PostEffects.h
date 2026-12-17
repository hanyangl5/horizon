#pragma once

#include "Graphics/FrameResources.h"
#include "RenderPass.h"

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

class PostEffects final: public RenderPass
{
public:
    struct Inputs
    {
        hz::FrameGraphTexture Color;
        hz::FrameGraphTexture Exposure;
        const hz::GPUTexture& Target;
        float                 DeltaSeconds;
        float                 InversePreExposure;
        bool                  WindowEncoding;
    };
    using Outputs = ColorOutput;

    static constexpr hz::Format AdaptedFormat = hz::Format::R32_SFLOAT;
    static constexpr hz::Format BloomFormat = hz::Format::B10G11R11_UFLOAT;

    PostEffects(hz::RenderContext& Context, const hz::FrameResources& Resources);
    float                 GetPreExposure(bool HistoryValid) const;
    // Rebuilds the tone map pipeline when the output format changes.
    void                  Resize(hz::Format OutputFormat);
    hz::FrameGraphTexture CreateExposure(hz::FrameGraph& FG) const;
    void                  AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);

    PostEffectsSettings Settings;

private:
    hz::FrameGraphTexture AddBloom(hz::FrameGraph& FG, hz::FrameGraphTexture SceneColor, hz::FrameGraphTexture Exposure, float Scale);
    void AddAdaptation(hz::FrameGraph& FG, hz::FrameGraphTexture SceneColor, hz::FrameGraphTexture Exposure, float DeltaSeconds,
                       float InversePreExposure);

    struct Readback
    {
        hz::GPUBuffer Buffer;
        uint64_t      Generation = 0;
    };
    const hz::FrameResources&   Resources;
    hz::FrameResource<Readback> ExposureReadback;
    uint64_t                    HistoryGeneration = 0;
    hz::GPUSampler              Sampler;
    hz::GPUPipeline             LuminanceHistogramPipeline;
    hz::GPUPipeline             AdaptationPipeline;
    hz::GPUPipeline             BloomDownsamplePipeline;
    hz::GPUPipeline             BloomUpsamplePipeline;
    hz::GPUPipeline             ToneMapPipeline;
    hz::Format                  ColorFormat = {};
};
