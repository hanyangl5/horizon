#pragma once

#include "RenderCategory.slang"

// Axis-aligned bounding box in world space.
struct AABB
{
    float3 Minimum;
    float3 Maximum;
};

// Matches GpuDrawData uploaded by the renderer.
struct GpuDrawData
{
    uint Instance;
    uint Material;
    uint MaterialId;
    RenderCategory Category;
    uint Positions;
    uint Normals;
    uint Texcoords;
    uint Indices;
    uint IndexStride;
    uint FirstIndex;
    int  VertexOffset;
    uint IndexCount;
    uint MeshletSrv;
    uint MeshletBoundsOffset;
    uint FirstMeshlet;
    uint MeshletCount;
};

// Matches hz::RenderInstance. Culling only reads Bounds; the leading fields keep the layout intact.
struct RenderInstance
{
    uint2    Id;
    uint2    Primitive;
    uint4    EntityGuid;
    float4x4 Current;
    float4x4 Previous;
    AABB     Bounds;
    uint2    Padding;
};
