#include "../../Source/Shaders/Renderer/Common/Frame.slang"
#include "../../Source/Shaders/Renderer/Lighting/DeferredLightCommon.slang"

cbuffer RootConstant0
{
    uint FrameIndex;
    uint OutputIndex;
    uint Width;
    uint Height;
    float4 Projection;
    float Near;
};

float3 AccumulateLocalLights(LightingFrameData Frame, FGBufferData GBuffer, float3 Position, float3 V)
{
    float3 Result = 0.0;
    if (Frame.LocalLightCount == 0)
    {
        return Result;
    }
    ByteAddressBuffer Lights = ResourceDescriptorHeap[Frame.LocalLightsIndex];
    ByteAddressBuffer ActiveLights = ResourceDescriptorHeap[Frame.ActiveLocalLightsIndex];
    for (uint Index = 0; Index < Frame.LocalLightCount; ++Index)
    {
        GpuLightData Light = LoadLocalLight(Lights, ActiveLights, Index);
        Result += EvaluateLocalLight(Light, GBuffer, Position, V);
    }
    return Result;
}

[numthreads(8, 8, 1)]
void CompareLighting(uint3 ID : SV_DispatchThreadID)
{
    if (ID.x >= Width || ID.y >= Height)
        return;
    // Mix tiles and depth bins within a wave while testing every pixel at every depth.
    const uint2 Pixel = uint2((ID.x + 1) % Width, ID.y);
    static const float Depths[] = {0.11, 1, 3, 7, 15.99};
    const uint DepthIndex = (ID.z + Pixel.x) % 5;
    const float Z = Depths[DepthIndex];
    const float2 Ndc = (float2(Pixel) + 0.5) / float2(Width, Height) * float2(2,-2) + float2(-1,1);
    const float3 P = float3((Ndc + Projection.xy) * Z / Projection.zw, -Z);
    const FGBufferData Surface = MakeDefaultLitMaterial(float3(0,0,1), float3(0.8,0.3,0.1), 0.2, 0.5, 0.5);
    StructuredBuffer<LightingFrameData> Frame = ResourceDescriptorHeap[FrameIndex];
    const float3 All = AccumulateLocalLights(Frame[0], Surface, P, normalize(-P));
    const float3 Culled = AccumulateScreenLights(Pixel, Near, Frame[0], Surface, P, normalize(-P));
    RWStructuredBuffer<float4> Result = ResourceDescriptorHeap[OutputIndex];
    const float3 Error = abs(All - Culled) / (1e-5 + abs(All) * 2e-5);
    Result[(DepthIndex * Height + Pixel.y) * Width + Pixel.x] = float4(Error, max(All.x,max(All.y, All.z)));
}

[numthreads(1, 1, 1)]
void CompareSourceRadii()
{
    const FGBufferData Surface = MakeDefaultLitMaterial(float3(0, 0, 1), 0.8.xxx, 0, 0.4, 0.5);
    const float3 V = float3(0, 0, 1);
    const float3 L = normalize(float3(1, 0, 1));
    const FDirectLighting Point = DefaultLitBxDF(Surface, V, L);
    const FDirectLighting Sphere = DefaultLitBxDF(Surface, V, L, 0.2);
    RWStructuredBuffer<float4> Result = ResourceDescriptorHeap[OutputIndex];
    Result[0] = float4(Point.Diffuse.x, Sphere.Diffuse.x, Point.Specular.x, Sphere.Specular.x);
}
