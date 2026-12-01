#include "HybridReflections.h"
#include "Core/ICVar.h"
#include "Shaders/Renderer/FidelityFX/HybridReflections/common_types.h"
#include "Shaders/Renderer/FidelityFX/HybridReflections/Declarations.h"
#include "Shaders/Renderer/FidelityFX/HybridReflections/BlueNoiseTables.inl"
#include <string.h>

#include "copy_depth_and_reset_buffers.h"
#include "spd.h"
#include "prepare_blue_noise.h"
#include "classifier.h"
#include "prepare_indirect_args_hybrid.h"
#include "intersect_sw.h"
#include "prepare_indirect_args_hw.h"
#include "intersect_hw.h"
#include "deferred_shade.h"
#include "reproject.h"
#include "prefilter.h"
#include "resolve_temporal.h"
#include "apply_reflections.h"
#include "fullscreen.h"

hz::CVar GHybridReflections("r.RayTracing.HybridReflections", false, "Use FidelityFX screen-space reflections with hardware ray fallback.");

template<size_t N>
static hz::GPUPipeline HybridCompute(hz::RenderContext& Context, const unsigned char (&Code)[N], const char* Name, const char* Entry)
{
    return Context.CreateComputePipeline(
        { .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pSource = Code, .sourceSize = N, .pEntryPoint = Entry } },
                          .language = hz::ShaderLanguage::DXIL },
          .Name = Name });
}

static hz::GPUTexture HybridTexture(hz::RenderContext& Context, const char* Name, uint32_t W, uint32_t H, hz::Format Format,
                                    uint32_t Mips = 1)
{
    return Context.CreateTexture({ .Width = W,
                                   .Height = H,
                                   .MipLevels = Mips,
                                   .Format = Format,
                                   .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                   .Descriptors = DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE,
                                   .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                   .Name = Name });
}

static hz::GPUBuffer HybridBuffer(hz::RenderContext& Context, const char* Name, uint32_t Count, uint32_t Stride, DescriptorType Type,
                                  const void* Initial = nullptr)
{
    const uint64_t Bytes = uint64_t(Count) * Stride;
    return Context.CreateBuffer({ .Size = Bytes,
                                  .ElementCount = Count,
                                  .StructStride = Stride,
                                  .Name = Name,
                                  .pInitialData = Initial,
                                  .initialDataSize = Initial ? Bytes : 0,
                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                  .StartState = Initial ? RESOURCE_STATE_SHADER_RESOURCE : RESOURCE_STATE_UNORDERED_ACCESS,
                                  .Descriptors = Type });
}

HybridReflections::HybridReflections(hz::RenderContext& Context): Context(Context)
{
    CopyDepth = HybridCompute(Context, Hsr_copy_depth_and_reset_buffers, "HSR.CopyDepth", "main");
    Downsample = HybridCompute(Context, Hsr_spd, "HSR.SPD", "CS");
    BlueNoise = HybridCompute(Context, Hsr_prepare_blue_noise, "HSR.BlueNoise", "main");
    Classify = HybridCompute(Context, Hsr_classifier, "HSR.Classify", "CS");
    PrepareSW = HybridCompute(Context, Hsr_prepare_indirect_args_hybrid, "HSR.PrepareHybrid", "main");
    IntersectSW = HybridCompute(Context, Hsr_intersect_sw, "HSR.IntersectSW", "main");
    PrepareHW = HybridCompute(Context, Hsr_prepare_indirect_args_hw, "HSR.PrepareHW", "main");
    IntersectHW = HybridCompute(Context, Hsr_intersect_hw, "HSR.IntersectHW", "main");
    Shade = HybridCompute(Context, Hsr_deferred_shade, "HSR.Shade", "DeferredShade");
    Reproject = HybridCompute(Context, Hsr_reproject, "HSR.Reproject", "CS");
    Prefilter = HybridCompute(Context, Hsr_prefilter, "HSR.Prefilter", "CS");
    Resolve = HybridCompute(Context, Hsr_resolve_temporal, "HSR.Resolve", "CS");
    Apply = Context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT,
                                                                           .pSource = Hsr_fullscreen,
                                                                           .sourceSize = sizeof(Hsr_fullscreen),
                                                                           .pEntryPoint = "FullscreenVS" },
                                                                         { .stage = SHADER_STAGE_FRAG,
                                                                           .pSource = Hsr_apply_reflections,
                                                                           .sourceSize = sizeof(Hsr_apply_reflections),
                                                                           .pEntryPoint = "ps_main" } },
                                                             .language = hz::ShaderLanguage::DXIL },
                                             .colorTargets = { { .Format = ResultFormat } },
                                             .Name = "HSR.Apply" });
    Clamp = Context.CreateSampler(
        { .AddressU = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressV = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressW = ADDRESS_MODE_CLAMP_TO_EDGE });
    Wrap = Context.CreateSampler();
    Sobol = HybridBuffer(Context, "HSR.Sobol", TF_ARRAY_COUNT(sobol_256spp_256d), 4, DESCRIPTOR_TYPE_BUFFER, sobol_256spp_256d);
    Scrambling = HybridBuffer(Context, "HSR.Scrambling", TF_ARRAY_COUNT(scramblingTile), 4, DESCRIPTOR_TYPE_BUFFER, scramblingTile);
    Ranking = HybridBuffer(Context, "HSR.Ranking", TF_ARRAY_COUNT(rankingTile), 4, DESCRIPTOR_TYPE_BUFFER, rankingTile);
    Counter = HybridBuffer(Context, "HSR.Counter", 6, 4, DESCRIPTOR_TYPE_RW_BUFFER_RAW);
    Arguments = HybridBuffer(Context, "HSR.Indirect", 12, 4, DESCRIPTOR_TYPE_RW_BUFFER_RAW | DESCRIPTOR_TYPE_INDIRECT_BUFFER);
    Atomic = HybridBuffer(Context, "HSR.SPDAtomic", 1, 24, DESCRIPTOR_TYPE_RW_BUFFER);
    Noise = HybridTexture(Context, "HSR.Noise", 128, 128, hz::Format::R16G16_SFLOAT);
}

