#include "DrawCommands.slang"

cbuffer RootConstant0
{
    uint DrawsSrv;
    uint PrimitiveVisibilitySrv;
    uint DrawListsSrv;
    uint DrawCountsUav;
    uint DrawCount;
    uint DrawListCount;
    uint GroupsX;
    uint MeshletWorkUav;
};

[shader("compute")]
[numthreads(64, 1, 1)]
void CSMain(uint Lane : SV_GroupIndex, uint3 Group : SV_GroupID)
{
    const uint DrawId = (Group.y * GroupsX + Group.x) * 64 + Lane;
    if (DrawId >= DrawCount)
        return;

    StructuredBuffer<GpuDrawData> Draws = ResourceDescriptorHeap[DrawsSrv];
    StructuredBuffer<uint> PrimitiveVisibility = ResourceDescriptorHeap[PrimitiveVisibilitySrv];

    const GpuDrawData Draw = Draws[DrawId];
    if (Draw.IndexCount == 0)
        return;

    const bool Visible = (PrimitiveVisibility[Draw.Instance / 32] & (1u << (Draw.Instance % 32))) != 0;
    if (Visible && Draw.MeshletCount != 0)
    {
        RWByteAddressBuffer Work = ResourceDescriptorHeap[MeshletWorkUav];
        const uint Batches = (Draw.MeshletCount + MESHLETS_PER_BATCH - 1) / MESHLETS_PER_BATCH;
        const uint Total = WaveActiveSum(Batches);
        const uint Offset = WavePrefixSum(Batches);
        uint Base = 0;
        if (WaveIsFirstLane())
        {
            Work.InterlockedAdd(BatchCountOffset, Total, Base);
            Work.InterlockedMax(0, min(Base + Total, MaxMeshletGroups));
        }
        const uint First = WaveReadLaneFirst(Base) + Offset;
        for (uint Batch = 0; Batch < Batches; ++Batch)
        {
            const MeshletBatch Range = { DrawId, Batch * MESHLETS_PER_BATCH };
            Work.Store<MeshletBatch>(MeshletBatchOffset(First + Batch), Range);
        }
    }

    const IndirectDrawCommand Command = { DrawId, 0xffffffffu, Draw.IndexCount, 1, 0, 0 };
    AppendDrawCommands(DrawListsSrv, DrawListCount, DrawCountsUav, Draw.Category, Visible && Draw.MeshletCount == 0, Command);
}
