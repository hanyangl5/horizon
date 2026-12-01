#include "TemporalAA.h"

struct TemporalAAConstants
{
    uint32_t CurrentSrv;
    uint32_t OpaqueSrv;
    uint32_t DepthSrv;
    uint32_t MotionSrv;
    uint32_t FrameDataSrv;
    uint32_t HistorySrv;
    uint32_t OutputUav;
    uint32_t LinearSampler;
    float    JitterX;
    float    JitterY;
    float    PreviousJitterX;
    float    PreviousJitterY;
};

TemporalAA::TemporalAA(hz::RenderContext& Context)
{
    Pipeline = Context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                                                               .pFileName = "PostProcess/TemporalAA.slang" },
                                               .Name = "Renderer.TemporalAA" });
    ASSERT(Pipeline.IsValid());
}

TemporalJitter TemporalAA::GetJitter(uint32_t FrameIndex, uint32_t Width, uint32_t Height)
{
    // Centered Halton(2, 3) samples in pixel units, expressed as UV offsets for the resolve.
    constexpr float JitterPixels[][2] = {
        { 0.0f, -1.0f / 6.0f },   { -0.25f, 1.0f / 6.0f },    { 0.25f, -7.0f / 18.0f }, { -0.375f, -1.0f / 18.0f },
        { 0.125f, 5.0f / 18.0f }, { -0.125f, -5.0f / 18.0f }, { 0.375f, 1.0f / 18.0f }, { -0.4375f, 7.0f / 18.0f },
    };
    const float* Sample = JitterPixels[FrameIndex % TF_ARRAY_COUNT(JitterPixels)];
    return { .X = Sample[0] / Width, .Y = Sample[1] / Height };
}

void TemporalAA::Execute(hz::CommandList& Commands, hz::BufferSrv Frame, const hz::GPUSampler& Sampler, const TemporalAAInputs& Inputs,
                         const hz::GPUTexture& Output, TemporalJitter Jitter, TemporalJitter PreviousJitter) const
{
    hz::DependencyList        Dependencies;
    const TemporalAAConstants Constants = {
        .CurrentSrv = Dependencies.Sample(Inputs.Color),
        .OpaqueSrv = Dependencies.Sample(Inputs.Opaque),
        .DepthSrv = Dependencies.Sample(Inputs.Depth),
        .MotionSrv = Dependencies.Sample(Inputs.Motion),
        .FrameDataSrv = Dependencies.Read(Frame),
        .HistorySrv = Dependencies.Sample(Inputs.History),
        .OutputUav = Dependencies.Store(&Output),
        .LinearSampler = Sampler.GetIndex(),
        .JitterX = Jitter.X,
        .JitterY = Jitter.Y,
        .PreviousJitterX = PreviousJitter.X,
        .PreviousJitterY = PreviousJitter.Y,
    };
    Commands.BeginGpuTimestamp("Temporal AA");
    Commands.SetPipeline(Pipeline);
    Commands.SetRootConstants(Constants);
    Commands.Dispatch((Output.GetWidth() + 7) / 8, (Output.GetHeight() + 7) / 8, 1, Dependencies.Get());
    Commands.EndGpuTimestamp();
}
