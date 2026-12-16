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

#include "commonintersect.hlsl"


#define GOLDEN_RATIO 1.61803398875f
#define FFX_REFLECTIONS_SKY_DISTANCE 100.0f

// Helper defines for hitcouter and classification
#define FFX_HITCOUNTER_SW_HIT_FLAG (1u << 0u)
#define FFX_HITCOUNTER_SW_HIT_SHIFT 0u
#define FFX_HITCOUNTER_SW_OLD_HIT_SHIFT 8u
#define FFX_HITCOUNTER_MASK 0xffu
#define FFX_HITCOUNTER_SW_MISS_FLAG (1u << 16u)
#define FFX_HITCOUNTER_SW_MISS_SHIFT 16u
#define FFX_HITCOUNTER_SW_OLD_MISS_SHIFT 24u

#define FFX_Hitcounter_GetSWHits(counter) ((counter >> FFX_HITCOUNTER_SW_HIT_SHIFT) & FFX_HITCOUNTER_MASK)
#define FFX_Hitcounter_GetSWMisses(counter) ((counter >> FFX_HITCOUNTER_SW_MISS_SHIFT) & FFX_HITCOUNTER_MASK)
#define FFX_Hitcounter_GetOldSWHits(counter) ((counter >> FFX_HITCOUNTER_SW_OLD_HIT_SHIFT) & FFX_HITCOUNTER_MASK)
#define FFX_Hitcounter_GetOldSWMisses(counter) ((counter >> FFX_HITCOUNTER_SW_OLD_MISS_SHIFT) & FFX_HITCOUNTER_MASK)

//=== Common functions of the HSRSample ===

uint PackFloat16(min16float2 v) {
    uint2 p = f32tof16(float2(v));
    return p.x | (p.y << 16);
}

min16float2 UnpackFloat16(uint a) {
    float2 tmp = f16tof32(uint2(a & 0xFFFF, a >> 16));
    return min16float2(tmp);
}

uint PackRayCoords(uint2 ray_coord, bool copy_horizontal, bool copy_vertical, bool copy_diagonal) {
    uint ray_x_15bit          = ray_coord.x & 0b111111111111111;
    uint ray_y_14bit          = ray_coord.y & 0b11111111111111;
    uint copy_horizontal_1bit = copy_horizontal ? 1 : 0;
    uint copy_vertical_1bit   = copy_vertical ? 1 : 0;
    uint copy_diagonal_1bit   = copy_diagonal ? 1 : 0;

    uint packed = (copy_diagonal_1bit << 31) | (copy_vertical_1bit << 30) | (copy_horizontal_1bit << 29) | (ray_y_14bit << 15) | (ray_x_15bit << 0);
    return packed;
}

void UnpackRayCoords(uint packed, out uint2 ray_coord, out bool copy_horizontal, out bool copy_vertical, out bool copy_diagonal) {
    ray_coord.x     = (packed >> 0) & 0b111111111111111;
    ray_coord.y     = (packed >> 15) & 0b11111111111111;
    copy_horizontal = (packed >> 29) & 0b1;
    copy_vertical   = (packed >> 30) & 0b1;
    copy_diagonal   = (packed >> 31) & 0b1;
}


//=== FFX_DNSR_Reflections_ override functions ===


bool FFX_DNSR_Reflections_IsGlossyReflection(float roughness) { return roughness < g_roughness_threshold; }

bool FFX_DNSR_Reflections_IsMirrorReflection(float roughness) { return roughness < 0.0001; }

float2 OctahedronUV(float3 N) {
    N.xy /= dot((1.0f).xxx, abs(N));
    if (N.z <= 0.0f) N.xy = (1.0f - abs(N.yx)) * (N.xy >= 0.0f ? (1.0f).xx : (-1.0f).xx);
    return N.xy * 0.5f + 0.5f;
}

float3 UVtoOctahedron(float2 UV) {
    UV       = 2.0f * (UV - 0.5f);
    float3 N = float3(UV, 1.0f - dot((1.0f).xx, abs(UV)));
    float  t = max(-N.z, 0.0f);
    N.xy += N.xy >= 0.0f ? -t : t;
    return normalize(N);
}

#define GOLDEN_RATIO 1.61803398875f

