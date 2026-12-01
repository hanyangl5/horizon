/* Copyright (c) 2026 Horizon */
#pragma once

#include "Graphics/FrameResources.h"

namespace hz
{
// Allocates shader data for one view from the current writable frame partition.
class FrameUploadBuffer
{
public:
    explicit FrameUploadBuffer(const FrameResources& Resources, uint32_t BytesPerFrame = 65536);
    bool             Upload(const void* Data, uint32_t Size, uint32_t& ByteOffset);
    BufferSrv        UploadStructured(const void* Data, uint32_t Stride);
    const GPUBuffer& GetBuffer() const { return Buffer; }

private:
    void BeginUpload();

    uint64_t              Recording = 0;
    const FrameResources& Resources;
    GPUBuffer             Buffer;
    uint32_t              Capacity;
    uint32_t              Used = 0;
    uint32_t              ViewCount = 0;
};
} // namespace hz
