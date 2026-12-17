#pragma once

#include "RenderPass.h"

struct TemporalJitter
{
    float X = 0.0f;
    float Y = 0.0f;
};

class TemporalAA final: public RenderPass
{
public:
    struct Inputs
    {
        hz::BufferSrv         Frame;
        const hz::GPUSampler& Sampler;
        hz::FrameGraphTexture Color;
        hz::FrameGraphTexture Opaque;
        hz::FrameGraphTexture Depth;
        hz::FrameGraphTexture Motion;
        TemporalJitter        Jitter;
        TemporalJitter        PreviousJitter;
    };
    using Outputs = ColorOutput;

    static constexpr hz::Format HistoryFormat = hz::Format::R16G16B16A16_SFLOAT;
    explicit TemporalAA(hz::RenderContext& Context);
    static TemporalJitter GetJitter(uint32_t FrameIndex, uint32_t Width, uint32_t Height);
    void                  AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out) const;

private:
    hz::GPUPipeline Pipeline;
};
