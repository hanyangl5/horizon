/*
 * Copyright (c) 2017-2024 The Forge Interactive Inc.
 *
 * This file is part of The-Forge
 * (see https://github.com/ConfettiFX/The-Forge).
 *
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */
#include "Core/ILog.h"
#include "Profiler/IProfiler.h"
#include "RHI/IGraphics.h"
#include "RHI/IRay.h"
#include "RendererResourceAPI.h"

#include "GraphicsConfig.h"

/************************************************************************/
// Internal initialization settings
/************************************************************************/

bool               gRendererUnsupported = false;
const char*        pRendererUnsupportedReason = "";
PlatformParameters gPlatformParameters = { RENDERER_API_D3D12 };

/************************************************************************/
// Internal initialization functions
/************************************************************************/
extern void     initD3D12Renderer(const char* appName, const RendererDesc* pSettings, Renderer** ppRenderer);
extern void     initD3D12RaytracingFunctions();
extern void     exitD3D12Renderer(Renderer* pRenderer);
extern void     initD3D12RendererContext(const char* appName, const RendererContextDesc* pSettings, RendererContext** ppContext);
extern void     exitD3D12RendererContext(RendererContext* pContext);
extern void     d3d12_addFence(Renderer* pRenderer, Fence** ppFence);
extern void     d3d12_removeFence(Renderer* pRenderer, Fence* pFence);
extern void     d3d12_addSemaphore(Renderer* pRenderer, Semaphore** ppSemaphore);
extern void     d3d12_removeSemaphore(Renderer* pRenderer, Semaphore* pSemaphore);
extern void     d3d12_addQueue(Renderer* pRenderer, QueueDesc* pDesc, Queue** ppQueue);
extern void     d3d12_removeQueue(Renderer* pRenderer, Queue* pQueue);
extern void     d3d12_addSwapChain(Renderer* pRenderer, const SwapChainDesc* pDesc, SwapChain** ppSwapChain);
extern void     d3d12_removeSwapChain(Renderer* pRenderer, SwapChain* pSwapChain);
extern void     d3d12_addResourceHeap(Renderer* pRenderer, const ResourceHeapDesc* pDesc, ResourceHeap** ppHeap);
extern void     d3d12_removeResourceHeap(Renderer* pRenderer, ResourceHeap* pHeap);
extern bool     d3d12_isGpuUploadHeapSupported(Renderer* pRenderer);
extern bool     d3d12_isDirectStorageSupported(Renderer* pRenderer);
extern HRESULT  d3d12_initDirectStorage(Renderer* pRenderer, const DirectStorageDesc* pDesc, DirectStorage** ppDirectStorage);
extern void     d3d12_exitDirectStorage(DirectStorage* pDirectStorage);
extern HRESULT  d3d12_addDirectStorageQueue(DirectStorage* pDirectStorage, const DirectStorageQueueDesc* pDesc,
                                            DirectStorageQueue** ppQueue);
extern void     d3d12_removeDirectStorageQueue(DirectStorageQueue* pQueue);
extern HRESULT  d3d12_openDirectStorageFile(DirectStorage* pDirectStorage, const wchar_t* pPath, DirectStorageFile** ppFile);
extern void     d3d12_closeDirectStorageFile(DirectStorageFile* pFile);
extern HRESULT  d3d12_addDirectStorageStatusArray(DirectStorage* pDirectStorage, uint32_t Capacity, const char* Name,
                                                  DirectStorageStatusArray** ppStatusArray);
extern void     d3d12_removeDirectStorageStatusArray(DirectStorageStatusArray* pStatusArray);
extern bool     d3d12_isDirectStorageStatusComplete(DirectStorageStatusArray* pStatusArray, uint32_t index);
extern HRESULT  d3d12_getDirectStorageStatus(DirectStorageStatusArray* pStatusArray, uint32_t index);
extern void     d3d12_directStorageEnqueueBufferRequest(DirectStorageQueue* pQueue, const DirectStorageBufferRequest* pRequest);
extern void     d3d12_directStorageEnqueueTextureRequest(DirectStorageQueue* pQueue, const DirectStorageTextureRequest* pRequest);
extern void     d3d12_directStorageEnqueueStatus(DirectStorageQueue* pQueue, DirectStorageStatusArray* pStatusArray, uint32_t index);
extern void     d3d12_directStorageEnqueueSignal(DirectStorageQueue* pQueue, Fence* pFence, uint64_t value);
extern void     d3d12_directStorageSubmit(DirectStorageQueue* pQueue);
extern void     d3d12_addCmdPool(Renderer* pRenderer, const CmdPoolDesc* pDesc, CmdPool** ppCmdPool);
extern void     d3d12_removeCmdPool(Renderer* pRenderer, CmdPool* pCmdPool);
extern void     d3d12_addCmd(Renderer* pRenderer, const CmdDesc* pDesc, Cmd** ppCmd);
extern void     d3d12_removeCmd(Renderer* pRenderer, Cmd* pCmd);
extern void     d3d12_addCmd_n(Renderer* pRenderer, const CmdDesc* pDesc, uint32_t cmdCount, Cmd*** pppCmds);
extern void     d3d12_removeCmd_n(Renderer* pRenderer, uint32_t cmdCount, Cmd** ppCmds);
extern void     d3d12_addRenderTarget(Renderer* pRenderer, const RenderTargetDesc* pDesc, RenderTarget** ppRenderTarget);
extern void     d3d12_removeRenderTarget(Renderer* pRenderer, RenderTarget* pRenderTarget);
extern void     d3d12_addSampler(Renderer* pRenderer, const SamplerDesc* pDesc, Sampler** ppSampler);
extern void     d3d12_removeSampler(Renderer* pRenderer, Sampler* pSampler);
extern void     d3d12_addShaderSource(Renderer* pRenderer, const ShaderSrcDesc* pDesc, Shader** ppShaderProgram);
extern void     d3d12_addShaderBinary(Renderer* pRenderer, const BinaryShaderDesc* pDesc, Shader** ppShaderProgram);
extern void     d3d12_removeShader(Renderer* pRenderer, Shader* pShaderProgram);
extern void     d3d12_addRootSignature(Renderer* pRenderer, const RootSignatureDesc* pDesc, RootSignature** ppRootSignature);
extern void     d3d12_removeRootSignature(Renderer* pRenderer, RootSignature* pRootSignature);
extern uint32_t d3d12_getDescriptorIndexFromName(const RootSignature* pRootSignature, const char* Name);
extern void     d3d12_addPipeline(Renderer* pRenderer, const PipelineDesc* pPipelineSettings, Pipeline** ppPipeline);
extern void     d3d12_removePipeline(Renderer* pRenderer, Pipeline* pPipeline);
extern void     d3d12_addPipelineCache(Renderer* pRenderer, const PipelineCacheDesc* pDesc, PipelineCache** ppPipelineCache);
extern void     d3d12_getPipelineCacheData(Renderer* pRenderer, PipelineCache* pPipelineCache, size_t* pSize, void* Data);
#if defined(SHADER_STATS_AVAILABLE)
extern void d3d12_addPipelineStats(Renderer* pRenderer, Pipeline* pPipeline, bool generateDisassembly, PipelineStats* pOutStats);
extern void d3d12_removePipelineStats(Renderer* pRenderer, PipelineStats* pStats);
#endif
extern void d3d12_removePipelineCache(Renderer* pRenderer, PipelineCache* pPipelineCache);
extern void d3d12_resetCmdPool(Renderer* pRenderer, CmdPool* pCmdPool);
extern void d3d12_beginCmd(Cmd* pCmd);
extern void d3d12_endCmd(Cmd* pCmd);
extern void d3d12_cmdBindRenderTargets(Cmd* pCmd, const BindRenderTargetsDesc* pDesc);
extern void d3d12_cmdSetSampleLocations(Cmd* pCmd, SampleCount samplesCount, uint32_t gridSizeX, uint32_t gridSizeY,
                                        SampleLocations* plocations);
