#pragma once

#include "Renderer/SceneRenderer.h"
#include "Core/IContainer.h"
#include "Core/IMath.h"
#include "Core/IUniquePtr.h"
#include "Graphics/FrameGraph.h"
#include "Graphics/RenderContext.h"
#include "Scene/GpuDrawList.h"
#include "Scene/GpuSkinning.h"
#include "FrustumCulling.h"
#include "ClusteredLighting.h"
#include "PostEffects.h"
#include "GTAO.h"
#include "TemporalAA.h"
#include "EnvironmentPass.h"
#include "ShadowMap.h"
#include "DeferredLighting.h"
#include "Transparency.h"
#include "RayTracedEffects.h"
#include "Skinning.h"
#include "RayTracingScene.h"

class GBuffer
{
public:
    static constexpr uint32_t TextureCount = 4;

    GBuffer(hz::RenderContext& Context);
    void Execute(hz::CommandList& Cmd, hz::BufferSrv Frame, const hz::SceneView& View, const hz::GpuDrawList& Draws,
                 const hz::GPUTexture* const (&Textures)[TextureCount], const hz::GPUTexture& Depth);

    hz::GPUPipeline Pipeline;
    hz::GPUSampler  Sampler;
};

// Frame graph handles of the renderer's resources; passes look up their concrete textures through these.
struct RenderTargets
{
    // The draw lists GpuDrawList owns; culling writes them and the drawing passes read them.
    hz::FrameGraphBuffer  DrawLists;
    hz::FrameGraphBuffer  TileLightBitMasks;
    // The streams the skinning pass writes; the passes that draw or trace geometry read them.
    hz::FrameGraphBuffer  SkinnedVertices;
    hz::FrameGraphTexture GBuffer[GBuffer::TextureCount];
    hz::FrameGraphTexture Depth;
    hz::FrameGraphTexture ShadowMap;
    hz::FrameGraphTexture Occlusion;
    hz::FrameGraphTexture OcclusionScratch;
    hz::FrameGraphTexture RTResult;
    hz::FrameGraphTexture RTScratch;
    hz::FrameGraphTexture RTReflection;
    hz::FrameGraphTexture HybridReflection;
    hz::FrameGraphTexture RTReflectionHistory;
    hz::FrameGraphTexture RTHistory;
    hz::FrameGraphTexture RTPreviousDepth;
    hz::FrameGraphTexture SceneColor;
    hz::FrameGraphTexture OITHeads;
    hz::FrameGraphTexture TransparentColor;
    hz::FrameGraphTexture TemporalColor;
    hz::FrameGraphBuffer  OITNodes;
    hz::FrameGraphBuffer  OITCounters;
    hz::FrameGraphTexture Histogram;
    hz::FrameGraphTexture BloomDown[PostEffectsTargets::BloomLevels];
    hz::FrameGraphTexture BloomUp[PostEffectsTargets::BloomLevels - 1];
    hz::FrameGraphTexture AdaptedLuminance;
    hz::FrameGraphTexture Output;
};

struct RenderViewState
{
    RenderViewState(hz::RenderContext& Context, RayTracingScene& RayScene, const hz::GPUTexture& Noise, uint32_t FrameCount):
        Upload(Context, FrameCount), RayTracing(Context, RayScene, Noise), PostProcessing(Context, FrameCount), Graph(hz::InitFrameGraph(&Context))
    {
    }
    ~RenderViewState() { hz::ExitFrameGraph(Graph); }

    hz::RenderCameraID CameraId;
    hz::FrameUpload                        Upload;
    RayTracedEffects                       RayTracing;
    PostEffects                            PostProcessing;
    hz::FrameGraph*                        Graph = nullptr;
    RenderTargets                          Targets;
    hz::FrameGraphPass                     SkinningGraphPass;
    hz::FrameGraphPass                     LightMaskPass;
    hz::FrameGraphPass                     GTAOGraphPass;
    hz::FrameGraphPass                     RayTracingPass;
    hz::FrameGraphPass                     HybridPass;
    hz::FrameGraphPass                     HybridHistoryPass;
    hz::FrameGraphPass                     TransparencyPass;
    hz::FrameGraphPass                     TemporalAAPass;
    TemporalJitter                         PreviousJitter = TemporalJitter{};
    float                                  PreviousPreExposure = 1.0f;
    bool                                   TemporalAAWasEnabled = false;
};
struct hz::SceneRenderer
{
public:
    SceneRenderer(RenderContext& Context, RenderScene& Scene, AssetManager& Assets);
    ~SceneRenderer();

    bool Load(const RendererAssets& Files);
    bool Render(Span<const RenderView> Requested, float DeltaSeconds, const RenderOverlay& Overlay);

private:
    void BuildGraph(RenderViewState& State);
    void Record(RenderViewState& State, const GPUTexture& Target, CommandList& Commands, const SceneView& View, float DeltaSeconds,
                bool FirstView, bool WindowEncoding, const hz::RenderOverlay* Overlay);
    bool Prepare(RenderViewState& State, const RenderView& View, const GPUTexture& Target);
    hz::RenderContext& Context;
    hz::RenderScene&   Scene;
    hz::AssetManager&  Assets;

    hz::UniquePtr<FrustumCulling>             Culling;
    hz::UniquePtr<SkinningPass>               SkinningCompute;
    hz::UniquePtr<GBuffer>                    GBufferPass;
    hz::UniquePtr<DeferredLighting>           Lighting;
    hz::UniquePtr<ClusteredLighting>          Clusters;
    hz::UniquePtr<GTAO>                       GroundTruthAO;
    hz::UniquePtr<EnvironmentPass>            Environment;
    hz::UniquePtr<ShadowMap>                  Shadows;
    hz::UniquePtr<Transparency>               Transparency;
    hz::UniquePtr<TemporalAA>                 Antialiasing;
    hz::GPUSampler                            LinearSampler;
    hz::GpuDrawList                           Draws;
    GPUPipeline                               PresentPipeline;
    Format                                    PresentFormat{};
    static constexpr uint32_t                 FrameCount = 3;
    uint32_t                                  NextFrame = 0;
    uint32_t                                  FrameNumber = 0;
    hz::GpuScene                              GpuSceneData;
    hz::GpuSkinning                           Skinning;
    hz::Array<hz::UniquePtr<RenderViewState>> Views;
    hz::GPUTexture                            Noise;
    RayTracingScene                           RayScene;
    hz::SubmitHandle                          Submissions[FrameCount]{};
};
