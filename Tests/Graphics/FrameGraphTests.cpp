#include <gtest/gtest.h>
#include <filesystem>
#include <fstream>

#include "Graphics/FrameGraph.h"
#include "FrameGraph/FrameGraphInternal.h"
#if defined(_WINDOWS)
#include <d3d12sdklayers.h>
#endif

#define IMEMORY_FROM_HEADER
#include "Core/IMemory.h"

namespace hz
{
struct FrameGraphTestAccess
{
    static FrameGraphData& Get(FrameGraph& Graph) { return *Graph.Data; }
};
} // namespace hz

// Compile without a device to inspect culling, lifetimes and history independently of the backend.
class FrameGraphTest: public ::testing::Test
{
protected:
    void SetUp() override
    {
        ASSERT_TRUE(InitMemoryAlloc(nullptr));
        Graph = MemNew(hz::FrameGraph, nullptr);
        ASSERT_TRUE(Graph->Begin(64, 32));
    }
    void TearDown() override
    {
        MemDelete(Graph);
        ExitMemoryAlloc();
    }
    hz::FrameGraphData&   Data() { return hz::FrameGraphTestAccess::Get(*Graph); }
    hz::FrameGraphTexture Texture(hz::Format Format = hz::Format::R8G8B8A8_UNORM)
    {
        return Graph->CreateTexture({ .Name = "Transient", .Format = Format });
    }
    hz::FrameGraphPass Blit(const char* Name, hz::FrameGraphTexture Input, hz::FrameGraphTexture Output)
    {
        hz::FrameGraphPass Pass = Graph->AddPass(Name);
        Pass.Read(Input);
        Pass.Write(Output);
        return Pass;
    }
    uint32_t        Physical(hz::FrameGraphTexture Texture) { return Data().Resources[Texture.Index].Physical; }
    hz::FrameGraph* Graph = nullptr;
    hz::GPUTexture  Target;
};

TEST_F(FrameGraphTest, CullsUnusedAndOverwrittenProducersAndKeepsExplicitEdges)
{
    const hz::FrameGraphTexture Color = Texture(), Unused = Texture();
    const hz::FrameGraphPass    Lost = Blit("Lost", {}, Color);
    const hz::FrameGraphPass    Cull = Graph->AddPass("Cull");
    hz::FrameGraphPass          Scene = Blit("Scene", {}, Color);
    Scene.After(Cull);
    hz::FrameGraphPass Debug = Blit("Debug", {}, Unused);
    hz::FrameGraphPass Stats = Graph->AddPass("Stats");
    Stats.SideEffect();
    hz::FrameGraphPass Overlay = Graph->AddPass("Overlay");
    Overlay.Modify(Color);
    const hz::FrameGraphTexture Output = Graph->Import(Target);
    EXPECT_EQ(Graph->Import(Target, true).Index, Output.Index);
    const hz::FrameGraphPass Present = Blit("Present", Color, Output);
    ASSERT_TRUE(Graph->Compile());
    EXPECT_FALSE(Lost.IsLive());
    EXPECT_TRUE(Cull.IsLive());
    EXPECT_TRUE(Scene.IsLive());
    EXPECT_FALSE(Debug.IsLive());
    EXPECT_EQ(Physical(Unused), UINT32_MAX);
    EXPECT_TRUE(Stats.IsLive());
    EXPECT_TRUE(Overlay.IsLive());
    EXPECT_TRUE(Present.IsLive());
}

TEST_F(FrameGraphTest, ConditionalInputCullsUnusedChain)
{
    for (bool Enabled : { true, false })
    {
        ASSERT_TRUE(Graph->Begin(64, 32));
        const hz::FrameGraphTexture AO = Texture(), Blur = Texture();
        const hz::FrameGraphPass    Trace = Blit("AO", {}, AO);
        const hz::FrameGraphPass    Filter = Blit("Blur", AO, Blur);
        hz::FrameGraphPass          Lighting = Graph->AddPass("Lighting");
        Lighting.Read(Enabled ? Blur : hz::FrameGraphTexture{});
        Lighting.Write(Graph->Import(Target, true));
        ASSERT_TRUE(Graph->Compile());
        EXPECT_EQ(Trace.IsLive(), Enabled);
        EXPECT_EQ(Filter.IsLive(), Enabled);
        EXPECT_TRUE(Lighting.IsLive());
        EXPECT_EQ(Physical(Blur) != UINT32_MAX, Enabled);
    }
}

