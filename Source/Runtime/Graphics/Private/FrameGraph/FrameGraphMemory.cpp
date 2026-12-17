/* Copyright (c) 2026 Horizon */
#include "FrameGraphInternal.h"
#include "Graphics/RenderContext.h"

namespace hz
{
// Each slot aliases at offset zero. Heap classes stay separate even on tier-2 devices.
uint32_t FrameGraphData::AcquireHeap(ResourceSizeAlign Requirements, bool Buffer, uint32_t First)
{
    uint32_t Best = UINT32_MAX;
    uint32_t Free = Heaps.Size();
    for (uint32_t I = 0; I < Heaps.Size(); ++I)
    {
        const GraphHeap& Slot = Heaps[I];
        if (!Slot.Heap)
        {
            Free = I;
            continue;
        }
        if (Slot.Buffer == Buffer && (Slot.LastFrame != Frame || Slot.LastPass < First) && Slot.Heap->Size >= Requirements.Size &&
            (Best == UINT32_MAX || Heaps[Best].Heap->Size > Slot.Heap->Size))
        {
            Best = I;
        }
    }
    if (Best != UINT32_MAX)
    {
        return Best;
    }
    if (Free == Heaps.Size())
    {
        Heaps.EmplaceBack();
    }
    GraphHeap& Slot = Heaps[Free];
    Slot.Buffer = Buffer;
    const ResourceHeapDesc Desc = { .Size = Requirements.Size,
                                    .MemoryUsage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                    .Flags =
                                        Buffer ? RESOURCE_HEAP_FLAG_ALLOW_ONLY_BUFFERS : RESOURCE_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES,
                                    .Name = "FrameGraph transient heap" };
    Slot.Heap = Context->CreateHeap(Desc);
    return Free;
}

void FrameGraphData::RetireHeaps(bool All)
{
    for (GraphHeap& Slot : Heaps)
    {
        if (Slot.Heap && (All || Frame - Slot.LastFrame > MaxIdleFrames))
        {
            Context->DeferRelease(Slot.Heap);
            Slot = {};
        }
    }
    if (All)
    {
        Heaps.Clear();
    }
}

uint32_t FrameGraphData::HeapIndex(const GraphResource& Resource) const
{
    if (Resource.Physical != UINT32_MAX)
    {
        if (Resource.Kind == GraphKind::Texture)
        {
            return Textures[Resource.Physical].Heap;
        }
        if (Resource.Kind == GraphKind::Buffer)
        {
            return Buffers[Resource.Physical].Heap;
        }
    }
    return UINT32_MAX;
}

void FrameGraphData::Create(PhysicalTexture& Physical, uint32_t First)
{
    const TextureDesc& Input = Physical.Desc;
    // RT/DS aliasing needs explicit metadata initialization. Keep these in the regular pool.
    if (!Options.Aliasing || Input.GetRenderTarget)
    {
        Physical.Texture = Context->CreateTexture(Input);
        return;
    }
    Physical.Heap = AcquireHeap(Context->GetAllocationInfo(Input), false, First);
    ResourcePlacement Placement = { .pHeap = Heaps[Physical.Heap].Heap };
    Physical.Texture = Context->CreateTexture(Input, &Placement);
}

void FrameGraphData::Create(PhysicalBuffer& Physical, uint32_t First)
{
    const BufferDesc& Input = Physical.Desc;
    if (!Options.Aliasing || Input.pInitialData || Input.usage != RESOURCE_MEMORY_USAGE_GPU_ONLY ||
        Input.Flags != BUFFER_CREATION_FLAG_NONE || !(Input.Descriptors & DESCRIPTOR_TYPE_RW_BUFFER))
    {
        Physical.Buffer = Context->CreateBuffer(Input);
        return;
    }
    Physical.Heap = AcquireHeap(Context->GetAllocationInfo(Input), true, First);
    ResourcePlacement Placement = { .pHeap = Heaps[Physical.Heap].Heap };
    Physical.Buffer = Context->CreateBuffer(Input, &Placement);
}
} // namespace hz
