/* Copyright (c) 2026 Horizon */
#include "Graphics/CommandList.h"
#include "Profiler/IProfiler.h"
#include "../../../RHI/Private/RendererResourceAPI.h"

#include <stdio.h>
#include <string.h>

#include <ThirdParty/stb/stb_ds.h>
#include <ThirdParty/tinyimageformat/tinyimageformat_query.h>

hz::CommandList::~CommandList()
{
    ASSERT(!arrlen(Uploads));
    arrfree(Uploads);
    arrfree(bufferBarriers);
    arrfree(textureBarriers);
    arrfree(renderTargetBarriers);
}

void hz::CommandList::Reset(Cmd* CmdValue, uint64_t ProfilerToken)
{
    pCmd = CmdValue;
    pCurrentRootSignature = nullptr;
    pCurrentDrawIndirectSignature = nullptr;
    gpuProfilerToken = ProfilerToken;
    memset(pVertexBuffers, 0, sizeof(pVertexBuffers));
    memset(vertexStrides, 0, sizeof(vertexStrides));
    memset(vertexOffsets, 0, sizeof(vertexOffsets));
    vertexBufferCount = 0;
}

void hz::CommandList::Clear()
{
    pCmd = nullptr;
    pCurrentRootSignature = nullptr;
    pCurrentDrawIndirectSignature = nullptr;
}

Cmd* hz::CommandList::Get()
{
    FlushBarriers();
    return pCmd;
}

void hz::CommandList::AliasingBarrier(const GPUBuffer& Buffer) { cmdActivateAlias(Get(), Buffer.Get(), nullptr); }

void hz::CommandList::AliasingBarrier(const GPUTexture& Texture) { cmdActivateAlias(Get(), nullptr, Texture.Get()); }

void hz::CommandList::AddBufferBarriers(hz::Span<const hz::GPUBuffer*> Buffers, bool Storage)
{
    for (const GPUBuffer* Value : Buffers)
    {
        if (Value)
        {
            Transition(*Value, Storage ? RESOURCE_STATE_UNORDERED_ACCESS : Value->ShaderReadState());
        }
    }
}

void hz::CommandList::Transition(const GPUBuffer& Buffer, ResourceState State)
{
    if (Buffer.IsValid() && Buffer.usage == RESOURCE_MEMORY_USAGE_GPU_ONLY &&
        (Buffer.state != State || State == RESOURCE_STATE_UNORDERED_ACCESS))
    {
        const BufferBarrier Barrier = { .pBuffer = Buffer.pBuffer, .currentState = Buffer.state, .newState = State };
        arrpush(bufferBarriers, Barrier);
        Buffer.state = State;
    }
}

void hz::CommandList::Indirect(const GPUBuffer& Buffer)
{
    if (!(Buffer.state & RESOURCE_STATE_INDIRECT_ARGUMENT))
    {
        Transition(Buffer, RESOURCE_STATE_INDIRECT_ARGUMENT);
    }
}

void hz::CommandList::Transition(const GPUTexture& TextureValue, ResourceState StateValue)
{
    if (TextureValue.state != StateValue || StateValue == RESOURCE_STATE_UNORDERED_ACCESS)
    {
        if (TextureValue.pRenderTarget)
        {
            const RenderTargetBarrier RenderTargetBarrierValue = {
                .pRenderTarget = TextureValue.pRenderTarget,
                .currentState = TextureValue.state,
                .newState = StateValue,
            };
            arrpush(renderTargetBarriers, RenderTargetBarrierValue);
        }
        else
        {
            const TextureBarrier TextureBarrierValue = {
                .pTexture = TextureValue.pTexture,
                .currentState = TextureValue.state,
                .newState = StateValue,
            };
            arrpush(textureBarriers, TextureBarrierValue);
        }
        TextureValue.state = StateValue;
    }
}

uint32_t hz::CommandList::Read(const GPUTexture* Texture)
{
    if (!Texture || !Texture->IsValid())
    {
        return UINT32_MAX;
    }
    Transition(*Texture, RESOURCE_STATE_SHADER_RESOURCE);
    return Texture->GetSrvIndex();
}

