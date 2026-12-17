#include "ClusteredLighting.h"
#include "DeferredLighting.h"
#include "RendererConstants.h"
#include "Profiler/IProfiler.h"

#include <math.h>
#include <stdlib.h>

ClusteredLighting::ClusteredLighting(hz::RenderContext& Context): RenderPass(Context, "BuildLightTileMasks")
{
    Pipeline = CreateComputePipeline("Renderer.BuildLightTileMasks", "Lighting/ClusteredLighting.slang", "BuildLightTileMasks");
    ASSERT(Pipeline.IsValid());
}

int ClusteredLighting::Compare(const void* A, const void* B)
{
    const LocalLightData& Left = *(const LocalLightData*)A;
    const LocalLightData& Right = *(const LocalLightData*)B;
    if (Left.Depth != Right.Depth)
    {
        return Left.Depth < Right.Depth ? -1 : 1;
    }
    return (Left.Index > Right.Index) - (Left.Index < Right.Index);
}

hz::FrameGraphBufferDesc ClusteredLighting::GetTileMaskDesc()
{
    return { .Buffer = { .Name = "Renderer.TileLightBitMasks",
                         .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                         .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                         .Descriptors = DescriptorType(DESCRIPTOR_TYPE_BUFFER_RAW | DESCRIPTOR_TYPE_RW_BUFFER_RAW) },
             .BytesPerTile = TILE_LIGHT_BITMASK_COUNT * sizeof(uint32_t),
             .TileSize = LIGHT_TILE_SIZE };
}

static constexpr uint32_t LightBatchCount(uint32_t LightCount) { return (LightCount + LIGHTS_PER_BITMASK - 1) / LIGHTS_PER_BITMASK; }

static uint32_t DepthBin(float Depth, float Near, float BinScale)
{
    return uint32_t(fminf(fmaxf((Depth - Near) * BinScale, 0), float(CLUSTER_DEPTH_BIN_COUNT - 1)));
}

bool ClusteredLighting::Prepare(LightingFrameData& Frame, hz::FrameUploadBuffer& Upload, const hz::GPUBuffer& TileLightBitMasks,
                                hz::Span<hz::RenderLight> Lights, hz::Span<uint32_t> Active, const FrameData& Camera)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("ClusteredLighting::Prepare");
    const Vector4 ClipX = Camera.ViewProjection.getRow(0);
    const Vector4 ClipY = Camera.ViewProjection.getRow(1);
    const Vector4 ClipW = Camera.ViewProjection.getRow(3);
    Frame.ClusterLightingClipW = ClipW;
    Frame.ClusterLightingBinScale = CLUSTER_DEPTH_BIN_COUNT / (Camera.Far - Camera.Near);
    Frame.ClusterLightingTilesX = (Camera.Width + LIGHT_TILE_SIZE - 1) / LIGHT_TILE_SIZE;
    Frame.ClusterLightingTileLightBitMasksSrv = UINT32_MAX;
    Frame.ClusterLightingZBinsSrv = UINT32_MAX;
    Vector4 Planes[] = { ClipW + ClipX, ClipW - ClipX, ClipW + ClipY, ClipW - ClipY };
    for (Vector4& Plane : Planes)
    {
        Plane /= length(Plane.getXYZ());
    }
    const float DepthScale = length(ClipW.getXYZ());
    SortedLightList.Clear();
    Indices.Clear();
    // gather active local lights
    for (uint32_t Index : Active)
    {
        const hz::RenderLight& Light = Lights.Data[Index];
        if (!Light.IsActiveLocalLight())
        {
            continue;
        }
        const float   Radius = Light.InfluenceRadius;
        const Vector4 Center(Light.transform.getCol3().getXYZ(), 1);
        const float   Depth = dot(ClipW, Center);
        if (Depth + Radius * DepthScale < Camera.Near || Depth - Radius * DepthScale > Camera.Far || dot(Planes[0], Center) < -Radius ||
            dot(Planes[1], Center) < -Radius || dot(Planes[2], Center) < -Radius || dot(Planes[3], Center) < -Radius)
        {
            continue;
        }
        if (SortedLightList.Size() == MaxClusteredLights)
        {
            return false;
        }
        SortedLightList.PushBack({ .Depth = Depth, .Index = Index });
    }
    if (!SortedLightList.Empty())
    {
        if (!Pipeline.IsValid() || TileLightBitMasks.GetSize() < GetTileMaskDesc().Resolve(Camera.Width, Camera.Height).Size)
        {
            return false;
        }
        // sort by depth
        qsort(SortedLightList.GetData(), SortedLightList.Size(), sizeof(LocalLightData), Compare);

        for (Bin& Entry : Bins)
        {
            Entry = { .First = UINT32_MAX, .Last = 0 };
        }
        for (uint32_t I = 0; I < SortedLightList.Size(); ++I)
        {
            const LocalLightData&  Sorted = SortedLightList[I];
            const hz::RenderLight& Light = Lights.Data[Sorted.Index];
            Indices.PushBack(Sorted.Index);
            const float    Extent = Light.InfluenceRadius * DepthScale;
            // find the first and last depth bin that this light affects
            const uint32_t First = DepthBin(Sorted.Depth - Extent, Camera.Near, Frame.ClusterLightingBinScale);
            const uint32_t Last = DepthBin(Sorted.Depth + Extent, Camera.Near, Frame.ClusterLightingBinScale);

            for (uint32_t Z = First; Z <= Last; ++Z)
            {
                if (Bins[Z].First == UINT32_MAX)
                {
                    Bins[Z].First = I;
                    // only set once
                }
                Bins[Z].Last = I;
                // update every time
            }
        }
    }
    if (!Indices.Empty() && !Upload.Upload(Bins, sizeof(Bins), Frame.ClusterLightingZBinsOffset))
    {
        Indices.Clear();
        return false;
    }
    Frame.ClusterLightingZBinsSrv = Upload.GetBuffer().GetSrvIndex();
    Frame.ClusterLightingTileLightBitMasksSrv = Indices.Empty() ? UINT32_MAX : TileLightBitMasks.GetSrvIndex();
    return true;
}

