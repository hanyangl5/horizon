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

// Matches IndirectDrawCommand in Scene/GpuDrawList.h. The first two values are root constants.
struct IndirectDrawCommand
{
    uint DrawId;
    uint MeshletIndex;
    uint VertexCount;
    uint InstanceCount;
    uint StartVertex;
    uint StartInstance;
};
