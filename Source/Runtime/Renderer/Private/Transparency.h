#pragma once
#include "RenderPass.h"

#include "DeferredLighting.h"
#include "GeometryPass.h"
#include "Scene/GpuDrawList.h"

// Per-pixel linked-list OIT; see ../Cookbook-LICENSE.txt.
class Transparency final: public RenderPass
{
public:
    struct Inputs
    {
        const GeometryInputs&    Geometry;
        const LightingResources& Lighting;
        hz::FrameGraphTexture    Depth;
        hz::FrameGraphTexture    OpaqueColor;
    };
    using Outputs = ColorOutput;

    static constexpr uint32_t   NodeBytes = 16;
    static constexpr hz::Format HeadsFormat = hz::Format::R32_UINT;
    static constexpr hz::Format ColorFormat = hz::Format::B10G11R11_UFLOAT;

    explicit Transparency(hz::RenderContext& Context, hz::Format DepthFormat = hz::Format::D24_UNORM_S8_UINT);

    void AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);

    float OpacityBoost = 0;
    bool  ShowHeatmap = false;

private:
    hz::GPUPipeline ClearPipeline;
    hz::GPUPipeline GatherPipeline;
    hz::GPUPipeline ResolvePipeline;
    hz::GPUSampler  SurfaceSampler;
};
