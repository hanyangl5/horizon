#pragma once

#include "../Common/Culling.slang"
#include "../Common/SceneData.slang"
#include "MeshletWork.h"

// Matches DrawList in GpuDrawList.h.
struct DrawList
{
    uint Categories;
    uint FrustumCull;
    uint CommandsUav;
};

// The shadow list keeps the full submesh. Camera lists receive either its indexed fallback or its visible meshlets.
void AppendDrawCommands(uint ListsSrv, uint ListCount, uint CountsUav, RenderCategory Category, bool CameraVisible,
                        IndirectDrawCommand Command)
{
    StructuredBuffer<DrawList> Lists = ResourceDescriptorHeap[ListsSrv];
    RWStructuredBuffer<uint> Counts = ResourceDescriptorHeap[CountsUav];
    for (uint I = 0; I < ListCount; ++I)
    {
        const DrawList List = Lists[I];
        if ((List.Categories & (1u << (uint)Category)) == 0)
            continue;
        if (List.FrustumCull != 0 ? !CameraVisible : Command.MeshletIndex != 0xffffffffu)
            continue;

        // Reserve one contiguous range per wave of matching draws.
        const uint Count = WaveActiveCountBits(true);
        const uint Offset = WavePrefixCountBits(true);
        uint Base = 0;
        if (WaveIsFirstLane())
            InterlockedAdd(Counts[I], Count, Base);

        RWStructuredBuffer<IndirectDrawCommand> Commands = ResourceDescriptorHeap[List.CommandsUav];
        Commands[WaveReadLaneFirst(Base) + Offset] = Command;
    }
}
