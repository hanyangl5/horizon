#pragma once

#include "Core/IMath.h"
#include "RenderPass.h"

struct EnvironmentFiles
{
    ResourceDirectory Directory = DirectoryTextures;
    const char*       Prefiltered = nullptr;
    const char*       Irradiance = nullptr;
    const char*       BrdfLut = nullptr;
};

class EnvironmentPass final: public RenderPass
{
public:
    struct Inputs
    {
        hz::BufferSrv         Frame;
        hz::FrameGraphTexture Color;
        hz::FrameGraphTexture Depth;
        float                 Intensity;
        Vector4               Tint;
        const hz::GPUTexture& Sky;
        float2                Rotation;
    };
    using Outputs = ColorOutput;

    EnvironmentPass(hz::RenderContext& Context, hz::Format ColorFormat, hz::Format DepthFormat = hz::Format::D24_UNORM_S8_UINT);
    // Resource replacement and unload require completion of earlier draws using this environment.
    bool Load(const EnvironmentFiles& Files);
    bool IsValid() const;
    void AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out) const;

    const hz::GPUTexture& GetPrefiltered() const { return Prefiltered; }
    const hz::GPUTexture& GetIrradiance() const { return Irradiance; }
    const hz::GPUTexture& GetBrdfLut() const { return BrdfLut; }
    const hz::GPUSampler& GetSampler() const { return Sampler; }
    uint32_t              GetPrefilteredMipCount() const { return PrefilteredMipCount; }

private:
    hz::GPUPipeline Pipeline;
    hz::GPUSampler  Sampler;
    hz::GPUTexture  Prefiltered;
    hz::GPUTexture  Irradiance;
    hz::GPUTexture  BrdfLut;
    uint32_t        PrefilteredMipCount = 0;
};
