#include "ClusterGrid.h"
#include "GpuLightData.h"

cbuffer RootConstant0
{
    float4 ClipX, ClipY, ClipW;
    uint Width, Height, LightCount, LightIndexOffset;
    uint LightsSrv, ActiveLightsSrv, TileMasksUav, Padding;
};

groupshared float4 Spheres[LIGHTS_PER_BITMASK];
float4 UnitPlane(float4 Plane) { return Plane * rsqrt(dot(Plane.xyz, Plane.xyz)); }

float4x4 GetTilePlanes(uint2 Pixel)
{
    const float2 Scale = float2(2, -2) / float2(Width, Height);
    const float2 Start = float2(-1, 1) + Pixel * Scale;
    const float2 End = Start + LIGHT_TILE_SIZE * Scale;
    return float4x4(UnitPlane(ClipX - Start.x * ClipW), UnitPlane(End.x * ClipW - ClipX),
                    UnitPlane(Start.y * ClipW - ClipY), UnitPlane(ClipY - End.y * ClipW));
}

[numthreads(LIGHT_MASK_GROUP_SIZE_X, LIGHT_MASK_GROUP_SIZE_Y, 1)]
void BuildLightTileMasks(uint3 Tile : SV_DispatchThreadID, uint Lane : SV_GroupIndex)
{
    // Tile.xy 是当前线程负责的屏幕 tile；Tile.z 是灯的批次号，每批最多 32 盏，不是深度分桶号。
    const uint FirstLight = Tile.z * LIGHTS_PER_BITMASK;
    const uint Light = FirstLight + Lane;
    if (Light < LightCount)
    {
        ByteAddressBuffer Indices = ResourceDescriptorHeap[ActiveLightsSrv];
        ByteAddressBuffer Lights = ResourceDescriptorHeap[LightsSrv];
        // 跳过索引表开头的全场灯列表，从按视图深度排序的列表取出灯在场景中的槽号。
        const uint Index = Indices.Load((LightIndexOffset + Light) * sizeof(uint));
        const float4 Bounds = Lights.Load<float4>(Index * GpuLightStride);
        Spheres[Lane] = float4(Bounds.xyz, rcp(Bounds.w));
    }
    // 每个线程加载一个影响球，整组 tile 共用这一批球。屏幕边缘的越界线程也要先参与同步。
    GroupMemoryBarrierWithGroupSync();
    const uint2 Pixel = Tile.xy * LIGHT_TILE_SIZE;
    if (any(Pixel >= uint2(Width, Height)))
        return;
    const float4x4 Planes = GetTilePlanes(Pixel);
    const uint Count = min(LIGHTS_PER_BITMASK, LightCount - FirstLight);
    uint Mask = 0;
    for (uint I = 0; I < Count; ++I)
    {
        const float4 Sphere = Spheres[I];
        // 四个侧平面的法线已归一化；球心到任一平面的有符号距离小于 -半径时，整个球都在外侧。
        if (all(mul(Planes, float4(Sphere.xyz, 1)) >= -Sphere.w))
            Mask |= 1u << I;
    }
    RWByteAddressBuffer Masks = ResourceDescriptorHeap[TileMasksUav];
    const uint TilesX = (Width + LIGHT_TILE_SIZE - 1) / LIGHT_TILE_SIZE;
    // 每个 tile 每批写一个 uint。第 I 位对应排序列表的 FirstLight + I，着色时再与像素的深度分桶范围取交集。
    Masks.Store((GetTileLightMaskBase(Tile.xy, TilesX) + Tile.z) * sizeof(uint), Mask);
}
