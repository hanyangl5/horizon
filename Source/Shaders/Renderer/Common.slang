#pragma once

#include "Math.slang"

static const uint  INVALID_TEXTURE = 0xffffffffu;

struct FrameData
{
    float4x4 ViewProjection;
    float4x4 PreviousViewProjection;
    float4x4 InverseViewProjection;
    float4   Eye;
    float    Near, Far;
    uint     Width, Height;
    float    PreExposure, InvPreviousPreExposure;
    float2   Padding;
};

// The ray traced effects run at a reduced resolution. Each of their texels samples one full-resolution GBuffer pixel,
// so tracing, denoising and the lighting upsample read the same surface.
int2 RTSourcePixel(int2 Pixel, int2 Size, int2 SourceSize) { return min(Pixel * SourceSize / Size, SourceSize - 1); }

#include "GBufferEncoding.hlsli"
