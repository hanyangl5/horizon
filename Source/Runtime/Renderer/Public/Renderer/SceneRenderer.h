#pragma once

#include "Graphics/RenderContext.h"
#include "Scene/RenderScene.h"

namespace hz
{
class GpuDrawList;
struct SceneView;
struct SceneRenderer;

struct RendererAssets
{
    ResourceDirectory Directory = DirectoryTextures;
    const char*       Prefiltered = nullptr;
    const char*       Irradiance = nullptr;
    const char*       BrdfLut = nullptr;
    const char*       BlueNoise = nullptr;
};

struct RenderOverlay
{
    void* UserData = nullptr;
    void (*Record)(void*, RenderContext&, CommandList&, const GPUTexture&, BufferSrv, const SceneView&, const GpuDrawList&,
                   const GPUSampler&, bool, float, float) = nullptr;
    void (*Submitted)(void*, SubmitHandle) = nullptr;
};

struct RenderView
{
    RenderCameraID    Camera;
    // Null renders to the window. A supplied render target sets the view size and format.
    const GPUTexture* Target = nullptr;
    // Display the offscreen target scaled to the window after rendering.
    bool              PresentToWindow = false;
};

SceneRenderer* InitSceneRenderer(RenderContext& Context, RenderScene& Scene, AssetManager& Assets, const RendererAssets& Files);
void           ExitSceneRenderer(SceneRenderer* Renderer);
// Batch order identifies view histories across frames. Only the last view can present or receive the overlay.
bool RenderSceneViews(SceneRenderer& Renderer, Span<const RenderView> Views, float DeltaSeconds, const RenderOverlay& Overlay = {});
bool RenderSceneView(SceneRenderer& Renderer, const RenderView& View, float DeltaSeconds, const RenderOverlay& Overlay = {});
} // namespace hz