extern void       d3d12_cmdSetViewport(Cmd* pCmd, float x, float y, float Width, float Height, float minDepth, float maxDepth);
extern void       d3d12_cmdSetScissor(Cmd* pCmd, uint32_t x, uint32_t y, uint32_t Width, uint32_t Height);
extern void d3d12_cmdSetStencilReferenceValue(Cmd* pCmd, uint32_t val);
extern void d3d12_cmdBindPipeline(Cmd* pCmd, Pipeline* pPipeline);
extern void d3d12_cmdBindPushConstants(Cmd* pCmd, RootSignature* pRootSignature, uint32_t paramIndex, const void* pConstants,
                                       uint32_t constantCount, uint32_t offsetIn32BitValues);
extern void d3d12_cmdBindIndexBuffer(Cmd* pCmd, Buffer* pBuffer, uint32_t indexType, uint64_t offset);
extern void d3d12_cmdBindVertexBuffer(Cmd* pCmd, uint32_t bufferCount, Buffer** ppBuffers, const uint32_t* pStrides,
                                      const uint64_t* pOffsets);
extern void d3d12_cmdDraw(Cmd* pCmd, uint32_t vertexCount, uint32_t firstVertex);
extern void d3d12_cmdDrawInstanced(Cmd* pCmd, uint32_t vertexCount, uint32_t firstVertex, uint32_t instanceCount, uint32_t firstInstance);
extern void d3d12_cmdDrawIndexed(Cmd* pCmd, uint32_t indexCount, uint32_t firstIndex, uint32_t firstVertex);
extern void d3d12_cmdDrawIndexedInstanced(Cmd* pCmd, uint32_t indexCount, uint32_t firstIndex, uint32_t instanceCount, uint32_t firstVertex,
                                          uint32_t firstInstance);
extern void d3d12_cmdDispatch(Cmd* pCmd, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ);
// extern void d3d12_cmdBarrier(Cmd* pCmd, const BarrierDesc* pDesc);
extern void       d3d12_cmdActivateAlias(Cmd* CmdValue, Buffer* BufferValue, Texture* TextureValue);
extern void d3d12_cmdResourceBarrier(Cmd* pCmd, uint32_t bufferBarrierCount, BufferBarrier* pBufferBarriers, uint32_t textureBarrierCount,
                                     TextureBarrier* pTextureBarriers, uint32_t rtBarrierCount, RenderTargetBarrier* pRtBarriers);
extern void d3d12_acquireNextImage(Renderer* pRenderer, SwapChain* pSwapChain, Semaphore* pSignalSemaphore, Fence* pFence,
                                   uint32_t* pImageIndex);
extern void d3d12_queueSubmit(Queue* pQueue, const QueueSubmitDesc* pDesc);
extern void d3d12_queuePresent(Queue* pQueue, const QueuePresentDesc* pDesc);
extern void d3d12_waitQueueIdle(Queue* pQueue);
extern void d3d12_getFenceStatus(Renderer* pRenderer, Fence* pFence, FenceStatus* pFenceStatus);
extern void d3d12_waitForFences(Renderer* pRenderer, uint32_t fenceCount, Fence** ppFences);
extern void d3d12_toggleVSync(Renderer* pRenderer, SwapChain** ppSwapchain);
extern hz::Format d3d12_getSupportedSwapchainFormat(Renderer* pRenderer, const SwapChainDesc* pDesc, ColorSpace colorSpace);
extern uint32_t   d3d12_getRecommendedSwapchainImageCount(Renderer* pRenderer, const WindowHandle* hwnd);
extern void       d3d12_addIndirectCommandSignature(Renderer* pRenderer, const CommandSignatureDesc* pDesc,
                                                    CommandSignature** ppCommandSignature);
extern void       d3d12_removeIndirectCommandSignature(Renderer* pRenderer, CommandSignature* pCommandSignature);
extern void d3d12_cmdExecuteIndirect(Cmd* pCmd, CommandSignature* pCommandSignature, unsigned int maxCommandCount, Buffer* pIndirectBuffer,
                                     uint64_t bufferOffset, Buffer* CounterBuffer, uint64_t counterBufferOffset);
