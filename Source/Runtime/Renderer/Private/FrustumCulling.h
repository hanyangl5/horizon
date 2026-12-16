#pragma once

#include "Core/IMath.h"
#include "Scene/GpuDrawList.h"

struct FrameData;

// Mirrors Frustum in Common/Culling.slang. Each plane stores its normal in xyz and its distance in w; a point is inside
// when dot(normal, point) + distance >= 0. The corners are the frustum's world-space points, precomputed on the CPU.
struct CullingFrustum
{
    Vector4 Planes[6];
    Vector4 Corners[8];
};
static_assert(sizeof(CullingFrustum) == (6 + 8) * sizeof(Vector4));

// Mirrors the RootConstant0 block of FrustumCulling.slang.
struct CullingConstants
{
    uint32_t       DrawsSrv = UINT32_MAX;
    uint32_t       InstancesSrv = UINT32_MAX;
    uint32_t       DrawListsSrv = UINT32_MAX;
    uint32_t       DrawListCount = 0;
    uint32_t       DrawCount = 0;
    uint32_t       CullingEnabled = 0;
    CullingFrustum ViewFrustum = {};
};
static_assert(sizeof(CullingConstants) == 64 * sizeof(uint32_t));

// Builds the clip planes and world-space corners consumed by the culling shader.
CullingFrustum BuildFrustum(const Matrix4& ViewProjection, const Matrix4& InverseViewProjection);

// Fills every list of a GpuDrawList on the GPU: each draw passes a list's filter by alpha mode and material tags, and
// lists that ask for it also drop draws outside the camera frustum. Later culling stages (occlusion, meshlets) can run
// before it and narrow the same lists.
class FrustumCulling
{
public:
    explicit FrustumCulling(hz::RenderContext& Context);
    void Execute(hz::CommandList& Commands, const FrameData& Camera, const hz::SceneView& View, const hz::GpuDrawList& Draws,
                 bool Culling = true);

private:
    hz::GPUPipeline Pipeline;
};
