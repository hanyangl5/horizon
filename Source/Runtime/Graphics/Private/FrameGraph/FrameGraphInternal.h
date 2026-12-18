/* Copyright (c) 2026 Horizon */
#pragma once
#include "Graphics/FrameGraph.h"
#include "Graphics/RenderContext.h"
#include "Core/IContainer.h"

namespace hz
{
enum class GraphAccess : uint8_t
{
    Read,
    Write,
    Modify
};
enum class GraphKind : uint8_t
{
    Texture,
    Buffer,
    History,
    Previous,
    ImportedTexture,
    ImportedBuffer
};

struct GraphUse;
struct GraphResource
{
    GraphKind            Kind = GraphKind::Texture;
    TextureDesc          Texture;
    BufferDesc           Buffer;
    const GPUTexture*    ExternalTexture = nullptr;
    const GPUBuffer*     ExternalBuffer = nullptr;
    uint32_t             Physical = UINT32_MAX;
    uint32_t             FirstUse = UINT32_MAX;
    uint32_t             LastUse = 0;
    uint32_t             Version = 0;
    FrameGraphPassEntry* Writer = nullptr;
    GraphUse*            LastAccess = nullptr;
    bool                 Output = false;
    bool                 IsBuffer() const { return Kind == GraphKind::Buffer || Kind == GraphKind::ImportedBuffer; }
};

struct GraphUse
{
    GraphUse*            Next;
    uint32_t             Index;
    GraphAccess          Access;
    ResourceState        State = RESOURCE_STATE_UNDEFINED;
    uint32_t             Version = 0;
    FrameGraphPassEntry* Producer = nullptr;
    uint32_t             PassIndex = 0;
    GraphUse*            NextBarrier = nullptr;
    bool                 Activate = false;
};

struct GraphDependency
{
    GraphDependency*     Next;
    FrameGraphPassEntry* Producer;
};

struct FrameGraphPassEntry
{
    FrameGraphData*  Graph;
    const char*      Name;
    uint32_t         Index;
    GraphUse*        Uses = nullptr;
    GraphUse*        Barriers = nullptr;
    GraphDependency* Dependencies = nullptr;
    bool             SideEffect = false;
    bool             Live = false;
    bool             AllowAsync = false;
    bool             ManualTransitions = false;
    void (*Record)(CommandList&, const PassResources&, const void*) = nullptr;
    void*             Capture = nullptr;
    void              Declare(uint32_t Resource, GraphAccess Access, ResourceState State);
    bool              Declared(uint32_t Resource, ResourceState State = RESOURCE_STATE_UNDEFINED) const;
    const GPUTexture* Resolve(FrameGraphTexture Texture, ResourceState View) const;
    const GPUBuffer*  Resolve(FrameGraphBuffer Buffer, ResourceState View) const;
    static void       RecordPass(CommandList& Commands, const void* Data);
};

struct GraphHeap
{
    ResourceHeap* Heap = nullptr;
    uint32_t      LastPass = 0;
    uint32_t      LastFrame = 0;
    bool          Buffer = false;
};

struct PhysicalTexture
{
    TextureDesc Desc;
    GPUTexture  Texture;
    uint32_t    Heap = UINT32_MAX;
    uint32_t    LastPass = 0;
    uint32_t    LastFrame = 0;
};
struct PhysicalBuffer
{
    BufferDesc Desc;
    GPUBuffer  Buffer;
    uint32_t   Heap = UINT32_MAX;
    uint32_t   LastPass = 0;
    uint32_t   LastFrame = 0;
};
struct GraphHistory
{
    TextureDesc Desc;
    GPUTexture  Copies[2];
    uint32_t    Current = 0;
    bool        Valid = false;
    uint32_t    LastFrame = 0;
    bool        Written = false;
};

struct FrameGraphData
{
    ~FrameGraphData();
    void* Allocate(uint32_t Size);
    template<typename T>
    T& New()
    {
        static_assert(FrameGraphPass::CanStore<T>);
        return *MemPlacementNew<T>(Allocate(sizeof(T)));
    }
    uint32_t                  Import(const GPUBuffer& Buffer, bool Output);
    uint32_t                  Import(const GPUTexture& Texture, bool Output);
    const GPUTexture*         GetTexture(const GraphResource& Resource) const;
    const GPUBuffer*          GetBuffer(const GraphResource& Resource) const;
    static constexpr uint32_t MaxIdleFrames = 60;
    void                      RetireHeaps(bool All);
    uint32_t                  AcquireHeap(ResourceSizeAlign Requirements, bool Buffer, uint32_t First);
    void                      Create(PhysicalTexture& Physical, uint32_t First);
    void                      Create(PhysicalBuffer& Physical, uint32_t First);
    uint32_t                  HeapIndex(const GraphResource& Resource) const;
    void                      PlanResources();
    void                      Finish();

    RenderContext*              Context = nullptr;
    Array<GraphResource>        Resources;
    Array<uint32_t>             Imports;
    uint32_t                    ImportCount = 0;
    uint32_t                    FindImport(const void* Object);
    Array<FrameGraphPassEntry*> Passes;
    Array<PhysicalTexture>      Textures;
    Array<PhysicalBuffer>       Buffers;
    Array<GraphHistory>         Histories;
    Array<GraphHeap>            Heaps;
    FrameGraphOptions           Options;
    uint32_t                    AsyncPass = UINT32_MAX;
    uint32_t                    AsyncJoin = UINT32_MAX;
    Array<void*>                Pages;
    uint32_t                    Page = 0, Used = 0;
    uint32_t                    Width = 0, Height = 0;
    uint32_t                    Frame = 0;
    bool                        Compiled = false;
    bool                        Finished = false;
};
} // namespace hz