uint32_t hz::CommandList::Write(const GPUTexture* Texture)
{
    if (!Texture || !Texture->IsValid())
    {
        return UINT32_MAX;
    }
    Transition(*Texture, RESOURCE_STATE_UNORDERED_ACCESS);
    return Texture->GetUavIndex();
}

uint32_t hz::CommandList::Read(BufferSrv View)
{
    if (!View.IsValid())
    {
        return UINT32_MAX;
    }
    Transition(*View.Buffer, View.Buffer->ShaderReadState());
    return View.Index;
}

uint32_t hz::CommandList::Read(const GPUBuffer* Buffer)
{
    if (!Buffer || !Buffer->IsValid())
    {
        return UINT32_MAX;
    }
    Transition(*Buffer, Buffer->ShaderReadState());
    return Buffer->GetSrvIndex();
}

uint32_t hz::CommandList::Write(const GPUBuffer& Buffer)
{
    if (!Buffer.IsValid())
    {
        return UINT32_MAX;
    }
    Transition(Buffer, RESOURCE_STATE_UNORDERED_ACCESS);
    return Buffer.GetUavIndex();
}

void hz::CommandList::Read(Span<const GPUBuffer*> Buffers) { AddBufferBarriers(Buffers, false); }
void hz::CommandList::Write(Span<const GPUBuffer*> Buffers) { AddBufferBarriers(Buffers, true); }

void hz::CommandList::Read(Span<const GPUTexture*> Textures)
{
    for (const GPUTexture* Texture : Textures)
    {
        if (Texture && Texture->IsValid())
        {
            Transition(*Texture, RESOURCE_STATE_SHADER_RESOURCE);
        }
    }
}

void hz::CommandList::Write(Span<const GPUTexture*> Textures)
{
    for (const GPUTexture* Texture : Textures)
    {
        if (Texture && Texture->IsValid())
        {
            Transition(*Texture, RESOURCE_STATE_UNORDERED_ACCESS);
        }
    }
}

void hz::CommandList::FlushBarriers()
{
    if (!arrlen(bufferBarriers) && !arrlen(textureBarriers) && !arrlen(renderTargetBarriers))
    {
        return;
    }
    cmdResourceBarrier(pCmd, (uint32_t)arrlen(bufferBarriers), bufferBarriers, (uint32_t)arrlen(textureBarriers), textureBarriers,
                       (uint32_t)arrlen(renderTargetBarriers), renderTargetBarriers);
    arrsetlen(bufferBarriers, 0);
    arrsetlen(textureBarriers, 0);
    arrsetlen(renderTargetBarriers, 0);
}

void hz::CommandList::BeginRendering(const hz::RenderPassDesc& Desc)
{
    ASSERT(Desc.colorAttachments.Count <= MAX_RENDER_TARGETS && (Desc.colorAttachments.Data || !Desc.colorAttachments.Count));
    BindRenderTargetsDesc Bind = { .renderTargetCount = Desc.colorAttachments.Count };
    for (uint32_t I = 0; I < Desc.colorAttachments.Count; ++I)
    {
        const hz::ColorAttachment& Input = Desc.colorAttachments.Data[I];
        Transition(*Input.pTexture, RESOURCE_STATE_RENDER_TARGET);
        Bind.renderTargets[I] = {
            .pRenderTarget = Input.pTexture->pRenderTarget,
            .loadAction = Input.loadAction,
            .storeAction = Input.storeAction,
            .ClearValue = Input.ClearValue,
            .overrideClearValue = Input.loadAction == LOAD_ACTION_CLEAR,
        };
    }

    if (Desc.depthAttachment.pTexture)
    {
        const hz::DepthAttachment& Input = Desc.depthAttachment;
        ASSERT(!Input.ReadOnly || Input.loadAction == LOAD_ACTION_LOAD);
        // A read-only DSV can share a pass with the depth SRV. Preserve the combined state.
        if (!Input.ReadOnly || !(Input.pTexture->state & RESOURCE_STATE_DEPTH_READ))
        {
            Transition(*Input.pTexture, Input.ReadOnly ? RESOURCE_STATE_DEPTH_READ : RESOURCE_STATE_DEPTH_WRITE);
        }
        Bind.depthStencil = {
            .pDepthStencil = Input.pTexture->pRenderTarget,
            .loadAction = Input.loadAction,
            .loadActionStencil = TinyImageFormat_HasStencil((TinyImageFormat)Input.pTexture->pRenderTarget->Format) ? Input.loadAction
                                                                                                                    : LOAD_ACTION_DONTCARE,
            .storeAction = Input.storeAction,
            .ClearValue = Input.ClearValue,
            .overrideClearValue = Input.loadAction == LOAD_ACTION_CLEAR,
            .ReadOnly = Input.ReadOnly,
        };
    }

    FlushBarriers();
    cmdBindRenderTargets(pCmd, &Bind);
}
void hz::CommandList::EndRendering() { cmdBindRenderTargets(pCmd, nullptr); }

