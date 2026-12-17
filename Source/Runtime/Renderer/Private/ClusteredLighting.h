#pragma once

#include "Shaders/Renderer/Lighting/ClusterGrid.h"
#include "Scene/RenderScene.h"
#include "RenderPass.h"
#include "Graphics/FrameUploadBuffer.h"

struct FrameData;
struct LightingFrameData;

class ClusteredLighting final: public RenderPass
{
public:
    struct Inputs
    {
        const FrameData&     Camera;
        const hz::GPUBuffer& TileLightBitMasks;
        const hz::GPUBuffer& Lights;
        const hz::GPUBuffer& ActiveLights;
        uint32_t             ActiveLocalLightCount;
    };
    struct Outputs
    {
        hz::FrameGraphBuffer TileLightBitMasks;
    };

    static constexpr uint32_t MaxClusteredLights = CLUSTER_MAX_LIGHTS;

    explicit ClusteredLighting(hz::RenderContext& Context);
    static hz::FrameGraphBufferDesc GetTileMaskDesc();
    bool                            Prepare(LightingFrameData& Frame, hz::FrameUploadBuffer& Upload, const hz::GPUBuffer& TileLightBitMasks,
                                            hz::Span<hz::RenderLight> Lights, hz::Span<uint32_t> Active, const FrameData& Camera);
    void                            AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out) const;

    hz::Span<uint32_t> GetLightIndices() const { return { Indices.GetData(), Indices.Size() }; }

private:
    struct LocalLightData
    {
        float    Depth;
        uint32_t Index;
    };
    struct Bin
    {
        uint32_t First, Last;
    };
    static int Compare(const void* A, const void* B);

    hz::GPUPipeline           Pipeline;
    hz::Array<LocalLightData> SortedLightList;
    hz::Array<uint32_t>       Indices;
    Bin                       Bins[CLUSTER_DEPTH_BIN_COUNT];
};
