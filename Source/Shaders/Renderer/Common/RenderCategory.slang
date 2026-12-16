#ifndef HORIZON_RENDER_CATEGORY_SLANG
#define HORIZON_RENDER_CATEGORY_SLANG

// Renderer-side render category. Values match MaterialAlphaMode in Scene/SceneAsset.h.
enum class RenderCategory : uint
{
    Opaque = 0,
    Masked = 1,
    Blended = 2,
};

#endif