void hz::CommandList::SetPipeline(const hz::GPUPipeline& PipelineObject)
{
    pCurrentRootSignature = PipelineObject.pRootSignature;
    pCurrentDrawIndirectSignature = PipelineObject.pDrawIndirectSignature;
    cmdBindPipeline(pCmd, PipelineObject.pPipeline);
}

void hz::CommandList::SetVertexBuffer(uint32_t BindingIndex, const hz::GPUBuffer& BufferValue, uint64_t Offset, uint32_t Stride)
{
    pVertexBuffers[BindingIndex] = BufferValue.pBuffer;
    vertexOffsets[BindingIndex] = Offset;
    vertexStrides[BindingIndex] = Stride;
    if (BindingIndex == vertexBufferCount)
    {
        ++vertexBufferCount;
    }
    cmdBindVertexBuffer(pCmd, vertexBufferCount, pVertexBuffers, vertexStrides, vertexOffsets);
}

void hz::CommandList::SetIndexBuffer(const hz::GPUBuffer& BufferValue, uint64_t Offset, IndexType Type)
{
    cmdBindIndexBuffer(pCmd, BufferValue.pBuffer, Type, Offset);
}

void hz::CommandList::SetViewport(float X, float Y, float W, float H, float MinD, float MaxD)
{
    cmdSetViewport(pCmd, X, Y, W, H, MinD, MaxD);
}
void hz::CommandList::SetScissor(uint32_t X, uint32_t Y, uint32_t W, uint32_t H) { cmdSetScissor(pCmd, X, Y, W, H); }
void hz::CommandList::SetRootConstant(Span<const uint32_t> Values, uint32_t OffsetIn32BitValues)
{
    ASSERT(pCurrentRootSignature && Values.Data && Values.Count);
    const uint32_t DescriptorIndex = getDescriptorIndexFromName(pCurrentRootSignature, "RootConstant0");
    ASSERT(DescriptorIndex != UINT32_MAX);
    // C++ mirrors of the shader block are maintained by hand; catch a struct that outgrew the reflected block.
    ASSERTMSG(OffsetIn32BitValues + Values.Count <= pCurrentRootSignature->pDescriptors[DescriptorIndex].Size,
              "Root constants [%u, %u) exceed the shader's RootConstant0 block of %u values", OffsetIn32BitValues,
              OffsetIn32BitValues + Values.Count, pCurrentRootSignature->pDescriptors[DescriptorIndex].Size);
    cmdBindPushConstants(pCmd, pCurrentRootSignature, DescriptorIndex, Values.Data, Values.Count, OffsetIn32BitValues);
}

void hz::CommandList::Draw(uint32_t Count, uint32_t First)
{
    FlushBarriers();
    cmdDraw(pCmd, Count, First);
}
void hz::CommandList::DrawIndexed(uint32_t Count, uint32_t First, uint32_t Vertex)
{
    FlushBarriers();
    cmdDrawIndexed(pCmd, Count, First, Vertex);
}

