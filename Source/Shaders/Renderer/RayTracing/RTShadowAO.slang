#include "RTShared.slang"
#include "../Common/BlueNoise.slang"
#include "../Shading/MonteCarlo.slang"

half TraceRTAO(float3 Origin, float3 N, uint2 Pixel, Texture2D<float2> BlueNoise, RaytracingAccelerationStructure Scene)
{
    float3x3 Basis = GetTangentBasis(N);

    half Occluded = half(0.0);
    for (uint I = 0; I != AoSamples; ++I)
    {
        // Each frame takes its own run of blue-noise slices so the temporal filter receives fresh samples.
        float2  Rnd = GetBlueNoiseVec2(BlueNoise, Pixel, FrameNumber * AoSamples + I);
        RayDesc Ray = { Origin, 0.0, normalize(mul(CosineSampleHemisphere(Rnd).xyz, Basis)), AoRadius };
        Occluded += half(1.0 - TraceRTShadow(Scene, Ray, AlphaTestMethod != 0));
    }

    return half(1.0) - Occluded / half(AoSamples);
}

[shader("compute")]
[numthreads(16, 16, 1)]
void main(uint3 Thread : SV_DispatchThreadID)
{
    RWTexture2D<float2> Output = ResourceDescriptorHeap[OutputUav];
    uint                Width;
    uint                Height;
    Output.GetDimensions(Width, Height);
    if (Thread.x >= Width || Thread.y >= Height)
    {
        return;
    }

    Texture2D<float>  Depth = ResourceDescriptorHeap[DepthSrv];
    Texture2D<float4> Normals = ResourceDescriptorHeap[NormalSrv];
    uint2             SourceSize;
    Depth.GetDimensions(SourceSize.x, SourceSize.y);
    const int2 Source = RTSourcePixel(int2(Thread.xy), int2(Width, Height), int2(SourceSize));
    float      D = Depth.Load(int3(Source, 0));
    if (D >= 1.0 || TlasSrv == INVALID_TEXTURE)
    {
        Output[Thread.xy] = 1.0;
        return;
    }

    StructuredBuffer<FrameData>         Frames = ResourceDescriptorHeap[FrameDataSrv];
    StructuredBuffer<LightingFrameData> Lights = ResourceDescriptorHeap[LightingFrameSrv];
    RaytracingAccelerationStructure     Scene = ResourceDescriptorHeap[TlasSrv];
    Texture2D<float2> BlueNoise = ResourceDescriptorHeap[BlueNoiseSrv];
    uint2 Pixel = Thread.xy;
    float2 UV = (float2(Source) + 0.5) / float2(SourceSize);
    // Decode in float, like the deferred pass, so the shadow ray leaves along the shaded normal.
    float3 N = DecodeOctNormal(Normals.Load(int3(Source, 0)).xy);
    float3 WorldPos = ReconstructWorldPosition(UV, D, Frames[0].InverseViewProjection);
    float3 Origin = RTGBufferRayOrigin(UV, D, WorldPos, N, Frames[0].Eye.xyz, Frames[0].InverseViewProjection);

    half Shadow = half(1.0);
    half AO = half(1.0);

    if (ShadowsEnabled != 0)
    {
        float3  L = -normalize(Lights[0].LightDirection.xyz);
        float2  Rnd = GetBlueNoiseVec2(BlueNoise, Pixel, FrameNumber);
        float3  LocalDirection = UniformSampleConeRobust(Rnd, Pow2(ShadowRadius)).xyz;
        float3  RayDir = normalize(mul(LocalDirection, GetTangentBasis(L)));
        RayDesc Ray = { Origin, 0.0, RayDir, 1e4 };
        if (dot(N, RayDir) <= 0.0)
        {
            Shadow = half(0.0);
        }
        else if (AlphaTestMethod != 2)
        {
            Shadow = half(TraceRTShadow(Scene, Ray, AlphaTestMethod != 0));
        }
        else
        {
            // Closest-hit retrace: every pass returns the nearest hit past TMin, so no occluder in front of it is skipped.
            RayQuery<RAY_FLAG_FORCE_OPAQUE | RAY_FLAG_SKIP_PROCEDURAL_PRIMITIVES> Rq;
            // Conservatively keep the shadow if the trace budget is exhausted.
            Shadow = half(0.0);
            for (uint Depth = 0; Depth < RetraceMaxDepth; ++Depth)
            {
                Rq.TraceRayInline(Scene, RAY_FLAG_NONE, 0xff, Ray);
                while (Rq.Proceed())
                {
                }
                if (Rq.CommittedStatus() == COMMITTED_NOTHING)
                {
                    Shadow = half(1.0);
                    break;
                }
                GpuDrawData Mesh = LoadRTDraw(uint(Rq.CommittedInstanceID()));
                if (Mesh.Category != RenderCategory::Masked)
                {
                    break;
                }
                ByteAddressBuffer Materials = ResourceDescriptorHeap[MaterialsSrv];
                GpuMaterialData   Material = Materials.Load<GpuMaterialData>(Mesh.Material * sizeof(GpuMaterialData));
                float Alpha = SampleRayTracingAlpha(Mesh, Material, Rq.CommittedPrimitiveIndex(), Rq.CommittedTriangleBarycentrics());
                if (Alpha >= Material.AlphaCutoff)
                {
                    break;
                }
                // Positive ray distances: advance one representable float without a fixed gap.
                Ray.TMin = asfloat(asuint(Rq.CommittedRayT()) + 1u);
                if (Ray.TMin >= Ray.TMax)
                {
                    Shadow = half(1.0);
                    break;
                }
            }
        }
    }

    if (AoEnabled != 0)
    {
        AO = TraceRTAO(Origin, N, Pixel, BlueNoise, Scene);
    }

    Output[Thread.xy] = float2(Shadow, AO);
}
