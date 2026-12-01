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
#include "raytracinglightfunctions.hlsl"

static SamplerState samBRDF = HYBRID_SAMPLER(0);
static SamplerState samIrradianceCube = HYBRID_SAMPLER(1);
static SamplerState samPrefilteredCube = HYBRID_SAMPLER(2);
static SamplerComparisonState SamShadow = HYBRID_SAMPLER(3);


static Texture2D<float4> g_gbuffer_depth = HYBRID_SRV(0);
static Texture2D<float4> g_gbuffer_normal = HYBRID_SRV(1);
static RaytracingAccelerationStructure g_global = HYBRID_SRV(2);
static Texture2D<float4> g_brdf_lut = HYBRID_SRV(3);
static TextureCube g_atmosphere_lut = HYBRID_SRV(4);
static TextureCube g_atmosphere_dif = HYBRID_SRV(5);
static Texture2D<float4> g_random_number_image = HYBRID_SRV(6);


static const uint ShadowMapTextures = HybridSrv[3].w;




static RWTexture2D<float4> g_rw_debug = HYBRID_UAV(0);



#include "../../Lighting/LightingFrameData.hlsli"
#include "../../Lighting/GpuLightData.h"
static StructuredBuffer<LightingFrameData> HybridLighting = HYBRID_SRV(22);


#define brdfTexture g_brdf_lut
#define irradianceCube g_atmosphere_dif
#define prefilteredCube g_atmosphere_lut
#define myPerFrame g_frame_info.perFrame
#define g_linear_sampler samPrefilteredCube

#include "common.hlsl"

float4 SampleBRDFTexture(float2 uv)
{
    return brdfTexture.SampleLevel(samBRDF, float2(uv.x, 1.0 - uv.y), 0);
}

float4 SampleIrradianceCube(float3 n)
{
    return irradianceCube.SampleLevel(samIrradianceCube, n * float3(-1, 1, -1), 0) * HybridLighting[0].EnvironmentTint;
}

float4 SamplePrefilteredCube(float3 reflection, float lod)
{
    return prefilteredCube.SampleLevel(samPrefilteredCube, reflection * float3(-1, 1, -1), lod) * HybridLighting[0].EnvironmentTint;
}

#define IBL_INDEX b3
#include "lightingcommon.h"

struct LocalBasis {
    float2 uv;
    float2 uv_ddx;
    float2 uv_ddy;
    float3 normal;
    float4 tangent;
};

void GetPBRPixelInfoFromMaterial(out PBRPixelInfo pixelInfo, in LocalBasis local_basis, in Material_Info material)
{
    float3 normal = normalize(local_basis.normal);
    float3 tangent = local_basis.tangent.xyz;
    if (material.normal_tex_id >= 0 && any(abs(tangent.xyz) > 0.0f))
    {
        tangent = normalize(tangent);
        float3 binormal = normalize(cross(normal, tangent) * local_basis.tangent.w);
        float3 normal_rgb = float3(0.0f, 0.0f, 1.0f);
        normal_rgb = HybridTexture(material.normal_tex_id).SampleLevel(HybridMaterialSampler(material.normal_tex_sampler_id), local_basis.uv, 2.0)
            .rgb;
        normal_rgb.xy = 2.0f * normal_rgb.xy - 1.0f;
        normal_rgb.z = sqrt(saturate(1.0f - dot(normal_rgb.xy, normal_rgb.xy)));
        normal = normalize(normal_rgb.z * normal + normal_rgb.x * tangent + normal_rgb.y * binormal);
    }
    pixelInfo.pixelBaseColorAlpha = float4(material.albedo_factor_x, material.albedo_factor_y, material.albedo_factor_z, material.albedo_factor_w);
    if (material.albedo_tex_id >= 0)
    {
        pixelInfo.pixelBaseColorAlpha = pixelInfo.pixelBaseColorAlpha * HybridTexture(material.albedo_tex_id).SampleLevel(HybridMaterialSampler(material.albedo_tex_sampler_id), local_basis.uv, 2.0);
    }
    float3 arm = float3(1.0f, material.arm_factor_y, material.arm_factor_z);
    if (material.arm_tex_id >= 0)
    {
        arm = arm * HybridTexture(material.arm_tex_id).SampleLevel(HybridMaterialSampler(material.arm_tex_sampler_id), local_basis.uv, 2.0)
            .xyz;
    }
    float3 emission = (0.0f).xxx;
    if (material.emission_tex_id >= 0)
    {
        emission =  // material.emission_factor *
            HybridTexture(material.emission_tex_id).SampleLevel(HybridMaterialSampler(material.emission_tex_sampler_id), local_basis.uv, 2.0)
            .xyz;
    }

    pixelInfo.pixelNormal = float4(normal, 1.f);
    pixelInfo.pixelAoRoughnessMetallic = float3(arm.r, saturate(arm.g), arm.b);
}