TEST_F(FrameGraphTest, RejectsMissingProducersAndWritesToPreviousHistory)
{
    Blit("Read before write", Texture(), Graph->Import(Target, true));
    EXPECT_FALSE(Graph->Compile());
    ASSERT_TRUE(Graph->Begin(64, 32));
    const hz::FrameGraphTexture History = Graph->CreateHistory({ .Name = "TAA", .Format = hz::Format::R8_UNORM });
    Blit("Overwrite previous", {}, Graph->Previous(History)).SideEffect();
    EXPECT_FALSE(Graph->Compile());
    ASSERT_TRUE(Graph->Begin(64, 32));
    hz::FrameGraphPass Pass = Graph->AddPass("Uninitialized modify");
    Pass.Modify(Graph->CreateBuffer({ .Buffer = { .Size = 16 } }));
    Pass.SideEffect();
    EXPECT_FALSE(Graph->Compile());
}

TEST_F(FrameGraphTest, NamedHistoryFollowsWritersAcrossGraphChangesAndCameraCuts)
{
    const hz::FrameGraphTextureDesc Desc = { .Name = "Temporal", .Format = hz::Format::R16G16B16A16_SFLOAT };
    for (uint32_t Frame = 0; Frame < 8; ++Frame)
    {
        ASSERT_TRUE(Graph->Begin(Frame < 6 ? 64 : 128, 32, Frame == 4));
        if (Frame & 1)
        {
            Texture();
        }
        if (Frame != 2)
        {
            const hz::FrameGraphTexture History = Graph->CreateHistory(Desc);
            EXPECT_EQ(Graph->HasHistory(History), Frame == 1 || Frame == 5 || Frame == 7);
            const hz::FrameGraphTexture Previous = Graph->Previous(History);
            const hz::FrameGraphPass    Temporal = Blit("Temporal", Previous, History);
            Blit("Present", Frame == 7 ? Previous : History, Graph->Import(Target, true));
            ASSERT_TRUE(Graph->Compile());
            EXPECT_EQ(Temporal.IsLive(), Frame != 7);
        }
        ASSERT_TRUE(Graph->Compile());
        Data().Finish();
    }
    ASSERT_TRUE(Graph->Begin(128, 32));
    EXPECT_FALSE(Graph->HasHistory(Graph->CreateHistory(Desc)));
}

TEST_F(FrameGraphTest, ReusesOnlyDisjointMatchingTexturesAndBuffers)
{
    const hz::FrameGraphTexture A = Texture(), B = Texture(), C = Texture(), D = Texture(hz::Format::R8_UNORM);
    Blit("A", {}, A);
    Blit("B", A, B);
    Blit("C", B, C);
    Blit("D", C, D);
    Blit("Present", D, Graph->Import(Target, true));
    const hz::FrameGraphBufferDesc Desc = { .Buffer = { .Size = 32 } };
    const hz::FrameGraphBuffer     First = Graph->CreateBuffer(Desc), Second = Graph->CreateBuffer(Desc), Third = Graph->CreateBuffer(Desc);
    hz::FrameGraphPass             Write = Graph->AddPass("Write");
    Write.Write(First);
    hz::FrameGraphPass Copy = Graph->AddPass("Copy");
    Copy.Read(First);
    Copy.Write(Second);
    hz::FrameGraphPass Consume = Graph->AddPass("Consume");
    Consume.Read(Second);
    Consume.Write(Third);
    Consume.SideEffect();
    ASSERT_TRUE(Graph->Compile());
    EXPECT_NE(Physical(A), Physical(B));
    EXPECT_EQ(Physical(A), Physical(C));
    EXPECT_NE(Physical(D), Physical(B));
    EXPECT_EQ(Data().Textures.Size(), 3u);
    EXPECT_NE(Data().Resources[First.Index].Physical, Data().Resources[Second.Index].Physical);
    EXPECT_EQ(Data().Resources[First.Index].Physical, Data().Resources[Third.Index].Physical);
}

