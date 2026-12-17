#pragma once

#include "GeometryPass.h"
#include "RenderPass.h"

class GBuffer final: public RenderPass
{
public:
    using Inputs = GeometryInputs;
    struct Outputs
    {
        hz::FrameGraphTexture Emissive;
        hz::FrameGraphTexture NormalMaterial;
        hz::FrameGraphTexture BaseColorMetallic;
        hz::FrameGraphTexture Motion;
        hz::FrameGraphTexture Depth;
    };

    static constexpr hz::Format DepthFormat = hz::Format::D24_UNORM_S8_UINT;

    explicit GBuffer(hz::RenderContext& Context);
    void AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);

    const hz::GPUSampler& GetSampler() const { return Sampler; }

private:
    hz::GPUPipeline Pipeline;
    hz::GPUSampler  Sampler;
};