extern void d3d12_getTimestampFrequency(Queue* pQueue, double* pFrequency);
extern void d3d12_addQueryPool(Renderer* pRenderer, const QueryPoolDesc* pDesc, QueryPool** ppQueryPool);
extern void d3d12_removeQueryPool(Renderer* pRenderer, QueryPool* pQueryPool);
extern void d3d12_cmdBeginQuery(Cmd* pCmd, QueryPool* pQueryPool, QueryDesc* pQuery);
extern void d3d12_cmdEndQuery(Cmd* pCmd, QueryPool* pQueryPool, QueryDesc* pQuery);
extern void d3d12_cmdResolveQuery(Cmd* pCmd, QueryPool* pQueryPool, uint32_t startQuery, uint32_t queryCount);
extern void d3d12_cmdResetQuery(Cmd* pCmd, QueryPool* pQueryPool, uint32_t startQuery, uint32_t queryCount);
extern void d3d12_getQueryData(Renderer* pRenderer, QueryPool* pQueryPool, uint32_t queryIndex, QueryData* pOutData);
extern void d3d12_calculateMemoryStats(Renderer* pRenderer, char** ppStats);
extern void d3d12_calculateMemoryUse(Renderer* pRenderer, uint64_t* usedBytes, uint64_t* totalAllocatedBytes);
extern void d3d12_freeMemoryStats(Renderer* pRenderer, char* pStats);
extern void d3d12_cmdBeginDebugMarker(Cmd* pCmd, float r, float g, float b, const char* Name);
extern void d3d12_cmdEndDebugMarker(Cmd* pCmd);
extern void d3d12_cmdAddDebugMarker(Cmd* pCmd, float r, float g, float b, const char* Name);
extern void d3d12_cmdWriteMarker(Cmd* pCmd, const MarkerDesc* pDesc);
extern void d3d12_setBufferName(Renderer* pRenderer, Buffer* pBuffer, const char* Name);
extern void d3d12_setTextureName(Renderer* pRenderer, Texture* pTexture, const char* Name);
extern void d3d12_setRenderTargetName(Renderer* pRenderer, RenderTarget* pRenderTarget, const char* Name);
extern void d3d12_setPipelineName(Renderer* pRenderer, Pipeline* pPipeline, const char* Name);
extern bool d3d12_initRaytracing(Renderer* pRenderer, Raytracing** ppRaytracing);
extern void d3d12_removeRaytracing(Renderer* pRenderer, Raytracing* pRaytracing);
extern void d3d12_addAccelerationStructure(Raytracing* pRaytracing, const AccelerationStructureDesc* pDesc,
                                           AccelerationStructure** ppAccelerationStructure);
extern uint32_t d3d12_getAccelerationStructureSrvIndex(const AccelerationStructure* pAccelerationStructure);
extern void     d3d12_removeAccelerationStructure(Raytracing* pRaytracing, AccelerationStructure* pAccelerationStructure);
extern void     d3d12_removeAccelerationStructureScratch(Raytracing* pRaytracing, AccelerationStructure* pAccelerationStructure);
extern void     d3d12_cmdBuildAccelerationStructure(Cmd* pCmd, Raytracing* pRaytracing, RaytracingBuildASDesc* pDesc);
extern uint64_t   d3d12_getAccelerationStructureGpuAddress(const AccelerationStructure*);
extern void       d3d12_addRaytracingPipeline(Raytracing*, const RaytracingPipelineDesc*, RaytracingPipeline**);
extern void       d3d12_removeRaytracingPipeline(Raytracing*, RaytracingPipeline*);
extern RootSignature* d3d12_getRaytracingPipelineRootSignature(RaytracingPipeline*);
extern void           d3d12_cmdBindRaytracingPipeline(Cmd*, RaytracingPipeline*);
extern void           d3d12_cmdTraceRays(Cmd*, RaytracingPipeline*, uint32_t, uint32_t, uint32_t);
extern void     d3d12_getBufferSizeAlign(Renderer* pRenderer, const BufferDesc* pDesc, ResourceSizeAlign* pOut);
extern void     d3d12_getTextureSizeAlign(Renderer* pRenderer, const TextureDesc* pDesc, ResourceSizeAlign* pOut);
extern uint32_t       d3d12_setBufferStructuredSrv(Renderer*, Buffer*, uint32_t, uint32_t, uint32_t);
extern void     d3d12_addBuffer(Renderer* pRenderer, const BufferDesc* pDesc, Buffer** ppBuffer);
extern void     d3d12_removeBuffer(Renderer* pRenderer, Buffer* pBuffer);
extern void     d3d12_mapBuffer(Renderer* pRenderer, Buffer* pBuffer, ReadRange* pRange);
extern void     d3d12_unmapBuffer(Renderer* pRenderer, Buffer* pBuffer);
extern void d3d12_cmdUpdateBuffer(Cmd* pCmd, Buffer* pBuffer, uint64_t dstOffset, Buffer* pSrcBuffer, uint64_t srcOffset, uint64_t Size);
extern void d3d12_cmdCopyTexture(Cmd* pCmd, Texture* pDstTexture, Texture* pSrcTexture);
extern void d3d12_cmdUpdateSubresource(Cmd* pCmd, Texture* pTexture, Buffer* pSrcBuffer, const SubresourceDataDesc* pSubresourceDesc);
extern void d3d12_cmdCopySubresource(Cmd* pCmd, Buffer* pDstBuffer, Texture* pTexture, const SubresourceDataDesc* pSubresourceDesc);
extern void d3d12_addTexture(Renderer* pRenderer, const TextureDesc* pDesc, Texture** ppTexture);
extern void d3d12_removeTexture(Renderer* pRenderer, Texture* pTexture);

bool d3d12dll_init();

static bool apiIsUnsupported(const RendererApi api) { return api == RENDERER_API_D3D12 && !d3d12dll_init(); }

void setRendererInitializationError(const char* reason)
{
    gRendererUnsupported = true;
    pRendererUnsupportedReason = reason;
}

bool hasRendererInitializationError(const char** outReason)
{
    *outReason = pRendererUnsupportedReason;
    return gRendererUnsupported;
}

FORGE_RENDERER_API void FORGE_CALLCONV addFence(Renderer* pRenderer, Fence** ppFence)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addFence(pRenderer, ppFence);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeFence(Renderer* pRenderer, Fence* pFence)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeFence(pRenderer, pFence);
}

FORGE_RENDERER_API void FORGE_CALLCONV addSemaphore(Renderer* pRenderer, Semaphore** ppSemaphore)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addSemaphore(pRenderer, ppSemaphore);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeSemaphore(Renderer* pRenderer, Semaphore* pSemaphore)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeSemaphore(pRenderer, pSemaphore);
}

FORGE_RENDERER_API void FORGE_CALLCONV addQueue(Renderer* pRenderer, QueueDesc* pQDesc, Queue** ppQueue)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addQueue(pRenderer, pQDesc, ppQueue);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeQueue(Renderer* pRenderer, Queue* pQueue)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeQueue(pRenderer, pQueue);
}

