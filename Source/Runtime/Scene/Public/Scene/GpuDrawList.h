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
};

// One indirect command slot written by the renderer's culling shader. Matches IndirectDrawCommand in
// Common/Culling.slang: the INDIRECT_CONSTANT draw id followed by the INDIRECT_DRAW arguments. The vertex count is the
// submesh index count because the vertex shader pulls the real indices from the index SRV.
struct IndirectDrawCommand
{
    uint32_t DrawId = 0;
    uint32_t VertexCount = 0;
    uint32_t InstanceCount = 0;
    uint32_t StartVertex = 0;
    uint32_t StartInstance = 0;
};
static_assert(sizeof(IndirectDrawCommand) == 5 * sizeof(uint32_t));

// Selects the draws of one indirect list, like an SRP renderer list. Uploaded as-is for the renderer's culling shader.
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

// Flattens the render scene into per-draw data and owns the indirect lists that the renderer's culling fills. Every list
// holds one indirect command per draw, with zero instances for draws its filter rejects, so draw ids stay valid across lists.
class GpuDrawList
{
public:
    static constexpr uint32_t MaxLists = 8;

    explicit GpuDrawList(RenderContext& Context);
    // Lists are registered at initialization.
    DrawListID         AddList(const DrawList& List);
    // Builds and uploads this frame's draw data. The lists stay unwritten until a culling pass fills them.
    void               Prepare(const SceneView&);
    // Draw indices refer to the complete draw data.
    Span<GpuDrawData>  GetDraws() const { return { DrawData.GetData(), DrawData.Size() }; }
    Span<DrawGeometry> GetGeometries() const { return { Geometries.GetData(), Geometries.Size() }; }
    uint32_t           GetGeometryIndex(uint32_t DrawIndex) const { return GeometryIndices[DrawIndex]; }
    uint64_t           GetGeometryRevision() const { return GeometryRevision; }
    const GPUBuffer&   GetDrawData() const { return *CurrentDrawData; }
    const GPUBuffer&   GetCommands(DrawListID List) const { return ListBuffers[List.index]; }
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
    uint32_t                        ListCapacity = 0;
    Array<GpuDrawData>              DrawData;
    Array<DrawGeometry>             Geometries;
    Array<uint32_t>                 GeometryIndices;
    uint64_t                        GeometryRevision = 0;
    Array<uint32_t>                 MaterialIds;
    uint64_t                        MaterialRevision = 0;
};
} // namespace hz
