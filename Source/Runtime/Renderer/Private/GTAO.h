#pragma once

#include "RenderPass.h"

// Half-resolution GTAO followed by a bilateral upsample to the lighting resolution.
class GTAO final: public RenderPass
{
public:
    struct Inputs
    {
        hz::BufferSrv         Frame;
        hz::FrameGraphTexture Depth;
        hz::FrameGraphTexture Normal;
    };
    struct Outputs
    {
        hz::FrameGraphTexture Occlusion;
    };

    static constexpr hz::Format TargetFormat = hz::Format::R8_UNORM;

    explicit GTAO(hz::RenderContext& Context);
    void AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);

private:
    hz::GPUPipeline HorizonPipeline;
    hz::GPUPipeline UpsamplePipeline;
};