FORGE_RENDERER_API void FORGE_CALLCONV addSwapChain(Renderer* pRenderer, const SwapChainDesc* pDesc, SwapChain** ppSwapChain)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addSwapChain(pRenderer, pDesc, ppSwapChain);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeSwapChain(Renderer* pRenderer, SwapChain* pSwapChain)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeSwapChain(pRenderer, pSwapChain);
}

FORGE_RENDERER_API void FORGE_CALLCONV addResourceHeap(Renderer* pRenderer, const ResourceHeapDesc* pDesc, ResourceHeap** ppHeap)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addResourceHeap(pRenderer, pDesc, ppHeap);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeResourceHeap(Renderer* pRenderer, ResourceHeap* pHeap)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeResourceHeap(pRenderer, pHeap);
}

FORGE_RENDERER_API bool FORGE_CALLCONV isGpuUploadHeapSupported(Renderer* pRenderer)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_isGpuUploadHeapSupported(pRenderer);
}

FORGE_RENDERER_API bool FORGE_CALLCONV isDirectStorageSupported(Renderer* pRenderer)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_isDirectStorageSupported(pRenderer);
}

FORGE_RENDERER_API HRESULT FORGE_CALLCONV initDirectStorage(Renderer* pRenderer, const DirectStorageDesc* pDesc,
                                                            DirectStorage** ppDirectStorage)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    return d3d12_initDirectStorage(pRenderer, pDesc, ppDirectStorage);
}

FORGE_RENDERER_API void FORGE_CALLCONV exitDirectStorage(DirectStorage* pDirectStorage)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_exitDirectStorage(pDirectStorage);
}

FORGE_RENDERER_API HRESULT FORGE_CALLCONV addDirectStorageQueue(DirectStorage* pDirectStorage, const DirectStorageQueueDesc* pDesc,
                                                                DirectStorageQueue** ppQueue)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    return d3d12_addDirectStorageQueue(pDirectStorage, pDesc, ppQueue);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeDirectStorageQueue(DirectStorageQueue* pQueue)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeDirectStorageQueue(pQueue);
}

FORGE_RENDERER_API HRESULT FORGE_CALLCONV openDirectStorageFile(DirectStorage* pDirectStorage, const wchar_t* pPath,
                                                                DirectStorageFile** ppFile)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_openDirectStorageFile(pDirectStorage, pPath, ppFile);
}

FORGE_RENDERER_API void FORGE_CALLCONV closeDirectStorageFile(DirectStorageFile* pFile)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_closeDirectStorageFile(pFile);
}

FORGE_RENDERER_API HRESULT FORGE_CALLCONV addDirectStorageStatusArray(DirectStorage* pDirectStorage, uint32_t Capacity, const char* Name,
                                                                      DirectStorageStatusArray** ppStatusArray)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_addDirectStorageStatusArray(pDirectStorage, Capacity, Name, ppStatusArray);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeDirectStorageStatusArray(DirectStorageStatusArray* pStatusArray)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeDirectStorageStatusArray(pStatusArray);
}

FORGE_RENDERER_API bool FORGE_CALLCONV isDirectStorageStatusComplete(DirectStorageStatusArray* pStatusArray, uint32_t index)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_isDirectStorageStatusComplete(pStatusArray, index);
}

FORGE_RENDERER_API HRESULT FORGE_CALLCONV getDirectStorageStatus(DirectStorageStatusArray* pStatusArray, uint32_t index)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_getDirectStorageStatus(pStatusArray, index);
}

FORGE_RENDERER_API void FORGE_CALLCONV directStorageEnqueueBufferRequest(DirectStorageQueue*               pQueue,
                                                                         const DirectStorageBufferRequest* pRequest)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_directStorageEnqueueBufferRequest(pQueue, pRequest);
}

FORGE_RENDERER_API void FORGE_CALLCONV directStorageEnqueueTextureRequest(DirectStorageQueue*                pQueue,
                                                                          const DirectStorageTextureRequest* pRequest)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_directStorageEnqueueTextureRequest(pQueue, pRequest);
}

FORGE_RENDERER_API void FORGE_CALLCONV directStorageEnqueueStatus(DirectStorageQueue* pQueue, DirectStorageStatusArray* pStatusArray,
                                                                  uint32_t index)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_directStorageEnqueueStatus(pQueue, pStatusArray, index);
}

FORGE_RENDERER_API void FORGE_CALLCONV directStorageEnqueueSignal(DirectStorageQueue* pQueue, Fence* pFence, uint64_t value)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_directStorageEnqueueSignal(pQueue, pFence, value);
}

FORGE_RENDERER_API void FORGE_CALLCONV directStorageSubmit(DirectStorageQueue* pQueue)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_directStorageSubmit(pQueue);
}

FORGE_RENDERER_API void FORGE_CALLCONV addCmdPool(Renderer* pRenderer, const CmdPoolDesc* pDesc, CmdPool** ppCmdPool)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addCmdPool(pRenderer, pDesc, ppCmdPool);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeCmdPool(Renderer* pRenderer, CmdPool* pCmdPool)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeCmdPool(pRenderer, pCmdPool);
}

FORGE_RENDERER_API void FORGE_CALLCONV addCmd(Renderer* pRenderer, const CmdDesc* pDesc, Cmd** ppCmd)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addCmd(pRenderer, pDesc, ppCmd);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeCmd(Renderer* pRenderer, Cmd* pCmd)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeCmd(pRenderer, pCmd);
}

FORGE_RENDERER_API void FORGE_CALLCONV addCmd_n(Renderer* pRenderer, const CmdDesc* pDesc, uint32_t cmdCount, Cmd*** pppCmds)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addCmd_n(pRenderer, pDesc, cmdCount, pppCmds);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeCmd_n(Renderer* pRenderer, uint32_t cmdCount, Cmd** ppCmds)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeCmd_n(pRenderer, cmdCount, ppCmds);
}

FORGE_RENDERER_API void FORGE_CALLCONV addRenderTarget(Renderer* pRenderer, const RenderTargetDesc* pDesc, RenderTarget** ppRenderTarget)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addRenderTarget(pRenderer, pDesc, ppRenderTarget);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeRenderTarget(Renderer* pRenderer, RenderTarget* pRenderTarget)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeRenderTarget(pRenderer, pRenderTarget);
}

FORGE_RENDERER_API void FORGE_CALLCONV addSampler(Renderer* pRenderer, const SamplerDesc* pDesc, Sampler** ppSampler)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addSampler(pRenderer, pDesc, ppSampler);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeSampler(Renderer* pRenderer, Sampler* pSampler)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeSampler(pRenderer, pSampler);
}

