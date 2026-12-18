/* Copyright (c) 2026 Horizon */
#include "FrameGraphInternal.h"
#include "../RenderContext/TextureDescs.h"
#include "Profiler/IProfiler.h"
#include <string.h>
#include "Core/IMemory.h"

namespace hz
{
FrameGraph::FrameGraph(RenderContext* Context): Data(MemNew(FrameGraphData)) { Data->Context = Context; }
FrameGraph::~FrameGraph() { MemDelete(Data); }

FrameGraphData::~FrameGraphData()
{
    Textures.Clear();
    Buffers.Clear();
    RetireHeaps(true);
    for (void* PageData : Pages)
    {
        MemDeallocate(PageData);
    }
}

// Keep addresses stable while adding passes, even when this frame needs more space than the last.
void* FrameGraphData::Allocate(uint32_t Size)
{
    constexpr uint32_t PageSize = FrameGraphPass::MaxBlockSize;
    constexpr uint32_t Alignment = FrameGraphPass::BlockAlignment;
    ASSERT(Size <= PageSize && !Compiled && !Finished);
    Size = (Size + Alignment - 1u) & ~(Alignment - 1u);
    if (Used + Size > PageSize)
    {
        ++Page;
        Used = 0;
    }
    if (Page == Pages.Size())
    {
        Pages.PushBack(MemAllocateAligned(Alignment, PageSize));
    }
    void* Storage = (uint8_t*)Pages[Page] + Used;
    Used += Size;
    return Storage;
}

// Keep resources warm across intermittent effects, but retire obsolete dimensions and disabled features.
template<typename T>
static void TrimPool(Array<T>& Pool, uint32_t Frame)
{
    for (uint32_t I = Pool.Size(); I > 0; --I)
    {
        if (Frame - Pool[I - 1].LastFrame > FrameGraphData::MaxIdleFrames)
        {
            if (I != Pool.Size())
            {
                Pool[I - 1] = std::move(Pool[Pool.Size() - 1]);
            }
            Pool.PopBack();
        }
    }
}

bool FrameGraph::Begin(uint32_t Width, uint32_t Height, bool CameraCut, FrameGraphOptions Options)
{
    if (!Width || !Height)
    {
        return false;
    }
    ++Data->Frame;
    const bool Resize = Data->Width != Width || Data->Height != Height;
    const bool ResetPool = Resize || Options.Aliasing != Data->Options.Aliasing;
    Data->Options = Options;
    if (ResetPool)
    {
        Data->Textures.Clear();
        Data->Buffers.Clear();
    }
    else
    {
        TrimPool(Data->Textures, Data->Frame);
        TrimPool(Data->Buffers, Data->Frame);
    }
    Data->RetireHeaps(ResetPool);
    TrimPool(Data->Histories, Data->Frame);
    for (GraphHistory& History : Data->Histories)
    {
        History.Written = false;
        if (Resize || CameraCut || !Data->Finished)
        {
            History.Valid = false;
        }
    }
    Data->Width = Width;
    Data->Height = Height;
    Data->Passes.Clear();
    Data->Resources.Clear();
    if (Data->ImportCount)
    {
        memset(Data->Imports.GetData(), 0, Data->Imports.Size() * sizeof(uint32_t));
        Data->ImportCount = 0;
    }
    Data->Page = Data->Used = 0;
    Data->Compiled = Data->Finished = false;
    return true;
}

FrameGraphTexture FrameGraph::CreateTexture(const FrameGraphTextureDesc& Desc)
{
    ASSERT(Data->Width && !Data->Compiled && Desc.SizeShift < 32 && bool(Desc.Width) == bool(Desc.Height));
    const bool     Storage = Desc.Usage == GraphTextureUsage::Storage;
    GraphResource& Resource = Data->Resources.EmplaceBack();
    Resource.Texture = {
        .Width = Desc.Width ? Desc.Width : TF_MAX(1u, Data->Width >> Desc.SizeShift),
        .Height = Desc.Height ? Desc.Height : TF_MAX(1u, Data->Height >> Desc.SizeShift),
        .Format = Desc.Format,
        .StartState = Storage                                  ? RESOURCE_STATE_UNORDERED_ACCESS
                      : Desc.Usage == GraphTextureUsage::Depth ? RESOURCE_STATE_DEPTH_WRITE
                                                               : RESOURCE_STATE_RENDER_TARGET,
        .Descriptors = Storage ? DescriptorType(DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE) : DESCRIPTOR_TYPE_TEXTURE,
        .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
        .GetRenderTarget = !Storage,
        .Name = Desc.Name,
    };
    return { .Index = Data->Resources.Size() - 1 };
}

FrameGraphTexture FrameGraph::CreateHistory(const FrameGraphTextureDesc& Desc)
{
    ASSERT(Desc.Name && *Desc.Name);
    const FrameGraphTexture Handle = CreateTexture(Desc);
    GraphResource&          Resource = Data->Resources[Handle.Index];
    Resource.Kind = GraphKind::History;
    uint32_t Index = 0;
    while (Index < Data->Histories.Size() && strcmp(Data->Histories[Index].Desc.Name, Desc.Name))
    {
        ++Index;
    }
    if (Index == Data->Histories.Size())
    {
        Data->Histories.EmplaceBack();
    }
    GraphHistory& History = Data->Histories[Index];
    ASSERT(History.LastFrame != Data->Frame);
    if (!SameTextureDesc(History.Desc, Resource.Texture))
    {
        History = {};
        History.Desc = Resource.Texture;
    }
    History.LastFrame = Data->Frame;
    Resource.Physical = Index;
    return Handle;
}

bool FrameGraph::HasHistory(FrameGraphTexture History) const
{
    const GraphResource& Resource = Data->Resources[History.Index];
    ASSERT(Resource.Kind == GraphKind::History);
    return Data->Histories[Resource.Physical].Valid;
}

FrameGraphTexture FrameGraph::Previous(FrameGraphTexture History)
{
    ASSERT(Data->Resources[History.Index].Kind == GraphKind::History && !Data->Compiled);
    const uint32_t Index = Data->Resources[History.Index].Physical;
    GraphResource& Resource = Data->Resources.EmplaceBack();
    Resource.Kind = GraphKind::Previous;
    Resource.Physical = Index;
    Resource.Texture = Data->Histories[Index].Desc;
    return { .Index = Data->Resources.Size() - 1 };
}

FrameGraphBuffer FrameGraph::CreateBuffer(const FrameGraphBufferDesc& Desc)
{
    ASSERT(Data->Width && !Data->Compiled && !Desc.Buffer.pInitialData);
    GraphResource& Resource = Data->Resources.EmplaceBack();
    Resource.Kind = GraphKind::Buffer;
    Resource.Buffer = Desc.Resolve(Data->Width, Data->Height);
    return { .Index = Data->Resources.Size() - 1 };
}

// A skinned draw imports three streams per instance and can consume them in multiple passes.
static const void* ImportedObject(const GraphResource& Resource)
{
    return Resource.ExternalTexture ? static_cast<const void*>(Resource.ExternalTexture) : Resource.ExternalBuffer;
}

static uint32_t ImportSlot(const Array<uint32_t>& Table, const Array<GraphResource>& Resources, const void* Object)
{
    const uint32_t Mask = Table.Size() - 1;
    uint32_t       Slot = uint32_t((uintptr_t(Object) >> 3) * 2654435761u) & Mask;
    while (Table[Slot] && ImportedObject(Resources[Table[Slot] - 1]) != Object)
    {
        Slot = (Slot + 1) & Mask;
    }
    return Slot;
}

uint32_t FrameGraphData::FindImport(const void* Object)
{
    ASSERT(!Compiled);
    if (ImportCount * 2 >= Imports.Size())
    {
        Imports.Resize(Imports.Empty() ? 64 : Imports.Size() * 2);
        memset(Imports.GetData(), 0, Imports.Size() * sizeof(uint32_t));
        for (uint32_t I = 0; I < Resources.Size(); ++I)
        {
            if (const void* Existing = ImportedObject(Resources[I]))
            {
                Imports[ImportSlot(Imports, Resources, Existing)] = I + 1;
            }
        }
    }
    uint32_t& Index = Imports[ImportSlot(Imports, Resources, Object)];
    if (!Index)
    {
        ++ImportCount;
        Resources.EmplaceBack();
        Index = Resources.Size();
    }
    return Index - 1;
}

uint32_t FrameGraphData::Import(const GPUTexture& Texture, bool Output)
{
    const uint32_t Index = FindImport(&Texture);
    GraphResource& Resource = Resources[Index];
    Resource.Kind = GraphKind::ImportedTexture;
    Resource.ExternalTexture = &Texture;
    Resource.Output |= Output;
    Resource.Texture.Width = Texture.GetWidth();
    Resource.Texture.Height = Texture.GetHeight();
    return Index;
}

uint32_t FrameGraphData::Import(const GPUBuffer& Buffer, bool Output)
{
    const uint32_t Index = FindImport(&Buffer);
    GraphResource& Resource = Resources[Index];
    Resource.Kind = GraphKind::ImportedBuffer;
    Resource.ExternalBuffer = &Buffer;
    Resource.Output |= Output;
    return Index;
}

FrameGraphTexture FrameGraph::Import(const GPUTexture& Texture, bool Output) { return { .Index = Data->Import(Texture, Output) }; }
FrameGraphBuffer  FrameGraph::Import(const GPUBuffer& Buffer, bool Output) { return { .Index = Data->Import(Buffer, Output) }; }

uint64_t FrameGraph::GetBufferSize(FrameGraphBuffer Buffer) const
{
    const GraphResource& Resource = Data->Resources[Buffer.Index];
    return Resource.ExternalBuffer ? Resource.ExternalBuffer->GetSize() : Resource.Buffer.Size;
}

DispatchGroups FrameGraph::GetDispatchGroups(FrameGraphTexture Output, uint32_t GroupWidth, uint32_t GroupHeight) const
{
    const TextureDesc& Desc = Data->Resources[Output.Index].Texture;
    ASSERT(Desc.Width && Desc.Height && GroupWidth && GroupHeight);
    return { .X = 1 + (Desc.Width - 1) / GroupWidth, .Y = 1 + (Desc.Height - 1) / GroupHeight };
}

FrameGraphPass FrameGraph::AddPass(const char* Name)
{
    ASSERT(Name && Data->Width && !Data->Compiled);
    FrameGraphPass Pass;
    Pass.Entry = &Data->New<FrameGraphPassEntry>();
    Pass.Entry->Graph = Data;
    Pass.Entry->Name = Name;
    Pass.Entry->Index = Data->Passes.Size();
    Data->Passes.PushBack(Pass.Entry);
    return Pass;
}

bool FrameGraphPass::IsLive() const { return Entry && Entry->Graph->Compiled && Entry->Live; }

void FrameGraphPass::After(FrameGraphPass Producer)
{
    if (!Producer.Entry)
    {
        return;
    }
    ASSERT(Entry->Graph == Producer.Entry->Graph && Producer.Entry->Index < Entry->Index);
    GraphDependency& Edge = Entry->Graph->New<GraphDependency>();
    Edge = { .Next = Entry->Dependencies, .Producer = Producer.Entry };
    Entry->Dependencies = &Edge;
}

void FrameGraphPass::SideEffect() { Entry->SideEffect = true; }

void* FrameGraphPass::AllocateCallback(uint32_t Size, void (*Record)(CommandList&, const PassResources&, const void*))
{
    ASSERT(!Entry->Record);
    Entry->Record = Record;
    Entry->Capture = Entry->Graph->Allocate(Size);
    return Entry->Capture;
}

void FrameGraphPassEntry::Declare(uint32_t Resource, GraphAccess Access, ResourceState State)
{
    ASSERT(Resource < Graph->Resources.Size());
    GraphUse& Use = Graph->New<GraphUse>();
    Use = { .Next = Uses, .Index = Resource, .Access = Access, .State = State };
    Uses = &Use;
    ManualTransitions |= State == RESOURCE_STATE_UNDEFINED;
}

bool FrameGraphPassEntry::Declared(uint32_t Resource, ResourceState State) const
{
    for (const GraphUse* Use = Uses; Use; Use = Use->Next)
    {
        if (Use->Index != Resource)
        {
            continue;
        }
        if (State == RESOURCE_STATE_UNDEFINED ||
            (State == RESOURCE_STATE_SHADER_RESOURCE && Use->Access == GraphAccess::Read &&
             (Use->State & RESOURCE_STATE_SHADER_RESOURCE)) ||
            (State == RESOURCE_STATE_UNORDERED_ACCESS && Use->Access != GraphAccess::Read && Use->State == RESOURCE_STATE_UNORDERED_ACCESS))
        {
            return true;
        }
    }
    return false;
}

void FrameGraphPass::Read(FrameGraphTexture Texture, ResourceState State)
{
    if (Texture.IsValid())
    {
        Entry->Declare(Texture.Index, GraphAccess::Read, State);
    }
}

void FrameGraphPass::Read(FrameGraphBuffer Buffer, ResourceState State)
{
    if (Buffer.IsValid())
    {
        Entry->Declare(Buffer.Index, GraphAccess::Read, State);
    }
}

FrameGraphTexture FrameGraphPass::Read(const GPUTexture* Texture)
{
    const FrameGraphTexture Handle = Texture ? FrameGraphTexture{ .Index = Entry->Graph->Import(*Texture, false) } : FrameGraphTexture{};
    Read(Handle);
    return Handle;
}

FrameGraphBuffer FrameGraphPass::Read(const GPUBuffer* Buffer)
{
    const FrameGraphBuffer Handle = Buffer ? FrameGraphBuffer{ .Index = Entry->Graph->Import(*Buffer, false) } : FrameGraphBuffer{};
    Read(Handle);
    return Handle;
}

void FrameGraphPass::Write(FrameGraphTexture Texture, ResourceState State) { Entry->Declare(Texture.Index, GraphAccess::Write, State); }
void FrameGraphPass::Write(FrameGraphBuffer Buffer, ResourceState State) { Entry->Declare(Buffer.Index, GraphAccess::Write, State); }
void FrameGraphPass::Modify(FrameGraphTexture Texture, ResourceState State) { Entry->Declare(Texture.Index, GraphAccess::Modify, State); }
void FrameGraphPass::Modify(FrameGraphBuffer Buffer, ResourceState State) { Entry->Declare(Buffer.Index, GraphAccess::Modify, State); }
void FrameGraphPass::AsyncCompute() { Entry->AllowAsync = true; }

const GPUTexture* FrameGraphData::GetTexture(const GraphResource& Resource) const
{
    if (Resource.ExternalTexture)
    {
        return Resource.ExternalTexture;
    }
    if (Resource.Kind == GraphKind::History || Resource.Kind == GraphKind::Previous)
    {
        const GraphHistory& History = Histories[Resource.Physical];
        return &History.Copies[History.Current ^ uint32_t(Resource.Kind == GraphKind::Previous)];
    }
    return &Textures[Resource.Physical].Texture;
}

const GPUBuffer* FrameGraphData::GetBuffer(const GraphResource& Resource) const
{
    return Resource.ExternalBuffer ? Resource.ExternalBuffer : &Buffers[Resource.Physical].Buffer;
}

const GPUTexture* FrameGraphPassEntry::Resolve(FrameGraphTexture Texture, ResourceState View) const
{
    if (!Texture.IsValid())
    {
        return nullptr;
    }
    ASSERTMSG(Declared(Texture.Index, View), "Pass '%s' did not declare texture %u for state %#x", Name, Texture.Index, uint32_t(View));
    const GraphResource& Resource = Graph->Resources[Texture.Index];
    ASSERT(!Resource.IsBuffer());
    if (View == RESOURCE_STATE_SHADER_RESOURCE && Resource.Kind == GraphKind::Previous && !Graph->Histories[Resource.Physical].Valid)
    {
        return nullptr;
    }
    return Graph->GetTexture(Resource);
}

const GPUBuffer* FrameGraphPassEntry::Resolve(FrameGraphBuffer Buffer, ResourceState View) const
{
    if (!Buffer.IsValid())
    {
        return nullptr;
    }
    ASSERTMSG(Declared(Buffer.Index, View), "Pass '%s' did not declare buffer %u for state %#x", Name, Buffer.Index, uint32_t(View));
    const GraphResource& Resource = Graph->Resources[Buffer.Index];
    ASSERT(Resource.IsBuffer());
    return Graph->GetBuffer(Resource);
}

const GPUTexture* PassResources::GetTexture(FrameGraphTexture Texture) const { return Pass.Resolve(Texture, RESOURCE_STATE_UNDEFINED); }
const GPUBuffer*  PassResources::GetBuffer(FrameGraphBuffer Buffer) const { return Pass.Resolve(Buffer, RESOURCE_STATE_UNDEFINED); }

uint32_t PassResources::GetSrv(FrameGraphTexture Texture) const
{
    const GPUTexture* Value = Pass.Resolve(Texture, RESOURCE_STATE_SHADER_RESOURCE);
    return Value && Value->IsValid() ? Value->GetSrvIndex() : UINT32_MAX;
}

uint32_t PassResources::GetSrv(FrameGraphBuffer Buffer) const
{
    const GPUBuffer* Value = Pass.Resolve(Buffer, RESOURCE_STATE_SHADER_RESOURCE);
    return Value && Value->IsValid() ? Value->GetSrvIndex() : UINT32_MAX;
}

uint32_t PassResources::GetUav(FrameGraphTexture Texture) const
{
    const GPUTexture* Value = Pass.Resolve(Texture, RESOURCE_STATE_UNORDERED_ACCESS);
    return Value && Value->IsValid() ? Value->GetUavIndex() : UINT32_MAX;
}

uint32_t PassResources::GetUav(FrameGraphBuffer Buffer) const
{
    const GPUBuffer* Value = Pass.Resolve(Buffer, RESOURCE_STATE_UNORDERED_ACCESS);
    return Value && Value->IsValid() ? Value->GetUavIndex() : UINT32_MAX;
}

void FrameGraphData::PlanResources()
{
    for (GraphResource& Resource : Resources)
    {
        Resource.LastAccess = nullptr;
    }
    uint32_t FirstKnown = 0;
    for (FrameGraphPassEntry* Pass : Passes)
    {
        if (!Pass->Live)
        {
            continue;
        }
        for (GraphUse* Use = Pass->Uses; Use; Use = Use->Next)
        {
            GraphResource& Resource = Resources[Use->Index];
            if ((Resource.Kind == GraphKind::Previous && !Histories[Resource.Physical].Valid) ||
                (Context && Use->State == RESOURCE_STATE_SHADER_RESOURCE && Resource.ExternalTexture &&
                 !Resource.ExternalTexture->IsValid()))
            {
                continue;
            }
            if (Context && Resource.IsBuffer() && (Use->State & RESOURCE_STATE_SHADER_RESOURCE) == RESOURCE_STATE_SHADER_RESOURCE)
            {
                Use->State |= GetBuffer(Resource)->ShaderReadState();
            }
            const GraphUse* Previous = Resource.LastAccess;
            if (Previous && Previous->PassIndex == Pass->Index)
            {
                continue;
            }
            Resource.LastAccess = Use;
            Use->Activate = !Previous && HeapIndex(Resource) != UINT32_MAX;
            if ((!Use->Activate && Use->State == RESOURCE_STATE_UNDEFINED) ||
                (Previous && Previous->PassIndex >= FirstKnown && Previous->State == Use->State && Use->Access == GraphAccess::Read &&
                 Previous->Access == GraphAccess::Read))
            {
                continue;
            }
            Use->NextBarrier = Pass->Barriers;
            Pass->Barriers = Use;
        }
        // A pass that handles its own transitions can leave resources in different states.
        if (Pass->ManualTransitions)
        {
            FirstKnown = Pass->Index + 1;
        }
    }
}

void FrameGraphPassEntry::RecordPass(CommandList& Commands, const void* Data)
{
    const FrameGraphPassEntry& Pass = *static_cast<const FrameGraphPassEntry*>(Data);
    Commands.BeginGpuTimestamp(Pass.Name);
    Pass.Record(Commands, PassResources(Pass), Pass.Capture);
    Commands.FlushBarriers();
    Commands.EndGpuTimestamp();
}

bool FrameGraph::Execute(CommandList& Commands)
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("ExecuteFrameGraph");
    if (!Compile())
    {
        return false;
    }
    bool Async = false;
    for (const FrameGraphPassEntry* Pass : Data->Passes)
    {
        if (!Pass->Live)
        {
            continue;
        }
        if (Async && Pass->Index == Data->AsyncJoin)
        {
            Data->Context->EndAsyncCompute(Commands);
            Async = false;
        }
        for (const GraphUse* Use = Pass->Barriers; Use; Use = Use->NextBarrier)
        {
            const GraphResource& Resource = Data->Resources[Use->Index];
            if (Resource.IsBuffer())
            {
                const GPUBuffer& Buffer = *Data->GetBuffer(Resource);
                if (Use->Activate)
                {
                    Commands.AliasingBarrier(Buffer);
                }
                if (Use->State != RESOURCE_STATE_UNDEFINED)
                {
                    Commands.Transition(Buffer, Use->State);
                }
            }
            else
            {
                const GPUTexture& Texture = *Data->GetTexture(Resource);
                if (Use->Activate)
                {
                    Commands.AliasingBarrier(Texture);
                }
                if (Use->State != RESOURCE_STATE_UNDEFINED)
                {
                    Commands.Transition(Texture, Use->State);
                }
            }
        }
        Commands.FlushBarriers();
        if (Pass->Index == Data->AsyncPass && Data->Context->BeginAsyncCompute(Commands, FrameGraphPassEntry::RecordPass, Pass))
        {
            Async = true;
            continue;
        }
        FrameGraphPassEntry::RecordPass(Commands, Pass);
    }
    if (Async)
    {
        Data->Context->EndAsyncCompute(Commands);
    }
    Data->Finish();
    return true;
}

void FrameGraphData::Finish()
{
    for (GraphHistory& History : Histories)
    {
        History.Valid = History.Written;
        if (History.Written)
        {
            History.Current ^= 1u;
        }
    }
    Finished = true;
}
} // namespace hz