void HybridReflections::Resize(uint32_t W, uint32_t H)
{
    const uint32_t TX = (W + 7) / 8, TY = (H + 7) / 8;
    const uint32_t Capacity = TX * TY * 64;
    uint32_t       Mips = 1;
    for (uint32_t Extent = W > H ? W : H; Extent > 1 && Mips < 13; Extent >>= 1)
    {
        ++Mips;
    }
    RayList = HybridBuffer(Context, "HSR.SoftwareRays", Capacity, 4, DESCRIPTOR_TYPE_RW_BUFFER_RAW);
    HardwareList = HybridBuffer(Context, "HSR.HardwareRays", Capacity, 4, DESCRIPTOR_TYPE_RW_BUFFER_RAW);
    HitList = HybridBuffer(Context, "HSR.Hits", Capacity * 3, 4, DESCRIPTOR_TYPE_RW_BUFFER_RAW);
    Tiles = HybridBuffer(Context, "HSR.Tiles", TX * TY, 4, DESCRIPTOR_TYPE_RW_BUFFER_RAW);
    DebugImage = HybridTexture(Context, "HSR.Debug", W, H, hz::Format::R16G16B16A16_SFLOAT);
    NormalHistory = Context.CreateTexture({ .Width = W,
                                            .Height = H,
                                            .Format = hz::Format::R10G10B10A2_UNORM,
                                            .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                            .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                            .Name = "HSR.NormalHistory" });
    ColorHistory = Context.CreateTexture({ .Width = W,
                                           .Height = H,
                                           .Format = DeferredLighting::ColorFormat,
                                           .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                           .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                           .Name = "HSR.ColorHistory" });
    Reprojected = HybridTexture(Context, "HSR.Reprojected", W, H, hz::Format::R16G16B16A16_SFLOAT);
    for (uint32_t I = 0; I < 2; ++I)
    {
        Hierarchy[I] = HybridTexture(Context, "HSR.Depth", W, H, hz::Format::R32_SFLOAT, Mips);
        Roughness[I] = HybridTexture(Context, "HSR.Roughness", W, H, hz::Format::R16_SFLOAT);
        Radiance[I] = HybridTexture(Context, "HSR.Radiance", W, H, hz::Format::R16G16B16A16_SFLOAT);
        Variance[I] = HybridTexture(Context, "HSR.Variance", W, H, hz::Format::R16_SFLOAT);
        Samples[I] = HybridTexture(Context, "HSR.SampleCount", W, H, hz::Format::R16_SFLOAT);
        Average[I] = HybridTexture(Context, "HSR.Average", TX, TY, hz::Format::R16G16B16A16_SFLOAT);
        Hits[I] = HybridTexture(Context, "HSR.HitCounts", TX, TY, hz::Format::R32_UINT);
    }
}

struct HybridBindings
{
    uint32_t Srv[24] = {}, Uav[16] = {}, Frame = 0, Padding[3] = {}, Samplers[8] = {};
};