FORGE_RENDERER_API void FORGE_CALLCONV addShaderSource(Renderer* pRenderer, const ShaderSrcDesc* pDesc, Shader** ppShaderProgram)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addShaderSource(pRenderer, pDesc, ppShaderProgram);
}

FORGE_RENDERER_API void FORGE_CALLCONV addShaderBinary(Renderer* pRenderer, const BinaryShaderDesc* pDesc, Shader** ppShaderProgram)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addShaderBinary(pRenderer, pDesc, ppShaderProgram);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeShader(Renderer* pRenderer, Shader* pShaderProgram)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeShader(pRenderer, pShaderProgram);
}

FORGE_RENDERER_API void FORGE_CALLCONV addRootSignature(Renderer* pRenderer, const RootSignatureDesc* pDesc,
                                                        RootSignature** ppRootSignature)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_addRootSignature(pRenderer, pDesc, ppRootSignature);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeRootSignature(Renderer* pRenderer, RootSignature* pRootSignature)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_removeRootSignature(pRenderer, pRootSignature);
}

FORGE_RENDERER_API uint32_t FORGE_CALLCONV getDescriptorIndexFromName(const RootSignature* pRootSignature, const char* Name)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_getDescriptorIndexFromName(pRootSignature, Name);
}

FORGE_RENDERER_API void FORGE_CALLCONV addPipeline(Renderer* pRenderer, const PipelineDesc* pPipelineSettings, Pipeline** ppPipeline)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_addPipeline(pRenderer, pPipelineSettings, ppPipeline);
}

FORGE_RENDERER_API void FORGE_CALLCONV removePipeline(Renderer* pRenderer, Pipeline* pPipeline)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_removePipeline(pRenderer, pPipeline);
}

FORGE_RENDERER_API void FORGE_CALLCONV addPipelineCache(Renderer* pRenderer, const PipelineCacheDesc* pDesc,
                                                        PipelineCache** ppPipelineCache)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addPipelineCache(pRenderer, pDesc, ppPipelineCache);
}

FORGE_RENDERER_API void FORGE_CALLCONV getPipelineCacheData(Renderer* pRenderer, PipelineCache* pPipelineCache, size_t* pSize, void* Data)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_getPipelineCacheData(pRenderer, pPipelineCache, pSize, Data);
}

#if defined(SHADER_STATS_AVAILABLE)
FORGE_RENDERER_API void FORGE_CALLCONV addPipelineStats(Renderer* pRenderer, Pipeline* pPipeline, bool generateDisassembly,
                                                        PipelineStats* pOutStats)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addPipelineStats(pRenderer, pPipeline, generateDisassembly, pOutStats);
}

FORGE_RENDERER_API void FORGE_CALLCONV removePipelineStats(Renderer* pRenderer, PipelineStats* pStats)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removePipelineStats(pRenderer, pStats);
}
#endif

FORGE_RENDERER_API void FORGE_CALLCONV removePipelineCache(Renderer* pRenderer, PipelineCache* pPipelineCache)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removePipelineCache(pRenderer, pPipelineCache);
}

FORGE_RENDERER_API void FORGE_CALLCONV resetCmdPool(Renderer* pRenderer, CmdPool* pCmdPool)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_resetCmdPool(pRenderer, pCmdPool);
}

FORGE_RENDERER_API void FORGE_CALLCONV beginCmd(Cmd* pCmd)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_beginCmd(pCmd);
}

FORGE_RENDERER_API void FORGE_CALLCONV endCmd(Cmd* pCmd)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_endCmd(pCmd);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdBindRenderTargets(Cmd* pCmd, const BindRenderTargetsDesc* pDesc)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_cmdBindRenderTargets(pCmd, pDesc);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdSetSampleLocations(Cmd* pCmd, SampleCount samplesCount, uint32_t gridSizeX, uint32_t gridSizeY,
                                                             SampleLocations* plocations)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdSetSampleLocations(pCmd, samplesCount, gridSizeX, gridSizeY, plocations);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdSetViewport(Cmd* pCmd, float x, float y, float Width, float Height, float minDepth,
                                                      float maxDepth)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdSetViewport(pCmd, x, y, Width, Height, minDepth, maxDepth);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdSetScissor(Cmd* pCmd, uint32_t x, uint32_t y, uint32_t Width, uint32_t Height)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdSetScissor(pCmd, x, y, Width, Height);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdSetStencilReferenceValue(Cmd* pCmd, uint32_t val)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdSetStencilReferenceValue(pCmd, val);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdBindPipeline(Cmd* pCmd, Pipeline* pPipeline)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdBindPipeline(pCmd, pPipeline);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdBindPushConstants(Cmd* pCmd, RootSignature* pRootSignature, uint32_t paramIndex,
                                                            const void* pConstants, uint32_t constantCount, uint32_t offsetIn32BitValues)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdBindPushConstants(pCmd, pRootSignature, paramIndex, pConstants, constantCount, offsetIn32BitValues);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdBindIndexBuffer(Cmd* pCmd, Buffer* pBuffer, uint32_t indexType, uint64_t offset)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdBindIndexBuffer(pCmd, pBuffer, indexType, offset);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdBindVertexBuffer(Cmd* pCmd, uint32_t bufferCount, Buffer** ppBuffers, const uint32_t* pStrides,
                                                           const uint64_t* pOffsets)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdBindVertexBuffer(pCmd, bufferCount, ppBuffers, pStrides, pOffsets);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdDraw(Cmd* pCmd, uint32_t vertexCount, uint32_t firstVertex)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdDraw(pCmd, vertexCount, firstVertex);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdDrawInstanced(Cmd* pCmd, uint32_t vertexCount, uint32_t firstVertex, uint32_t instanceCount,
                                                        uint32_t firstInstance)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdDrawInstanced(pCmd, vertexCount, firstVertex, instanceCount, firstInstance);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdDrawIndexed(Cmd* pCmd, uint32_t indexCount, uint32_t firstIndex, uint32_t firstVertex)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdDrawIndexed(pCmd, indexCount, firstIndex, firstVertex);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdDrawIndexedInstanced(Cmd* pCmd, uint32_t indexCount, uint32_t firstIndex, uint32_t instanceCount,
                                                               uint32_t firstVertex, uint32_t firstInstance)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdDrawIndexedInstanced(pCmd, indexCount, firstIndex, instanceCount, firstVertex, firstInstance);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdDispatch(Cmd* pCmd, uint32_t groupCountX, uint32_t groupCountY, uint32_t groupCountZ)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdDispatch(pCmd, groupCountX, groupCountY, groupCountZ);
}

