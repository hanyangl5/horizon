#ifndef HYBRID_BINDINGS_HLSLI
#define HYBRID_BINDINGS_HLSLI

#include "../Common/GBufferEncoding.hlsli"

// Slots correspond to the SDK pass declarations. Values are Horizon heap indices.
cbuffer RootConstant0
{
    uint4 HybridSrv[6];
    uint4 HybridUav[4];
    uint4 HybridFrame;
    uint4 HybridSampler[2];
};

#define HYBRID_SRV(Slot) ResourceDescriptorHeap[HybridSrv[(Slot) / 4][(Slot) % 4]]
#define HYBRID_UAV(Slot) ResourceDescriptorHeap[HybridUav[(Slot) / 4][(Slot) % 4]]
#define HYBRID_SAMPLER(Slot) SamplerDescriptorHeap[HybridSampler[(Slot) / 4][(Slot) % 4]]

int2 HybridPixel(Texture2D<float4> texture, float2 uv)
{
    uint width, height;
    texture.GetDimensions(width, height);
    return clamp(int2(uv * float2(width, height)), 0, int2(width, height) - 1);
}

Texture2D<float4> HybridTexture(uint Index)
{
    Texture2D<float4> Texture = ResourceDescriptorHeap[NonUniformResourceIndex(Index)];
    return Texture;
}
SamplerState HybridMaterialSampler(uint Index)
{
    SamplerState Sampler = SamplerDescriptorHeap[NonUniformResourceIndex(Index)];
    return Sampler;
}
#endif
