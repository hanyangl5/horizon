#pragma once

#include "DeferredLighting.h"
#include "Core/ICVar.h"
#include "Scene/GpuDrawList.h"
#include "Core/IUniquePtr.h"

extern hz::CVar GRTShadows;
extern hz::CVar GRTAO;
extern hz::CVar GRTReflections;

struct RayTracedEffectsSettings
{
    uint32_t AOSamples = 1;
    float    AOPower = 1.0f;
    // 0: opaque candidates, 1: any-hit alpha test, 2: bounded closest-hit retracing.
    uint32_t ShadowAlphaTestMethod = 1;
    uint32_t RetraceMaxDepth = 3;
    // Minimum blend weight of the current frame once the per-pixel history is long.
    float    TemporalAlpha = 0.05f;
    // History is rejected when its view depth differs by more than this fraction.
    float    TemporalDepthThreshold = 0.05f;
    // A-trous plane distance falloff as a fraction of the view distance.
    float    AtrousPlaneSigma = 0.01f;
    // Minimum blend weight of the current reflection once its history is long.
    float    ReflectionTemporalAlpha = 0.1f;
    bool     operator==(const RayTracedEffectsSettings&) const = default;
};

class RayTracingScene;
class ScreenSpaceDenoise;
class HybridReflections;
struct HybridReflectionView;

// Viewport-sized resources of the ray traced effects. History and PreviousDepth are written this frame; the Previous*
// copies hold last frame's, valid only when HistoryValid is set.
struct RayTracedEffectsTargets
{
    const hz::GPUTexture* Result = nullptr;
    const hz::GPUTexture* Scratch = nullptr;
    const hz::GPUTexture* Reflection = nullptr;
    const hz::GPUTexture* History = nullptr;
    const hz::GPUTexture* PreviousHistory = nullptr;
    const hz::GPUTexture* PreviousDepth = nullptr;
    const hz::GPUTexture* PreviousFrameDepth = nullptr;
    // Temporal reflection history; filtered output reuses Reflection once tracing is consumed.
    const hz::GPUTexture* ReflectionHistory = nullptr;
    const hz::GPUTexture* PreviousReflectionHistory = nullptr;
    bool                  HistoryValid = false;
    bool                  ReflectionHistoryValid = false;
};

class RayTracedEffects
{
public:
    static constexpr hz::Format ResultFormat = hz::Format::R8G8_UNORM;
    static constexpr hz::Format ScratchFormat = hz::Format::R16G16_SFLOAT;
    // Shadow, AO and the per-pixel history length.
    static constexpr hz::Format HistoryFormat = hz::Format::R16G16B16A16_SFLOAT;
    static constexpr hz::Format DepthFormat = hz::Format::R32_SFLOAT;
    static constexpr hz::Format ReflectionFormat = hz::Format::R32G32B32A32_SFLOAT;
    // The effects trace one ray per texel at half the viewport resolution; lighting upsamples them by depth.
    static constexpr uint32_t   ResolutionShift = 1;

    RayTracedEffects(hz::RenderContext& Context, RayTracingScene& Scene, const hz::GPUTexture& Noise);
    ~RayTracedEffects();

    void MarkDirty();
    void Execute(hz::CommandList& Commands, hz::BufferSrv Frame, const DeferredGBuffer& GBuffer, const hz::SceneView& View,
                 const hz::GpuDrawList& Draws, const LightingResources& Lighting, const RayTracedEffectsTargets& Targets,
                 bool HybridEnabled, bool UpdateScene);
    void StoreHybridSceneColor(hz::CommandList& Cmd, const hz::GPUTexture& Color);
    void ExecuteHybrid(hz::CommandList& Commands, hz::BufferSrv Frame, const DeferredGBuffer& GBuffer, const hz::SceneView& View,
                       const hz::GpuDrawList& Draws, const LightingResources& Lighting, const HybridReflectionView& HybridView);
    bool IsSupported() const { return Supported; }
    RayTracedEffectsSettings Settings;

private:
    hz::RenderContext&                Context;
    RayTracingScene&                  RayScene;
    hz::UniquePtr<ScreenSpaceDenoise> Denoiser;
    hz::UniquePtr<HybridReflections>  Hybrid;
    hz::GPUPipeline                   ShadowPipeline;
    hz::GPURayTracingPipeline         ReflectionPipeline;
    hz::GPUSampler                    MaterialSampler;
    const hz::GPUTexture&             BlueNoise;
    struct HistorySettings
    {
        RayTracedEffectsSettings Parameters;
        bool                     Shadows;
        bool                     AO;
        bool                     Reflections;
        float                    AORadius;
        bool                     Hybrid;
        bool                     operator==(const HistorySettings&) const = default;
    };
    HistorySettings PreviousSettings{};
    uint32_t        FrameIndex = 0;
    uint64_t        AssetRevision = 0;
    bool            MarkedDirty = true;
    bool            Supported = false;
    bool            HybridDirty = true;
};
