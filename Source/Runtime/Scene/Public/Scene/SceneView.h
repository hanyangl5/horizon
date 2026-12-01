#pragma once

#include "Scene/GpuScene.h"

namespace hz
{
// Scene inputs for one frame. The scene is frozen between GpuScene::BeginFrame and EndFrame.
class GpuSkinning;

struct SceneView
{
    const RenderScene&  Scene;
    const GpuScene&     GpuScene;
    const AssetManager& Assets;
    // Skinned instances draw and trace the streams it writes; without it they use their mesh streams.
    const GpuSkinning*  Skinning = nullptr;
};
} // namespace hz
