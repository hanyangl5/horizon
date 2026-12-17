#pragma once

#include "Renderer/SceneRenderer.h"
#include "Core/IContainer.h"
#include "Core/IMath.h"
#include "Core/IUniquePtr.h"
#include "GBuffer.h"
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

struct RenderViewState
{
    RenderViewState(hz::RenderContext& Context, const hz::FrameResources& Resources):
        Upload(Resources), PostProcessing(Context, Resources), Graph(&Context)
    {
    }

    hz::RenderCameraID              CameraId;
    hz::FrameUploadBuffer           Upload;
    PostEffects                     PostProcessing;
    hz::FrameGraph                  Graph;
    hz::GPUBuffer                   TileMasks;
    hz::UniquePtr<RayTracedEffects> RayTracing;
    TemporalJitter                  PreviousJitter;
    float                           PreviousPreExposure = 1.0f;
};

struct hz::SceneRenderer
{
public:
    SceneRenderer(RenderContext& Context, RenderScene& Scene, AssetManager& Assets);
    ~SceneRenderer();

    bool Load(const RendererAssets& Files);
    bool Render(Span<const RenderView> Requested, float DeltaSeconds, const RenderOverlay& Overlay);

private:
    bool Record(RenderViewState& State, const GPUTexture& Target, CommandList& Commands, const SceneView& View, float DeltaSeconds,
                bool FirstView, bool WindowEncoding, const hz::RenderOverlay* Overlay);
    bool Prepare(RenderViewState& State, const RenderView& View, const GPUTexture& Target);
    hz::RenderContext&                        Context;
    hz::RenderScene&                          Scene;
    hz::AssetManager&                         Assets;
    hz::UniquePtr<BuildDrawCommands>          DrawCommandBuilder;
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
    uint32_t                                  FrameNumber = 0;
    hz::GpuScene                              GpuSceneData;
    hz::GpuSkinning                           Skinning;
    hz::Array<hz::UniquePtr<RenderViewState>> Views;
    hz::GPUTexture                            Noise;
    RayTracingScene                           RayScene;
};