float2 SampleRandomVector2DBaked(uint2 pixel) {
    int2   coord = int2(pixel.x & 127u, pixel.y & 127u);
    float2 xi    = g_random_number_image[coord].xy;
    float2 u     = float2(fmod(xi.x + (((int)(pixel.x / 128)) & 0xFFu) * GOLDEN_RATIO, 1.0f), fmod(xi.y + (((int)(pixel.y / 128)) & 0xFFu) * GOLDEN_RATIO, 1.0f));
    return u;
}

float FFX_DNSR_Reflections_GetLinearDepth(float2 uv, float depth) {
    const float3 view_space_pos = InvProjectPosition(float3(uv, depth), g_inv_proj);
    return abs(view_space_pos.z);
}

bool FFX_DNSR_Reflections_IsBackground(float depth) 
{
#if FFX_SSSR_OPTION_INVERTED_DEPTH
    return depth < 1.e-6f;
#else
    return depth >= (1.0f - 1.e-6f);
#endif
}
float3 SampleEnvironmentMap(float3 direction, float preceptualRoughness)
{
    float Width; float Height;
    if (g_frame_info.ibl_factor <= 0.0) return 0.0;
    direction.xz = -direction.xz;
    g_atmosphere_lut.GetDimensions(Width, Height);
    int maxMipLevel = int(log2(float(Width > 0 ? Width : 1)));
    float mip = clamp(preceptualRoughness * float(maxMipLevel), 0.0, float(maxMipLevel));
    return g_atmosphere_lut.SampleLevel(g_linear_sampler, direction, mip).xyz * g_iblFactor * HybridLighting[0].EnvironmentTint.rgb;
}
float3 FFX_GetEnvironmentSample(float3 world_space_position, float3 world_space_reflected_direction, float roughness) {
    return SampleEnvironmentMap(world_space_reflected_direction, sqrt(roughness));
}

#include "sample_ggx_vndf.h"

float3 Sample_GGX_VNDF_Ellipsoid(float3 Ve, float alpha_x, float alpha_y, float U1, float U2) { return SampleGGXVNDF(Ve, alpha_x, alpha_y, U1, U2); }

float3 Sample_GGX_VNDF_Hemisphere(float3 Ve, float alpha, float U1, float U2) { return Sample_GGX_VNDF_Ellipsoid(Ve, alpha, alpha, U1, U2); }

float3x3 CreateTBN(float3 N) {
    float3 U;
    if (abs(N.z) > 0.0) {
        float k = sqrt(N.y * N.y + N.z * N.z);
        U.x     = 0.0;
        U.y     = -N.z / k;
        U.z     = N.y / k;
    } else {
        float k = sqrt(N.x * N.x + N.y * N.y);
        U.x     = N.y / k;
        U.y     = -N.x / k;
        U.z     = 0.0;
    }

    float3x3 TBN;
    TBN[0] = U;
    TBN[1] = cross(N, U);
    TBN[2] = N;
    return transpose(TBN);
}


float3 SampleReflectionVector(float3 view_direction, float3 normal, float roughness, int2 dispatch_thread_id) {
    if (roughness < 0.001f) {
        return reflect(view_direction, normal);
    }
    float3x3 tbn_transform = CreateTBN(normal);
    float3   view_direction_tbn = mul(-view_direction, tbn_transform);
    float2   u = SampleRandomVector2DBaked(dispatch_thread_id);
    float3   sampled_normal_tbn = Sample_GGX_VNDF_Hemisphere(view_direction_tbn, roughness, u.x, u.y);
#ifdef PERFECT_REFLECTIONS
    sampled_normal_tbn = float3(0, 0, 1); // Overwrite normal sample to produce perfect reflection.
#endif
    float3 reflected_direction_tbn = reflect(-view_direction_tbn, sampled_normal_tbn);
    // Transform reflected_direction back to the initial space.
    float3x3 inv_tbn_transform = transpose(tbn_transform);
    return mul(reflected_direction_tbn, inv_tbn_transform);
}

#include "../../RayTracing/RTGeometry.slang"
#include "../../Common/Material.slang"

