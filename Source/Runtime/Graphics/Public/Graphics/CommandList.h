/* Copyright (c) 2026 Horizon */
#pragma once

#include "Graphics/RenderResources.h"

namespace hz
{
struct AsyncComputeBatch;

struct BufferCopyRegion
{
    uint64_t srcOffset = 0;
    uint64_t dstOffset = 0;
    uint64_t Size = 0;
};

class CommandList
{
public:
    ~CommandList();

    // Flush pending transitions before issuing native RHI commands.
    Cmd* Get();
    void Transition(const GPUBuffer& Buffer, ResourceState State);
    void Transition(const GPUTexture& Texture, ResourceState State);
    void AliasingBarrier(const GPUBuffer& Buffer);
    void AliasingBarrier(const GPUTexture& Texture);
    void FlushBarriers();

    // Queue transitions for the next GPU command and return the descriptor used by the shader.
    uint32_t Read(const GPUTexture* Texture);
    uint32_t Read(const GPUTexture& Texture) { return Read(&Texture); }
    uint32_t Read(const GPUBuffer* Buffer);
    uint32_t Read(const GPUBuffer& Buffer) { return Read(&Buffer); }
    uint32_t Read(BufferSrv View);
    // Acceleration structure builds issue their own barrier before shader reads.
    uint32_t Read(const GPUAccelerationStructure& Structure) { return Structure.GetSrvIndex(); }
    uint32_t Write(const GPUTexture* Texture);
    uint32_t Write(const GPUTexture& Texture) { return Write(&Texture); }
    uint32_t Write(const GPUBuffer& Buffer);
    void     Read(Span<const GPUBuffer*> Buffers);
    void     Read(Span<const GPUTexture*> Textures);
    void     Write(Span<const GPUBuffer*> Buffers);
    void     Write(Span<const GPUTexture*> Textures);
    void     Indirect(const GPUBuffer& Buffer);

    void BeginRendering(const RenderPassDesc&);
    void EndRendering();
    void SetPipeline(const GPUPipeline&);
    void SetPipeline(const GPURayTracingPipeline&);
    void BuildAccelerationStructure(GPUAccelerationStructure&, Span<AccelerationStructureInstance> instances = {}, bool Update = false);
    void UpdateAccelerationStructure(GPUAccelerationStructure&);
    void TraceRays(const GPURayTracingPipeline&, uint32_t Width, uint32_t Height, uint32_t Depth = 1);
    void SetVertexBuffer(uint32_t bindingIndex, const GPUBuffer&, uint64_t offset, uint32_t stride);
    void SetIndexBuffer(const GPUBuffer&, uint64_t offset, IndexType);
    void SetViewport(float x, float y, float Width, float Height, float minDepth = 0.0f, float maxDepth = 1.0f);
    void SetScissor(uint32_t x, uint32_t y, uint32_t Width, uint32_t Height);
    void SetRootConstant(Span<const uint32_t> values, uint32_t offsetIn32BitValues = 0);
    // Typed block form. T must mirror the shader constant block field for field, in declaration order.
    template<typename T>
    void SetRootConstants(const T& values, uint32_t offsetIn32BitValues = 0)
    {
        static_assert(sizeof(T) % sizeof(uint32_t) == 0, "Root constants are uploaded as 32-bit words");
        SetRootConstant({ (const uint32_t*)&values, (uint32_t)(sizeof(T) / sizeof(uint32_t)) }, offsetIn32BitValues);
    }

    void Draw(uint32_t vertexCount, uint32_t firstVertex = 0);
    void DrawIndexed(uint32_t indexCount, uint32_t firstIndex = 0, uint32_t firstVertex = 0);
    void DrawIndirect(const GPUBuffer& Buffer, uint64_t Offset, uint32_t MaxDrawCount, const GPUBuffer* CountBuffer = nullptr,
                      uint64_t CountOffset = 0);
    void DrawIndexedIndirect(const GPUBuffer& buffer, uint64_t offset, uint32_t drawCount);
    void Dispatch(uint32_t groupCountX, uint32_t groupCountY = 1, uint32_t groupCountZ = 1);
    void DispatchIndirect(const GPUBuffer& buffer, uint64_t offset);

    void BeginGpuTimestamp(const char* name);
    void EndGpuTimestamp();

    void CopyBuffer(const GPUBuffer& dst, uint64_t dstOffset, const GPUBuffer& src, uint64_t srcOffset, uint64_t Size);
    // Transitions both buffers once for all regions.
    void CopyBufferRegions(const GPUBuffer& dst, const GPUBuffer& src, Span<BufferCopyRegion> regions);
    void FillBuffer(const GPUBuffer& dst, uint64_t dstOffset, uint32_t value, uint64_t Size);
    void UpdateBuffer(const GPUBuffer& dst, uint64_t dstOffset, const void* Data, uint64_t Size);

    void CopyTexture(const GPUTexture& dst, const GPUTexture& src);

    void PushDebugGroupLabel(const char* label, uint32_t colorRGBA) const;
    void InsertDebugEventLabel(const char* label, uint32_t colorRGBA) const;
    void PopDebugGroupLabel() const;

private:
    CommandList() = default;
    CommandList(const CommandList&) = delete;
    CommandList& operator=(const CommandList&) = delete;
    void         Reset(Cmd*, uint64_t gpuProfilerToken);
    void         Clear();
    void         BeginGpuFrameProfile();
    void         EndGpuFrameProfile();
    void         AddBufferBarriers(Span<const GPUBuffer*> buffers, bool storage);
    Buffer*      CreateUploadBuffer(uint64_t Size);
    void         CopyUpload(const GPUBuffer& Dst, uint64_t DstOffset, Buffer* Upload, uint64_t Size);
    friend struct AsyncComputeBatch;

    Cmd* pCmd = nullptr;
    struct DeviceObjects
    {
        const RenderContext* Owner = nullptr;
        CommandSignature*    Draw = nullptr;
        CommandSignature*    DrawIndexed = nullptr;
        CommandSignature*    Dispatch = nullptr;
        Raytracing*          RayTracing = nullptr;
    };
    const DeviceObjects* Device = nullptr;
    Buffer**             Uploads = nullptr;
    void                 ReleaseUploads(Renderer* Renderer);
    RootSignature*       pCurrentRootSignature = nullptr;
    CommandSignature*    pCurrentDrawIndirectSignature = nullptr;
    uint64_t             gpuProfilerToken = UINT64_MAX;
    Buffer*              pVertexBuffers[MAX_VERTEX_BINDINGS] = {};
    uint32_t             vertexStrides[MAX_VERTEX_BINDINGS] = {};
    uint64_t             vertexOffsets[MAX_VERTEX_BINDINGS] = {};
    uint32_t             vertexBufferCount = 0;
    uint32_t             commandIndex = UINT32_MAX;
    BufferBarrier*       bufferBarriers = nullptr;
    TextureBarrier*      textureBarriers = nullptr;
    RenderTargetBarrier* renderTargetBarriers = nullptr;
    friend class RenderContext;
};
} // namespace hz
