#pragma once

struct LightingFrameData
{
    float4x4 ShadowViewProjection;
    float4   LightDirection;
    float4   LightColor;
    float    EnvironmentIntensity;
    float    ShadowBias;
    uint     ShadowEnabled;
    uint     RTShadowEnabled;
    uint     RTAOEnabled;
    uint     EnvironmentMipCount;
    float    MainDiffuseScale;
    uint     ShadowFilterRadius;
    // Applied after denoising so the filters average linear occlusion.
    float    RTAOPower;
    uint     LocalLightsIndex;
    uint     LocalLightCount;
    uint     ActiveLocalLightsIndex;
    float4   EnvironmentTint;
    float MainSpecularScale;
    uint MainExcludedPasses;
    uint ClusterLightingZBinsOffset;
    uint HybridReflectionsEnabled;
    float4 ClusterLightingClipW;
    float  ClusterLightingBinScale;
    uint   ClusterLightingTilesX;
    uint   ClusterLightingTileLightBitMasksIndex;
    uint   ClusterLightingZBinsIndex;
};
