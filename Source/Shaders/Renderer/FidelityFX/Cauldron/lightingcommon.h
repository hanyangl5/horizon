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

#ifndef LIGHTINGCOMMON_HLSL
#define LIGHTINGCOMMON_HLSL

#if __cplusplus
struct LightingCBData
{
    mutable float IBLFactor = 1.0f;
    mutable float SpecularIBLFactor = 1.0f;
};
#else
static const float IBLFactor = HybridLighting[0].EnvironmentIntensity;
static const float SpecularIBLFactor = 1.0;

LightInformation HybridLight(uint index)
{
    LightingFrameData frame = HybridLighting[0];
    LightInformation light = (LightInformation)0;
    light.ShadowMapIndex0 = -1;
    if (index == 0)
    {
        light.DirectionRange = float4(-frame.LightDirection.xyz, 0);
        light.ColorIntensity = float4(frame.LightColor.rgb, frame.LightDirection.w);
        light.ShadowMapIndex0 = frame.ShadowEnabled ? int(ShadowMapTextures) : -1;
        light.LightViewProj[0] = frame.ShadowViewProjection;
        light.ShadowMapTransformation[0] = float4(0.5, -0.5, 0.5, 0.5);
        light.PosDepthBias.w = frame.ShadowBias;
    }
    else
    {
        ByteAddressBuffer indices = ResourceDescriptorHeap[frame.ActiveLocalLightsIndex];
        ByteAddressBuffer lights = ResourceDescriptorHeap[frame.LocalLightsIndex];
        GpuLightData source = lights.Load<GpuLightData>(indices.Load(4 * (index - 1)) * GpuLightStride);
        light.Type = uint(source.DirectionAndType.w) == 2 ? 1 : 2;
        light.DirectionRange = float4(-source.DirectionAndType.xyz, rcp(source.PositionAndInvRadius.w));
        light.PosDepthBias.xyz = source.PositionAndInvRadius.xyz;
        light.ColorIntensity = float4(source.Color.rgb, 1);
        light.OuterConeCos = source.SpotAngles.x;
        light.InnerConeCos = light.OuterConeCos + rcp(max(source.SpotAngles.y, 1e-5));
    }
    return light;
}

// Calculation of the lighting contribution from an optional Image Based Light source.
// Precomputed Environment Maps are required uniform inputs and are computed as outlined in [1].
// See our README.md on Environment Maps [3] for additional discussion.
float3 getIBLContribution(MaterialInfo materialInfo, float3 n, float3 v)
{
    float NdotV = clamp(dot(n, v), 0.0, 1.0);
    float3 reflection = normalize(reflect(-v, n));

    float Width; float Height;;
    if (g_frame_info.ibl_factor <= 0.0) return 0.0;
    prefilteredCube.GetDimensions(Width, Height);
    int maxMipLevel = int(log2(float(Width > 0 ? Width : 1)));
    float lod = clamp(materialInfo.perceptualRoughness * float(maxMipLevel), 0.0, float(maxMipLevel));

    // In Vulkan and DirectX (0, 0) is on the top left corner. We need to flip the y-axis as the brdf lut has roughness y-up.
    float2 brdfSamplePoint = clamp(float2(NdotV, 1.0 - materialInfo.perceptualRoughness), float2(0.0, 0.0), float2(1.0, 1.0));
    // retrieve a scale and bias to F0. See [1], Figure 3
    float2 brdf = SampleBRDFTexture(brdfSamplePoint).rg;

    float3 irradianceSample  = SampleIrradianceCube(n).rgb;
    float3 prefilteredSample = SamplePrefilteredCube(reflection, lod).rgb;

    float3 diffuse = irradianceSample * materialInfo.baseColor;
    float3 specular = prefilteredSample * (materialInfo.reflectance0 * brdf.x + materialInfo.reflectance90 * brdf.y) * SpecularIBLFactor;

    return diffuse + specular;
}

float3 PBRLighting(in PBRPixelInfo pixelInfo, uint ShadowMapTextures)
{
    MaterialInfo materialInfo;
    materialInfo.perceptualRoughness    = sqrt(pixelInfo.pixelAoRoughnessMetallic.g);
    materialInfo.alphaRoughness         = pixelInfo.pixelAoRoughnessMetallic.g;
    materialInfo.metallic               = pixelInfo.pixelAoRoughnessMetallic.b;
    materialInfo.baseColor              = pixelInfo.pixelBaseColorAlpha.rgb * (1.0 - pixelInfo.pixelAoRoughnessMetallic.b);
    float3 metallic                     = float3(pixelInfo.pixelAoRoughnessMetallic.b, pixelInfo.pixelAoRoughnessMetallic.b, pixelInfo.pixelAoRoughnessMetallic.b);
    materialInfo.reflectance0           = lerp(float3(MinReflectance, MinReflectance, MinReflectance), pixelInfo.pixelBaseColorAlpha.rgb, metallic);
    materialInfo.reflectance90          = float3(1.0, 1.0, 1.0);

    // Resolve the view vector to this pixel
    float3 viewVec = normalize(mul(g_inv_view, float4(0, 0, 0, 1)).xyz - pixelInfo.pixelWorldPos.xyz);

    float3 color = float3(0.f, 0.f, 0.f);

    // Accumulate contribution from punctual lights
    for (int i = 0; i <= int(HybridLighting[0].LocalLightCount); ++i)
    {
        LightInformation light = HybridLight(i);
        float shadowFactor;
        if (pixelInfo.pixelCoordinates.z)
            // Use screenSpaceShadowTexture, stored at index 0
            shadowFactor = CalcShadows(pixelInfo.pixelCoordinates.xy, HybridTexture(ShadowMapTextures));
        else
            shadowFactor = CalcShadows(pixelInfo.pixelWorldPos.xyz, pixelInfo.pixelNormal.xyz, light, SamShadow, ShadowMapTextures);
        color += ApplyPunctualLight(pixelInfo.pixelWorldPos.xyz, pixelInfo.pixelNormal.xyz, viewVec, materialInfo, light) * shadowFactor;
    }

    // Calculate lighting contribution from image based lighting source (IBL)
#if (DEF_SSAO == 1)
    color += getIBLContribution(materialInfo, pixelInfo.pixelNormal.xyz, viewVec) * IBLFactor* pixelInfo.pixelAoRoughnessMetallic.r;
#else
    color += getIBLContribution(materialInfo, pixelInfo.pixelNormal.xyz, viewVec) * IBLFactor;
#endif

    // TODO add AO etc.

    return color;
}
#endif // __cplusplus
#endif // LIGHTINGCOMMON_HLSL
