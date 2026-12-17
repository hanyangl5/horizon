#include "../Common/Culling.slang"
#include "../Common/SceneData.slang"

cbuffer RootConstant0
{
    uint DrawsSrv;
    uint PrimitiveVisibilitySrv;
    uint DrawListsSrv;
    uint DrawCountsUav;
    uint DrawCount;
    uint DrawListCount;
    uint GroupsX;
};

// Matches DrawList in GpuDrawList.h.
struct DrawList
{
    uint Categories;
    uint FrustumCull;
    uint CommandsUav;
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
    StructuredBuffer<DrawList> DrawLists = ResourceDescriptorHeap[DrawListsSrv];
    RWStructuredBuffer<uint> DrawCounts = ResourceDescriptorHeap[DrawCountsUav];

    const GpuDrawData Draw = Draws[DrawId];
    const bool Visible = (PrimitiveVisibility[Draw.Instance / 32] & (1u << (Draw.Instance % 32))) != 0;
    for (uint I = 0; I < DrawListCount; ++I)
    {
        const DrawList List = DrawLists[I];
        const bool Included = Draw.IndexCount != 0 && (List.Categories & (1u << (uint)Draw.Category)) != 0 &&
                              (List.FrustumCull == 0 || Visible);

        // Reserve one contiguous range per wave. DrawId remains the index in the unfiltered draw table.
        const uint Count = WaveActiveCountBits(Included);
        const uint Offset = WavePrefixCountBits(Included);
        uint Base = 0;
        if (WaveIsFirstLane() && Count != 0)
            InterlockedAdd(DrawCounts[I], Count, Base);
        Base = WaveReadLaneFirst(Base);
        if (Included)
        {
            RWStructuredBuffer<IndirectDrawCommand> Commands = ResourceDescriptorHeap[List.CommandsUav];
            const IndirectDrawCommand Command = { DrawId, Draw.IndexCount, 1, 0, 0 };
            Commands[Base + Offset] = Command;
        }
    }
}
