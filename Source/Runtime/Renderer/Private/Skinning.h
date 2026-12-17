#pragma once

#include "RenderPass.h"

namespace hz
{
class GpuSkinning;
struct GpuSkinnedVertices;
} // namespace hz

// Skins the frame's GpuSkinning jobs in one dispatch; the shader matches the renderer's vertex layout.
class SkinningPass final: public RenderPass
{
public:
    struct Inputs
    {
        const hz::GpuSkinning& Skinning;
        bool                   FirstView = true;
    };
    struct Outputs
    {
        hz::Span<hz::GpuSkinnedVertices> Streams;
    };

    explicit SkinningPass(hz::RenderContext& Context);
    void AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);

private:
    hz::GPUPipeline Pipeline;
};