[numthreads(8, 8, 1)] void main(uint3 tid
    : SV_DispatchThreadID) {
    uint width, height;
    g_rw_debug.GetDimensions(width, height);
    if (tid.x >= width || tid.y >= height) return;

    float2 screen_uv = (float2(tid.xy) + float2(0.5f, 0.5f)) / float2(width, height);

    float  z = g_gbuffer_depth.Load(int3(tid.xy, 0)).x;
    float3 screen_uv_space_ray_origin = float3(screen_uv, z);
    float3 view_space_hit = ScreenSpaceToViewSpace(screen_uv_space_ray_origin, g_inv_proj);
    float3 world_space_hit = mul(g_inv_view, float4(view_space_hit, 1)).xyz;
    float3 camera_position = ViewSpaceToWorldSpace(float4(0.0f, 0.0f, 0.0f, 1.0f), g_inv_view);

    float3 wnormal = DecodeOctNormal(g_gbuffer_normal.Load(int3(tid.xy, 0)).xy);
    float3 ve = ScreenSpaceToViewSpace(float3(screen_uv, z), g_inv_proj);
    float3 vo = float3(0.0f, 0.0f, 0.0f);
    float3 wo = mul(g_inv_view, float4(vo, 1.0f)).xyz;
    float3 we = mul(g_inv_view, float4(ve, 1.0f)).xyz;
    float3 wdir = normalize(we - wo);
    float3 reflected = -reflect(wdir, wnormal);

    bool   hit = false;
    float2 bary = float2(0.0, 0.0);
    RayQuery<RAY_FLAG_CULL_NON_OPAQUE              //
        | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES //
    >
        q;
    RayDesc ray;
    ray.Origin = wo;
    ray.Direction = wdir;
    ray.TMin = 0.1f;
    ray.TMax = 1000.0f;
    q.TraceRayInline(g_global, 0, 0xff, ray);

    q.Proceed();
    if (q.CommittedStatus() == COMMITTED_TRIANGLE_HIT) {
        bary = q.CommittedTriangleBarycentrics();
        hit = true;

        uint          instance_id;
        uint          triangle_id;
        GpuDrawData  sinfo;
        Material_Info material;
        float2        bary;
        uint3         face3;
        float3x3      obj_to_world;

        obj_to_world = float3x3(q.CommittedObjectToWorld3x4()[0].xyz, q.CommittedObjectToWorld3x4()[1].xyz, q.CommittedObjectToWorld3x4()[2].xyz);
        bary = q.CommittedTriangleBarycentrics();
        instance_id = q.CommittedInstanceID();
        triangle_id = q.CommittedPrimitiveIndex();

        // bool opaque = true;
        sinfo = LoadHybridDraw(instance_id);
        material = LoadHybridMaterial(sinfo.Material);

        face3 = LoadRTTriangle(sinfo, triangle_id);

        float3 normal;
        float4 tangent;
        float2 uv;
        // Fetch interpolated local geometry basis
        FFX_Fetch_Local_Basis(/* in */ sinfo, /* in */ face3, /* in */ bary, /* out */ uv, /* out */ normal, /* out */ tangent);

        normal = normalize(rotate(obj_to_world, normal));
        tangent.xyz = normalize(rotate(obj_to_world, tangent.xyz));

        PBRPixelInfo pixelInfo;
        LocalBasis lbasis;
        lbasis.uv = uv;
        lbasis.uv_ddx = 1.0e-3f;
        lbasis.uv_ddy = 1.0e-3f;
        lbasis.normal = normal;
        lbasis.tangent = tangent;

        GetPBRPixelInfoFromMaterial(pixelInfo, lbasis, material);
        pixelInfo.pixelWorldPos = float4(ray.Origin + ray.Direction * q.CommittedRayT(), 1);
        pixelInfo.pixelCoordinates = float4(0, 0, 0, 0);

        float3 reflection_radiance = PBRLighting(pixelInfo, ShadowMapTextures);

        float4 emission = float4(material.emission_factor_x, material.emission_factor_y, material.emission_factor_z, 1.0);
        if (material.emission_tex_id >= 0)
        {
            emission = emission * HybridTexture(material.emission_tex_id).SampleLevel(HybridMaterialSampler(material.emission_tex_sampler_id), uv, 0).xyzw;
        }

        reflection_radiance += emission.xyz * g_emissiveFactor;

        g_rw_debug[tid.xy] = float4(reflection_radiance, 1.0f);
        return;
    }

    g_rw_debug[tid.xy] = float4(0.0, 0.0, 0.0, 1.0f);
}