// void FORGE_CALLCONV cmdBarrier(Cmd* pCmd, const BarrierDesc* pDesc) { d3d12_cmdBarrier(pCmd, pDesc); }

FORGE_RENDERER_API void FORGE_CALLCONV cmdActivateAlias(Cmd* CmdValue, Buffer* BufferValue, Texture* TextureValue)
{
    d3d12_cmdActivateAlias(CmdValue, BufferValue, TextureValue);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdResourceBarrier(Cmd* pCmd, uint32_t bufferBarrierCount, BufferBarrier* pBufferBarriers,
                                                          uint32_t textureBarrierCount, TextureBarrier* pTextureBarriers,
                                                          uint32_t rtBarrierCount, RenderTargetBarrier* pRtBarriers)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_cmdResourceBarrier(pCmd, bufferBarrierCount, pBufferBarriers, textureBarrierCount, pTextureBarriers, rtBarrierCount, pRtBarriers);
}

FORGE_RENDERER_API void FORGE_CALLCONV acquireNextImage(Renderer* pRenderer, SwapChain* pSwapChain, Semaphore* pSignalSemaphore,
                                                        Fence* pFence, uint32_t* pImageIndex)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_acquireNextImage(pRenderer, pSwapChain, pSignalSemaphore, pFence, pImageIndex);
}

FORGE_RENDERER_API void FORGE_CALLCONV queueSubmit(Queue* pQueue, const QueueSubmitDesc* pDesc)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_queueSubmit(pQueue, pDesc);
}

FORGE_RENDERER_API void FORGE_CALLCONV queuePresent(Queue* pQueue, const QueuePresentDesc* pDesc)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_queuePresent(pQueue, pDesc);
}

FORGE_RENDERER_API void FORGE_CALLCONV waitQueueIdle(Queue* pQueue)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    d3d12_waitQueueIdle(pQueue);
}

FORGE_RENDERER_API void FORGE_CALLCONV getFenceStatus(Renderer* pRenderer, Fence* pFence, FenceStatus* pFenceStatus)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_getFenceStatus(pRenderer, pFence, pFenceStatus);
}

FORGE_RENDERER_API void FORGE_CALLCONV waitForFences(Renderer* pRenderer, uint32_t fenceCount, Fence** ppFences)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_waitForFences(pRenderer, fenceCount, ppFences);
}

FORGE_RENDERER_API void FORGE_CALLCONV toggleVSync(Renderer* pRenderer, SwapChain** ppSwapchain)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_toggleVSync(pRenderer, ppSwapchain);
}

FORGE_RENDERER_API hz::Format FORGE_CALLCONV getSupportedSwapchainFormat(Renderer* pRenderer, const SwapChainDesc* pDesc,
                                                                         ColorSpace colorSpace)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_getSupportedSwapchainFormat(pRenderer, pDesc, colorSpace);
}

FORGE_RENDERER_API uint32_t FORGE_CALLCONV getRecommendedSwapchainImageCount(Renderer* pRenderer, const WindowHandle* hwnd)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_getRecommendedSwapchainImageCount(pRenderer, hwnd);
}

FORGE_RENDERER_API void FORGE_CALLCONV addIndirectCommandSignature(Renderer* pRenderer, const CommandSignatureDesc* pDesc,
                                                                   CommandSignature** ppCommandSignature)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addIndirectCommandSignature(pRenderer, pDesc, ppCommandSignature);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeIndirectCommandSignature(Renderer* pRenderer, CommandSignature* pCommandSignature)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeIndirectCommandSignature(pRenderer, pCommandSignature);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdExecuteIndirect(Cmd* pCmd, CommandSignature* pCommandSignature, unsigned int maxCommandCount,
                                                          Buffer* pIndirectBuffer, uint64_t bufferOffset, Buffer* CounterBuffer,
                                                          uint64_t counterBufferOffset)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdExecuteIndirect(pCmd, pCommandSignature, maxCommandCount, pIndirectBuffer, bufferOffset, CounterBuffer, counterBufferOffset);
}

FORGE_RENDERER_API void FORGE_CALLCONV getTimestampFrequency(Queue* pQueue, double* pFrequency)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_getTimestampFrequency(pQueue, pFrequency);
}

FORGE_RENDERER_API void FORGE_CALLCONV addQueryPool(Renderer* pRenderer, const QueryPoolDesc* pDesc, QueryPool** ppQueryPool)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addQueryPool(pRenderer, pDesc, ppQueryPool);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeQueryPool(Renderer* pRenderer, QueryPool* pQueryPool)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeQueryPool(pRenderer, pQueryPool);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdBeginQuery(Cmd* pCmd, QueryPool* pQueryPool, QueryDesc* pQuery)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdBeginQuery(pCmd, pQueryPool, pQuery);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdEndQuery(Cmd* pCmd, QueryPool* pQueryPool, QueryDesc* pQuery)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdEndQuery(pCmd, pQueryPool, pQuery);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdResolveQuery(Cmd* pCmd, QueryPool* pQueryPool, uint32_t startQuery, uint32_t queryCount)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdResolveQuery(pCmd, pQueryPool, startQuery, queryCount);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdResetQuery(Cmd* pCmd, QueryPool* pQueryPool, uint32_t startQuery, uint32_t queryCount)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdResetQuery(pCmd, pQueryPool, startQuery, queryCount);
}

FORGE_RENDERER_API void FORGE_CALLCONV getQueryData(Renderer* pRenderer, QueryPool* pQueryPool, uint32_t queryIndex, QueryData* pOutData)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_getQueryData(pRenderer, pQueryPool, queryIndex, pOutData);
}

FORGE_RENDERER_API void FORGE_CALLCONV calculateMemoryStats(Renderer* pRenderer, char** ppStats)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_calculateMemoryStats(pRenderer, ppStats);
}

FORGE_RENDERER_API void FORGE_CALLCONV calculateMemoryUse(Renderer* pRenderer, uint64_t* usedBytes, uint64_t* totalAllocatedBytes)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_calculateMemoryUse(pRenderer, usedBytes, totalAllocatedBytes);
}

