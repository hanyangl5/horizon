// This file is part of the FidelityFX SDK.
//
// Copyright (C) 2024 Advanced Micro Devices, Inc.
// 
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#include "../HybridBindings.hlsli"
#include "common_types.h"

static Texture2D<float4> g_gbuffer_depth = HYBRID_SRV(0);
static RWTexture2D<float> g_hiz = HYBRID_UAV(0);
static RWTexture2D<float4> g_debug_image = HYBRID_UAV(1);
RWTexture2D<float> g_rw_radiance_variance(uint index)
{
    RWTexture2D<float> resource = HYBRID_UAV(2 + index);
    return resource;
}
RWTexture2D<float4> g_rw_radiance(uint index)
{
    RWTexture2D<float4> resource = HYBRID_UAV(4 + index);
    return resource;
}



static RWTexture2D<float> PreviousSamples = HYBRID_UAV(6);
static RWTexture2D<float> NextSamples = HYBRID_UAV(7);
static RWTexture2D<float4> PreviousAverage = HYBRID_UAV(8);
static RWTexture2D<float4> NextAverage = HYBRID_UAV(9);
static RWTexture2D<uint> PreviousHits = HYBRID_UAV(10);
static RWTexture2D<uint> NextHits = HYBRID_UAV(11);
static RWTexture2D<float> PreviousDepth = HYBRID_UAV(12);
static RWTexture2D<float> PreviousRoughness = HYBRID_UAV(13);

[numthreads(32, 8, 1)] void main(uint group_index
                                 : SV_GroupIndex, uint3 group_id
                                 : SV_GroupID, uint3    dispatch_thread_id
                                 : SV_DispatchThreadID) {
    float2 depth_image_size = float2(0.0f, 0.0f);
    g_gbuffer_depth.GetDimensions(depth_image_size.x, depth_image_size.y);

    for (int i = 0; i < 2; ++i)
    {
        for (int j = 0; j < 8; ++j)
        {
            uint2 idx = uint2(2 * dispatch_thread_id.x + i, 8 * dispatch_thread_id.y + j);
            if (idx.x < depth_image_size.x && idx.y < depth_image_size.y)
            {
                g_hiz[idx] = g_gbuffer_depth[idx].x;
                g_debug_image[idx] = float4(0, 0, 0, 0);
                g_rw_radiance_variance((g_frame_index + 1) % 2)[idx] = 0;
                if (g_frame_info.reset) {
                    PreviousDepth[idx] = 1.0;
                    PreviousRoughness[idx] = 1.0;
                    PreviousSamples[idx] = NextSamples[idx] = 0;
                    if (all((idx & 7u) == 0))
                    {
                        PreviousAverage[idx / 8] = NextAverage[idx / 8] = 0;
                        PreviousHits[idx / 8] = NextHits[idx / 8] = 0;
                    }
                    g_rw_radiance((g_frame_index + 1) % 2)[idx] = 0;
                    g_rw_radiance(g_frame_index % 2)[idx] = 0;
                    g_rw_radiance_variance(g_frame_index % 2)[idx] = 0;
                }
            }
        }
    }
}
