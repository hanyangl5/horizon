#include "Core/ICVar.h"
#include "GTAO.h"

struct GTAOConstants
{
    uint32_t FrameDataSrv = UINT32_MAX;
    uint32_t DepthSrv = UINT32_MAX;
    uint32_t NormalSrv = UINT32_MAX;
    uint32_t SourceSrv = UINT32_MAX;
    uint32_t OutputUav = UINT32_MAX;
    float    Radius = 0.0f;
};

static hz::CVar GGTAORadius("r.GTAO.Radius", 1.0f, 0.0001f, "GTAO search radius in meters.");

GTAO::GTAO(hz::RenderContext& Context): RenderPass(Context, "GTAO")
{
    HorizonPipeline = CreateComputePipeline("Renderer.GTAO.HorizonSearch", "Lighting/GTAO.slang");
    UpsamplePipeline = CreateComputePipeline("Renderer.GTAO.Upsample", "Lighting/GTAO.slang", "BlurMain");
    ASSERT(HorizonPipeline.IsValid() && UpsamplePipeline.IsValid());
}

void GTAO::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out)
{
    const hz::FrameGraphTexture Scratch = FG.CreateTexture({ .Name = "Renderer.GTAO.Half", .Format = TargetFormat, .SizeShift = 1 });
    hz::FrameGraphPass          Horizon = FG.AddPass("GTAO.HorizonSearch");
    Horizon.Read(In.Frame.Buffer);
    Horizon.Read(In.Depth);
    Horizon.Read(In.Normal);
    Horizon.Write(Scratch);
    Horizon.Execute(
        [this, In, Scratch, Radius = GGTAORadius.GetFloat(),
         Groups = FG.GetDispatchGroups(Scratch, 16, 16)](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const GTAOConstants Params = {
                .FrameDataSrv = In.Frame.Index,
                .DepthSrv = Resources.GetSrv(In.Depth),
                .NormalSrv = Resources.GetSrv(In.Normal),
                .OutputUav = Resources.GetUav(Scratch),
                .Radius = Radius,
            };
            Cmd.SetPipeline(HorizonPipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(Groups.X, Groups.Y);
        });

    Out.Occlusion = FG.CreateTexture({ .Name = "Renderer.GTAO", .Format = TargetFormat });
    hz::FrameGraphPass Upsample = FG.AddPass("GTAO.Upsample");
    Upsample.Read(In.Depth);
    Upsample.Read(In.Normal);
    Upsample.Read(Scratch);
    Upsample.Write(Out.Occlusion);
    Upsample.Execute(
        [this, In, Out, Scratch, Groups = FG.GetDispatchGroups(Out.Occlusion, 16, 16)](hz::CommandList&         Cmd,
                                                                                       const hz::PassResources& Resources)
        {
            const GTAOConstants Params = {
                .DepthSrv = Resources.GetSrv(In.Depth),
                .NormalSrv = Resources.GetSrv(In.Normal),
                .SourceSrv = Resources.GetSrv(Scratch),
                .OutputUav = Resources.GetUav(Out.Occlusion),
            };
            Cmd.SetPipeline(UpsamplePipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(Groups.X, Groups.Y);
        });
}
