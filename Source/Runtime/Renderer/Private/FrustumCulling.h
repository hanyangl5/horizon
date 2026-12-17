#pragma once
#include "RenderPass.h"
#include "GeometryPass.h"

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
    uint32_t       InstancesSrv = UINT32_MAX;
    uint32_t       InstanceCount = 0;
    uint32_t       PrimitiveVisibilityUav = UINT32_MAX;
    uint32_t       DrawCountsUav = UINT32_MAX;
    uint32_t       DrawListCount = 0;
    uint32_t       CullingEnabled = 0;
    uint32_t       GroupsX = 1;
    uint32_t       MeshletWorkUav = UINT32_MAX;
    CullingFrustum ViewFrustum = {};
};
static_assert(sizeof(CullingConstants) == 64 * sizeof(uint32_t));

// Builds the clip planes and world-space corners consumed by the culling shader.
CullingFrustum BuildFrustum(const Matrix4& ViewProjection, const Matrix4& InverseViewProjection);

struct BuildDrawConstants
{
    uint32_t DrawsSrv;
    uint32_t PrimitiveVisibilitySrv;
    uint32_t DrawListsSrv;
    uint32_t DrawCountsUav;
    uint32_t DrawCount;
    uint32_t DrawListCount;
    uint32_t GroupsX;
    uint32_t MeshletWorkUav = UINT32_MAX;
};

class FrustumCulling final: public RenderPass
{
public:
    struct Inputs
    {
        const FrameData&       Camera;
        const hz::SceneView&   View;
        const hz::GpuDrawList& Draws;
        bool                   Culling = true;
    };
    struct Outputs
    {
        hz::FrameGraphBuffer PrimitiveVisibility;
        hz::FrameGraphBuffer Counts;
        hz::FrameGraphBuffer MeshletWork;
    };

    explicit FrustumCulling(hz::RenderContext& Context);
    void AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);

private:
    hz::GPUPipeline Pipeline;
};

class BuildDrawCommands final: public RenderPass
{
public:
    struct Inputs
    {
        const hz::SceneView&           View;
        const hz::GpuDrawList&         Draws;
        hz::BufferSrv                  Frame;
        const FrustumCulling::Outputs& Culling;
        bool                           ConeCulling = false;
    };
    using Outputs = IndirectDrawBuffers;

    explicit BuildDrawCommands(hz::RenderContext& Context);
    void AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out);

private:
    hz::GPUPipeline Pipeline;
    hz::GPUPipeline MeshletPipeline;
};
