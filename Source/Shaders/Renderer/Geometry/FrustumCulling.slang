// Adapted from Cookbook Renderer/shaders/FrustumCulling.comp.slang.
// Copyright (c) 2024 Packt. MIT license: ../../../../Examples/Renderer/Cookbook-LICENSE.txt.
#include "../Common/Culling.slang"
#include "../Common/Material.slang"
#include "../Common/SceneData.slang"

cbuffer RootConstant0
{
    uint    DrawsSrv;
    uint    InstancesSrv;
    uint    DrawListsSrv;
    uint    DrawListCount;
    uint    DrawCount;
    uint    CullingEnabled;
    Frustum ViewFrustum;
};

// Matches DrawList in GpuDrawList.h. A draw enters a list when its render category bit is set in Categories; frustum culling
// applies only to lists that ask for it.
struct DrawList
{
    uint Categories;
    uint FrustumCull;
    uint CommandsUav;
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

// A draw enters a list when its category is accepted and the list either skips frustum culling or the draw is visible.
bool IsDrawIncluded(DrawList List, RenderCategory Category, bool Visible)
{
    return (List.Categories & (1u << (uint)Category)) != 0 && (List.FrustumCull == 0 || Visible);
}

[shader("compute")]
[numthreads(64, 1, 1)]
void CSMain(uint3 ID : SV_DispatchThreadID)
{
    if (ID.x >= DrawCount)
    {
        return;
    }
    StructuredBuffer<GpuDrawData> Draws = ResourceDescriptorHeap[DrawsSrv];
    ByteAddressBuffer             Instances = ResourceDescriptorHeap[InstancesSrv];
    StructuredBuffer<DrawList>    DrawLists = ResourceDescriptorHeap[DrawListsSrv];

    const GpuDrawData Draw = Draws[ID.x];
    const AABB        Bounds = Instances.Load<RenderInstance>(Draw.Instance * sizeof(RenderInstance)).Bounds;
    const bool        Visible = CullingEnabled == 0 || IsAABBInFrustum(Bounds, ViewFrustum);

    // One thread owns one draw. It computes visibility once, then writes this draw's command into every registered list:
    // each list has its own filter and command buffer, and DrawListCount is small (opaque, blended, shadow).
    for (uint I = 0; I < DrawListCount; ++I)
    {
        const DrawList List = DrawLists[I];
        const bool     Included = IsDrawIncluded(List, Draw.Category, Visible);

        // Each list holds one slot per draw, so rejected draws write zero instances and every draw id stays valid.
        IndirectDrawCommand Command;
        Command.DrawId = ID.x;
        Command.VertexCount = Draw.IndexCount;
        Command.InstanceCount = Included ? 1u : 0u;
        Command.StartVertex = 0;
        Command.StartInstance = 0;

        RWStructuredBuffer<IndirectDrawCommand> Commands = ResourceDescriptorHeap[List.CommandsUav];
        Commands[ID.x] = Command;
    }
}