TEST_F(FrameGraphTest, RetiresIdlePoolEntriesAndPreservesActiveHistory)
{
    const hz::FrameGraphTextureDesc Active = { .Name = "Active", .Format = hz::Format::R8_UNORM };
    const hz::FrameGraphTextureDesc Idle = { .Name = "Idle", .Format = hz::Format::R8_UNORM };
    for (uint32_t Frame = 0; Frame < 90; ++Frame)
    {
        ASSERT_TRUE(Graph->Begin(32, 32));
        if (!Frame)
        {
            Blit("Idle", {}, Graph->CreateHistory(Idle)).SideEffect();
            Blit("Debug", {}, Texture()).SideEffect();
        }
        const hz::FrameGraphTexture History = Graph->CreateHistory(Active);
        EXPECT_EQ(Graph->HasHistory(History), Frame > 0);
        Blit("Active", Graph->Previous(History), History).SideEffect();
        const hz::FrameGraphBuffer Scratch = Graph->CreateBuffer({ .Buffer = { .Size = 4u * (Frame + 1) } });
        hz::FrameGraphPass         Pass = Graph->AddPass("Variable size");
        Pass.Write(Scratch);
        Pass.SideEffect();
        ASSERT_TRUE(Graph->Compile());
        Data().Finish();
    }
    EXPECT_EQ(Data().Histories.Size(), 1u);
    EXPECT_TRUE(Data().Textures.Empty());
    EXPECT_LT(Data().Buffers.Size(), 90u);
}

TEST_F(FrameGraphTest, ResolvesViewportRelativeAndFixedSizes)
{
    ASSERT_FALSE(Graph->Begin(0, 1));
    ASSERT_TRUE(Graph->Begin(4, 3));
    const hz::FrameGraphTexture Tiny = Graph->CreateTexture({ .Name = "Tiny", .Format = hz::Format::R8_UNORM, .SizeShift = 3 });
    const hz::FrameGraphTexture Fixed = Graph->CreateTexture({ .Name = "Fixed", .Format = hz::Format::R8_UNORM, .Width = 16, .Height = 9 });
    EXPECT_EQ(Graph->GetDispatchGroups(Tiny, 1, 1).X, 1u);
    EXPECT_EQ(Graph->GetDispatchGroups(Tiny, 1, 1).Y, 1u);
    EXPECT_EQ(Graph->GetDispatchGroups(Fixed, 8, 8).X, 2u);
    EXPECT_EQ(Graph->GetDispatchGroups(Fixed, 8, 8).Y, 2u);
    const hz::FrameGraphBuffer Nodes = Graph->CreateBuffer({ .BytesPerPixel = 16 });
    const hz::FrameGraphBuffer Tiles = Graph->CreateBuffer({ .BytesPerTile = 32, .TileSize = 2 });
    EXPECT_EQ(Data().Resources[Nodes.Index].Buffer.Size, 4u * 3u * 16u);
    EXPECT_EQ(Data().Resources[Tiles.Index].Buffer.Size, 2u * 2u * 32u);
}

TEST_F(FrameGraphTest, LinksVersionsAndPlansOnlyNecessaryBarriers)
{
    const hz::FrameGraphBuffer Count = Graph->CreateBuffer({ .Buffer = { .Size = 16 } });
    hz::FrameGraphPass         Reset = Graph->AddPass("Reset");
    Reset.Write(Count);
    hz::FrameGraphPass Build = Graph->AddPass("Append");
    Build.Modify(Count);
    hz::FrameGraphPass Draw = Graph->AddPass("Draw");
    Draw.Read(Count, RESOURCE_STATE_INDIRECT_ARGUMENT);
    Draw.SideEffect();
    hz::FrameGraphPass Shadow = Graph->AddPass("Shadow");
    Shadow.Read(Count, RESOURCE_STATE_INDIRECT_ARGUMENT);
    Shadow.SideEffect();
    ASSERT_TRUE(Graph->Compile());
    EXPECT_TRUE(Reset.IsLive());
    EXPECT_TRUE(Build.IsLive());
    EXPECT_EQ(Data().Resources[Count.Index].Version, 2u);
    EXPECT_EQ(Data().Passes[1]->Uses->Producer, Data().Passes[0]);
    EXPECT_EQ(Data().Passes[2]->Uses->Producer, Data().Passes[1]);
    ASSERT_NE(Data().Passes[1]->Barriers, nullptr);
    EXPECT_EQ(Data().Passes[1]->Barriers->State, RESOURCE_STATE_UNORDERED_ACCESS);
    ASSERT_NE(Data().Passes[2]->Barriers, nullptr);
    EXPECT_EQ(Data().Passes[2]->Barriers->State, RESOURCE_STATE_INDIRECT_ARGUMENT);
    EXPECT_EQ(Data().Passes[3]->Barriers, nullptr);
}