FORGE_RENDERER_API void FORGE_CALLCONV freeMemoryStats(Renderer* pRenderer, char* pStats)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_freeMemoryStats(pRenderer, pStats);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdBeginDebugMarker(Cmd* pCmd, float r, float g, float b, const char* Name)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdBeginDebugMarker(pCmd, r, g, b, Name);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdEndDebugMarker(Cmd* pCmd)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdEndDebugMarker(pCmd);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdAddDebugMarker(Cmd* pCmd, float r, float g, float b, const char* Name)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdAddDebugMarker(pCmd, r, g, b, Name);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdWriteMarker(Cmd* pCmd, const MarkerDesc* pDesc)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdWriteMarker(pCmd, pDesc);
}

FORGE_RENDERER_API void FORGE_CALLCONV setBufferName(Renderer* pRenderer, Buffer* pBuffer, const char* Name)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_setBufferName(pRenderer, pBuffer, Name);
}

FORGE_RENDERER_API void FORGE_CALLCONV setTextureName(Renderer* pRenderer, Texture* pTexture, const char* Name)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_setTextureName(pRenderer, pTexture, Name);
}

FORGE_RENDERER_API void FORGE_CALLCONV setRenderTargetName(Renderer* pRenderer, RenderTarget* pRenderTarget, const char* Name)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_setRenderTargetName(pRenderer, pRenderTarget, Name);
}

FORGE_RENDERER_API void FORGE_CALLCONV setPipelineName(Renderer* pRenderer, Pipeline* pPipeline, const char* Name)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_setPipelineName(pRenderer, pPipeline, Name);
}

FORGE_RENDERER_API bool FORGE_CALLCONV initRaytracing(Renderer* pRenderer, Raytracing** ppRaytracing)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    return d3d12_initRaytracing(pRenderer, ppRaytracing);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeRaytracing(Renderer* pRenderer, Raytracing* pRaytracing)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeRaytracing(pRenderer, pRaytracing);
}

FORGE_RENDERER_API void FORGE_CALLCONV addAccelerationStructure(Raytracing* pRaytracing, const AccelerationStructureDesc* pDesc,
                                                                AccelerationStructure** ppAccelerationStructure)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addAccelerationStructure(pRaytracing, pDesc, ppAccelerationStructure);
}

FORGE_RENDERER_API uint32_t FORGE_CALLCONV getAccelerationStructureSrvIndex(const AccelerationStructure* pAccelerationStructure)
{
    return d3d12_getAccelerationStructureSrvIndex(pAccelerationStructure);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeAccelerationStructure(Raytracing* pRaytracing, AccelerationStructure* pAccelerationStructure)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeAccelerationStructure(pRaytracing, pAccelerationStructure);
}

FORGE_RENDERER_API void FORGE_CALLCONV removeAccelerationStructureScratch(Raytracing*            pRaytracing,
                                                                          AccelerationStructure* pAccelerationStructure)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeAccelerationStructureScratch(pRaytracing, pAccelerationStructure);
}

FORGE_RENDERER_API void FORGE_CALLCONV cmdBuildAccelerationStructure(Cmd* pCmd, Raytracing* pRaytracing, RaytracingBuildASDesc* pDesc)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdBuildAccelerationStructure(pCmd, pRaytracing, pDesc);
}

void FORGE_CALLCONV getBufferSizeAlign(Renderer* pRenderer, const BufferDesc* pDesc, ResourceSizeAlign* pOut)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_getBufferSizeAlign(pRenderer, pDesc, pOut);
}

void FORGE_CALLCONV getTextureSizeAlign(Renderer* pRenderer, const TextureDesc* pDesc, ResourceSizeAlign* pOut)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_getTextureSizeAlign(pRenderer, pDesc, pOut);
}

uint32_t FORGE_CALLCONV setBufferStructuredSrv(Renderer* renderer, Buffer* buffer, uint32_t slot, uint32_t firstElement, uint32_t stride)
{
    return d3d12_setBufferStructuredSrv(renderer, buffer, slot, firstElement, stride);
}

void FORGE_CALLCONV addBuffer(Renderer* pRenderer, const BufferDesc* pDesc, Buffer** ppBuffer)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addBuffer(pRenderer, pDesc, ppBuffer);
}

void FORGE_CALLCONV removeBuffer(Renderer* pRenderer, Buffer* pBuffer)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeBuffer(pRenderer, pBuffer);
}

void FORGE_CALLCONV mapBuffer(Renderer* pRenderer, Buffer* pBuffer, ReadRange* pRange)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_mapBuffer(pRenderer, pBuffer, pRange);
}

void FORGE_CALLCONV unmapBuffer(Renderer* pRenderer, Buffer* pBuffer)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_unmapBuffer(pRenderer, pBuffer);
}

void FORGE_CALLCONV cmdUpdateBuffer(Cmd* pCmd, Buffer* pBuffer, uint64_t dstOffset, Buffer* pSrcBuffer, uint64_t srcOffset, uint64_t Size)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdUpdateBuffer(pCmd, pBuffer, dstOffset, pSrcBuffer, srcOffset, Size);
}

void FORGE_CALLCONV cmdCopyTexture(Cmd* pCmd, Texture* pDstTexture, Texture* pSrcTexture)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdCopyTexture(pCmd, pDstTexture, pSrcTexture);
}

void FORGE_CALLCONV cmdUpdateSubresource(Cmd* pCmd, Texture* pTexture, Buffer* pSrcBuffer, const SubresourceDataDesc* pSubresourceDesc)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdUpdateSubresource(pCmd, pTexture, pSrcBuffer, pSubresourceDesc);
}

void FORGE_CALLCONV cmdCopySubresource(Cmd* pCmd, Buffer* pDstBuffer, Texture* pTexture, const SubresourceDataDesc* pSubresourceDesc)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_cmdCopySubresource(pCmd, pDstBuffer, pTexture, pSubresourceDesc);
}

void FORGE_CALLCONV addTexture(Renderer* pRenderer, const TextureDesc* pDesc, Texture** ppTexture)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_addTexture(pRenderer, pDesc, ppTexture);
}

void FORGE_CALLCONV removeTexture(Renderer* pRenderer, Texture* pTexture)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    d3d12_removeTexture(pRenderer, pTexture);
}

static void initRendererAPI(const char* appName, const RendererDesc* pSettings, Renderer** ppRenderer, const RendererApi api)
{
    switch (api)
    {
    case RENDERER_API_D3D12:
        initD3D12RaytracingFunctions();
        initD3D12Renderer(appName, pSettings, ppRenderer);
        break;
    default:
        LOGF(LogLevel::Error, "No Renderer API defined!");
        break;
    }
}

