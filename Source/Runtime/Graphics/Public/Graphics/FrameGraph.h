/* Copyright (c) 2026 Horizon */
#pragma once
#include "Graphics/CommandList.h"
#include <new>

namespace hz
{
struct FrameGraphOptions
{
    bool Aliasing = false;
    bool AsyncCompute = false;
};

struct FrameGraphData;
struct FrameGraphPassEntry;

// Handles belong to one view and expire at its next Begin().
struct FrameGraphTexture
{
    uint32_t Index = UINT32_MAX;
    bool     IsValid() const { return Index != UINT32_MAX; }
};
struct FrameGraphBuffer
{
    uint32_t Index = UINT32_MAX;
    bool     IsValid() const { return Index != UINT32_MAX; }
};

enum class GraphTextureUsage : uint8_t
{
    Storage,
    Color,
    Depth
};

struct FrameGraphTextureDesc
{
    const char*       Name = nullptr;
    hz::Format        Format = hz::Format::UNDEFINED;
    GraphTextureUsage Usage = GraphTextureUsage::Storage;
    // Zero dimensions follow the viewport. A shift of one gives half resolution.
    uint32_t          Width = 0, Height = 0, SizeShift = 0;
};

struct FrameGraphBufferDesc
{
    BufferDesc Buffer = {};
    uint32_t   BytesPerPixel = 0;
    uint32_t   BytesPerTile = 0;
    uint32_t   TileSize = 1;
    BufferDesc Resolve(uint32_t Width, uint32_t Height) const;
};

struct DispatchGroups
{
    uint32_t X = 1, Y = 1, Z = 1;
};

// A non-owning view of one compiled pass. Only valid during its Execute callback.
class PassResources
{
public:
    const GPUTexture* GetTexture(FrameGraphTexture Texture) const;
    const GPUBuffer*  GetBuffer(FrameGraphBuffer Buffer) const;
    uint32_t          GetSrv(FrameGraphTexture Texture) const;
    uint32_t          GetSrv(FrameGraphBuffer Buffer) const;
    uint32_t          GetUav(FrameGraphTexture Texture) const;
    uint32_t          GetUav(FrameGraphBuffer Buffer) const;

private:
    friend struct FrameGraphPassEntry;
    explicit PassResources(const FrameGraphPassEntry& Pass): Pass(Pass) {}
    const FrameGraphPassEntry& Pass;
};

struct FrameGraphPass
{
    bool IsValid() const { return Entry != nullptr; }
    bool IsLive() const;
    // Only for ordering constraints that cannot be expressed by a resource access.
    void After(FrameGraphPass Producer);
    void SideEffect();

    // UNDEFINED delegates transitions within this pass to its command list.
    void              Read(FrameGraphTexture Texture, ResourceState State = RESOURCE_STATE_SHADER_RESOURCE);
    void              Read(FrameGraphBuffer Buffer, ResourceState State = RESOURCE_STATE_SHADER_RESOURCE);
    void              Write(FrameGraphTexture Texture, ResourceState State = RESOURCE_STATE_UNORDERED_ACCESS);
    void              Write(FrameGraphBuffer Buffer, ResourceState State = RESOURCE_STATE_UNORDERED_ACCESS);
    void              Modify(FrameGraphTexture Texture, ResourceState State = RESOURCE_STATE_UNORDERED_ACCESS);
    void              Modify(FrameGraphBuffer Buffer, ResourceState State = RESOURCE_STATE_UNORDERED_ACCESS);
    // Import an external shader input and declare a read in one step.
    FrameGraphTexture Read(const GPUTexture* Texture);
    FrameGraphBuffer  Read(const GPUBuffer* Buffer);

    // The callback may run on a worker. Declare every access and use compute-compatible commands only.
    void AsyncCompute();

    // Captures are copied into reusable graph storage. References must survive until Execute returns.
    template<typename Fn>
    void Execute(const Fn& Record)
    {
        static_assert(__is_trivially_destructible(Fn) && alignof(Fn) <= 16 && sizeof(Fn) <= MaxBlockSize);
        ::new (AllocateCallback(sizeof(Fn),
                                [](CommandList& Cmd, const PassResources& Resources, const void* Capture)
                                {
                                    const Fn& Callback = *static_cast<const Fn*>(Capture);
                                    if constexpr (requires { Callback(Cmd, Resources); })
                                    {
                                        Callback(Cmd, Resources);
                                    }
                                    else
                                    {
                                        Callback(Cmd);
                                    }
                                })) Fn(Record);
    }

private:
    friend struct FrameGraph;
    friend struct FrameGraphData;
    static constexpr uint32_t MaxBlockSize = 16384;
    FrameGraphPassEntry*      Entry = nullptr;
    void*                     AllocateCallback(uint32_t Size, void (*Record)(CommandList&, const PassResources&, const void*));
};

// One graph per view. Build in submission order every frame. GPU pools and named history survive Begin.
struct FrameGraph
{
    explicit FrameGraph(RenderContext* Context);
    ~FrameGraph();
    FrameGraph(const FrameGraph&) = delete;
    FrameGraph& operator=(const FrameGraph&) = delete;

    bool              Begin(uint32_t Width, uint32_t Height, bool CameraCut = false, FrameGraphOptions Options = {});
    FrameGraphTexture CreateTexture(const FrameGraphTextureDesc& Desc);
    FrameGraphBuffer  CreateBuffer(const FrameGraphBufferDesc& Desc);
    // Imports must survive Execute. Mark presentation and other external results as outputs.
    FrameGraphTexture Import(const GPUTexture& Texture, bool Output = false);
    FrameGraphBuffer  Import(const GPUBuffer& Buffer, bool Output = false);
    // History names are unique per view and must outlive the graph. Skipping a writer invalidates its history.
    FrameGraphTexture CreateHistory(const FrameGraphTextureDesc& Desc);
    // GetSrv returns UINT32_MAX for invalid history. GetTexture still exposes its backing for denoisers.
    FrameGraphTexture Previous(FrameGraphTexture History);
    bool              HasHistory(FrameGraphTexture History) const;

    uint64_t       GetBufferSize(FrameGraphBuffer Buffer) const;
    DispatchGroups GetDispatchGroups(FrameGraphTexture Output, uint32_t GroupWidth, uint32_t GroupHeight) const;
    FrameGraphPass AddPass(const char* Name);
    bool           Compile();
    // Writes a self-contained HTML view of the compiled passes, versions and lifetimes.
    bool           Dump(const char* Path) const;
    bool           Execute(CommandList& Commands);

private:
    friend struct FrameGraphTestAccess;
    FrameGraphData* Data;
};
} // namespace hz