void ClusteredLighting::AddPass(hz::FrameGraph& FG, const Inputs& In, Outputs& Out) const
{
    struct Constants
    {
        Vector4  ClipX, ClipY, ClipW;
        uint32_t Width, Height, LightCount, LightIndexOffset;
        uint32_t LightsSrv, ActiveLightsSrv, TileMasksUav, Padding;
    };
    const FrameData& Camera = In.Camera;
    Out.TileLightBitMasks = FG.Import(In.TileLightBitMasks);
    const uint32_t           TilesX = (Camera.Width + LIGHT_TILE_SIZE - 1) / LIGHT_TILE_SIZE;
    const uint32_t           TilesY = (Camera.Height + LIGHT_TILE_SIZE - 1) / LIGHT_TILE_SIZE;
    // 每个 8×4 线程组覆盖 32 个屏幕 tile；沿 Z 分派灯批次，每个线程为自己的 tile 生成该批灯的掩码。
    const hz::DispatchGroups Groups = { .X = (TilesX + LIGHT_MASK_GROUP_SIZE_X - 1) / LIGHT_MASK_GROUP_SIZE_X,
                                        .Y = (TilesY + LIGHT_MASK_GROUP_SIZE_Y - 1) / LIGHT_MASK_GROUP_SIZE_Y,
                                        .Z = LightBatchCount(Indices.Size()) };
    hz::FrameGraphPass       Pass = FG.AddPass(GetName());
    Pass.AsyncCompute();
    const hz::FrameGraphBuffer Lights = Pass.Read(&In.Lights);
    const hz::FrameGraphBuffer ActiveLights = Pass.Read(&In.ActiveLights);
    Pass.Write(Out.TileLightBitMasks);
    Pass.Execute(
        [this, Groups, Lights, ActiveLights, Out, &Camera, Count = Indices.Size(),
         Offset = In.ActiveLocalLightCount](hz::CommandList& Cmd, const hz::PassResources& Resources)
        {
            const Constants Params = {
                .ClipX = Camera.ViewProjection.getRow(0),
                .ClipY = Camera.ViewProjection.getRow(1),
                .ClipW = Camera.ViewProjection.getRow(3),
                .Width = Camera.Width,
                .Height = Camera.Height,
                .LightCount = Count,
                .LightIndexOffset = Offset,
                .LightsSrv = Resources.GetSrv(Lights),
                .ActiveLightsSrv = Resources.GetSrv(ActiveLights),
                .TileMasksUav = Resources.GetUav(Out.TileLightBitMasks),
            };
            Cmd.SetPipeline(Pipeline);
            Cmd.SetRootConstants(Params);
            Cmd.Dispatch(Groups.X, Groups.Y, Groups.Z);
        });
}