TEST_F(FrameGraphTest, ValidatesViewsAgainstTheDeclaringPass)
{
    const hz::FrameGraphTexture Input = Texture(), Output = Texture();
    Graph->AddPass("Initialize").Write(Input);
    Blit("Filter", Input, Output);
    Graph->AddPass("Accumulate").Modify(Output);
    hz::FrameGraphPass Copy = Graph->AddPass("Copy");
    Copy.Read(Output, RESOURCE_STATE_COPY_SOURCE);
    Copy.SideEffect();
    ASSERT_TRUE(Graph->Compile());

    const hz::FrameGraphPassEntry& Filter = *Data().Passes[1];
    EXPECT_TRUE(Filter.Declared(Input.Index, RESOURCE_STATE_SHADER_RESOURCE));
    EXPECT_FALSE(Filter.Declared(Input.Index, RESOURCE_STATE_UNORDERED_ACCESS));
    EXPECT_TRUE(Filter.Declared(Output.Index, RESOURCE_STATE_UNORDERED_ACCESS));
    EXPECT_FALSE(Filter.Declared(Output.Index, RESOURCE_STATE_SHADER_RESOURCE));
    EXPECT_TRUE(Data().Passes[2]->Declared(Output.Index, RESOURCE_STATE_UNORDERED_ACCESS));
    EXPECT_FALSE(Data().Passes[2]->Declared(Input.Index));
    EXPECT_TRUE(Data().Passes[3]->Declared(Output.Index));
    EXPECT_FALSE(Data().Passes[3]->Declared(Output.Index, RESOURCE_STATE_SHADER_RESOURCE));
}

TEST_F(FrameGraphTest, RejectsConflictingAccessAndKeepsReadOnlyDepthOnOneVersion)
{
    const hz::FrameGraphBuffer Count = Graph->CreateBuffer({ .Buffer = { .Size = 16 } });
    hz::FrameGraphPass         Pass = Graph->AddPass("Conflict");
    Pass.Write(Count);
    Pass.Read(Count);
    Pass.SideEffect();
    EXPECT_FALSE(Graph->Compile());
    ASSERT_TRUE(Graph->Begin(32, 32));
    const hz::FrameGraphTexture Depth =
        Graph->CreateTexture({ .Name = "Depth", .Format = hz::Format::D16_UNORM, .Usage = hz::GraphTextureUsage::Depth });
    hz::FrameGraphPass Geometry = Graph->AddPass("Geometry");
    Geometry.Write(Depth, RESOURCE_STATE_DEPTH_WRITE);
    hz::FrameGraphPass Sky = Graph->AddPass("Skybox");
    Sky.Read(Depth, RESOURCE_STATE_DEPTH_READ);
    Sky.SideEffect();
    ASSERT_TRUE(Graph->Compile());
    EXPECT_TRUE(Geometry.IsLive());
    EXPECT_EQ(Data().Resources[Depth.Index].Version, 1u);
    EXPECT_EQ(Data().Passes[1]->Barriers->State, RESOURCE_STATE_DEPTH_READ);
}

