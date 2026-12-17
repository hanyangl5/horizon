#pragma once

#include "Core/IContainer.h"
#include "Core/IMath.h"
#include "GBuffer.h"
#include "Scene/SceneView.h"

// Shared CPU/Slang layout. Direction follows emitted rays; w is perpendicular illuminance in lux.
// Fields mirror the shader block, so they keep the shader's names.
struct alignas(16) LightingFrameData
{
    Matrix4                ShadowViewProjection = Matrix4::identity();
    Vector4                LightDirection = Vector4(0, -1, 0, 0);
    Vector4                LightColor = Vector4(1, 1, 1, 1);
    static constexpr float DefaultEnvironmentIntensity = 0.0f;
    float                  EnvironmentIntensity = DefaultEnvironmentIntensity; // cd/m^2 per unit HDR environment radiance.
    float                  ShadowBias = 0;
    uint32_t               ShadowEnabled = 0;
    uint32_t               RTShadowEnabled = 0;
    uint32_t               RTAOEnabled = 0;
    uint32_t               EnvironmentMipCount = 1;
    float                  MainDiffuseScale = 1;
    uint32_t               ShadowFilterRadius = 0;
    float                  RTAOPower = 1;
    uint32_t               LocalLightsSrv = UINT32_MAX;
    uint32_t               LocalLightCount = 0;
    uint32_t               ActiveLocalLightsSrv = UINT32_MAX;
    Vector4                EnvironmentTint = Vector4(1.0f);
    float                  MainSpecularScale = 1;
    uint32_t               MainExcludedPasses = 0;
    uint32_t               ClusterLightingZBinsOffset = 0;
    uint32_t               HybridReflectionsEnabled = 0;
    Vector4                ClusterLightingClipW = Vector4(0.0f);
    float                  ClusterLightingBinScale = 0;
    uint32_t               ClusterLightingTilesX = 0;
    uint32_t               ClusterLightingTileLightBitMasksSrv = UINT32_MAX;
    uint32_t               ClusterLightingZBinsSrv = UINT32_MAX;
};
static_assert(sizeof(LightingFrameData) == 208);

struct LightingResources
{
    hz::BufferSrv         LightingFrame;
    bool                  TraceShadows = false;
    float                 ShadowConeRadius = 0;
    hz::FrameGraphTexture ShadowMap;
    const hz::GPUSampler* ShadowComparisonSampler = nullptr;
    const hz::GPUTexture* Environment = nullptr;
    const hz::GPUTexture* Irradiance = nullptr;
    const hz::GPUTexture* BRDFLut = nullptr;
    const hz::GPUSampler* EnvironmentSampler = nullptr;
    const hz::GPUBuffer*  LocalLights = nullptr;
    const hz::GPUBuffer*  ActiveLocalLights = nullptr;
    hz::FrameGraphBuffer  TileLightBitMasks;

    void ReadLightBuffers(hz::FrameGraphPass Pass) const;
};

struct DeferredGBuffer
{
    const hz::GPUTexture* NormalMaterial = nullptr;
    const hz::GPUTexture* BaseColorMetallic = nullptr;
    const hz::GPUTexture* Depth = nullptr;
    const hz::GPUTexture* Motion = nullptr;
};

class DeferredLighting final: public RenderPass
{
public:
    struct Inputs
    {
        hz::BufferSrv            Frame;
        GBuffer::Outputs         Geometry;
        const LightingResources& Lighting;
        hz::FrameGraphTexture    Occlusion;
        hz::FrameGraphTexture    RTShadowAO;
        hz::FrameGraphTexture    RTReflection;
    };
    using Outputs = ColorOutput;

    static constexpr hz::Format ColorFormat = hz::Format::B10G11R11_UFLOAT;

    explicit DeferredLighting(hz::RenderContext& Context);
    void AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);

private:
    hz::GPUPipeline Pipeline;
};