static void exitRendererAPI(Renderer* pRenderer, const RendererApi api)
{
    switch (api)
    {
    case RENDERER_API_D3D12:
        exitD3D12Renderer(pRenderer);
        break;
    default:
        LOGF(LogLevel::Error, "No Renderer API defined!");
        break;
    }
}

static void initRendererContextAPI(const char* appName, const RendererContextDesc* pSettings, RendererContext** ppContext,
                                   const RendererApi api)
{
    switch (api)
    {
    case RENDERER_API_D3D12:
        initD3D12RendererContext(appName, pSettings, ppContext);
        break;
    default:
        LOGF(LogLevel::Error, "No Renderer API defined!");
        break;
    }
}

static void exitRendererContextAPI(RendererContext* pContext, const RendererApi api)
{
    switch (api)
    {
    case RENDERER_API_D3D12:
        exitD3D12RendererContext(pContext);
        break;
    default:
        LOGF(LogLevel::Error, "No Renderer API defined!");
        break;
    }
}

void initRendererContext(const char* appName, const RendererContextDesc* pSettings, RendererContext** ppContext)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    ASSERT(ppContext);
    ASSERT(*ppContext == NULL);

    ASSERT(pSettings);

    // no need for extendedSettings for configuring gpu, applyExtendedSettings is not called in this function
    ExtendedSettings* extendedSettings = NULL;
    addGPUConfigurationRules(extendedSettings);

    // Init requested renderer API
    if (!apiIsUnsupported(gPlatformParameters.selectedRendererApi))
    {
        initRendererContextAPI(appName, pSettings, ppContext, gPlatformParameters.selectedRendererApi);
    }
    else
    {
        LOGF(LogLevel::Warning, "Requested Graphics API has been marked as disabled and/or not supported in the Renderer's descriptor!");
        LOGF(LogLevel::Warning, "Falling back to the first available API...");
    }

    removeGPUConfigurationRules();
}

void exitRendererContext(RendererContext* pContext)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    ASSERT(pContext);

    exitRendererContextAPI(pContext, gPlatformParameters.selectedRendererApi);
}

void setupPlatformParameters(Renderer* pRenderer)
{
    PROFILER_SET_CPU_SCOPE_AUTO_VERBOSE();
    gPlatformParameters.availableGpuCount = 0;
    gPlatformParameters.selectedGpuIndex = 0;

    // Update available gpus and renderer api
    if (pRenderer != NULL)
    {
        uint32_t gpuCount = pRenderer->pContext->gpuCount;
        ASSERT(gpuCount <= MAX_MULTIPLE_GPUS);
        gPlatformParameters.selectedRendererApi = pRenderer->rendererApi;
        gPlatformParameters.availableGpuCount = gpuCount;
        gPlatformParameters.selectedGpuIndex = (uint32_t)(pRenderer->pGpu - pRenderer->pContext->gpus);
        for (uint32_t i = 0; i < gpuCount; ++i)
        {
            GPUSettings& gpuSettings = pRenderer->pContext->gpus[i].settings;
            strncpy(gPlatformParameters.ppAvailableGpuNames[i], gpuSettings.gpuVendorPreset.gpuName, MAX_GPU_VENDOR_STRING_LENGTH);
            gPlatformParameters.pAvailableGpuIds[i] = gpuSettings.gpuVendorPreset.modelId;
        }
    }
}

void initRenderer(const char* appName, const RendererDesc* pSettings, Renderer** ppRenderer)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    ASSERT(ppRenderer);
    ASSERT(*ppRenderer == NULL);

    ASSERT(pSettings);

    addGPUConfigurationRules(pSettings->pExtendedSettings);

    // Init requested renderer API
    if (!apiIsUnsupported(gPlatformParameters.selectedRendererApi))
    {
        initRendererAPI(appName, pSettings, ppRenderer, gPlatformParameters.selectedRendererApi);
    }
    else
    {
        LOGF(LogLevel::Warning, "Requested Graphics API has been marked as disabled and/or not supported in the Renderer's descriptor!");
        LOGF(LogLevel::Warning, "Falling back to the first available API...");
    }

    // Set available gpus and renderer api
    setupPlatformParameters(*ppRenderer);
    // configure the user's settings using the newly created device
    if (pSettings->pExtendedSettings && *ppRenderer)
    {
        setupExtendedSettings(pSettings->pExtendedSettings, &(*ppRenderer)->pGpu->settings);
    }

    removeGPUConfigurationRules();
}

void exitRenderer(Renderer* pRenderer)
{
    PROFILER_SET_CPU_SCOPE_AUTO();
    ASSERT(pRenderer);

    exitRendererAPI(pRenderer, pRenderer->rendererApi);
    gPlatformParameters.availableGpuCount = 0;
    gPlatformParameters.selectedGpuIndex = 0;
}

FORGE_RENDERER_API uint64_t FORGE_CALLCONV getAccelerationStructureGpuAddress(const AccelerationStructure* structure)
{
    return d3d12_getAccelerationStructureGpuAddress(structure);
}
FORGE_RENDERER_API void FORGE_CALLCONV addRaytracingPipeline(Raytracing* rt, const RaytracingPipelineDesc* desc,
                                                             RaytracingPipeline** pipeline)
{
    d3d12_addRaytracingPipeline(rt, desc, pipeline);
}
FORGE_RENDERER_API void FORGE_CALLCONV removeRaytracingPipeline(Raytracing* rt, RaytracingPipeline* pipeline)
{
    d3d12_removeRaytracingPipeline(rt, pipeline);
}
FORGE_RENDERER_API RootSignature* FORGE_CALLCONV getRaytracingPipelineRootSignature(RaytracingPipeline* pipeline)
{
    return d3d12_getRaytracingPipelineRootSignature(pipeline);
}
FORGE_RENDERER_API void FORGE_CALLCONV cmdBindRaytracingPipeline(Cmd* cmd, RaytracingPipeline* pipeline)
{
    d3d12_cmdBindRaytracingPipeline(cmd, pipeline);
}
FORGE_RENDERER_API void FORGE_CALLCONV cmdTraceRays(Cmd* cmd, RaytracingPipeline* pipeline, uint32_t Width, uint32_t Height, uint32_t Depth)
{
    d3d12_cmdTraceRays(cmd, pipeline, Width, Height, Depth);
}