TEST_F(FrameGraphTest, CombinesSampledDepthAndReadOnlyAttachment)
{
    const hz::FrameGraphTexture Depth =
        Graph->CreateTexture({ .Name = "Depth", .Format = hz::Format::D16_UNORM, .Usage = hz::GraphTextureUsage::Depth });
    hz::FrameGraphPass Geometry = Graph->AddPass("Geometry");
    Geometry.Write(Depth, RESOURCE_STATE_DEPTH_WRITE);
    hz::FrameGraphPass Draw = Graph->AddPass("Draw");
    Draw.Read(Depth);
    Draw.Read(Depth, RESOURCE_STATE_DEPTH_READ);
    Draw.SideEffect();
    ASSERT_TRUE(Graph->Compile());
    const hz::GraphUse* Barrier = Data().Passes[1]->Barriers;
    ASSERT_NE(Barrier, nullptr);
    EXPECT_EQ(Barrier->State, RESOURCE_STATE_SHADER_RESOURCE | RESOURCE_STATE_DEPTH_READ);
    EXPECT_EQ(Barrier->NextBarrier, nullptr);
}

TEST_F(FrameGraphTest, ManualCommandsPreventOverlapAndReconcileSubsequentReads)
{
    ASSERT_TRUE(Graph->Begin(32, 32, false, { .AsyncCompute = true }));
    const hz::FrameGraphBuffer Input = Graph->CreateBuffer({ .Buffer = { .Size = 16 } });
    Graph->AddPass("Produce").Write(Input);
    hz::FrameGraphPass First = Graph->AddPass("Read");
    First.Read(Input);
    First.SideEffect();
    hz::FrameGraphPass Manual = Graph->AddPass("Manual");
    Manual.Read(Input, RESOURCE_STATE_UNDEFINED);
    Manual.AsyncCompute();
    Blit("Independent", {}, Graph->Import(Target, true));
    hz::FrameGraphPass Last = Graph->AddPass("Read again");
    Last.Read(Input);
    Last.After(Manual);
    Last.SideEffect();
    ASSERT_TRUE(Graph->Compile());
    EXPECT_EQ(Data().AsyncPass, UINT32_MAX);
    EXPECT_EQ(Data().Passes[2]->Barriers, nullptr);
    ASSERT_NE(Data().Passes[4]->Barriers, nullptr);
    EXPECT_EQ(Data().Passes[4]->Barriers->State, RESOURCE_STATE_SHADER_RESOURCE);
}

