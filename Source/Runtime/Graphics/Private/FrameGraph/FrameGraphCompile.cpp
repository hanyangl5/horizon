/* Copyright (c) 2026 Horizon */

#include "FrameGraphInternal.h"
#include "../RenderContext/TextureDescs.h"

#include "Core/ILog.h"
#include "Profiler/IProfiler.h"

#include "Core/IMemory.h"

namespace hz
{
BufferDesc FrameGraphBufferDesc::Resolve(uint32_t Width, uint32_t Height) const
{
    BufferDesc Desc = Buffer;
    if (BytesPerTile)
    {
        ASSERT(!BytesPerPixel && TileSize && Width && Height);
        Desc.Size = uint64_t(1 + (Width - 1) / TileSize) * (1 + (Height - 1) / TileSize) * BytesPerTile;
        Desc.ElementCount = uint32_t(Desc.Size / (Desc.StructStride ? Desc.StructStride : sizeof(uint32_t)));
    }
    else if (BytesPerPixel)
    {
        Desc.Size = uint64_t(Width) * Height * BytesPerPixel;
        if (Desc.StructStride)
        {
            Desc.ElementCount = uint32_t(Desc.Size / Desc.StructStride);
        }
    }
    return Desc;
}

// Link each read to a specific logical version. A full overwrite never consumes its predecessor.
static void LinkVersions(FrameGraphData& Graph)
{
    for (GraphResource& Resource : Graph.Resources)
    {
        Resource.Version = 0;
        Resource.Writer = nullptr;
        Resource.FirstUse = UINT32_MAX;
        Resource.LastUse = 0;
        Resource.LastAccess = nullptr;
    }
    for (FrameGraphPassEntry* Pass : Graph.Passes)
    {
        Pass->Live = Pass->SideEffect;
        Pass->Barriers = nullptr;
        for (GraphUse* Use = Pass->Uses; Use; Use = Use->Next)
        {
            GraphResource& Resource = Graph.Resources[Use->Index];
            Use->PassIndex = Pass->Index;
            Use->Producer = Use->Access == GraphAccess::Write ? nullptr : Resource.Writer;
            Use->Version = Resource.Version;
        }
        for (GraphUse* Use = Pass->Uses; Use; Use = Use->Next)
        {
            if (Use->Access != GraphAccess::Read)
            {
                GraphResource& Resource = Graph.Resources[Use->Index];
                if (Resource.Writer != Pass)
                {
                    ++Resource.Version;
                    Resource.Writer = Pass;
                }
                Use->Version = Resource.Version;
            }
        }
    }
    for (const GraphResource& Resource : Graph.Resources)
    {
        if (Resource.Output && Resource.Writer)
        {
            Resource.Writer->Live = true;
        }
    }
}

static bool CullPasses(FrameGraphData& Graph)
{
    for (uint32_t I = Graph.Passes.Size(); I > 0; --I)
    {
        FrameGraphPassEntry& Pass = *Graph.Passes[I - 1];
        if (!Pass.Live)
        {
            continue;
        }
        if (Graph.Context && !Pass.Record)
        {
            LOGF(Error, "Frame graph pass '%s' has no Execute callback", Pass.Name);
            return false;
        }
        for (const GraphDependency* Edge = Pass.Dependencies; Edge; Edge = Edge->Next)
        {
            Edge->Producer->Live = true;
        }
        for (GraphUse* Use = Pass.Uses; Use; Use = Use->Next)
        {
            GraphResource& Resource = Graph.Resources[Use->Index];
            if (Use->Producer)
            {
                Use->Producer->Live = true;
            }
            else if (Use->Access != GraphAccess::Write && !Resource.ExternalTexture && !Resource.ExternalBuffer &&
                     Resource.Kind != GraphKind::Previous)
            {
                const char* Name = Resource.IsBuffer() ? Resource.Buffer.Name : Resource.Texture.Name;
                LOGF(Error, "Frame graph pass '%s' reads '%s' before its first write", Pass.Name, Name ? Name : "");
                return false;
            }
            if (Use->Access != GraphAccess::Read && Resource.Kind == GraphKind::Previous)
            {
                LOGF(Error, "Frame graph pass '%s' writes previous-frame history", Pass.Name);
                return false;
            }
            // Combine simultaneous reads such as depth + SRV or indirect arguments + SRV.
            GraphUse* Other = Resource.LastAccess;
            if (Other && Other->PassIndex == Pass.Index)
            {
                if (Use->Access != GraphAccess::Read || Other->Access != GraphAccess::Read ||
                    ((Other->State == RESOURCE_STATE_UNDEFINED) != (Use->State == RESOURCE_STATE_UNDEFINED)))
                {
                    LOGF(Error, "Frame graph pass '%s' has conflicting resource accesses. Use Modify for a read-write UAV", Pass.Name);
                    return false;
                }
                Other->State |= Use->State;
            }
            else
            {
                Resource.LastAccess = Use;
            }
            Resource.FirstUse = Pass.Index;
            Resource.LastUse = TF_MAX(Resource.LastUse, Pass.Index);
        }
    }
    return true;
}

// One fork/join per submission. Manual transitions and side effects bound the overlap.
static void ScheduleAsync(FrameGraphData& Graph)
{
    Graph.AsyncPass = Graph.AsyncJoin = UINT32_MAX;
    if (!Graph.Options.AsyncCompute)
    {
        return;
    }
    for (const FrameGraphPassEntry* Pass : Graph.Passes)
    {
        if (!Pass->Live || !Pass->AllowAsync || Pass->ManualTransitions || Pass->SideEffect)
        {
            continue;
        }
        uint32_t Join = Graph.Passes.Size();
        bool     Overlap = false;
        for (uint32_t I = Pass->Index + 1; I < Graph.Passes.Size(); ++I)
        {
            const FrameGraphPassEntry* Other = Graph.Passes[I];
            if (!Other->Live)
            {
                continue;
            }
            bool Wait = Other->ManualTransitions || Other->SideEffect;
            for (const GraphDependency* Edge = Other->Dependencies; Edge && !Wait; Edge = Edge->Next)
            {
                Wait = Edge->Producer == Pass;
            }
            for (const GraphUse* A = Pass->Uses; A && !Wait; A = A->Next)
            {
                for (const GraphUse* B = Other->Uses; B; B = B->Next)
                {
                    if (A->Index == B->Index)
                    {
                        Wait = true;
                        break;
                    }
                }
            }
            if (Wait)
            {
                Join = I;
                break;
            }
            Overlap = true;
        }
        if (Overlap)
        {
            Graph.AsyncPass = Pass->Index;
            Graph.AsyncJoin = Join;
            for (const GraphUse* Use = Pass->Uses; Use; Use = Use->Next)
            {
                GraphResource& Resource = Graph.Resources[Use->Index];
                Resource.LastUse = TF_MAX(Resource.LastUse, Join - 1);
            }
            return;
        }
    }
}

static bool SamePoolDesc(const TextureDesc& A, const TextureDesc& B) { return SameTextureDesc(A, B); }
static bool SamePoolDesc(const BufferDesc& A, const BufferDesc& B)
{
    return A.Size == B.Size && A.ElementCount == B.ElementCount && A.StructStride == B.StructStride && A.usage == B.usage &&
           A.StartState == B.StartState && A.Descriptors == B.Descriptors && A.Flags == B.Flags;
}

// First use is a full write. Do not reuse anything that this same pass still reads.
template<typename Physical, typename Desc>
static uint32_t AcquirePhysical(FrameGraphData& Graph, Array<Physical>& Pool, const Desc& Description, uint32_t First, uint32_t Last)
{
    uint32_t Index = 0;
    for (; Index < Pool.Size(); ++Index)
    {
        const uint32_t Heap = Pool[Index].Heap;
        if (Heap != UINT32_MAX && Graph.Heaps[Heap].LastFrame == Graph.Frame && Graph.Heaps[Heap].LastPass >= First)
        {
            continue;
        }
        if ((Pool[Index].LastFrame != Graph.Frame || Pool[Index].LastPass < First) && SamePoolDesc(Pool[Index].Desc, Description))
        {
            break;
        }
    }
    if (Index == Pool.Size())
    {
        Pool.EmplaceBack().Desc = Description;
    }
    if (Graph.Context && Pool[Index].LastFrame == 0)
    {
        Graph.Create(Pool[Index], First);
    }
    if (Pool[Index].Heap != UINT32_MAX)
    {
        GraphHeap& Heap = Graph.Heaps[Pool[Index].Heap];
        Heap.LastFrame = Graph.Frame;
        Heap.LastPass = Last;
    }
    Pool[Index].LastFrame = Graph.Frame;
    Pool[Index].LastPass = Last;
    return Index;
}

static void AllocateResources(FrameGraphData& Graph)
{
    for (const FrameGraphPassEntry* Pass : Graph.Passes)
    {
        if (!Pass->Live)
        {
            continue;
        }
        for (const GraphUse* Use = Pass->Uses; Use; Use = Use->Next)
        {
            GraphResource& Resource = Graph.Resources[Use->Index];
            if (Resource.Kind == GraphKind::History || Resource.Kind == GraphKind::Previous)
            {
                GraphHistory& History = Graph.Histories[Resource.Physical];
                History.Written |= Use->Access != GraphAccess::Read;
                if (Graph.Context && !History.Copies[0].IsValid())
                {
                    for (GPUTexture& Copy : History.Copies)
                    {
                        Copy = Graph.Context->CreateTexture(History.Desc);
                    }
                }
            }
            else if (Resource.Physical == UINT32_MAX && Resource.Kind == GraphKind::Texture)
            {
                Resource.Physical = AcquirePhysical(Graph, Graph.Textures, Resource.Texture, Pass->Index, Resource.LastUse);
            }
            else if (Resource.Physical == UINT32_MAX && Resource.Kind == GraphKind::Buffer)
            {
                Resource.Physical = AcquirePhysical(Graph, Graph.Buffers, Resource.Buffer, Pass->Index, Resource.LastUse);
            }
        }
    }
}

bool FrameGraph::Compile()
{
    PROFILER_SET_CPU_SCOPE_AUTO_NAMED("CompileFrameGraph");
    if (!Data->Width || Data->Finished)
    {
        return false;
    }
    if (Data->Compiled)
    {
        return true;
    }
    LinkVersions(*Data);
    if (!CullPasses(*Data))
    {
        return false;
    }
    ScheduleAsync(*Data);
    AllocateResources(*Data);
    Data->PlanResources();
    Data->Compiled = true;
    return true;
}
} // namespace hz
