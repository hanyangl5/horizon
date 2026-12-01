#pragma once
#include "../Common/SceneData.slang"
#include "../Common/GBufferEncoding.hlsli"

uint3 LoadRTTriangle(GpuDrawData Draw, uint Primitive)
{
    ByteAddressBuffer Indices = ResourceDescriptorHeap[NonUniformResourceIndex(Draw.Indices)];
    uint Offset = (Draw.FirstIndex + Primitive * 3) * Draw.IndexStride;
    uint3 Triangle;
    if (Draw.IndexStride == 2)
    {
        uint2 Packed = Indices.Load2(Offset & ~3u);
        Triangle = (Offset & 2u) == 0
            ? uint3(Packed.x & 0xffffu, Packed.x >> 16, Packed.y & 0xffffu)
            : uint3(Packed.x >> 16, Packed.y & 0xffffu, Packed.y >> 16);
    }
    else
    {
        Triangle = Indices.Load3(Offset);
    }
    return uint3(int3(Triangle) + Draw.VertexOffset);
}

float2 LoadRTUV(GpuDrawData Draw, uint Vertex)
{
    if (Draw.Texcoords == 0xffffffffu)
    {
        return 0.0;
    }
    ByteAddressBuffer Texcoords = ResourceDescriptorHeap[NonUniformResourceIndex(Draw.Texcoords)];
    uint              Packed = Texcoords.Load(Vertex * 4);
    return float2(f16tof32(Packed & 0xffffu), f16tof32(Packed >> 16));
}
