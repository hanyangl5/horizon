#pragma once

// Half-space used by frustum culling: dot(Normal, Point) + Distance >= 0 is inside.
struct FrustumPlane
{
    float3 Normal;
    float  Distance;
};

// Precomputed on the CPU from the view-projection matrices. Corners are the frustum's world-space points; their w is unused.
struct Frustum
{
    FrustumPlane Planes[6];
    float4       Corners[8];
};

// One command per included draw. Matches IndirectDrawCommand in Scene/GpuDrawList.h and the renderer's
// INDIRECT_CONSTANT + INDIRECT_DRAW signature. VertexCount is the submesh index count because the vertex shader pulls the
// real indices from the index SRV.
struct IndirectDrawCommand
{
    uint DrawId;
    uint VertexCount;
    uint InstanceCount;
    uint StartVertex;
    uint StartInstance;
};
