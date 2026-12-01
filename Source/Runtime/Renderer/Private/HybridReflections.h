#pragma once

#include "DeferredLighting.h"
#include "Core/ICVar.h"
#include "Graphics/FrameUploadBuffer.h"
#include "RendererConstants.h"

extern hz::CVar GHybridReflections;

struct HybridReflectionView
{
    hz::FrameUploadBuffer&      Upload;
    const FrameData&      Camera;
    const Matrix4&        Pose;
    const hz::GPUTexture& Output;
    float                 EnvironmentIntensity;
    uint32_t              FrameNumber;
};

class HybridReflections
{
public:
    static constexpr hz::Format ResultFormat = hz::Format::R32G32B32A32_SFLOAT;
    explicit HybridReflections(hz::RenderContext& Context);
    void StoreSceneColor(hz::CommandList& Cmd, const hz::GPUTexture& Color) { Cmd.CopyTexture(ColorHistory, Color); }
    void Execute(hz::CommandList& Commands, const HybridReflectionView& View, const DeferredGBuffer& GBuffer,
                 const LightingResources& Light, hz::BufferSrv Draws, const hz::GPUBuffer& Materials, uint32_t Tlas,
                 const hz::Dependencies& Scene, bool Reset);

private:
    void               Resize(uint32_t Width, uint32_t Height);
    hz::RenderContext& Context;
    hz::GPUPipeline CopyDepth, Downsample, BlueNoise, Classify, PrepareSW, IntersectSW, PrepareHW, IntersectHW, Shade, Reproject, Prefilter,
        Resolve, Apply;
    hz::GPUSampler Clamp, Wrap;
    hz::GPUBuffer  Sobol, Scrambling, Ranking, Counter, Arguments, Atomic, RayList, HardwareList, HitList, Tiles;
    hz::GPUTexture Noise, DebugImage, NormalHistory, ColorHistory, Reprojected;
    hz::GPUTexture Hierarchy[2], Roughness[2], Radiance[2], Variance[2], Samples[2], Average[2], Hits[2];
    uint32_t       FrameIndex = 0;
    uint32_t       LastFrame = UINT32_MAX;
    Matrix4        PreviousView = Matrix4::identity();
};