void hz::CommandList::DrawIndirect(const hz::GPUBuffer& BufferValue, uint64_t Offset, uint32_t MaxDrawCount, const GPUBuffer* CountBuffer,
                                   uint64_t CountOffset)
{
    Indirect(BufferValue);
    if (CountBuffer)
    {
        Indirect(*CountBuffer);
    }
    FlushBarriers();
    cmdExecuteIndirect(pCmd, pCurrentDrawIndirectSignature ? pCurrentDrawIndirectSignature : Device->Draw, MaxDrawCount,
                       BufferValue.pBuffer, Offset, CountBuffer ? CountBuffer->pBuffer : nullptr, CountOffset);
}

void hz::CommandList::DrawIndexedIndirect(const hz::GPUBuffer& BufferValue, uint64_t Offset, uint32_t DrawCount)
{
    Indirect(BufferValue);
    FlushBarriers();
    cmdExecuteIndirect(pCmd, Device->DrawIndexed, DrawCount, BufferValue.pBuffer, Offset, nullptr, 0);
}

void hz::CommandList::Dispatch(uint32_t X, uint32_t Y, uint32_t Z)
{
    FlushBarriers();
    cmdDispatch(pCmd, X, Y, Z);
}

void hz::CommandList::DispatchIndirect(const hz::GPUBuffer& BufferValue, uint64_t Offset)
{
    Indirect(BufferValue);
    FlushBarriers();
    cmdExecuteIndirect(pCmd, Device->Dispatch, 1, BufferValue.pBuffer, Offset, nullptr, 0);
}

void hz::CommandList::ReleaseUploads(Renderer* Renderer)
{
    for (uint32_t I = 0; I < (uint32_t)arrlen(Uploads); ++I)
    {
        removeBuffer(Renderer, Uploads[I]);
    }
    arrsetlen(Uploads, 0);
}

Buffer* hz::CommandList::CreateUploadBuffer(uint64_t Size)
{
    const ::BufferDesc Desc = {
        .Size = Size,
        .Name = "CommandList Upload buffer",
        .MemoryUsage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
        .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT,
        .QueueType = QUEUE_TYPE_GRAPHICS,
        .StartState = RESOURCE_STATE_GENERIC_READ,
    };
    Buffer* BufferValue = nullptr;
    addBuffer(pCmd->pRenderer, &Desc, &BufferValue);
    arrpush(Uploads, BufferValue);
    return BufferValue;
}

void hz::CommandList::CopyBuffer(const hz::GPUBuffer& Dst, uint64_t DstOffset, const hz::GPUBuffer& Src, uint64_t SrcOffset, uint64_t Size)
{
    const BufferCopyRegion Region = { .srcOffset = SrcOffset, .dstOffset = DstOffset, .Size = Size };
    CopyBufferRegions(Dst, Src, { &Region, 1 });
}

void hz::CommandList::CopyBufferRegions(const hz::GPUBuffer& Dst, const hz::GPUBuffer& Src, Span<BufferCopyRegion> Regions)
{
    if (!Regions.Count)
    {
        return;
    }
    FlushBarriers();
    const ResourceState DstState = Dst.state;
    const ResourceState SrcState = Src.state;
    Transition(Dst, RESOURCE_STATE_COPY_DEST);
    Transition(Src, RESOURCE_STATE_COPY_SOURCE);
    FlushBarriers();
    for (const BufferCopyRegion& Region : Regions)
    {
        cmdUpdateBuffer(pCmd, Dst.pBuffer, Region.dstOffset, Src.pBuffer, Region.srcOffset, Region.Size);
    }

    Transition(Dst, DstState);
    Transition(Src, SrcState);
    FlushBarriers();
}

void hz::CommandList::CopyUpload(const GPUBuffer& Dst, uint64_t DstOffset, Buffer* Upload, uint64_t Size)
{
    const ResourceState Previous = Dst.state;
    Transition(Dst, RESOURCE_STATE_COPY_DEST);
    FlushBarriers();
    cmdUpdateBuffer(pCmd, Dst.pBuffer, DstOffset, Upload, 0, Size);
    Transition(Dst, Previous);
    FlushBarriers();
}

