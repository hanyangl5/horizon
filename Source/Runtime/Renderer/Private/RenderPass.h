#pragma once

#include "Graphics/FrameGraph.h"
#include "Graphics/RenderContext.h"

// Renderer features own pipelines. Inputs and outputs belong to a single view's graph.
class RenderPass
{
public:
    const char* GetName() const { return Name; }

    struct ColorOutput
    {
        hz::FrameGraphTexture Color;
    };

protected:
    RenderPass(hz::RenderContext& Context, const char* Name): Context(Context), Name(Name) {}
    ~RenderPass() = default;

    hz::GPUPipeline CreateComputePipeline(const char* Label, const char* File, const char* Entry = "CSMain") const;
    hz::GPUPipeline CreateFullscreenPipeline(const char* Label, const char* File, hz::Format Format) const;

    hz::RenderContext& Context;

private:
    const char* Name;
};
