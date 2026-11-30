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
#include "declarations.h"
#include "common_types.h"
#include "commonintersect.hlsl"

static SamplerState g_linear_sampler = HYBRID_SAMPLER(0);

static Texture2D<float4> reflectionTarget = HYBRID_SRV(0);
static Texture2D<float4> normalsTexture = HYBRID_SRV(1);
static Texture2D<float4> aoRoughnessMetallicTexture = HYBRID_SRV(2);
static Texture2D<float4> brdfTexture = HYBRID_SRV(3);
static Texture2D<float4> depthTexture = HYBRID_SRV(4);
static Texture2D<float4> g_debug = HYBRID_SRV(5);
static Texture2D<float4> baseColorAlphaTexture = HYBRID_SRV(6);



struct VertexOut
{
    float4 position : SV_Position;
    float2 texcoord : TEXCOORD0;
};

// Important bits from the PBR shader
float3 getIBLContribution(float perceptualRoughness, float3 f0, float3 specularLight, float3 n, float3 v)
{
    float NdotV = clamp(dot(n, v), 0.0, 1.0);
    float2 brdfSamplePoint = clamp(float2(NdotV, perceptualRoughness), float2(0.0, 0.0), float2(1.0, 1.0));
    // retrieve a scale and bias to F0. See [1], Figure 3
    float2 brdf = brdfTexture.Sample(g_linear_sampler, brdfSamplePoint).rg;

    return specularLight * (f0 * brdf.x + brdf.y);;
}

float4 ps_main(VertexOut input)
    : SV_Target0
{
    float3 radiance            = reflectionTarget.Sample(g_linear_sampler, input.texcoord).xyz;
    int3 pixel = int3(input.position.xy, 0);
    float  perceptualRoughness = UnpackMaterialProperties(normalsTexture.Load(pixel).ba).x;
    float3 baseColor = baseColorAlphaTexture.Sample(g_linear_sampler, input.texcoord).rgb;
    float  central_depth       = depthTexture.Sample(g_linear_sampler, input.texcoord).x;
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), baseColor, baseColorAlphaTexture.Load(pixel).aaa);
    float3 normal              = DecodeOctNormal(normalsTexture.Load(pixel).xy);

#ifdef HSR_DEBUG
    if (g_hsr_mask & HSR_FLAGS_SHOW_INTERSECTION)
    {
        float4 radiance_weight = g_debug.SampleLevel(g_linear_sampler, input.texcoord, 0.0f);
        return (radiance_weight.xyz / radiance_weight.w).xyzz;
    }

    if (g_hsr_mask & HSR_FLAGS_SHOW_REFLECTION_TARGET)
    {
        // Show just the reflection view
        return float4(radiance, 0);
    }

    if (g_hsr_mask & HSR_FLAGS_SHOW_DEBUG_TARGET)
    {
        float4 debug_value = float4(g_debug.SampleLevel(g_linear_sampler, input.texcoord, 0.0f).xyz, 1.0f);
        if (any(isinf(debug_value)) || any(isnan(debug_value)))
            return float4(1.0f, 0.0f, 1.0f, 1.0f);
        else
            return debug_value;
    }
#endif

    if (g_hsr_mask & HSR_FLAGS_APPLY_REFLECTIONS)
    {
        float3 screen_uv_space_ray_origin = float3(input.texcoord, central_depth);
        float3 view_space_ray             = ScreenSpaceToViewSpace(screen_uv_space_ray_origin, g_inv_proj);
        float3 view_space_ray_direction   = normalize(view_space_ray);
        float3 world_space_ray_direction  = mul(g_inv_view, float4(view_space_ray_direction, 0)).xyz;
        radiance                          = getIBLContribution(perceptualRoughness, f0, radiance, normal, -world_space_ray_direction);
        return float4(radiance * g_frame_info.reflection_factor, 1);  // Show the reflections applied to the scene
    }
    else
    {
        // Show just the scene
        return float4(0, 0, 0, 1);
    }
}
