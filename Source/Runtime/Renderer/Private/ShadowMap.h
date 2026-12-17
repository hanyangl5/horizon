#pragma once
#include "GeometryPass.h"
#include "RenderPass.h"
#include "Graphics/FrameUploadBuffer.h"

class ShadowMap final: public RenderPass
{
public:
    using Inputs = GeometryInputs;
    struct Outputs
    {
        hz::FrameGraphTexture Depth;
    };

    // One map covers the whole scene, so the resolution trades 8 MB of D16 and shadow fill rate for texel density.
    static constexpr uint32_t   Resolution = 2048;
    static constexpr hz::Format DepthFormat = hz::Format::D16_UNORM;

    explicit ShadowMap(hz::RenderContext& Context);
    Matrix4 Prepare(const hz::SceneView&, const Vector3& LightDirection, hz::FrameUploadBuffer& Upload, hz::BufferSrv& ShadowCamera) const;
    void    AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);
    const hz::GPUSampler& GetShadowComparisonSampler() const { return ShadowComparisonSampler; }

private:
    hz::GPUPipeline Pipeline;
    hz::GPUSampler  ShadowComparisonSampler;
    hz::GPUSampler  AlphaMaskSampler;
};
