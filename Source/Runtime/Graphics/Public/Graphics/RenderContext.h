/* Copyright (c) 2026 Horizon */
#pragma once

#include "Graphics/CommandList.h"

namespace slang
{
struct IGlobalSession;
}

namespace hz
{
enum OutputMode : uint32_t
{
    OUTPUT_MODE_SDR = 0,
    OUTPUT_MODE_HDR10,
    OUTPUT_MODE_SCRGB,
};

struct ContextDesc
{
    const char*  pAppName;
    WindowHandle windowHandle;
    uint32_t     Width;
    uint32_t     Height;
    uint32_t     imageCount;
    hz::Format   colorFormat;
    ColorSpace   colorSpace;
    HDRMetadata  hdrMetadata;
    bool         enableHDR = false;
    bool         enableVSync;
    bool         enableGpuValidation;
    bool         enableGpuProfiler;
    // Persists the driver pipeline cache between runs; only apps that map DirectoryShaderBinaries should enable it.
    bool         enablePipelineCache = false;
};

struct SubmitHandle
{
    uint64_t id = 0;
    uint32_t commandIndex = 0;
    bool     IsValid() const { return id != 0; }
};

class RenderContext
{
public:
    RenderContext(const ContextDesc&);
    ~RenderContext();
    RenderContext(const RenderContext&) = delete;
    RenderContext& operator=(const RenderContext&) = delete;
    bool           IsValid() const { return ready; }

    void WaitIdle();
    // Persists the driver-owned pipeline cache; call once the startup pipelines exist.
    void SavePipelineCache();

    bool                  Resize(uint32_t Width, uint32_t Height);
    bool                  SetVSync(bool enabled);
    CommandList&          AcquireCommandList();
    // A successful fork records on a compute worker until EndAsyncCompute. Otherwise record on Graphics.
    bool                  BeginAsyncCompute(CommandList& Graphics, void (*Record)(CommandList&, const void*), const void* Data);
    void                  EndAsyncCompute(CommandList& Graphics);
    SubmitHandle          Submit(CommandList&, const GPUTexture* pPresent = nullptr);
    void                  Wait(SubmitHandle);
    bool                  IsComplete(SubmitHandle) const;
    uint32_t              GetWidth() const;
    uint32_t              GetHeight() const;
    hz::Format            GetColorFormat() const;
    bool                  IsHDREnabled() const;
    OutputMode            GetOutputMode() const;
    const HDRDisplayInfo& GetHDRDisplayInfo() const;
    const HDRMetadata&    GetHDRMetadata() const;
    const GPUTexture&     GetCurrentBackbuffer();
    bool                  IsSuspended() const;

    bool                     SupportsRayTracing() const;
    GPUAccelerationStructure CreateAccelerationStructure(const AccelerationStructureDesc&);
    GPURayTracingPipeline    CreateRayTracingPipeline(const RayTracingPipelineDesc&);
    ResourceSizeAlign        GetAllocationInfo(const BufferDesc&) const;
    ResourceSizeAlign        GetAllocationInfo(const TextureDesc&) const;
    ResourceHeap*            CreateHeap(const ResourceHeapDesc&);
    void                     DeferRelease(ResourceHeap* Heap);
    GPUBuffer                CreateBuffer(const BufferDesc&, ResourcePlacement* Placement = nullptr);
    GPUTexture               CreateTexture(const TextureDesc&, ResourcePlacement* Placement = nullptr);
    // Pooled per-frame target, or null when every matching slot is still in use. The pool keeps the
    // Handle alive between frames, so its resource state survives; ReleaseTransient parks it again.
    GPUTexture*              AcquireTransient(const TextureDesc&);
    void                     ReleaseTransient(GPUTexture* pTexture);
    // Destroys parked targets, for example when the render Size changes and their Descriptors no longer
    // match. Call after waiting for the GPU; targets still in use are kept.
    void                     PurgeTransients();
    GPUTexture               LoadTexture(ResourceDirectory, const char* pFileName, TextureCreationFlags = TEXTURE_CREATION_FLAG_NONE);
    GPUSampler               CreateSampler(const SamplerDesc& = {});
    GPUPipeline              CreateGraphicsPipeline(const GraphicsPipelineDesc&);
    GPUPipeline              CreateComputePipeline(const ComputePipelineDesc&);
    bool                     GetGpuAddress(const GPUBuffer&, uint64_t* pAddress) const;
    bool                     UpdateBuffer(const GPUBuffer&, uint64_t offset, const void* Data, uint64_t Size);
    // Destroys the buffer once the open command list and all earlier submissions complete.
    void                     DeferRelease(GPUBuffer&& buffer);
    // Identifies the open command list, or the latest submission when none is open.
    uint64_t                 GetResourceUseId() const;
    bool                     IsResourceUseComplete(uint64_t useId) const;

private:
    enum class ResourceType
    {
        Buffer,
        Texture,
        RenderTarget,
        Sampler,
        Shader,
        Pipeline,
        AccelerationStructure,
        RayTracingPipeline,
        Heap
    };
    struct DeferredResource
    {
        void*        resource = nullptr;
        void*        secondary = nullptr;
        void*        tertiary = nullptr;
        uint64_t     useId = 0;
        ResourceType Type = ResourceType::Buffer;
    };
    void DeferResource(ResourceType Type, void* resource, void* secondary = nullptr, void* tertiary = nullptr);
    void ReleaseAccelerationStructure(AccelerationStructureData*);
    void DestroyAccelerationStructure(AccelerationStructureData*);
    void ReleaseTransientSlots();

