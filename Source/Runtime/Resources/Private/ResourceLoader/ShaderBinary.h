/* Copyright (c) 2026 Horizon */
#pragma once

#include "Core/IFileSystem.h"
#include "Core/ILog.h"
#include "RHI/IGraphics.h"
#include <string.h>

#define IMEMORY_FROM_HEADER
#include "Core/IMemory.h"

// One load owns the bytecode of all stages until addShaderBinary returns.
class ShaderByteCodeBuffer
{
public:
    static constexpr uint32_t StackSize = 128u * TF_KB;
    static constexpr uint32_t Alignment = 256;

    ShaderByteCodeBuffer() = default;
    ShaderByteCodeBuffer(const ShaderByteCodeBuffer&) = delete;
    ShaderByteCodeBuffer& operator=(const ShaderByteCodeBuffer&) = delete;
    ~ShaderByteCodeBuffer()
    {
        for (uint32_t I = 0; I < HeapCount; ++I)
        {
            MemDeallocate(Heap[I]);
        }
    }

    void* Allocate(uint32_t Size)
    {
        const uint32_t Offset = (Used + Alignment - 1) & ~(Alignment - 1);
        if (Size <= StackSize - Offset)
        {
            Used = Offset + Size;
            return Stack + Offset;
        }
        ASSERT(HeapCount < SHADER_STAGE_COUNT);
        void* Data = MemAllocateAligned(Alignment, Size);
        Heap[HeapCount++] = Data;
        return Data;
    }

private:
    alignas(Alignment) uint8_t Stack[StackSize];
    void*    Heap[SHADER_STAGE_COUNT];
    uint32_t Used = 0;
    uint32_t HeapCount = 0;
};

struct FSLDerivative
{
    uint64_t Hash, offset, Size;
};

struct FSLMetadata
{
    uint32_t useMultiView;
    uint32_t icbCompatible;
    uint32_t numThreadsPerGroup[4];
    uint32_t outputRenderTargetTypesMask;
};

struct FSLHeader
{
    char        magic[4];
    uint32_t    derivativeCount;
    FSLMetadata metadata;
};

// Leave the stream at the raw bytecode or the selected FSL derivative.
inline bool SeekShaderByteCode(FileStream& Stream, uint32_t& Size, FSLMetadata* Metadata)
{
    const ssize_t FileSize = GetStreamFileSize(&Stream);
    FSLHeader     Header = {};
    if (FileSize < (ssize_t)sizeof(Header.magic) || ReadFromStream(&Stream, Header.magic, sizeof(Header.magic)) != sizeof(Header.magic))
    {
        return false;
    }
    if (memcmp(Header.magic, "@FSL", sizeof(Header.magic)) != 0)
    {
        if ((uint64_t)FileSize > UINT32_MAX)
        {
            return false;
        }
        Size = (uint32_t)FileSize;
        return SeekStream(&Stream, SBO_START_OF_FILE, 0);
    }

    constexpr size_t Remaining = sizeof(Header) - sizeof(Header.magic);
    if (ReadFromStream(&Stream, (uint8_t*)&Header + sizeof(Header.magic), Remaining) != Remaining)
    {
        return false;
    }
    const uint64_t TableEnd = sizeof(Header) + uint64_t(Header.derivativeCount) * sizeof(FSLDerivative);
    if (TableEnd > (uint64_t)FileSize)
    {
        return false;
    }
    for (uint32_t I = 0; I < Header.derivativeCount; ++I)
    {
        FSLDerivative Entry;
        if (ReadFromStream(&Stream, &Entry, sizeof(Entry)) != sizeof(Entry))
        {
            return false;
        }
        if (Header.derivativeCount != 1 && Entry.Hash != 0)
        {
            continue;
        }
        if (Entry.offset < TableEnd || Entry.offset > (uint64_t)FileSize || !Entry.Size || Entry.Size > UINT32_MAX ||
            Entry.Size > (uint64_t)FileSize - Entry.offset || !SeekStream(&Stream, SBO_START_OF_FILE, (ssize_t)Entry.offset))
        {
            return false;
        }
        Size = (uint32_t)Entry.Size;
        if (Metadata)
        {
            *Metadata = Header.metadata;
        }
        return true;
    }
    return false;
}