class HybridDispatch
{
public:
    HybridDispatch(hz::CommandList& Cmd, hz::BufferSrv Frame, uint32_t Sampler): Cmd(Cmd)
    {
        Bind.Frame = Resources.Read(Frame);
        for (uint32_t& Index : Bind.Samplers)
        {
            Index = Sampler;
        }
    }
    void Run(const hz::GPUPipeline& Pipeline, uint32_t X, uint32_t Y)
    {
        Cmd.SetPipeline(Pipeline);
        Cmd.SetRootConstants(Bind);
        Cmd.Dispatch(X, Y, 1, Resources.Get());
    }
    void Indirect(const hz::GPUPipeline& Pipeline, const hz::GPUBuffer& Args, uint32_t Offset, const hz::Dependencies* Shared = nullptr)
    {
        hz::Dependencies Deps = Resources.Get();
        Deps.pShared = Shared;
        Cmd.SetPipeline(Pipeline);
        Cmd.SetRootConstants(Bind);
        Cmd.DispatchIndirect(Args, Offset, Deps);
    }
    void               Sample(uint32_t Slot, const hz::GPUTexture* T) { Bind.Srv[Slot] = Resources.Sample(T); }
    void               Store(uint32_t Slot, const hz::GPUTexture& T) { Bind.Uav[Slot] = Resources.Store(&T); }
    void               Store(uint32_t Slot, const hz::GPUBuffer& B) { Bind.Uav[Slot] = Resources.Write(B); }
    hz::CommandList&   Cmd;
    HybridBindings     Bind;
    hz::DependencyList Resources;
};

