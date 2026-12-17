#include "Scene/GpuDrawList.h"
#include "Profiler/IProfiler.h"
#include "Core/ILog.h"
#include "Scene/GpuSkinning.h"
#include "Shaders/Renderer/Geometry/MeshletWork.h"

namespace hz
{

GpuDrawList::GpuDrawList(RenderContext& Context): Context(Context)
{
    DrawCounts = Context.CreateBuffer({ .Size = MaxLists * sizeof(uint32_t),
                                        .ElementCount = MaxLists,
                                        .StructStride = sizeof(uint32_t),
                                        .Name = "Renderer.DrawCounts",
                                        .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                        .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                        .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER | DESCRIPTOR_TYPE_INDIRECT_BUFFER });
    ASSERT(DrawCounts.IsValid());
    const uint32_t Opaque = RenderCategoryBit(RenderCategory::Opaque) | RenderCategoryBit(RenderCategory::Masked);
    OpaqueList = AddList({ .Categories = Opaque });
    TransparentList = AddList({ .Categories = RenderCategoryBit(RenderCategory::Blended) });
    ShadowCasterList = AddList({ .Categories = Opaque, .FrustumCull = 0 });
}

static_assert(sizeof(DrawList) == 3 * sizeof(uint32_t));

DrawListID GpuDrawList::AddList(const DrawList& List)
{
    ASSERT(ListCount < MaxLists && List.Categories);
    Lists[ListCount] = List;
    return { ListCount++ };
}

void GpuDrawList::DrawIndirect(CommandList& Commands, DrawListID List) const
{
    if (MaxCommands[List.index])
    {
        Commands.DrawIndirect(GetCommands(List), 0, MaxCommands[List.index], &DrawCounts, List.index * sizeof(uint32_t));
    }
}

static bool MatchesGeometry(const DrawGeometry& Geometry, GpuSubmeshRef Mesh, bool Opaque, RenderInstanceID SkinnedInstance)
{
    return Geometry.Mesh == Mesh && Geometry.Opaque == Opaque && Geometry.SkinnedInstance == SkinnedInstance;
}

void GpuDrawList::Prepare(const SceneView& View, bool UseMeshlets)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("GpuDrawList::Prepare");
    const GpuAssetTables& Tables = View.GpuScene.GetAssetTables();
    if (MaterialRevision != Tables.revision)
    {
        PROFILER_SET_CPU_SCOPE_AUTO_NAMED("GpuDrawList::UpdateMaterialIds");
        MaterialIds.Resize(Tables.materials.Count);
        uint32_t Id = 0;
        for (uint32_t Index = 0; Index < Tables.materials.Count; ++Index)
        {
            MaterialIds[Index] = Tables.materials.Data[Index].Id.IsValid() ? Id++ : UINT32_MAX;
        }
        MaterialRevision = Tables.revision;
    }
    DrawData.Clear();
    MaxMeshletBatches = 0;
    uint32_t   CategoryCommands[uint32_t(RenderCategory::Count)] = {};
    uint32_t   GeometryCount = 0;
    bool       GeometryChanged = false;
    const auto MarkGeometryChanged = [&]
    {
        if (!GeometryChanged)
        {
            for (uint32_t Index = 0; Index < Geometries.Size(); ++Index)
            {
                Geometries[Index].PreviousIndex = Index;
            }
            GeometryChanged = true;
        }
    };
    {
        PROFILER_SET_CPU_SCOPE_AUTO_NAMED("GpuDrawList::BuildDrawData");
        for (uint32_t MeshBatchIndex : View.Scene.GetActiveMeshBatches())
        {
            const RenderMeshBatch& Draw = View.Scene.GetMeshBatches().Data[MeshBatchIndex];
            const RenderPrimitive& Primitive = View.Scene.GetPrimitives().Data[Draw.primitive.index];
            const GpuMeshData*     Mesh = Tables.GetMesh(Draw.mesh.mesh);
            const GpuMaterialData* Material = Tables.GetMaterial(Draw.material);
            if (!Primitive.instanceCount || !Mesh || !Material)
            {
                continue;
            }
            // The first three bindings are position, normal and texture coordinates; only positions are required.
            ASSERT(Mesh->vertexStreamCount >= 3 && Tables.vertexStreams.Data[Mesh->vertexStreamOffset].srv != UINT32_MAX &&
                   Primitive.id == Draw.primitive);
            const GpuSubmeshData&     Submesh = Tables.submeshes.Data[Mesh->submeshOffset + Draw.mesh.submeshIndex];
            // Skinned primitives have one instance, which draws its own skinned streams.
            const GpuSkinnedVertices* Skinned =
                View.Skinning && Primitive.instanceCount == 1
                    ? View.Skinning->Find(View.Scene.GetInstances().Data[View.Scene.GetInstanceIndices().Data[Primitive.instanceOffset]].id)
                    : nullptr;
            const RenderInstanceID SkinnedInstance = Skinned ? Skinned->Instance : RenderInstanceID{};
            uint32_t               GeometryIndex = UINT32_MAX;
            if (Material->AlphaMode != uint32_t(MaterialAlphaMode::Blend))
            {
                const bool     Opaque = Material->AlphaMode == uint32_t(MaterialAlphaMode::Opaque);
                // Draw order usually persists. Reuse the preceding frame's index only while its geometry still matches.
                const uint32_t FirstDraw = DrawData.Size();
                GeometryIndex = FirstDraw < GeometryIndices.Size() ? GeometryIndices[FirstDraw] : UINT32_MAX;
                if (GeometryIndex >= Geometries.Size() || !MatchesGeometry(Geometries[GeometryIndex], Draw.mesh, Opaque, SkinnedInstance))
                {
                    GeometryIndex = 0;
                    while (GeometryIndex < Geometries.Size() &&
                           !MatchesGeometry(Geometries[GeometryIndex], Draw.mesh, Opaque, SkinnedInstance))
                    {
                        ++GeometryIndex;
                    }
                }
                if (GeometryIndex >= GeometryCount)
                {
                    if (GeometryIndex != GeometryCount || GeometryIndex == Geometries.Size())
                    {
                        MarkGeometryChanged();
                    }
                    if (GeometryIndex == Geometries.Size())
                    {
                        Geometries.PushBack({ .Mesh = Draw.mesh, .Opaque = Opaque, .SkinnedInstance = SkinnedInstance });
                    }
                    std::swap(Geometries[GeometryIndex], Geometries[GeometryCount]);
                    GeometryIndex = GeometryCount++;
                }
            }
            const uint32_t DrawEnd = DrawData.Size() + Primitive.instanceCount;
            if (DrawEnd > GeometryIndices.Size())
            {
                GeometryIndices.Resize(DrawEnd);
            }
            for (uint32_t Index = 0; Index < Primitive.instanceCount; ++Index)
            {
                GeometryIndices[DrawData.Size()] = GeometryIndex;
                GpuDrawData& Output = DrawData.EmplaceBack();
                Output = { .Instance = View.Scene.GetInstanceIndices().Data[Primitive.instanceOffset + Index],
                           .Material = Draw.material.index,
                           .MaterialId = MaterialIds[Draw.material.index],
                           .Category = (uint32_t)Material->AlphaMode,
                           .Positions = Tables.vertexStreams.Data[Mesh->vertexStreamOffset].srv,
                           .Normals = Tables.vertexStreams.Data[Mesh->vertexStreamOffset + 1].srv,
                           .Texcoords = Tables.vertexStreams.Data[Mesh->vertexStreamOffset + 2].srv,
                           .Indices = Mesh->indexSrv,
                           .IndexStride = Mesh->indexStride,
                           .FirstIndex = Submesh.firstIndex,
                           .VertexOffset = Submesh.vertexOffset,
                           .IndexCount = Submesh.indexCount };
                // The cooked sphere and cone are only valid for undeformed geometry.
                if (UseMeshlets && !Skinned && Submesh.MeshletCount)
                {
                    Output.MeshletSrv = Mesh->MeshletSrv;
                    Output.MeshletBoundsOffset = Mesh->MeshletBoundsOffset;
                    Output.FirstMeshlet = Submesh.FirstMeshlet;
                    Output.MeshletCount = Submesh.MeshletCount;
                    MaxMeshletBatches += (Output.MeshletCount + MESHLETS_PER_BATCH - 1) / MESHLETS_PER_BATCH;
                }
                CategoryCommands[Output.Category] += TF_MAX(1u, Output.MeshletCount);
                if (Skinned)
                {
                    Output.Positions = Skinned->Positions.GetSrvIndex();
                    Output.Normals = Skinned->Normals.GetSrvIndex();
                    Output.Texcoords = Skinned->Texcoords.IsValid() ? Skinned->Texcoords.GetSrvIndex() : UINT32_MAX;
                }
            }
        }
    }
    GeometryIndices.Resize(DrawData.Size());
    if (GeometryCount != Geometries.Size())
    {
        MarkGeometryChanged();
        Geometries.Resize(GeometryCount);
    }
    if (GeometryChanged)
    {
        ++GeometryRevision;
    }
    GPUBuffer& DrawBuffer = View.GpuScene.GetFrameResources().Get(DrawBuffers);
    CurrentDrawData = &DrawBuffer;
    const uint32_t Count = DrawData.Size();
    if (!DrawBuffer.IsValid() || DrawBuffer.GetSize() < uint64_t(Count) * sizeof(GpuDrawData))
    {
        const uint64_t Size = TF_MAX(uint64_t(TF_MAX(64u, Count)) * sizeof(GpuDrawData), DrawBuffer.GetSize() * 2);
        DrawBuffer = Context.CreateBuffer({ .Size = Size,
                                            .ElementCount = uint32_t(Size / sizeof(GpuDrawData)),
                                            .StructStride = sizeof(GpuDrawData),
                                            .Name = "Renderer.DrawData",
                                            .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                            .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                            .Descriptors = DESCRIPTOR_TYPE_BUFFER,
                                            .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
        ASSERT(DrawBuffer.IsValid());
    }
    const uint64_t MaskBytes = VisibilityMaskCount(View.Scene.GetInstances().Count) * sizeof(uint32_t);
    if (PrimitiveVisibility.GetSize() < MaskBytes)
    {
        const uint64_t Size = TF_MAX(MaskBytes, PrimitiveVisibility.GetSize() * 2);
        PrimitiveVisibility = Context.CreateBuffer({ .Size = Size,
                                                     .ElementCount = uint32_t(Size / sizeof(uint32_t)),
                                                     .StructStride = sizeof(uint32_t),
                                                     .Name = "Renderer.PrimitiveVisibility",
                                                     .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                     .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                     .Descriptors = DESCRIPTOR_TYPE_BUFFER | DESCRIPTOR_TYPE_RW_BUFFER });
        ASSERT(PrimitiveVisibility.IsValid());
    }
    const uint64_t WorkBytes = sizeof(MeshletDispatch) + MaxMeshletBatches * sizeof(MeshletBatch);
    if (MaxMeshletBatches && MeshletWork.GetSize() < WorkBytes)
    {
        const uint64_t Size = TF_MAX(WorkBytes, MeshletWork.GetSize() * 2);
        MeshletWork = Context.CreateBuffer(
            { .Size = Size,
              .ElementCount = uint32_t(Size / sizeof(uint32_t)),
              .Name = "Renderer.MeshletWork",
              .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
              .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
              .Descriptors = DESCRIPTOR_TYPE_BUFFER_RAW | DESCRIPTOR_TYPE_RW_BUFFER_RAW | DESCRIPTOR_TYPE_INDIRECT_BUFFER });
        ASSERT(MeshletWork.IsValid());
    }
    bool UpdateLists = !DrawListBuffer.IsValid();
    for (uint32_t List = 0; List < ListCount; ++List)
    {
        uint32_t Limit = 0;
        for (uint32_t Category = 0; Category < TF_ARRAY_COUNT(CategoryCommands); ++Category)
        {
            if (Lists[List].Categories & (1u << Category))
            {
                Limit += CategoryCommands[Category];
            }
        }
        MaxCommands[List] = Lists[List].FrustumCull ? Limit : Count;
        const uint32_t Capacity = uint32_t(ListBuffers[List].GetSize() / sizeof(IndirectDrawCommand));
        if (!Capacity || MaxCommands[List] > Capacity)
        {
            const uint32_t NewCapacity = TF_MAX(64u, TF_MAX(MaxCommands[List], Capacity * 2));
            ListBuffers[List] = Context.CreateBuffer({ .Size = uint64_t(NewCapacity) * sizeof(IndirectDrawCommand),
                                                       .ElementCount = NewCapacity,
                                                       .StructStride = sizeof(IndirectDrawCommand),
                                                       .Name = "Renderer.IndirectDraws",
                                                       .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                       .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                       .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER | DESCRIPTOR_TYPE_INDIRECT_BUFFER });
            ASSERT(ListBuffers[List].IsValid());
            UpdateLists = true;
        }
    }
    if (UpdateLists)
    {
        DrawListBuffer = Context.CreateBuffer({ .Size = sizeof(DrawList) * MaxLists,
                                                .ElementCount = MaxLists,
                                                .StructStride = sizeof(DrawList),
                                                .Name = "Renderer.DrawLists",
                                                .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                                .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                                .Descriptors = DESCRIPTOR_TYPE_BUFFER,
                                                .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
        ASSERT(DrawBuffer.IsValid() && DrawListBuffer.IsValid());
        DrawList Uploaded[MaxLists] = {};
        for (uint32_t List = 0; List < ListCount; ++List)
        {
            Uploaded[List] = Lists[List];
            Uploaded[List].CommandsUav = ListBuffers[List].GetUavIndex();
        }
        const bool Written = Context.UpdateBuffer(DrawListBuffer, 0, Uploaded, sizeof(Uploaded));
        ASSERT(Written);
    }
    if (!Count)
    {
        return;
    }
    {
        PROFILER_SET_CPU_SCOPE_AUTO_NAMED("GpuDrawList::UploadDrawData");
        const bool Uploaded = Context.UpdateBuffer(DrawBuffer, 0, DrawData.GetData(), uint64_t(Count) * sizeof(GpuDrawData));
        ASSERT(Uploaded);
    }
}
} // namespace hz
