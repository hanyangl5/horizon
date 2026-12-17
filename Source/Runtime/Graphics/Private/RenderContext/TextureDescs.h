/* Copyright (c) 2026 Horizon */
#pragma once

#include "Graphics/RenderContext.h"

namespace hz
{
inline ::BufferDesc NativeBufferDesc(const BufferDesc& Input)
{
    ::BufferDesc Desc = {};
    Desc.Size = Input.Size;
    Desc.ElementCount = Input.ElementCount;
    Desc.StructStride = Input.StructStride;
    Desc.Name = Input.Name;
    Desc.QueueType = QUEUE_TYPE_GRAPHICS;
    Desc.MemoryUsage = Input.usage;
    Desc.StartState = Input.StartState;
    Desc.Descriptors = Input.Descriptors;
    Desc.Flags = Input.Flags;
    return Desc;
}

inline ::TextureDesc NativeTextureDesc(const TextureDesc& Input)
{
    ::TextureDesc Desc = {};
    Desc.Width = Input.Width;
    Desc.Height = Input.Height;
    Desc.Depth = Input.Depth;
    Desc.ArraySize = Input.ArraySize;
    Desc.MipLevels = Input.MipLevels;
    Desc.SampleCount = Input.SampleCount;
    Desc.Format = Input.Format;
    Desc.StartState = Input.StartState;
    Desc.Descriptors = Input.Descriptors;
    Desc.Flags = Input.Flags;
    Desc.Name = Input.Name;
    return Desc;
}

// Two textures with equal descs are interchangeable; the name is a debug label only.
inline bool SameTextureDesc(const TextureDesc& a, const TextureDesc& b)
{
    return a.Width == b.Width && a.Height == b.Height && a.Depth == b.Depth && a.ArraySize == b.ArraySize && a.MipLevels == b.MipLevels &&
           a.SampleCount == b.SampleCount && a.Format == b.Format && a.StartState == b.StartState && a.Descriptors == b.Descriptors &&
           a.Flags == b.Flags && a.GetRenderTarget == b.GetRenderTarget;
}
} // namespace hz
