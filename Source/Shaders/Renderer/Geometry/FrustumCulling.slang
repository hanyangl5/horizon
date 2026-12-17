// Adapted from Cookbook Renderer/shaders/FrustumCulling.comp.slang.
// Copyright (c) 2024 Packt. MIT license: ../../../../Examples/Renderer/Cookbook-LICENSE.txt.
#include "../Common/Culling.slang"
#include "../Common/SceneData.slang"
#include "MeshletWork.h"

cbuffer RootConstant0
{
    uint    InstancesSrv;
    uint    InstanceCount;
    uint    PrimitiveVisibilityUav;
    uint    DrawCountsUav;
    uint    DrawListCount;
    uint    CullingEnabled;
    uint    GroupsX;
    uint    MeshletWorkUav;
    Frustum ViewFrustum;
};

// Conservative frustum vs AABB test. The frustum is precomputed on the CPU and its planes point inward.
bool IsAABBInFrustum(AABB Box, Frustum ViewFrustum)
{
    // A plane rejects the box when even the box corner furthest along the plane's normal is behind it.
    for (int I = 0; I < 6; ++I)
    {
        FrustumPlane Plane = ViewFrustum.Planes[I];
        float3       Positive = lerp(Box.Minimum, Box.Maximum, step(0.0, Plane.Normal));
        if (dot(Plane.Normal, Positive) + Plane.Distance < 0.0)
        {
            return false;
        }
    }

    // The frustum also rejects the box when all of its corners fall beyond one of the box's slab planes.
    float3 FrustumMin = ViewFrustum.Corners[0].xyz;
    float3 FrustumMax = ViewFrustum.Corners[0].xyz;
    for (int I = 1; I < 8; ++I)
    {
        FrustumMin = min(FrustumMin, ViewFrustum.Corners[I].xyz);
        FrustumMax = max(FrustumMax, ViewFrustum.Corners[I].xyz);
    }
    return all(FrustumMax >= Box.Minimum) && all(FrustumMin <= Box.Maximum);
}

// The group overwrites one complete mask, including the unused bits in the final group.
groupshared uint VisibleBits;

[shader("compute")]
[numthreads(32, 1, 1)]
void CSMain(uint Lane : SV_GroupIndex, uint3 Group : SV_GroupID)
{
    const uint Mask = Group.y * GroupsX + Group.x;
    if (Mask != 0 && Mask * 32 >= InstanceCount)
        return;

    const uint InstanceIndex = Mask * 32 + Lane;
    // Reset the append counters before BuildDrawCommands without a separate clear dispatch.
    if (InstanceIndex < DrawListCount)
    {
        RWStructuredBuffer<uint> DrawCounts = ResourceDescriptorHeap[DrawCountsUav];
        DrawCounts[InstanceIndex] = 0;
    }

    if (InstanceIndex == 0 && MeshletWorkUav != 0xffffffffu)
    {
        RWByteAddressBuffer Work = ResourceDescriptorHeap[MeshletWorkUav];
        const MeshletDispatch Dispatch = { 0, 1, 1, 0 };
        Work.Store<MeshletDispatch>(0, Dispatch);
    }
    if (Lane == 0)
        VisibleBits = 0;
    GroupMemoryBarrierWithGroupSync();

    if (InstanceIndex < InstanceCount)
    {
        ByteAddressBuffer Instances = ResourceDescriptorHeap[InstancesSrv];
        const RenderInstance Instance = Instances.Load<RenderInstance>(InstanceIndex * sizeof(RenderInstance));
        if (Instance.Id.x == InstanceIndex && (CullingEnabled == 0 || IsAABBInFrustum(Instance.Bounds, ViewFrustum)))
            InterlockedOr(VisibleBits, 1u << Lane);
    }
    GroupMemoryBarrierWithGroupSync();

    if (Lane == 0)
    {
        RWStructuredBuffer<uint> PrimitiveVisibility = ResourceDescriptorHeap[PrimitiveVisibilityUav];
        PrimitiveVisibility[Mask] = VisibleBits;
    }
}