void hz::CommandList::FillBuffer(const hz::GPUBuffer& Dst, uint64_t DstOffset, uint32_t Value, uint64_t Size)
{
    FlushBarriers();
    const auto Fill = [&](void* Data)
    {
        uint8_t* Bytes = (uint8_t*)Data;
        for (uint64_t Offset = 0; Offset < Size; Offset += sizeof(Value))
        {
            const size_t WriteSize = (size_t)TF_MIN((uint64_t)sizeof(Value), Size - Offset);
            memcpy(Bytes + Offset, &Value, WriteSize);
        }
    };

    if (Dst.usage == RESOURCE_MEMORY_USAGE_CPU_TO_GPU)
    {
        Fill((uint8_t*)Dst.pBuffer->pCpuMappedAddress + DstOffset);
    }
    else
    {
        Buffer* Upload = CreateUploadBuffer(Size);
        Fill(Upload->pCpuMappedAddress);
        CopyUpload(Dst, DstOffset, Upload, Size);
    }
}

void hz::CommandList::UpdateBuffer(const hz::GPUBuffer& Dst, uint64_t DstOffset, const void* Data, uint64_t Size)
{
    FlushBarriers();
    if (Dst.usage == RESOURCE_MEMORY_USAGE_CPU_TO_GPU)
    {
        memcpy((uint8_t*)Dst.pBuffer->pCpuMappedAddress + DstOffset, Data, (size_t)Size);
    }
    else
    {
        Buffer* Upload = CreateUploadBuffer(Size);
        memcpy(Upload->pCpuMappedAddress, Data, (size_t)Size);
        CopyUpload(Dst, DstOffset, Upload, Size);
    }
}

void hz::CommandList::CopyTexture(const hz::GPUTexture& Dst, const hz::GPUTexture& Src)
{
    FlushBarriers();
    const ResourceState DstState = Dst.state;
    const ResourceState SrcState = Src.state;
    Transition(Dst, RESOURCE_STATE_COPY_DEST);
    Transition(Src, RESOURCE_STATE_COPY_SOURCE);
    FlushBarriers();
    cmdCopyTexture(pCmd, Dst.pTexture, Src.pTexture);
    Transition(Dst, DstState);
    Transition(Src, SrcState);
    FlushBarriers();
}

void hz::CommandList::PushDebugGroupLabel(const char* Label, uint32_t ColorRgba) const
{
    const float R = (float)((ColorRgba >> 0) & 0xff) / 255.0f;
    const float G = (float)((ColorRgba >> 8) & 0xff) / 255.0f;
    const float B = (float)((ColorRgba >> 16) & 0xff) / 255.0f;
    cmdBeginDebugMarker(pCmd, R, G, B, Label);
}

void hz::CommandList::InsertDebugEventLabel(const char* Label, uint32_t ColorRgba) const
{
    const float R = (float)((ColorRgba >> 0) & 0xff) / 255.0f;
    const float G = (float)((ColorRgba >> 8) & 0xff) / 255.0f;
    const float B = (float)((ColorRgba >> 16) & 0xff) / 255.0f;
    cmdAddDebugMarker(pCmd, R, G, B, Label);
}

void hz::CommandList::PopDebugGroupLabel() const { cmdEndDebugMarker(pCmd); }

void hz::CommandList::BeginGpuFrameProfile()
{
    if (gpuProfilerToken != PROFILE_INVALID_TOKEN)
        cmdBeginGpuFrameProfile(pCmd, gpuProfilerToken, false);
}
void hz::CommandList::EndGpuFrameProfile()
{
    if (gpuProfilerToken != PROFILE_INVALID_TOKEN)
        cmdEndGpuFrameProfile(pCmd, gpuProfilerToken);
}
void hz::CommandList::BeginGpuTimestamp(const char* NameValue)
{
    if (gpuProfilerToken != PROFILE_INVALID_TOKEN)
    {
        cmdBeginGpuTimestampQuery(pCmd, gpuProfilerToken, NameValue);
    }
    else
    {
        cmdBeginDebugMarker(pCmd, 1, 1, 0, NameValue);
    }
}
void hz::CommandList::EndGpuTimestamp()
{
    if (gpuProfilerToken != PROFILE_INVALID_TOKEN)
    {
        cmdEndGpuTimestampQuery(pCmd, gpuProfilerToken);
    }
    else
    {
        cmdEndDebugMarker(pCmd);
    }
}
