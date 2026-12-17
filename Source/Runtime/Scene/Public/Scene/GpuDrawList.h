#pragma once
#include "Core/IContainer.h"
#include "Graphics/RenderContext.h"
#include "Scene/SceneAsset.h"
#include "Scene/SceneView.h"

namespace hz
{
// Renderer-side render category. Values currently match MaterialAlphaMode.
enum class RenderCategory : uint32_t
{
    Opaque,
    Masked,
    Blended,
    Count,
};
static_assert((uint32_t)RenderCategory::Opaque == (uint32_t)MaterialAlphaMode::Opaque &&
              (uint32_t)RenderCategory::Masked == (uint32_t)MaterialAlphaMode::Mask &&
              (uint32_t)RenderCategory::Blended == (uint32_t)MaterialAlphaMode::Blend);
constexpr uint32_t RenderCategoryBit(RenderCategory Category) { return 1u << (uint32_t)Category; }

// Uploaded to shaders as-is, so the fields keep the shader's names.
struct GpuDrawData
{
    uint32_t Instance;
    uint32_t Material;
    uint32_t MaterialId;
    uint32_t Category;
    uint32_t Positions;
    uint32_t Normals;
    uint32_t Texcoords;
    uint32_t Indices;
    uint32_t IndexStride;
    uint32_t FirstIndex;
    int32_t  VertexOffset;
    uint32_t IndexCount;
    uint32_t MeshletSrv = UINT32_MAX;
    uint32_t MeshletBoundsOffset = 0;
    uint32_t FirstMeshlet = 0;
    uint32_t MeshletCount = 0;
};
static_assert(sizeof(GpuDrawData) == 64);

// Two indirect root constants followed by DRAW arguments. UINT32_MAX selects the original index buffer.
struct IndirectDrawCommand
{
    static constexpr uint32_t ConstantCount = 2;
    uint32_t                  DrawId = 0;
    uint32_t                  MeshletIndex = UINT32_MAX;
    uint32_t                  VertexCount = 0;
    uint32_t                  InstanceCount = 0;
    uint32_t                  StartVertex = 0;
    uint32_t                  StartInstance = 0;
};
static_assert(sizeof(IndirectDrawCommand) == (IndirectDrawCommand::ConstantCount + 4) * sizeof(uint32_t));

// Selects the draws of one indirect list, like an SRP renderer list. Uploaded as-is for BuildDrawCommands.
struct DrawList
{
    // Bit (1 << RenderCategory) for every category the list accepts.
    uint32_t Categories = 0;
    // Shadow casters outside the camera frustum still cast, so their list keeps uncullable draws.
    uint32_t FrustumCull = 1;
    uint32_t CommandsUav = UINT32_MAX;
};

struct DrawListID
{
    uint32_t index = UINT32_MAX;
    bool     IsValid() const { return index != UINT32_MAX; }
};

struct DrawGeometry
{
    GpuSubmeshRef    Mesh;
    bool             Opaque = true;
    // Valid for a skinned instance, whose geometry is its own skinned streams instead of the shared mesh streams.
    RenderInstanceID SkinnedInstance;
    uint32_t         PreviousIndex = UINT32_MAX; // Geometry index in the preceding revision.
};

// The complete draw table is shared by rasterization and RT. Only the indirect lists are compacted.
class GpuDrawList
{
public:
    static constexpr uint32_t MaxLists = 8;
    static constexpr uint32_t InstancesPerMask = 32;
    static constexpr uint32_t VisibilityMaskCount(uint32_t Instances)
    {
        return Instances ? (Instances + InstancesPerMask - 1) / InstancesPerMask : 1;
    }

    explicit GpuDrawList(RenderContext& Context);
    // Lists are registered at initialization.
    DrawListID         AddList(const DrawList& List);
    // Builds and uploads this frame's draw data. BuildDrawCommands fills the indirect lists.
    void               Prepare(const SceneView&, bool UseMeshlets = true);
    // Draw indices refer to the complete draw data.
    Span<GpuDrawData>  GetDraws() const { return { DrawData.GetData(), DrawData.Size() }; }
    Span<DrawGeometry> GetGeometries() const { return { Geometries.GetData(), Geometries.Size() }; }
    uint32_t           GetGeometryIndex(uint32_t DrawIndex) const { return GeometryIndices[DrawIndex]; }
    uint64_t           GetGeometryRevision() const { return GeometryRevision; }
    const GPUBuffer&   GetDrawData() const { return *CurrentDrawData; }
    const GPUBuffer&   GetCommands(DrawListID List) const { return ListBuffers[List.index]; }
    const GPUBuffer&   GetDrawCounts() const { return DrawCounts; }
    const GPUBuffer&   GetMeshletWork() const { return MeshletWork; }
    bool               HasMeshlets() const { return MaxMeshletBatches != 0; }
    // Each primitive instance has one visibility bit shared by all its submeshes.
    const GPUBuffer&   GetPrimitiveVisibility() const { return PrimitiveVisibility; }
    void               DrawIndirect(CommandList& Commands, DrawListID List) const;
    // The renderer's standard lists, registered at construction.
    DrawListID         GetOpaqueList() const { return OpaqueList; }
    DrawListID         GetTransparentList() const { return TransparentList; }
    DrawListID         GetShadowCasterList() const { return ShadowCasterList; }
    // The registered lists with each list's UAV index filled in, one DrawList per list.
    const GPUBuffer&   GetDrawLists() const { return DrawListBuffer; }
    uint32_t           GetListCount() const { return ListCount; }
    uint32_t           GetCount() const { return DrawData.Size(); }

private:
    FixedArray<DrawList, MaxLists>  Lists;
    uint32_t                        ListCount = 0;
    DrawListID                      OpaqueList;
    DrawListID                      TransparentList;
    DrawListID                      ShadowCasterList;
    RenderContext&                  Context;
    FrameResource<GPUBuffer>        DrawBuffers;
    const GPUBuffer*                CurrentDrawData = nullptr;
    FixedArray<GPUBuffer, MaxLists> ListBuffers;
    GPUBuffer                       DrawListBuffer;
    GPUBuffer                       DrawCounts;
    GPUBuffer                       PrimitiveVisibility;
    GPUBuffer                       MeshletWork;
    uint32_t                        MaxMeshletBatches = 0;
    uint32_t                        MaxCommands[MaxLists] = {};
    Array<GpuDrawData>              DrawData;
    Array<DrawGeometry>             Geometries;
    Array<uint32_t>                 GeometryIndices;
    uint64_t                        GeometryRevision = 0;
    Array<uint32_t>                 MaterialIds;
    uint64_t                        MaterialRevision = 0;
};
} // namespace hz