TEST_F(FrameGraphTest, DumpsEscapedPassNamesDependenciesAndLifetimes)
{
    const hz::FrameGraphTexture Scene = Texture();
    Blit("Producer <main> & scene", {}, Scene);
    Blit("Discard", {}, Texture());
    Blit("Display", Scene, Graph->Import(Target, true));
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "HorizonFrameGraphDumpTest.html";
    ASSERT_FALSE(Graph->Dump(path.string().c_str()));
    ASSERT_TRUE(Graph->Compile());
    ASSERT_TRUE(Graph->Dump(path.string().c_str()));
    std::ifstream     file(path);
    const std::string html((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    EXPECT_NE(html.find("Producer &lt;main&gt; &amp; scene"), std::string::npos);
    EXPECT_NE(html.find("Resource lifetimes"), std::string::npos);
    EXPECT_NE(html.find("Transient v1"), std::string::npos);
    EXPECT_NE(html.find("1 culled"), std::string::npos);
    EXPECT_NE(html.find("href=#p0"), std::string::npos);
    file.close();
    std::filesystem::remove(path);
}

TEST_F(FrameGraphTest, AsyncDispatchExtendsInputsAndStopsAtDependencies)
{
    ASSERT_TRUE(Graph->Begin(32, 32, false, { .AsyncCompute = true }));
    const hz::FrameGraphTexture Input = Texture(), Computed = Texture(), Other = Texture();
    Blit("Seed", {}, Input);
    hz::FrameGraphPass Compute = Graph->AddPass("Async");
    Compute.Read(Input);
    Compute.Write(Computed);
    Compute.AsyncCompute();
    Blit("Independent", {}, Other);
    hz::FrameGraphPass Join = Graph->AddPass("Join");
    Join.Read(Other);
    Join.Read(Computed);
    Join.Write(Graph->Import(Target, true));
    ASSERT_TRUE(Graph->Compile());
    EXPECT_EQ(Data().AsyncPass, 1u);
    EXPECT_EQ(Data().AsyncJoin, 3u);
    EXPECT_EQ(Data().Resources[Input.Index].LastUse, 2u);
    EXPECT_NE(Physical(Input), Physical(Other));

    ASSERT_TRUE(Graph->Begin(32, 32, false, { .AsyncCompute = true }));
    const hz::FrameGraphTexture Only = Texture();
    hz::FrameGraphPass          Candidate = Graph->AddPass("No overlap");
    Candidate.Write(Only);
    Candidate.AsyncCompute();
    Blit("Consumer", Only, Graph->Import(Target, true));
    ASSERT_TRUE(Graph->Compile());
    EXPECT_EQ(Data().AsyncPass, UINT32_MAX);
}

TEST_F(FrameGraphTest, DeduplicatesManyImportedStreamsAndResetsTheTable)
{
    hz::GPUBuffer Streams[256];
    for (int frame = 0; frame < 2; ++frame)
    {
        ASSERT_TRUE(Graph->Begin(16, 16));
        for (const hz::GPUBuffer& Stream : Streams)
        {
            Graph->Import(Stream);
        }
        for (uint32_t i = 0; i < 256; ++i)
        {
            EXPECT_EQ(Graph->Import(Streams[i]).Index, i);
        }
        EXPECT_EQ(Data().Resources.Size(), 256u);
    }
}

TEST(FrameGraphLiveTest, BindsReadsAndWritesPerDispatch)
{
#if defined(_WINDOWS)
    hz::RenderContext Context({ .pAppName = "FrameGraphBindings", .enableGpuValidation = true });
    const char        Source[] = R"(
        cbuffer RootConstant0 { uint InputSrv, OutputUav; };
        [numthreads(1, 1, 1)]
        void CSMain()
        {
            RWByteAddressBuffer Output = ResourceDescriptorHeap[OutputUav];
            uint Value = 41;
            if (InputSrv != 0xffffffffu)
            {
                ByteAddressBuffer Input = ResourceDescriptorHeap[InputSrv];
                Value = Input.Load(0) + 1;
            }
            Output.Store(0, Value);
        }
    )";
    hz::GPUPipeline   Pipeline = Context.CreateComputePipeline(
        { .shaderDesc = {
              .stages = { { .stage = SHADER_STAGE_COMP, .pSource = Source, .sourceSize = sizeof(Source) - 1, .pEntryPoint = "CSMain" } },
              .language = hz::ShaderLanguage::Slang } });
    ASSERT_TRUE(Pipeline.IsValid());
    const hz::BufferDesc Desc = { .Size = 4,
                                  .ElementCount = 1,
                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                  .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                  .Descriptors = DESCRIPTOR_TYPE_BUFFER_RAW | DESCRIPTOR_TYPE_RW_BUFFER_RAW };
    hz::GPUBuffer        Second = Context.CreateBuffer(Desc);
    hz::GPUBuffer        Readback = Context.CreateBuffer({ .Size = 4,
                                                           .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                           .StartState = RESOURCE_STATE_COPY_DEST,
                                                           .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    hz::FrameGraph       Graph(&Context);
    struct Bindings
    {
        uint32_t InputSrv, OutputUav;
    };
    hz::GPUTexture Optional;
    Buffer*        Physical = nullptr;
    uint32_t       Copied = 0;
    for (uint32_t Frame = 0; Frame < 3; ++Frame)
    {
        ASSERT_TRUE(Graph.Begin(1, 1));
        const hz::FrameGraphBuffer  First = Graph.CreateBuffer({ .Buffer = Desc });
        const hz::FrameGraphBuffer  Output = Graph.Import(Second);
        hz::FrameGraphPass          Init = Graph.AddPass("Initialize");
        const hz::FrameGraphTexture Input = Init.Read(Frame ? &Optional : nullptr);
        Init.Write(First);
        Init.Execute(
            [&Pipeline, Input, First](hz::CommandList& Cmd, const hz::PassResources& Resources)
            {
                const Bindings Start = { .InputSrv = Resources.GetSrv(Input), .OutputUav = Resources.GetUav(First) };
                EXPECT_EQ(Start.InputSrv, UINT32_MAX);
                EXPECT_EQ(Start.OutputUav, Resources.GetBuffer(First)->GetUavIndex());
                Cmd.SetPipeline(Pipeline);
                Cmd.SetRootConstants(Start);
                Cmd.Get()->dx.pCmdList->Dispatch(1, 1, 1);
            });
        hz::FrameGraphPass Add = Graph.AddPass("Increment");
        Add.Read(First);
        Add.Write(Output);
        Add.Execute(
            [&Pipeline, First, Output](hz::CommandList& Cmd, const hz::PassResources& Resources)
            {
                const Bindings Next = { .InputSrv = Resources.GetSrv(First), .OutputUav = Resources.GetUav(Output) };
                Cmd.SetPipeline(Pipeline);
                Cmd.SetRootConstants(Next);
                Cmd.Dispatch(1);
            });
        hz::FrameGraphPass Copy = Graph.AddPass("Copy");
        Copy.Read(Output, Frame ? RESOURCE_STATE_COPY_SOURCE : RESOURCE_STATE_UNDEFINED);
        Copy.SideEffect();
        Copy.Execute(
            [&Readback, &Copied, Output, Frame](hz::CommandList& Cmd, const hz::PassResources& Resources)
            {
                const hz::GPUBuffer* SourceBuffer = Resources.GetBuffer(Output);
                EXPECT_EQ(Copied, Frame);
                ++Copied;
                if (Frame)
                {
                    Cmd.CopyBuffer(Readback, 0, *SourceBuffer, 0, 4);
                    return;
                }
                // A native copy observes transitions queued through CommandList before Get().
                Cmd.Transition(*SourceBuffer, RESOURCE_STATE_COPY_SOURCE);
                Cmd.Get()->dx.pCmdList->CopyBufferRegion(Readback.Get()->dx.pResource, 0, SourceBuffer->Get()->dx.pResource, 0, 4);
            });
        hz::CommandList& Commands = Context.AcquireCommandList();
        ASSERT_TRUE(Graph.Execute(Commands));
        EXPECT_FALSE(Graph.Execute(Commands));
        Context.Wait(Context.Submit(Commands));
        const hz::FrameGraphData& Data = hz::FrameGraphTestAccess::Get(Graph);
        ASSERT_EQ(Data.Buffers.Size(), 1u);
        if (!Frame)
        {
            Physical = Data.Buffers[0].Buffer.Get();
        }
        EXPECT_EQ(Data.Buffers[0].Buffer.Get(), Physical);
        EXPECT_EQ(*static_cast<const uint32_t*>(Readback.Get()->pCpuMappedAddress), 42u);
    }
    EXPECT_EQ(Copied, 3u);

    hz::GPUBuffer  Parallel = Context.CreateBuffer(Desc);
    hz::BufferDesc Wider = Desc;
    Wider.Size = 8;
    Wider.ElementCount = 2;
    // Reuse a submission slot and toggle the heap policy while GPU work is in flight.
    for (uint32_t Frame = 0; Frame < 20; ++Frame)
    {
        const bool Aliasing = Frame != 1;
        ASSERT_TRUE(Graph.Begin(1, 1, false, { .Aliasing = Aliasing, .AsyncCompute = true }));
        const hz::FrameGraphBuffer A = Graph.CreateBuffer({ .Buffer = Desc });
        const hz::FrameGraphBuffer B = Graph.CreateBuffer({ .Buffer = Desc });
        const hz::FrameGraphBuffer C = Graph.CreateBuffer({ .Buffer = Wider });
        const auto                 Dispatch = [&](const char* Name, hz::FrameGraphBuffer Source, hz::FrameGraphBuffer Destination)
        {
            hz::FrameGraphPass Pass = Graph.AddPass(Name);
            Pass.Read(Source);
            Pass.Write(Destination);
            Pass.Execute(
                [&Pipeline, Source, Destination](hz::CommandList& Cmd, const hz::PassResources& Resources)
                {
                    const Bindings Params = { .InputSrv = Resources.GetSrv(Source), .OutputUav = Resources.GetUav(Destination) };
                    Cmd.SetPipeline(Pipeline);
                    Cmd.SetRootConstants(Params);
                    Cmd.Dispatch(1);
                });
            return Pass;
        };
        Dispatch("Compute", {}, A).AsyncCompute();
        Dispatch("Independent", {}, Graph.Import(Parallel, true));
        Dispatch("Join", A, B);
        Dispatch("Reuse", B, C);
        Dispatch("Final", C, Graph.Import(Second, true));
        hz::CommandList& Commands = Context.AcquireCommandList();
        ASSERT_TRUE(Graph.Execute(Commands));
        const hz::FrameGraphData& Data = hz::FrameGraphTestAccess::Get(Graph);
        EXPECT_EQ(Data.AsyncPass, 0u);
        EXPECT_EQ(Data.AsyncJoin, 2u);
        if (Aliasing)
        {
            EXPECT_NE(Data.HeapIndex(Data.Resources[A.Index]), UINT32_MAX);
            EXPECT_EQ(Data.HeapIndex(Data.Resources[A.Index]), Data.HeapIndex(Data.Resources[C.Index]));
            EXPECT_NE(Data.HeapIndex(Data.Resources[A.Index]), Data.HeapIndex(Data.Resources[B.Index]));
        }
        if (Frame == 19)
        {
            Commands.CopyBuffer(Readback, 0, Second, 0, 4);
            Context.Wait(Context.Submit(Commands));
            EXPECT_EQ(*static_cast<const uint32_t*>(Readback.Get()->pCpuMappedAddress), 44u);
        }
        else
        {
            Context.Submit(Commands);
        }
    }
    for (uint32_t Frame = 0; Frame < 4; ++Frame)
    {
        ASSERT_TRUE(Graph.Begin(1, 1, Frame == 2));
        const hz::FrameGraphTexture History = Graph.CreateHistory({ .Name = "History", .Format = hz::Format::R32_UINT });
        const hz::FrameGraphTexture Previous = Graph.Previous(History);
        hz::FrameGraphPass          Pass = Graph.AddPass("Check history views");
        Pass.Read(Previous);
        Pass.Write(History);
        Pass.SideEffect();
        Pass.Execute(
            [History, Previous, Frame](hz::CommandList&, const hz::PassResources& Resources)
            {
                const hz::GPUTexture* Prior = Resources.GetTexture(Previous);
                const hz::GPUTexture* Current = Resources.GetTexture(History);
                ASSERT_NE(Prior, nullptr);
                ASSERT_NE(Current, nullptr);
                EXPECT_NE(Prior, Current);
                EXPECT_EQ(Resources.GetSrv(Previous), (Frame == 1 || Frame == 3) ? Prior->GetSrvIndex() : UINT32_MAX);
                EXPECT_EQ(Resources.GetUav(History), Current->GetUavIndex());
            });
        hz::CommandList& Commands = Context.AcquireCommandList();
        ASSERT_TRUE(Graph.Execute(Commands));
        Context.Wait(Context.Submit(Commands));
    }
    ID3D12Device* device = nullptr;
    ASSERT_EQ(Readback.Get()->dx.pResource->GetDevice(IID_PPV_ARGS(&device)), S_OK);
    EXPECT_EQ(device->GetDeviceRemovedReason(), S_OK);
    ID3D12InfoQueue* info = nullptr;
    if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&info))))
    {
        for (UINT64 i = 0; i < info->GetNumStoredMessagesAllowedByRetrievalFilter(); ++i)
        {
            SIZE_T Size = 0;
            info->GetMessage(i, nullptr, &Size);
            std::vector<uint8_t> bytes(Size);
            D3D12_MESSAGE*       message = (D3D12_MESSAGE*)bytes.data();
            info->GetMessage(i, message, &Size);
            EXPECT_GT(message->Severity, D3D12_MESSAGE_SEVERITY_ERROR) << message->pDescription;
        }
        info->Release();
    }
    device->Release();
#else
    GTEST_SKIP() << "Requires D3D12";
#endif
}