    struct CommandResources
    {
        CmdPool*    pCmdPool = nullptr;
        Cmd*        pCmd = nullptr;
        Fence*      pFence = nullptr;
        Semaphore*  pSemaphore = nullptr;
        CommandList commands = {};
        AsyncComputeBatch* Async = nullptr;
        uint64_t    submitId = 0;
    };

    // A parked target keeps its Handle so resource state and descriptor indices stay valid between frames.
    struct TransientSlot
    {
        GPUTexture  texture;
        TextureDesc desc = {};
        uint64_t    useId = 0;
        bool        inUse = false;
        bool        used = false;
    };

    bool     InitDevice();
    bool     CreateSwapChain();
    void     DestroySwapChain();
    void     DestroyDevice(bool waitForGpu);
    void     SubmitAsync(CommandResources& Resources, QueueSubmitDesc& SubmitDesc);
    void     DestroyAsync();
    Queue*   ComputeQueue = nullptr;
    void*    ComputeWorker = nullptr;
    void     Cleanup();
    void     CollectDeferredResources();
    uint64_t GetPendingUseId() const;
    Shader*  CreateShader(const ShaderDesc&);
    Shader*  CreateSlangShader(const ShaderSrcDesc&);
    bool     InitPipelineCache();

    CommandList::DeviceObjects CommandObjects;
    PipelineCache* pPipelineCache = nullptr;

    ContextDesc               desc = {};
    HDRDisplayInfo            hdrDisplayInfo = {};
    HDRMetadata               hdrMetadata = {};
    OutputMode                outputMode = OUTPUT_MODE_SDR;
    RendererContext*          pRendererContext = nullptr;
    Renderer*                 pRenderer = nullptr;
    Queue*                    pGraphicsQueue = nullptr;
    SwapChain*                pSwapChain = nullptr;
    // TODO: Use a dynamic array for command resources to support more than 32 command lists if needed
    static constexpr uint32_t maxCommandLists = 16;
    CommandResources          commandResources[maxCommandLists] = {};
    Semaphore*                pImageAcquiredSemaphore = nullptr;
    GPUTexture                backbuffers[MAX_SWAPCHAIN_IMAGES] = {};
    DeferredResource*         deferredResources = nullptr;
    uint64_t                  gpuProfilerToken = UINT64_MAX;
    uint64_t                  nextSubmitId = 1;
    uint64_t                  completedSubmitId = 0;
    uint32_t                  nextCommandIndex = 0;
    static constexpr uint32_t transientCapacity = 64;
    TransientSlot             transientSlots[transientCapacity] = {};
    uint32_t                  swapchainImageIndex = 0;
    char                      appName[128] = {};
    bool                      resourceLoaderInitialized = false;
    bool                      profilerInitialized = false;
    bool                      imageAcquired = false;
    bool                      imageAcquireWaitPending = false;
    bool                      suspended = false;
    bool                      ready = false;
    uint32_t                  resourceCount = 0;
    friend class FrameUploadBuffer;
    friend class GPUBuffer;
    friend class GPUTexture;
    friend class GPUSampler;
    friend class GPUShader;
    friend class GPUPipeline;
    friend class GPUAccelerationStructure;
    friend class GPURayTracingPipeline;
    friend class AccelerationStructureData;
};

} // namespace hz
