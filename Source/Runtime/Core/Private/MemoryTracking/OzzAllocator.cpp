/* Copyright (c) 2026 Horizon */
#include <ozz/base/memory/allocator.h>
#include "Core/ILog.h"
#include "Core/IMemory.h"

namespace
{
class OzzAllocator final: public ozz::memory::Allocator
{
public:
    void* Allocate(size_t Size, size_t Alignment) override { return MemAllocateAligned(Alignment, Size); }
    void  Deallocate(void* Data) override { MemDeallocate(Data); }
};

OzzAllocator            Allocator;
ozz::memory::Allocator* PreviousAllocator = nullptr;
} // namespace

extern "C" void InitOzzAllocator()
{
    ASSERT(!PreviousAllocator);
    PreviousAllocator = ozz::memory::SetDefaulAllocator(&Allocator);
}

extern "C" void ExitOzzAllocator()
{
    ASSERT(PreviousAllocator && ozz::memory::default_allocator() == &Allocator);
    ozz::memory::SetDefaulAllocator(PreviousAllocator);
    PreviousAllocator = nullptr;
}