GpuDrawData LoadHybridDraw(uint instance)
{
    ByteAddressBuffer draws = HYBRID_SRV(RAYTRACING_INFO_INSTANCE);
    return draws.Load<GpuDrawData>(instance * sizeof(GpuDrawData));
}

Material_Info LoadHybridMaterial(uint index)
{
    ByteAddressBuffer materials = HYBRID_SRV(RAYTRACING_INFO_MATERIAL);
    GpuMaterialData data = materials.Load<GpuMaterialData>(index * sizeof(GpuMaterialData));
    Material_Info material = (Material_Info)0;
    material.albedo_factor_x = data.BaseColorFactor.x;
    material.albedo_factor_y = data.BaseColorFactor.y;
    material.albedo_factor_z = data.BaseColorFactor.z;
    material.albedo_factor_w = data.BaseColorFactor.w;
    material.arm_factor_x = 1.0;
    material.arm_factor_y = data.RoughnessFactor;
    material.arm_factor_z = data.MetallicFactor;
    material.arm_tex_id = int(data.MetallicRoughnessTexture);
    material.emission_factor_x = data.EmissiveFactor.x;
    material.emission_factor_y = data.EmissiveFactor.y;
    material.emission_factor_z = data.EmissiveFactor.z;
    material.emission_tex_id = int(data.EmissiveTexture);
    material.normal_tex_id = int(data.NormalTexture);
    material.albedo_tex_id = int(data.BaseColorTexture);
    material.alpha_cutoff = data.AlphaCutoff;
    material.is_opaque = data.AlphaMode == RenderCategory::Opaque;
    material.arm_tex_sampler_id = material.emission_tex_sampler_id =
        material.normal_tex_sampler_id = material.albedo_tex_sampler_id = HybridSampler[1].z;
    return material;
}

void FFX_Fetch_Local_Basis(GpuDrawData draw, uint3 face, float2 attributes, out float2 uv, out float3 normal, out float4 tangent)
{
    float3 bary = float3(1.0 - attributes.x - attributes.y, attributes);
    float2 uv0 = LoadRTUV(draw, face.x);
    float2 uv1 = LoadRTUV(draw, face.y);
    float2 uv2 = LoadRTUV(draw, face.z);
    uv = uv0 * bary.x + uv1 * bary.y + uv2 * bary.z;
    ByteAddressBuffer positions = ResourceDescriptorHeap[NonUniformResourceIndex(draw.Positions)];
    float3 p0 = asfloat(positions.Load3(face.x * 12));
    float3 e1 = asfloat(positions.Load3(face.y * 12)) - p0;
    float3 e2 = asfloat(positions.Load3(face.z * 12)) - p0;
    normal = normalize(cross(e1, e2));
    if (draw.Normals != 0xffffffffu)
    {
        ByteAddressBuffer normals = ResourceDescriptorHeap[NonUniformResourceIndex(draw.Normals)];
        normal = normalize(DecodeVertexNormal(normals.Load(face.x * 4)) * bary.x +
                           DecodeVertexNormal(normals.Load(face.y * 4)) * bary.y +
                           DecodeVertexNormal(normals.Load(face.z * 4)) * bary.z);
    }
    float2 d1 = uv1 - uv0;
    float2 d2 = uv2 - uv0;
    float det = d1.x * d2.y - d1.y * d2.x;
    tangent = 0.0;
    if (abs(det) > 1e-8)
    {
        float3 t = (e1 * d2.y - e2 * d1.y) / det;
        tangent = float4(normalize(t - normal * dot(t, normal)), sign(det));
    }
}

void FFX_Fetch_Local_Basis(GpuDrawData draw, uint3 face, float2 bary, out float2 uv, out float3 normal)
{
    float4 tangent;
    FFX_Fetch_Local_Basis(draw, face, bary, uv, normal, tangent);
}

float3 rotate(float4x4 mat, float3 v) { return mul(float3x3(mat[0].xyz, mat[1].xyz, mat[2].xyz), v); }
float3 rotate(float3x4 mat, float3 v) { return mul(float3x3(mat[0].xyz, mat[1].xyz, mat[2].xyz), v); }
float3 rotate(float3x3 mat, float3 v) { return mul(float3x3(mat[0].xyz, mat[1].xyz, mat[2].xyz), v); }