void HybridReflections::Execute(hz::CommandList& Cmd, const HybridReflectionView& View, const DeferredGBuffer& G,
                                const LightingResources& Light, hz::BufferSrv Draws, const hz::GPUBuffer& Materials, uint32_t Tlas,
                                const hz::Dependencies& Scene, bool Reset)
{
    Reset |= LastFrame == UINT32_MAX || LastFrame + 1 != View.FrameNumber;
    LastFrame = View.FrameNumber;
    const uint32_t W = View.Camera.Width, H = View.Camera.Height;
    if (!Hierarchy[0].IsValid() || Hierarchy[0].GetWidth() != W || Hierarchy[0].GetHeight() != H)
    {
        Resize(W, H);
        Reset = true;
    }
    const uint32_t Prev = FrameIndex & 1, Curr = Prev ^ 1, TX = (W + 7) / 8, TY = (H + 7) / 8;
    const uint32_t NX = (W + 63) / 64, NY = (H + 63) / 64;
    const Matrix4  Projection = View.Camera.ViewProjection * View.Pose;
    const Matrix4  InvProjection = inverse(Projection), CameraView = inverse(View.Pose);
    FrameInfo      Info = {};
    memcpy(Info.proj, &Projection, sizeof(Matrix4));
    memcpy(Info.inv_proj, &InvProjection, sizeof(Matrix4));
    memcpy(Info.view, &CameraView, sizeof(Matrix4));
    memcpy(Info.inv_view, &View.Pose, sizeof(Matrix4));
    memcpy(Info.inv_view_proj, &View.Camera.InverseViewProjection, sizeof(Matrix4));
    memcpy(Info.prev_view_proj, &View.Camera.PreviousViewProjection, sizeof(Matrix4));
    memcpy(Info.prev_view, Reset ? &CameraView : &PreviousView, sizeof(Matrix4));
    PreviousView = CameraView;
    Info.frame_index = FrameIndex++;
    Info.base_width = Info.reflection_width = W;
    Info.base_height = Info.reflection_height = H;
    Info.mip_count = Hierarchy[Curr].GetMipLevels() - 1;
    Info.spd_group_count = NX * NY;
    Info.reset = Reset;
    Info.inv_previous_pre_exposure = View.Camera.InvPreviousPreExposure;
    Info.hsr_mask = HSR_FLAGS_USE_HIT_COUNTER | HSR_FLAGS_USE_SCREEN_SPACE | HSR_FLAGS_APPLY_REFLECTIONS;
    if (Tlas != UINT32_MAX)
    {
        Info.hsr_mask |= HSR_FLAGS_USE_RAY_TRACING;
    }
    if (!Reset)
    {
        Info.hsr_mask |= HSR_FLAGS_SHADING_USE_SCREEN;
    }
    Info.max_traversal_intersections = 128;
    Info.samples_per_quad = 4;
    Info.random_samples_per_pixel = 32;
    Info.temporal_stability_factor = 0.7f;
    Info.ssr_confidence_threshold = 0.9f;
    Info.depth_buffer_thickness = 0.2f;
    Info.roughness_threshold = Info.rt_roughness_threshold = 0.22f;
    Info.hybrid_miss_weight = 0.5f;
    Info.hybrid_spawn_rate = Info.vrt_variance_threshold = 0.02f;
    Info.reflections_backfacing_threshold = 1;
    Info.ssr_thickness_length_factor = 0.01f;
    Info.fsr_roughness_threshold = 0.03f;
    Info.ray_length_exp_factor = 5;
    Info.max_raytraced_distance = 100;
    Info.reflection_factor = Info.emissive_factor = 1;
    Info.ibl_factor = Light.Environment && Light.Irradiance ? View.EnvironmentIntensity : 0;
    const hz::BufferSrv Frame = View.Upload.UploadStructured(&Info, sizeof(Info));
    const uint32_t      Sampler = Clamp.GetIndex();
    Cmd.BeginGpuTimestamp("Hybrid Reflections");
    if (Reset)
    {
        Cmd.FillBuffer(Atomic, 0, 0, 24);
        Cmd.FillBuffer(Counter, 0, 0, 24);
        Cmd.CopyTexture(NormalHistory, *G.NormalMaterial);
    }
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Sample(0, G.Depth);
        P.Store(0, Hierarchy[Curr]);
        P.Store(1, DebugImage);
        for (uint32_t I = 0; I < 2; ++I)
        {
            P.Store(2 + I, Variance[I]);
            P.Store(4 + I, Radiance[I]);
        }
        if (Reset)
        {
            P.Store(6, Samples[Prev]);
            P.Store(7, Samples[Curr]);
            P.Store(8, Average[Prev]);
            P.Store(9, Average[Curr]);
            P.Store(10, Hits[Prev]);
            P.Store(11, Hits[Curr]);
            P.Store(12, Hierarchy[Prev]);
            P.Store(13, Roughness[Prev]);
        }
        P.Run(CopyDepth, NX, NY);
    }
    if (Info.mip_count)
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Store(0, Atomic);
        P.Store(2, Hierarchy[Curr]);
        P.Bind.Uav[1] = Hierarchy[Curr].GetUavIndex(Info.mip_count >= 6 ? 6 : 0);
        for (uint32_t Mip = 1; Mip <= Info.mip_count; ++Mip)
        {
            P.Bind.Uav[2 + Mip] = Hierarchy[Curr].GetUavIndex(Mip);
        }
        P.Run(Downsample, NX, NY);
    }
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Bind.Srv[0] = P.Resources.Read(Sobol);
        P.Bind.Srv[1] = P.Resources.Read(Scrambling);
        P.Bind.Srv[2] = P.Resources.Read(Ranking);
        P.Store(0, Noise);
        P.Run(BlueNoise, 16, 16);
    }
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Sample(0, G.NormalMaterial);
        P.Bind.Srv[1] = P.Bind.Srv[0];
        P.Sample(2, Light.Environment);
        P.Sample(3, G.Motion);
        P.Bind.Srv[22] = P.Resources.Read(Light.LightingFrame);
        P.Sample(6, &Variance[Prev]);
        P.Sample(7, &Hits[Prev]);
        P.Sample(8, G.Depth);
        P.Store(0, Radiance[Curr]);
        P.Store(1, RayList);
        P.Store(2, HardwareList);
        P.Store(3, Tiles);
        P.Store(4, Counter);
        P.Store(5, Roughness[Curr]);
        P.Store(7, Hits[Curr]);
        P.Run(Classify, TX, TY);
    }
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Store(0, Counter);
        P.Store(1, Arguments);
        P.Run(PrepareSW, 1, 1);
    }
    for (uint32_t Stage = 0; Stage < (Tlas == UINT32_MAX ? 1u : 3u); ++Stage)
    {
        if (Stage == 1)
        {
            HybridDispatch Args(Cmd, Frame, Sampler);
            Args.Store(0, Counter);
            Args.Store(1, Arguments);
            Args.Run(PrepareHW, 1, 1);
        }
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Bind.Srv[0] = Tlas;
        P.Sample(1, Light.BRDFLut);
        P.Sample(2, Light.Environment);
        P.Sample(3, Light.Irradiance);
        P.Sample(4, G.Motion);
        P.Sample(5, G.NormalMaterial);
        P.Sample(6, G.Depth);
        P.Bind.Srv[7] = P.Bind.Srv[5];
        P.Sample(8, &Hierarchy[Curr]);
        P.Sample(9, &Roughness[Curr]);
        P.Sample(10, Reset ? nullptr : &ColorHistory);
        P.Sample(11, &Noise);
        P.Sample(12, G.BaseColorMetallic);
        P.Sample(15, Light.ShadowMap);
        P.Bind.Srv[20] = Materials.IsValid() ? Materials.GetSrvIndex() : UINT32_MAX;
        P.Bind.Srv[21] = Draws.Index;
        P.Bind.Srv[22] = P.Resources.Read(Light.LightingFrame);
        P.Resources.Read(Light.LocalLights);
        P.Resources.Read(Light.ActiveLocalLights);
        P.Bind.Samplers[1] = Wrap.GetIndex();
        P.Bind.Samplers[5] = Light.ShadowComparisonSampler->GetIndex();
        P.Bind.Samplers[6] = Wrap.GetIndex();
        P.Store(Curr, Hits[Curr]);
        P.Store(2 + Curr, Radiance[Curr]);
        P.Store(4 + Curr, Variance[Curr]);
        P.Store(6, DebugImage);
        P.Store(7, HardwareList);
        P.Store(8, RayList);
        P.Store(9, Counter);
        P.Store(10, HitList);
        P.Indirect(Stage == 0   ? IntersectSW
                   : Stage == 1 ? IntersectHW
                                : Shade,
                   Arguments, Stage == 0 ? INDIRECT_ARGS_SW_OFFSET : INDIRECT_ARGS_HW_OFFSET, &Scene);
    }
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Sample(2, &Hierarchy[Curr]);
        P.Sample(3, G.Motion);
        P.Sample(4, G.NormalMaterial);
        P.Sample(7, &Radiance[Curr]);
        P.Sample(8, &Radiance[Prev]);
        P.Sample(9, &Variance[Prev]);
        P.Sample(10, &Samples[Prev]);
        P.Sample(12, &Roughness[Curr]);
        P.Sample(13, &Hierarchy[Prev]);
        P.Sample(14, &NormalHistory);
        P.Sample(15, &Roughness[Prev]);
        P.Store(1, Variance[Curr]);
        P.Store(2, Samples[Curr]);
        P.Store(3, Average[Curr]);
        P.Store(5, Tiles);
        P.Store(9, Reprojected);
        P.Indirect(Reproject, Arguments, INDIRECT_ARGS_DENOISE_OFFSET);
    }
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Sample(2, &Hierarchy[Curr]);
        P.Sample(4, G.NormalMaterial);
        P.Sample(7, &Radiance[Curr]);
        P.Sample(9, &Variance[Curr]);
        P.Sample(11, &Average[Curr]);
        P.Sample(12, &Roughness[Curr]);
        P.Store(0, Radiance[Prev]);
        P.Store(1, Variance[Prev]);
        P.Store(5, Tiles);
        P.Indirect(Prefilter, Arguments, INDIRECT_ARGS_DENOISE_OFFSET);
    }
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Sample(7, &Radiance[Prev]);
        P.Sample(9, &Variance[Prev]);
        P.Sample(10, &Samples[Curr]);
        P.Sample(11, &Average[Curr]);
        P.Sample(12, &Roughness[Curr]);
        P.Sample(16, &Reprojected);
        P.Store(0, Radiance[Curr]);
        P.Store(1, Variance[Curr]);
        P.Store(5, Tiles);
        P.Indirect(Resolve, Arguments, INDIRECT_ARGS_DENOISE_OFFSET);
    }
    Cmd.CopyTexture(NormalHistory, *G.NormalMaterial);
    {
        HybridDispatch P(Cmd, Frame, Sampler);
        P.Sample(0, &Radiance[Curr]);
        P.Sample(1, G.NormalMaterial);
        P.Sample(3, Light.BRDFLut);
        P.Sample(4, G.Depth);
        P.Sample(5, &DebugImage);
        P.Sample(6, G.BaseColorMetallic);
        Cmd.BeginRendering(
            { .colorAttachments = { { .pTexture = &View.Output, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } },
            P.Resources.Get());
        Cmd.SetViewport(0, 0, (float)W, (float)H);
        Cmd.SetScissor(0, 0, W, H);
        Cmd.SetPipeline(Apply);
        Cmd.SetRootConstants(P.Bind);
        Cmd.Draw(3);
        Cmd.EndRendering();
    }
    Cmd.EndGpuTimestamp();
}
