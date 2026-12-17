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

TemporalAA::TemporalAA(hz::RenderContext& Context): RenderPass(Context, "Temporal AA")
{
    Pipeline = CreateComputePipeline("Renderer.TemporalAA", "PostProcess/TemporalAA.slang");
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

void TemporalAA::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out) const
{
    Out.Color = FG.CreateHistory({ .Name = "Renderer.TAA.History", .Format = HistoryFormat });
    hz::FrameGraphPass          Pass = FG.AddPass(GetName());
    const hz::FrameGraphTexture Previous = FG.Previous(Out.Color);
    Pass.Read(In.Color);
    Pass.Read(In.Opaque);
    Pass.Read(In.Depth);
    Pass.Read(In.Motion);
    Pass.Read(In.Frame.Buffer);
    Pass.Read(Previous);
    Pass.Write(Out.Color);
    Pass.Execute(
        [this, In, Out, Previous, Groups = FG.GetDispatchGroups(Out.Color, 8, 8)](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const TemporalAAConstants Params = {
                .CurrentSrv = Resources.GetSrv(In.Color),
                .OpaqueSrv = Resources.GetSrv(In.Opaque),
                .DepthSrv = Resources.GetSrv(In.Depth),
                .MotionSrv = Resources.GetSrv(In.Motion),
                .FrameDataSrv = In.Frame.Index,
                .HistorySrv = Resources.GetSrv(Previous),
                .OutputUav = Resources.GetUav(Out.Color),
                .LinearSampler = In.Sampler.GetIndex(),
                .JitterX = In.Jitter.X,
                .JitterY = In.Jitter.Y,
                .PreviousJitterX = In.PreviousJitter.X,
                .PreviousJitterY = In.PreviousJitter.Y,
            };
            Cmd.SetPipeline(Pipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(Groups.X, Groups.Y);
        });
}
