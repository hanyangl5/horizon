// GPU tests of the runtime renderer shaders and passes, built on the shared asset fixtures.
#include "AssetTestFixtures.h"
#include "../../Source/Runtime/Renderer/Private/RendererConstants.h"
#include "../../Source/Runtime/Renderer/Private/RenderPasses.h"
#include "Renderer/GeometryBindings.h"
#include "Core/ICVar.h"
#include "Platform/IOperatingSystem.h"
#include <bit>
#include <cmath>
#include <concepts>
#include <fstream>
#include <d3d12sdklayers.h>

#define IMEMORY_FROM_HEADER
#include "Core/IMemory.h"

template<typename T>
concept RendererPassContract =
    std::derived_from<T, RenderPass> && requires(T& pass, hz::FrameGraph& graph, const typename T::Inputs& in, typename T::Outputs& out) {
        { pass.AddPass(graph, in, out) } -> std::same_as<void>;
        { pass.GetName() } -> std::same_as<const char*>;
    };

static_assert(RendererPassContract<SkinningPass> && RendererPassContract<FrustumCulling> && RendererPassContract<BuildDrawCommands>);
static_assert(RendererPassContract<ClusteredLighting> && RendererPassContract<ShadowMap> && RendererPassContract<GBuffer>);
static_assert(RendererPassContract<GTAO> && RendererPassContract<RayTracedEffects> && RendererPassContract<DeferredLighting>);
static_assert(RendererPassContract<EnvironmentPass> && RendererPassContract<Transparency> && RendererPassContract<TemporalAA> &&
              RendererPassContract<PostEffects>);

class SlangCacheTest: public SceneAssetLoaderTest
{
protected:
    void TearDown() override
    {
        SetResourceDirectoryPath(SystemFileIO, MountDebug, DirectoryShaderBinaries, "CompiledShaders");
        SceneAssetLoaderTest::TearDown();
    }
};

TEST_F(SlangCacheTest, SlangCacheTracksNestedIncludes)
{
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryShaderBinaries, directory.string().c_str());
    const auto writeSource = [](const char* name, const char* source)
    {
        FileStream stream = {};
        ASSERT_TRUE(OpenStreamFromPath(DirectoryOtherFiles, name, FileModeWrite, &stream));
        EXPECT_EQ(WriteToStream(&stream, source, strlen(source)), strlen(source));
        CloseStream(&stream);
    };
    writeSource("Root.slang", R"(#include "Middle.slang"
        cbuffer RootConstant0 { uint outputIndex; };
        [numthreads(1,1,1)] void CSMain() {
            RWStructuredBuffer<uint> result = ResourceDescriptorHeap[outputIndex];
            result[0] = VALUE;
        })");
    writeSource("Middle.slang", "#include \"Leaf.slang\"\n");
    writeSource("Leaf.slang", "#define VALUE 17\n");
    hz::RenderContext context({ .pAppName = "SlangCacheTest", .Width = 0, .Height = 0 });
    hz::GPUBuffer     output = context.CreateBuffer({ .Size = 4,
                                                      .ElementCount = 1,
                                                      .StructStride = 4,
                                                      .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                      .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                      .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer     readback = context.CreateBuffer({ .Size = 4,
                                                        .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                        .StartState = RESOURCE_STATE_COPY_DEST,
                                                        .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    const auto        checkResult = [&](uint32_t expected)
    {
        hz::GPUPipeline pipeline =
            context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                                                            .sourceDirectory = DirectoryOtherFiles,
                                                            .pFileName = "Root.slang" } });
        ASSERT_TRUE(pipeline.IsValid());
        hz::CommandList& commands = context.AcquireCommandList();
        commands.SetPipeline(pipeline);
        commands.SetRootConstant({ output.GetUavIndex() });
        commands.Write(output);
        commands.Dispatch(1, 1, 1);
        commands.CopyBuffer(readback, 0, output, 0, 4);
        context.Wait(context.Submit(commands));
        EXPECT_EQ(*static_cast<const uint32_t*>(readback.Get()->pCpuMappedAddress), expected);
    };
    checkResult(17);
    std::filesystem::path cache;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(directory))
    {
        if (entry.path().extension() == ".shadercache")
        {
            cache = entry.path();
        }
    }
    ASSERT_FALSE(cache.empty());
    const std::filesystem::file_time_type timestamp = std::filesystem::last_write_time(cache);
    checkResult(17);
    EXPECT_EQ(std::filesystem::last_write_time(cache), timestamp);
    writeSource("Leaf.slang", "#define VALUE 42\n");
    checkResult(42);
}

TEST_F(SceneAssetLoaderTest, RendererMotionUsesPerspectiveCorrectSubmittedTransforms)
{
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::RenderContext context({ .pAppName = "RendererMotionTest", .enableGpuValidation = true });
    hz::GPUPipeline   pipeline = context.CreateGraphicsPipeline({
          .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                      { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                          .sourceDirectory = DirectoryOtherFiles,
                          .pFileName = "Geometry/Geometry.slang" },
          .colorTargets = { { .Format = hz::Format::R8G8B8A8_UNORM },
                            { .Format = hz::Format::R8G8B8A8_UNORM },
                            { .Format = hz::Format::R8G8B8A8_UNORM },
                            { .Format = hz::Format::R8G8B8A8_UNORM } },
    });
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    ASSERT_TRUE(pipeline.IsValid());
    // Project x/z, y/z at constant Depth, with vertex w = 1, 1, 2.
    const Matrix4      projection(Vector4(1, 0, 0, 0), Vector4(0, 1, 0, 0), Vector4(0, 0, 0.5f, 1), Vector4(0));
    const FrameData    frameData = { .ViewProjection = projection,
                                     .PreviousViewProjection = projection,
                                     .InverseViewProjection = Matrix4::identity(),
                                     .Eye = Vector4(0, 0, 0, 1) };
    const float        positions[] = { -0.8f, -0.8f, 1, 0.6f, -0.8f, 1, -0.2f, 1, 2 };
    const uint32_t     normals[] = { 0x80008000, 0x80008000, 0x80008000 }, texcoords[] = { 0, 0, 0 };
    hz::RenderInstance instance;
    instance.current = Matrix4::translation(Vector3(0.2f, 0, 0));
    const hz::GpuMaterialData   material;
    const auto                  input = [&](const void* data, uint32_t Size, uint32_t stride = 0)
    {
        return context.CreateBuffer({ .Size = Size,
                                      .ElementCount = stride ? Size / stride : Size / 4,
                                      .StructStride = stride,
                                      .pInitialData = data,
                                      .initialDataSize = Size,
                                      .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                      .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                      .Descriptors = stride ? DESCRIPTOR_TYPE_BUFFER : DESCRIPTOR_TYPE_BUFFER_RAW });
    };
    hz::GPUBuffer  frame = input(&frameData, sizeof(frameData), sizeof(frameData));
    hz::GPUBuffer  instances = input(&instance, sizeof(instance)), materials = input(&material, sizeof(material));
    hz::GPUBuffer  vertices = input(positions, sizeof(positions)), normal = input(normals, sizeof(normals));
    hz::GPUBuffer  uv = input(texcoords, sizeof(texcoords));
    hz::GPUSampler sampler = context.CreateSampler();
    hz::GPUTexture targets[4];
    for (hz::GPUTexture& target : targets)
        target = context.CreateTexture({ .Width = 64,
                                         .Height = 64,
                                         .Format = hz::Format::R8G8B8A8_UNORM,
                                         .StartState = RESOURCE_STATE_RENDER_TARGET,
                                         .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                         .GetRenderTarget = true });
    const char      readPixel[] = R"hlsl(
        cbuffer RootConstant0 { uint textureIndex; uint outputIndex; };
        [numthreads(1,1,1)] void CSMain() {
            Texture2D<float4> motion = ResourceDescriptorHeap[textureIndex];
            RWStructuredBuffer<uint4> output = ResourceDescriptorHeap[outputIndex];
            output[0] = uint4(round(motion.Load(int3(32,32,0)) * 255.0));
        }
    )hlsl";
    hz::GPUPipeline reader = context.CreateComputePipeline(
        { .shaderDesc = {
              .stages = {
                  { .stage = SHADER_STAGE_COMP, .pSource = readPixel, .sourceSize = sizeof(readPixel) - 1, .pEntryPoint = "CSMain" } } } });
    hz::GPUBuffer output = context.CreateBuffer({ .Size = 16,
                                                  .ElementCount = 1,
                                                  .StructStride = 16,
                                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                  .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                  .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer readback = context.CreateBuffer({ .Size = 16,
                                                    .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                    .StartState = RESOURCE_STATE_COPY_DEST,
                                                    .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    ASSERT_TRUE(reader.IsValid() && sampler.IsValid());
    hz::CommandList& commands = context.AcquireCommandList();
    commands.Read({ &frame, &instances, &materials, &vertices, &normal, &uv });
    commands.BeginRendering({ .colorAttachments = {
        { .pTexture = &targets[0], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
        { .pTexture = &targets[1], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
        { .pTexture = &targets[2], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
        { .pTexture = &targets[3], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
    } });
    commands.SetViewport(0, 0, 64, 64);
    commands.SetScissor(0, 0, 64, 64);
    commands.SetPipeline(pipeline);
    commands.SetRootConstant({ 0, 0, 7, frame.GetSrvIndex(), instances.GetSrvIndex(), materials.GetSrvIndex(), UINT32_MAX,
                               sampler.GetIndex(), vertices.GetSrvIndex(), normal.GetSrvIndex(), uv.GetSrvIndex() });
    commands.Draw(3);
    commands.EndRendering();
    commands.SetPipeline(reader);
    commands.SetRootConstant({ targets[3].GetSrvIndex(), output.GetUavIndex() });
    commands.Read(targets[3]);
    commands.Write(output);
    commands.Dispatch(1, 1, 1);
    commands.CopyBuffer(readback, 0, output, 0, 16);
    context.Wait(context.Submit(commands));
    const uint32_t* pixel = (const uint32_t*)readback.Get()->pCpuMappedAddress;
    ASSERT_EQ(pixel[3], 7u); // The sampled pixel was covered by the triangle.
    const uint32_t packed = pixel[0] | (pixel[1] << 8) | (pixel[2] << 16);
    const float    motion = (float)(packed & 0xfff) / 4095.0f * 2 - 1;
    const float    topWeight = ((1 - 2 * 32.5f / 64) + 0.8f) / 1.3f;
    const float    expected = 0.2f * (1 - topWeight * 0.5f) * 0.5f;
    EXPECT_NEAR(motion, expected, 1.0f / 4095.0f + 1e-5f);
    EXPECT_NEAR((float)(packed >> 12) / 4095.0f * 2 - 1, 0, 1.0f / 4095.0f + 1e-5f);
}

TEST_F(SceneAssetLoaderTest, RendererGpuCullingFillsFilteredDrawLists)
{
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::RenderContext context({ .pAppName = "RendererCullingTest", .enableGpuValidation = true });
    hz::GPUPipeline   pipeline =
        context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                                                        .sourceDirectory = DirectoryOtherFiles,
                                                        .pFileName = "Geometry/FrustumCulling.slang" } });
    hz::GPUPipeline build =
        context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                                                        .sourceDirectory = DirectoryOtherFiles,
                                                        .pFileName = "Geometry/BuildDrawCommands.slang" } });
    ASSERT_TRUE(build.IsValid());
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    ASSERT_TRUE(pipeline.IsValid());
    FrameData          camera = { .Eye = Vector4(0, 0, 0, 1) };
    // Sparse slots straddle mask boundaries. Multiple draws share each instance, spanning several waves.
    constexpr uint32_t slots[] = { 0, 31, 32, 63, 66 };
    constexpr uint32_t InstanceCount = 67, DrawCount = 69, MaskCount = (InstanceCount + 31) / 32;
    hz::RenderInstance instances[InstanceCount];
    const float        bounds[5][6] = { { -.2f, -.2f, .2f, .2f, .2f, .8f },
                                        { 1.1f, 0, .2f, 1.5f, .2f, .8f },
                                        { 0, 0, -.8f, .2f, .2f, -.2f },
                                        { -.2f, -.2f, .2f, .2f, .2f, .8f },
                                        { -2, -2, -1, 2, 2, 2 } };
    hz::GpuDrawData    drawData[DrawCount] = {};
    for (uint32_t i = 0; i < 5; ++i)
    {
        instances[slots[i]].id = { slots[i], 1 };
        memcpy(instances[slots[i]].bounds.minimum, bounds[i], 12);
        memcpy(instances[slots[i]].bounds.maximum, bounds[i] + 3, 12);
    }
    for (uint32_t i = 0; i < DrawCount; ++i)
    {
        drawData[i].Instance = slots[i % 5];
        drawData[i].Category = i % 5 == 3 ? 2u : i % 2;
        drawData[i].IndexCount = i == 5 ? 0 : 3 * (i + 1);
    }
    const auto input = [&](const void* data, uint32_t Size, uint32_t stride = 0)
    {
        return context.CreateBuffer({ .Size = Size,
                                      .ElementCount = stride ? Size / stride : Size / 4,
                                      .StructStride = stride,
                                      .pInitialData = data,
                                      .initialDataSize = Size,
                                      .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                      .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                      .Descriptors = stride ? DESCRIPTOR_TYPE_BUFFER : DESCRIPTOR_TYPE_BUFFER_RAW,
                                      .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    };
    hz::GPUBuffer instanceBuffer = input(instances, sizeof(instances));
    hz::GPUBuffer drawBuffer = input(drawData, sizeof(drawData), sizeof(hz::GpuDrawData));
    constexpr uint32_t ListCount = 3;
    constexpr uint32_t ListBytes = DrawCount * sizeof(hz::IndirectDrawCommand);
    const auto         storage = [&](uint32_t count)
    {
        return context.CreateBuffer({ .Size = count * sizeof(uint32_t),
                                      .ElementCount = count,
                                      .StructStride = sizeof(uint32_t),
                                      .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                      .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                      .Descriptors = DESCRIPTOR_TYPE_BUFFER | DESCRIPTOR_TYPE_RW_BUFFER });
    };
    hz::GPUBuffer visibility = storage(MaskCount), counts = storage(ListCount);
    hz::GPUBuffer outputs[ListCount];
    for (hz::GPUBuffer& buffer : outputs)
    {
        buffer = context.CreateBuffer({ .Size = ListBytes,
                                        .ElementCount = DrawCount,
                                        .StructStride = sizeof(hz::IndirectDrawCommand),
                                        .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                        .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                        .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    }
    // Opaque and masked, blended, and uncullable casters.
    const uint32_t opaqueCategories = hz::RenderCategoryBit(hz::RenderCategory::Opaque) | hz::RenderCategoryBit(hz::RenderCategory::Masked);
    hz::DrawList filters[ListCount] = { { .Categories = opaqueCategories },
                                        { .Categories = hz::RenderCategoryBit(hz::RenderCategory::Blended) },
                                        { .Categories = opaqueCategories, .FrustumCull = 0 } };
    for (uint32_t i = 0; i < ListCount; ++i)
        filters[i].CommandsUav = outputs[i].GetUavIndex();
    hz::GPUBuffer  filterBuffer = input(filters, sizeof(filters), sizeof(hz::DrawList));
    hz::GPUBuffer  readback = context.CreateBuffer({ .Size = ListCount * ListBytes + (ListCount + MaskCount) * sizeof(uint32_t),
                                                     .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                     .StartState = RESOURCE_STATE_COPY_DEST,
                                                     .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    // With a 90-degree frustum, the first camera sees centers (3,0,-2) and (4,0,-2), while (12,0,-2) is outside right.
    // Moving to (9,0,2) and looking diagonally toward +X/-Z makes that outside box visible and leaves both old boxes behind.
    const float    perspectiveBounds[5][6] = { { 2.75f, -.25f, -2.25f, 3.25f, .25f, -1.75f },
                                               { 11.75f, -.25f, -2.25f, 12.25f, .25f, -1.75f },
                                               { 2.75f, -.25f, 3.75f, 3.25f, .25f, 4.25f },
                                               { 3.75f, -.25f, -2.25f, 4.25f, .25f, -1.75f },
                                               { -20, -20, -20, 30, 20, 20 } };
    const uint32_t visibleMasks[] = { 0x19, 0x19, 0x12 };
    for (uint32_t cameraCase = 0; cameraCase < 3; ++cameraCase)
    {
        SCOPED_TRACE(cameraCase);
        if (cameraCase)
        {
            for (uint32_t i = 0; i < 5; ++i)
            {
                memcpy(instances[slots[i]].bounds.minimum, perspectiveBounds[i], 12);
                memcpy(instances[slots[i]].bounds.maximum, perspectiveBounds[i] + 3, 12);
            }
            const Matrix4 pose = cameraCase == 1 ? Matrix4::translation(Vector3(3, 0, 2))
                                                 : Matrix4::translation(Vector3(9, 0, 2)) * Matrix4::rotationY(-PI / 4.0f);
            camera.ViewProjection = Matrix4::perspectiveRH(PI / 2.0f, 1.0f, 0.1f, 10.0f) * inverse(pose);
            camera.PreviousViewProjection = camera.ViewProjection;
            camera.InverseViewProjection = inverse(camera.ViewProjection);
            camera.Eye = pose.getCol3();
            ASSERT_TRUE(context.UpdateBuffer(instanceBuffer, 0, instances, sizeof(instances)));
        }
        for (bool culling : { true, false })
        {
            SCOPED_TRACE(culling);
            hz::CommandList& commands = context.AcquireCommandList();
            commands.SetPipeline(pipeline);
            const CullingConstants constants = { .InstancesSrv = commands.Read(instanceBuffer),
                                                 .InstanceCount = InstanceCount,
                                                 .PrimitiveVisibilityUav = commands.Write(visibility),
                                                 .DrawCountsUav = commands.Write(counts),
                                                 .DrawListCount = ListCount,
                                                 .CullingEnabled = culling ? 1u : 0u,
                                                 .GroupsX = 2,
                                                 .ViewFrustum = BuildFrustum(camera.ViewProjection, camera.InverseViewProjection) };
            commands.SetRootConstants(constants);
            // Force a second row with one unused group, without allocating millions of instances.
            commands.Dispatch(constants.GroupsX, 2);
            commands.SetPipeline(build);
            const BuildDrawConstants binding = { .DrawsSrv = commands.Read(drawBuffer),
                                                 .PrimitiveVisibilitySrv = commands.Read(visibility),
                                                 .DrawListsSrv = commands.Read(filterBuffer),
                                                 .DrawCountsUav = commands.Write(counts),
                                                 .DrawCount = DrawCount,
                                                 .DrawListCount = ListCount,
                                                 .GroupsX = 1 };
            commands.SetRootConstants(binding);
            commands.Write({ &outputs[0], &outputs[1], &outputs[2] });
            commands.Dispatch(binding.GroupsX, (DrawCount + 63) / 64);
            for (uint32_t i = 0; i < ListCount; ++i)
                commands.CopyBuffer(readback, i * ListBytes, outputs[i], 0, ListBytes);
            commands.CopyBuffer(readback, ListCount * ListBytes, counts, 0, ListCount * sizeof(uint32_t));
            commands.CopyBuffer(readback, ListCount * ListBytes + ListCount * sizeof(uint32_t), visibility, 0,
                                MaskCount * sizeof(uint32_t));
            context.Wait(context.Submit(commands));
            const auto* data = (const hz::IndirectDrawCommand*)readback.Get()->pCpuMappedAddress;
            ASSERT_NE(data, nullptr);
            const uint32_t* sizes = (const uint32_t*)(data + ListCount * DrawCount);
            uint32_t        masks[MaskCount] = {};
            for (uint32_t i = 0; i < 5; ++i)
                if (!culling || (visibleMasks[cameraCase] & (1u << i)))
                {
                    masks[slots[i] / 32] |= 1u << (slots[i] % 32);
                }
            for (uint32_t i = 0; i < MaskCount; ++i)
            {
                EXPECT_EQ(sizes[ListCount + i], masks[i]);
            }

            for (uint32_t stream = 0; stream < ListCount; ++stream)
            {
                SCOPED_TRACE(stream);
                ASSERT_LE(sizes[stream], DrawCount);
                bool present[DrawCount] = {};
                for (uint32_t j = 0; j < sizes[stream]; ++j)
                {
                    const hz::IndirectDrawCommand& command = data[stream * DrawCount + j];
                    ASSERT_LT(command.DrawId, DrawCount);
                    EXPECT_FALSE(present[command.DrawId]);
                    present[command.DrawId] = true;
                    EXPECT_EQ(command.VertexCount, drawData[command.DrawId].IndexCount);
                    EXPECT_EQ(command.InstanceCount, 1u);
                    EXPECT_EQ(command.MeshletIndex, UINT32_MAX);
                    EXPECT_EQ(command.StartVertex, 0u);
                    EXPECT_EQ(command.StartInstance, 0u);
                }
                for (uint32_t i = 0; i < DrawCount; ++i)
                {
                    const bool visible = !culling || (visibleMasks[cameraCase] & (1u << (i % 5)));
                    const bool opaque = i % 5 != 3;
                    const bool expected[] = { visible && opaque, visible && !opaque, opaque };
                    EXPECT_EQ(present[i], expected[stream] && drawData[i].IndexCount != 0) << "draw " << i;
                }
            }
        }
    }
}

TEST_F(TypedAssetLiveTest, MeshletDrawsCullPerViewAndKeepIndexedShadows)
{
    writeTexture();
    std::string text = kTypedScene;
    text.replace(text.find("\"doubleSided\":true"), sizeof("\"doubleSided\":true") - 1, "\"doubleSided\":false");
    writeScene(text.c_str());
    writeGeometry(INDEX_TYPE_UINT32, true, true);
    hz::SceneAsset asset;
    ASSERT_TRUE(asset.Parse({ text.data(), (uint32_t)text.size() }));
    hz::AssetCatalog catalog;
    ASSERT_TRUE(catalog.AddScene(asset, "scene.sceneasset.json"));
    hz::RenderContext context({ .pAppName = "MeshletDrawTest", .enableGpuValidation = true });
    const VertexLayout layout = {
        .bindings = { { .stride = 12 }, { .stride = 4 }, { .stride = 4 } },
        .attribs = {
            { .semantic = SEMANTIC_POSITION, .Format = hz::Format::R32G32B32_SFLOAT, .binding = 0 },
            { .semantic = SEMANTIC_NORMAL, .Format = hz::Format::R32_UINT, .binding = 1 },
            { .semantic = SEMANTIC_TEXCOORD0, .Format = hz::Format::R32_UINT, .binding = 2 },
        },
        .bindingCount = 3, .attribCount = 3,
    };
    hz::AssetLoaders loaders(context, { .vertexLayout = layout, .cookedDirectory = DirectoryOtherFiles });
    hz::AssetManager assets(catalog, &context);
    loaders.RegisterLoaders(assets);
    const hz::AssetHandle root = assets.Request(asset.GetID());
    Wait(assets, root);
    ASSERT_EQ(assets.GetState(root), hz::AssetState::Ready);
    hz::TypeRegistry types;
    ASSERT_TRUE(types.RegisterBuiltins());
    hz::World        world(types);
    hz::RenderScene  scene(world, assets);
    hz::GpuScene     gpu(scene, assets, context);
    hz::MeshRenderer mesh = { .mesh = asset.GetMeshes().Data[0].id };
    const hz::Entity entity = world.CreateEntity();
    ASSERT_TRUE(world.SetComponent(entity, hz::SceneTypes::meshRenderer, &mesh));
    const std::filesystem::path shaders =
        std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer";
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryShaderSources, shaders.string().c_str());
    hz::GpuDrawList   draws(context);
    FrustumCulling    culling(context);
    BuildDrawCommands builder(context);
    hz::GPUPipeline   pick =
        context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSIndirect" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PickPS" } },
                                                         .pFileName = "../../Editor/Shaders/InspectorGeometry.slang" },
                                         .colorTargets = { { .Format = hz::Format::R32G32_UINT } },
                                         .IndirectConstantCount = hz::IndirectDrawCommand::ConstantCount });
    ASSERT_TRUE(pick.IsValid());
    const char      source[] = R"hlsl(
        cbuffer RootConstant0 { uint ids; uint result; };
        [numthreads(1,1,1)] void CSMain() {
            Texture2D<uint2> input = ResourceDescriptorHeap[ids];
            RWStructuredBuffer<uint2> output = ResourceDescriptorHeap[result];
            output[0] = input.Load(int3(16,16,0));
        })hlsl";
    hz::GPUPipeline sample = context.CreateComputePipeline(
        { .shaderDesc = {
              .stages = {
                  { .stage = SHADER_STAGE_COMP, .pSource = source, .sourceSize = sizeof(source) - 1, .pEntryPoint = "CSMain" } } } });
    hz::GPUSampler sampler = context.CreateSampler();
    hz::GPUTexture ids = context.CreateTexture({ .Width = 32,
                                                 .Height = 32,
                                                 .Format = hz::Format::R32G32_UINT,
                                                 .StartState = RESOURCE_STATE_RENDER_TARGET,
                                                 .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                                 .GetRenderTarget = true });
    hz::GPUBuffer  result = context.CreateBuffer({ .Size = 8,
                                                   .ElementCount = 1,
                                                   .StructStride = 8,
                                                   .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                   .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                   .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    struct Results
    {
        hz::RenderInstanceID    Pick;
        uint32_t                Counts[3];
        hz::IndirectDrawCommand Camera[TestMeshletCount];
        hz::IndirectDrawCommand Shadow;
    };
    hz::GPUBuffer  readback = context.CreateBuffer({ .Size = sizeof(Results),
                                                     .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                     .StartState = RESOURCE_STATE_COPY_DEST,
                                                     .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    // Test the tail batch, all meshlets, none, the indexed fallback, then the back and front of the cone.
    const uint32_t expected[] = { 1, TestMeshletCount, 0, 1, 0, 1 };
    for (uint32_t pass = 0; pass < TF_ARRAY_COUNT(expected); ++pass)
    {
        SCOPED_TRACE(pass);
        ASSERT_TRUE(gpu.BeginFrame());
        const hz::SceneView view = { .Scene = scene, .GpuScene = gpu, .Assets = assets };
        draws.Prepare(view, pass != 3);
        ASSERT_EQ(draws.GetCount(), 1u);
        ASSERT_EQ(draws.HasMeshlets(), pass != 3);
        FrameData camera = {};
        if (pass == 1)
        {
            camera.ViewProjection = Matrix4::scale(Vector3(.2f, 1, 1));
        }
        if (pass == 2)
        {
            camera.ViewProjection = Matrix4::translation(Vector3(10, 0, 0));
        }
        if (pass == 5)
        {
            camera.Eye = Vector4(0, 0, 1, 1);
        }
        camera.InverseViewProjection = inverse(camera.ViewProjection);
        hz::GPUBuffer    frame = context.CreateBuffer({ .Size = sizeof(camera),
                                                        .ElementCount = 1,
                                                        .StructStride = sizeof(camera),
                                                        .pInitialData = &camera,
                                                        .initialDataSize = sizeof(camera),
                                                        .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                                        .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                                        .Descriptors = DESCRIPTOR_TYPE_BUFFER });
        hz::CommandList& cmd = context.AcquireCommandList();
        gpu.Upload(cmd);
        hz::FrameGraph graph(&context);
        ASSERT_TRUE(graph.Begin(ids.GetWidth(), ids.GetHeight()));
        FrustumCulling::Outputs visibility;
        culling.AddPass(graph, { .Camera = camera, .View = view, .Draws = draws }, visibility);
        BuildDrawCommands::Outputs built;
        builder.AddPass(
            graph,
            { .View = view, .Draws = draws, .Frame = { &frame, frame.GetSrvIndex() }, .Culling = visibility, .ConeCulling = pass >= 4 },
            built);
        EXPECT_EQ(built.Counts.Index, graph.Import(draws.GetDrawCounts(), true).Index);
        ASSERT_TRUE(graph.Execute(cmd));
        EXPECT_TRUE(visibility.PrimitiveVisibility.IsValid());
        cmd.BeginRendering(
            { .colorAttachments = { { .pTexture = &ids, .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE } } });
        cmd.SetViewport(0, 0, 32, 32);
        cmd.SetScissor(0, 0, 32, 32);
        cmd.SetPipeline(pick);
        cmd.SetRootConstant(
            { cmd.Read(frame), cmd.Read(gpu.GetBuffers().instances), cmd.Read(gpu.GetBuffers().materials), UINT32_MAX, sampler.GetIndex() },
            GeometryBindingSlot);
        cmd.SetRootConstant({ cmd.Read(draws.GetDrawData()) }, GeometryDrawSlot);
        draws.DrawIndirect(cmd, draws.GetOpaqueList());
        cmd.EndRendering();
        cmd.SetPipeline(sample);
        cmd.SetRootConstant({ cmd.Read(ids), cmd.Write(result) });
        cmd.Dispatch(1);
        cmd.CopyBuffer(readback, offsetof(Results, Pick), result, 0, 8);
        cmd.CopyBuffer(readback, offsetof(Results, Counts), draws.GetDrawCounts(), 0, 12);
        cmd.CopyBuffer(readback, offsetof(Results, Camera), draws.GetCommands(draws.GetOpaqueList()), 0, sizeof(Results::Camera));
        cmd.CopyBuffer(readback, offsetof(Results, Shadow), draws.GetCommands(draws.GetShadowCasterList()), 0, sizeof(Results::Shadow));
        const hz::SubmitHandle submission = context.Submit(cmd);
        gpu.EndFrame(submission);
        context.Wait(submission);
        const Results& values = *(const Results*)readback.Get()->pCpuMappedAddress;
        EXPECT_EQ(values.Counts[0], expected[pass]);
        EXPECT_EQ(values.Counts[1], 0u);
        EXPECT_EQ(values.Counts[2], 1u);
        EXPECT_EQ(values.Shadow.MeshletIndex, UINT32_MAX);
        EXPECT_EQ(values.Shadow.VertexCount, TestMeshletCount * 3);
        if (pass == 0)
        {
            EXPECT_EQ(values.Camera[0].DrawId, 0u);
            EXPECT_EQ(values.Camera[0].MeshletIndex, TestMeshletCount - 1);
            EXPECT_EQ(values.Camera[0].VertexCount, 3u);
        }
        if (pass == 1)
        {
            bool seen[TestMeshletCount] = {};
            for (const hz::IndirectDrawCommand& draw : values.Camera)
            {
                ASSERT_LT(draw.MeshletIndex, TestMeshletCount);
                EXPECT_FALSE(seen[draw.MeshletIndex]);
                seen[draw.MeshletIndex] = true;
            }
        }
        if (pass == 3)
        {
            EXPECT_EQ(values.Camera[0].MeshletIndex, UINT32_MAX);
            EXPECT_EQ(values.Camera[0].VertexCount, TestMeshletCount * 3);
        }
        if (!expected[pass])
        {
            EXPECT_EQ(values.Pick.generation, 0u);
        }
        else
        {
            EXPECT_EQ(values.Pick, scene.GetInstances().Data[draws.GetDraws().Data[0].Instance].id);
        }
    }
}

TEST_F(TypedAssetLiveTest, RayTracingSceneUsesUnculledDrawIdsAndSharesGeometry)
{
    std::string       text = kTypedScene;
    const size_t      materialStart = text.find("[", text.find("\"materials\"")) + 1;
    const size_t      materialEnd = text.rfind("]", text.find("\"meshes\""));
    std::string       blend = text.substr(materialStart, materialEnd - materialStart);
    const std::string originalID = "00000000-0000-4000-8000-000000000003";
    blend.replace(blend.find(originalID), originalID.size(), "00000000-0000-4000-8000-000000000006");
    blend.replace(blend.find("\"alphaMode\":1"), 13, "\"alphaMode\":2");
    text.insert(materialEnd, "," + blend);
    writeTexture();
    writeScene(text.c_str());
    writeGeometry(INDEX_TYPE_UINT16, true);
    hz::SceneAsset asset;
    ASSERT_TRUE(asset.Parse({ text.data(), (uint32_t)text.size() }));
    hz::AssetCatalog catalog;
    ASSERT_TRUE(catalog.AddScene(asset, "scene.sceneasset.json"));
    hz::RenderContext context({ .pAppName = "RayTracingSceneTest", .enableGpuValidation = true });
    if (!context.SupportsRayTracing())
    {
        GTEST_SKIP() << "Selected device does not support ray tracing";
    }
    const VertexLayout layout = {
        .bindings = { { .stride = 12 }, { .stride = 4 }, { .stride = 4 } },
        .attribs = {
            { .semantic = SEMANTIC_POSITION, .Format = hz::Format::R32G32B32_SFLOAT, .binding = 0 },
            { .semantic = SEMANTIC_NORMAL, .Format = hz::Format::R32_UINT, .binding = 1 },
            { .semantic = SEMANTIC_TEXCOORD0, .Format = hz::Format::R32_UINT, .binding = 2 },
        },
        .bindingCount = 3, .attribCount = 3,
    };

    hz::AssetLoaders loaders(context, { .vertexLayout = layout, .cookedDirectory = DirectoryOtherFiles });
    hz::AssetManager assetManager(catalog, &context);
    loaders.RegisterLoaders(assetManager);
    const hz::AssetHandle root = assetManager.Request(asset.GetID());
    Wait(assetManager, root);
    ASSERT_EQ(assetManager.GetState(root), hz::AssetState::Ready);

    hz::TypeRegistry types;
    ASSERT_TRUE(types.RegisterBuiltins());
    hz::World       world(types);
    hz::RenderScene scene(world, assetManager);
    hz::GpuScene    gpu(scene, assetManager, context);
    const float     offsets[] = { 0, 10, 20, 40 };
    hz::Entity      entities[4];
    for (uint32_t i = 0; i < 4; ++i)
    {
        entities[i] = world.CreateEntity();
        hz::MeshRenderer renderer = { .mesh = asset.GetMeshes().Data[i == 3 ? 1 : 0].id };
        if (i == 1)
        {
            renderer.overrides.PushBack({ .submesh = UINT64_C(0x8000000000000001), .material = asset.GetMaterials().Data[1].id });
        }
        const Matrix4 transform = Matrix4::translation(Vector3(offsets[i], 0, 0));
        ASSERT_TRUE(world.SetComponent(entities[i], hz::SceneTypes::meshRenderer, &renderer));
        ASSERT_TRUE(world.SetComponent(entities[i], hz::SceneTypes::localMatrix, &transform));
    }

    scene.Update();
    const hz::AssetHandle blendMaterial = assetManager.Find(asset.GetMaterials().Data[1].id);
    ASSERT_TRUE(blendMaterial.IsValid());
    Wait(assetManager, blendMaterial);
    ASSERT_EQ(assetManager.GetState(blendMaterial), hz::AssetState::Ready);
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryShaderSources, shaders.string().c_str());

    hz::GpuDrawList     draws(context);
    FrustumCulling      culling(context);
    BuildDrawCommands   buildCommands(context);
    RayTracingScene rayScene(context);

    const char      source[] = R"hlsl(
        cbuffer RootConstant0 { uint topIndex; uint outputIndex; };
        [numthreads(4,1,1)] void CSMain(uint3 id : SV_DispatchThreadID) {
            RaytracingAccelerationStructure scene = ResourceDescriptorHeap[topIndex];
            RWStructuredBuffer<uint> output = ResourceDescriptorHeap[outputIndex];
            float offsets[4] = { 0, 10, 20, 40 };
            RayDesc ray;
            ray.Origin = float3(1 + offsets[id.x], -2.0 / 3.0, -10);
            ray.Direction = float3(0, 0, 1); ray.TMin = 0.001; ray.TMax = 30;
            RayQuery<RAY_FLAG_FORCE_OPAQUE> query;
            query.TraceRayInline(scene, RAY_FLAG_NONE, 0xff, ray);
            while (query.Proceed()) {}
            output[id.x] = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedInstanceID() : 0xffffffff;
        }
    )hlsl";
    hz::GPUPipeline trace = context.CreateComputePipeline(
        { .shaderDesc = {
              .stages = {
                  { .stage = SHADER_STAGE_COMP, .pSource = source, .sourceSize = sizeof(source) - 1, .pEntryPoint = "CSMain" } } } });
    ASSERT_TRUE(trace.IsValid());

    const FrameData camera = { .Eye = Vector4(0, 0, -10, 1) };
    hz::GPUBuffer output = context.CreateBuffer({ .Size = 16,
                                                  .ElementCount = 4,
                                                  .StructStride = 4,
                                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                  .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                  .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    struct Readback
    {
        uint32_t                Hits[4];
        hz::IndirectDrawCommand Opaque[4];
        uint32_t                OpaqueCount;
    };
    hz::GPUBuffer readback = context.CreateBuffer({ .Size = sizeof(Readback),
                                                    .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                    .StartState = RESOURCE_STATE_COPY_DEST,
                                                    .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });

    for (uint32_t pass = 0; pass < 4; ++pass)
    {
        if (pass == 1)
        {
            ASSERT_TRUE(world.DestroyEntity(entities[0]));
        }
        if (pass == 2)
        {
            ASSERT_TRUE(world.DestroyEntity(entities[2]));
        }
        if (pass == 3)
        {
            ASSERT_TRUE(world.DestroyEntity(entities[1]));
            ASSERT_TRUE(world.DestroyEntity(entities[3]));
        }

        ASSERT_TRUE(gpu.BeginFrame());
        const hz::SceneView view = { .Scene = scene, .GpuScene = gpu, .Assets = assetManager };
        hz::CommandList& commands = context.AcquireCommandList();

        gpu.Upload(commands);
        draws.Prepare(view);
        hz::FrameGraph graph(&context);
        ASSERT_TRUE(graph.Begin(1, 1));
        FrustumCulling::Outputs visibility;
        culling.AddPass(graph, { .Camera = camera, .View = view, .Draws = draws }, visibility);
        BuildDrawCommands::Outputs built;
        buildCommands.AddPass(graph, { .View = view, .Draws = draws, .Culling = visibility }, built);
        EXPECT_EQ(built.Counts.Index, graph.Import(draws.GetDrawCounts(), true).Index);
        ASSERT_TRUE(graph.Execute(commands));
        commands.CopyBuffer(readback, offsetof(Readback, OpaqueCount), draws.GetDrawCounts(),
                            draws.GetOpaqueList().index * sizeof(uint32_t), sizeof(uint32_t));
        rayScene.Update(commands, view, draws);
        EXPECT_EQ(rayScene.GetSceneTLAS().GetInstanceCount(), pass < 3 ? 3 - pass : 0);
        EXPECT_EQ(draws.GetGeometries().Count, pass < 2 ? 2u : (pass == 2 ? 1u : 0u));
        uint32_t expected[] = { UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX };
        if (pass < 3)
        {
            const hz::Span<hz::GpuDrawData> prepared = draws.GetDraws();
            EXPECT_EQ(prepared.Count, 4 - pass);
            for (uint32_t i = 0; i < prepared.Count; ++i)
            {
                const hz::GpuDrawData& Draw = prepared.Data[i];
                const float        x = (float)scene.GetInstances().Data[Draw.Instance].current.getTranslation().getX();
                for (uint32_t j = 0; j < 4; ++j)
                {
                    if (x == offsets[j] && Draw.Category != uint32_t(hz::MaterialAlphaMode::Blend))
                    {
                        expected[j] = i;
                    }
                }
            }
            commands.SetPipeline(trace);
            commands.SetRootConstant({ commands.Read(rayScene.GetSceneTLAS()), commands.Write(output) });
            commands.Dispatch(1, 1, 1);
            commands.CopyBuffer(readback, 0, output, 0, 16);
            commands.CopyBuffer(readback, offsetof(Readback, Opaque), draws.GetCommands(draws.GetOpaqueList()), 0,
                                prepared.Count * sizeof(hz::IndirectDrawCommand));
        }

        const hz::SubmitHandle submission = context.Submit(commands);
        gpu.EndFrame(submission);
        context.Wait(submission);
        const Readback& values = *(const Readback*)readback.Get()->pCpuMappedAddress;
        if (pass < 3)
        {
            for (uint32_t i = 0; i < 4; ++i)
            {
                EXPECT_EQ(values.Hits[i], expected[i]) << "pass " << pass << ", ray " << i;
            }
            ASSERT_NE(expected[3], UINT32_MAX);
            // A ray can still hit an offscreen draw omitted from the compact raster list.
            ASSERT_LE(values.OpaqueCount, draws.GetCount());
            for (uint32_t j = 0; j < values.OpaqueCount; ++j)
            {
                EXPECT_NE(values.Opaque[j].DrawId, expected[3]);
            }
        }
        else
        {
            EXPECT_FALSE(rayScene.GetSceneTLAS().IsValid());
            EXPECT_EQ(values.OpaqueCount, 0u);
        }
    }
}

TEST_F(TypedAssetLiveTest, IndirectDrawIdsSelectDistinctGeometryAndReadThreeUint16Indices)
{
    writeTexture();
    writeScene();
    writeGeometry(INDEX_TYPE_UINT16);
    hz::SceneAsset asset;
    ASSERT_TRUE(asset.Parse(kTypedScene));
    hz::AssetCatalog catalog;
    ASSERT_TRUE(catalog.AddScene(asset, "scene.sceneasset.json"));
    hz::RenderContext context({ .pAppName = "IndirectDrawIdTest", .enableGpuValidation = true });
    hz::AssetLoaders  loaders(context, { .vertexLayout = kAssetTestLayout, .cookedDirectory = DirectoryOtherFiles });
    hz::AssetManager  assetManager(catalog, &context);
    loaders.RegisterLoaders(assetManager);
    const hz::AssetHandle Handle = assetManager.Request(asset.GetMeshes().Data[0].id);
    Wait(assetManager, Handle);
    ASSERT_EQ(assetManager.GetState(Handle), hz::AssetState::Ready);
    const hz::MeshAsset* mesh = assetManager.GetMesh(Handle);
    ASSERT_NE(mesh, nullptr);
    ASSERT_EQ(mesh->GetIndexType(), INDEX_TYPE_UINT16);
    // Three indices consume six bytes; RAW loads require a second complete DWORD.
    ASSERT_EQ(mesh->GetIndexBuffer().GetSize(), 8u);
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::GPUPipeline pipeline = context.CreateGraphicsPipeline({
        .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSIndirect" },
                                    { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                        .sourceDirectory = DirectoryOtherFiles,
                        .pFileName = "Geometry/Geometry.slang" },
        .colorTargets = { { .Format = hz::Format::R8G8B8A8_UNORM },
                          { .Format = hz::Format::R8G8B8A8_UNORM },
                          { .Format = hz::Format::R8G8B8A8_UNORM },
                          { .Format = hz::Format::R8G8B8A8_UNORM } },
        .IndirectConstantCount = hz::IndirectDrawCommand::ConstantCount,
    });
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    ASSERT_TRUE(pipeline.IsValid());
    const FrameData frameData = { .Eye = Vector4(0, 0, -2, 1) };
    hz::RenderInstance instances[2];
    instances[0].primitive = { 2, 5 };
    instances[1].primitive = { 4, 8 };
    instances[0].id = { 0, 9 };
    instances[1].id = { 1, 15 };
    instances[0].current = instances[0].previous = Matrix4::translation(Vector3(-0.5f, 0, 0));
    instances[1].current = instances[1].previous = Matrix4::translation(Vector3(0.5f, 0, 0));
    hz::GpuMaterialData materials[2];
    materials[0].BaseColorFactor[1] = materials[0].BaseColorFactor[2] = 0;
    materials[1].BaseColorFactor[0] = materials[1].BaseColorFactor[2] = 0;
    materials[0].MetallicFactor = materials[1].MetallicFactor = 0;
    const float    positions[] = { -0.3f, -0.5f, 0.5f, 0.3f, -0.5f, 0.5f, 0, 0.5f, 0.5f };
    const uint32_t normals[] = { 0x80008000, 0x80008000, 0x80008000 }, uvs[] = { 0, 0, 0 };
    const auto     input = [&](const void* data, uint32_t Size, uint32_t stride = 0)
    {
        return context.CreateBuffer({ .Size = Size,
                                      .ElementCount = stride ? Size / stride : Size / 4,
                                      .StructStride = stride,
                                      .pInitialData = data,
                                      .initialDataSize = Size,
                                      .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                      .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                      .Descriptors = stride ? DESCRIPTOR_TYPE_BUFFER : DESCRIPTOR_TYPE_BUFFER_RAW });
    };
    hz::GPUBuffer frame = input(&frameData, sizeof(frameData), sizeof(frameData));
    hz::GPUBuffer instanceBuffer = input(instances, sizeof(instances)), materialBuffer = input(materials, sizeof(materials));
    hz::GPUBuffer vertices = input(positions, sizeof(positions)), normal = input(normals, sizeof(normals)), uv = input(uvs, sizeof(uvs));
    hz::GpuDrawData drawData[2] = { { .Instance = 0,
                                      .Material = 0,
                                      .MaterialId = 17,
                                      .Category = 0,
                                      .Positions = vertices.GetSrvIndex(),
                                      .Normals = normal.GetSrvIndex(),
                                      .Texcoords = uv.GetSrvIndex(),
                                      .Indices = mesh->GetIndexBuffer().GetSrvIndex(),
                                      .IndexStride = 2,
                                      .FirstIndex = 0,
                                      .VertexOffset = 0,
                                      .IndexCount = 3 } };
    drawData[1] = drawData[0];
    drawData[1].Instance = drawData[1].Material = 1;
    drawData[1].MaterialId = 39;
    hz::GPUBuffer draws = input(drawData, sizeof(drawData), sizeof(hz::GpuDrawData));
    const hz::IndirectDrawCommand arguments[] = { { .DrawId = 0, .VertexCount = 3, .InstanceCount = 1 },
                                                  { .DrawId = 1, .VertexCount = 3, .InstanceCount = 1 } };
    hz::GPUBuffer     indirect = context.CreateBuffer({ .Size = sizeof(arguments),
                                                        .pInitialData = arguments,
                                                        .initialDataSize = sizeof(arguments),
                                                        .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                                        .StartState = RESOURCE_STATE_INDIRECT_ARGUMENT,
                                                        .Descriptors = DESCRIPTOR_TYPE_INDIRECT_BUFFER });
    hz::GPUSampler    sampler = context.CreateSampler();
    hz::GPUTexture    targets[4];
    for (hz::GPUTexture& target : targets)
    {
        target = context.CreateTexture({ .Width = 64,
                                         .Height = 64,
                                         .Format = hz::Format::R8G8B8A8_UNORM,
                                         .StartState = RESOURCE_STATE_RENDER_TARGET,
                                         .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                         .GetRenderTarget = true });
    }
    const char      readPixel[] = R"hlsl(
        cbuffer RootConstant0 { uint textureIndex; uint outputIndex; };
        [numthreads(1,1,1)] void CSMain() {
            Texture2D<float4> source = ResourceDescriptorHeap[textureIndex];
            RWStructuredBuffer<uint4> output = ResourceDescriptorHeap[outputIndex];
            output[0] = uint4(round(source.Load(int3(16,32,0)) * 255));
            output[1] = uint4(round(source.Load(int3(48,32,0)) * 255));
        }
    )hlsl";
    hz::GPUPipeline reader = context.CreateComputePipeline(
        { .shaderDesc = {
              .stages = {
                  { .stage = SHADER_STAGE_COMP, .pSource = readPixel, .sourceSize = sizeof(readPixel) - 1, .pEntryPoint = "CSMain" } } } });
    hz::GPUBuffer    output = context.CreateBuffer({ .Size = 32,
                                                     .ElementCount = 2,
                                                     .StructStride = 16,
                                                     .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                     .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                     .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer    readback = context.CreateBuffer({ .Size = 48,
                                                       .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                       .StartState = RESOURCE_STATE_COPY_DEST,
                                                       .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    hz::CommandList& commands = context.AcquireCommandList();
    commands.Read({ &frame, &instanceBuffer, &materialBuffer, &vertices, &normal, &uv, &draws, &mesh->GetIndexBuffer() });
    commands.BeginRendering({ .colorAttachments = {
        { .pTexture = &targets[0], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
        { .pTexture = &targets[1], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
        { .pTexture = &targets[2], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
        { .pTexture = &targets[3], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
    } });
    commands.SetViewport(0, 0, 64, 64);
    commands.SetScissor(0, 0, 64, 64);
    commands.SetPipeline(pipeline);
    uint32_t constants[27] = {};
    constants[3] = frame.GetSrvIndex();
    constants[4] = instanceBuffer.GetSrvIndex();
    constants[5] = materialBuffer.GetSrvIndex();
    constants[6] = UINT32_MAX;
    constants[7] = sampler.GetIndex();
    constants[11] = draws.GetSrvIndex();
    commands.SetRootConstant({ constants, 27 });
    commands.DrawIndirect(indirect, 0, 2);
    commands.EndRendering();
    commands.SetPipeline(reader);
    commands.SetRootConstant({ targets[2].GetSrvIndex(), output.GetUavIndex() });
    commands.Read(targets[2]);
    commands.Write(output);
    commands.Dispatch(1, 1, 1);
    commands.CopyBuffer(readback, 0, output, 0, 32);
    context.Wait(context.Submit(commands));
    const uint32_t* pixels = (const uint32_t*)readback.Get()->pCpuMappedAddress;
    ASSERT_NE(pixels, nullptr);
    EXPECT_EQ(pixels[0], 255u);
    EXPECT_EQ(pixels[1], 0u);
    EXPECT_EQ(pixels[2], 0u);
    EXPECT_EQ(pixels[4], 0u);
    EXPECT_EQ(pixels[5], 255u);
    EXPECT_EQ(pixels[6], 0u);

    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::GPUPipeline pick =
        context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSIndirect" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PickPS" } },
                                                         .sourceDirectory = DirectoryOtherFiles,
                                                         .pFileName = "../../Editor/Shaders/InspectorGeometry.slang" },
                                         .Depth = { .depthTest = true, .depthWrite = true, .depthFunc = CMP_LEQUAL },
                                         .colorTargets = { { .Format = hz::Format::R32G32_UINT } },
                                         .depthStencilFormat = hz::Format::D24_UNORM_S8_UINT,
                                         .IndirectConstantCount = hz::IndirectDrawCommand::ConstantCount });
    hz::GPUPipeline maskPipeline =
        context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "MaskVS" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "MaskPS" } },
                                                         .sourceDirectory = DirectoryOtherFiles,
                                                         .pFileName = "../../Editor/Shaders/InspectorGeometry.slang" },
                                         .Depth = { .depthTest = true, .depthWrite = true, .depthFunc = CMP_LEQUAL },
                                         .colorTargets = { { .Format = hz::Format::R8_UNORM } },
                                         .depthStencilFormat = hz::Format::D24_UNORM_S8_UINT,
                                         .IndirectConstantCount = hz::IndirectDrawCommand::ConstantCount });
    ASSERT_TRUE(maskPipeline.IsValid());
    const std::filesystem::path editorShaders = shaders.parent_path().parent_path() / "Editor/Shaders";
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, editorShaders.string().c_str());
    hz::GPUPipeline readPick =
        context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                                                        .sourceDirectory = DirectoryOtherFiles,
                                                        .pFileName = "ViewportPickReadback.slang" } });
    ASSERT_TRUE(pick.IsValid() && readPick.IsValid());
    hz::GPUTexture ids = context.CreateTexture({ .Width = 8,
                                                 .Height = 8,
                                                 .Format = hz::Format::R32G32_UINT,
                                                 .StartState = RESOURCE_STATE_RENDER_TARGET,
                                                 .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                                 .GetRenderTarget = true });
    hz::GPUBuffer  result = context.CreateBuffer({ .Size = 8,
                                                   .ElementCount = 1,
                                                   .StructStride = 8,
                                                   .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                   .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                   .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUTexture pickDepth = context.CreateTexture({ .Width = 8,
                                                       .Height = 8,
                                                       .Format = hz::Format::D24_UNORM_S8_UINT,
                                                       .StartState = RESOURCE_STATE_DEPTH_WRITE,
                                                       .GetRenderTarget = true });
    // A transparent triangle behind a fully cut-out foreground triangle shares the clicked pixel.
    instances[1].current = Matrix4::translation(Vector3(-0.5f, 0, 0.25f));
    materials[0].AlphaMode = 1;
    materials[0].AlphaCutoff = 0.5f;
    materials[1].AlphaMode = 2;
    materials[0].BaseColorFactor[3] = materials[1].BaseColorFactor[3] = 0;
    hz::GPUBuffer    overlap = input(instances, sizeof(instances)), cutout = input(materials, sizeof(materials));
    const uint32_t   drawCounts[] = { 2, 2, 2, 2, 1, 0 };
    hz::GPUBuffer    countBuffer = context.CreateBuffer({ .Size = sizeof(drawCounts),
                                                          .pInitialData = drawCounts,
                                                          .initialDataSize = sizeof(drawCounts),
                                                          .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                          .StartState = RESOURCE_STATE_INDIRECT_ARGUMENT,
                                                          .Descriptors = DESCRIPTOR_TYPE_INDIRECT_BUFFER });
    hz::CommandList& picks = context.AcquireCommandList();
    const uint32_t   x[] = { 16, 48, 63, 16, 48, 16 };
    for (uint32_t i = 0; i < TF_ARRAY_COUNT(x); ++i)
    {
        const hz::GPUBuffer& objects = i == 3 ? overlap : instanceBuffer;
        const hz::GPUBuffer& surfaces = i == 3 ? cutout : materialBuffer;
        constants[4] = objects.GetSrvIndex();
        constants[5] = surfaces.GetSrvIndex();
        picks.Read({ &frame, &objects, &surfaces, &vertices, &normal, &uv, &draws, &mesh->GetIndexBuffer() });
        picks.Indirect(indirect);
        picks.BeginRendering(
            { .colorAttachments = { { .pTexture = &ids, .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE } },
              .depthAttachment = { .pTexture = &pickDepth, .loadAction = LOAD_ACTION_CLEAR, .ClearValue = { .Depth = 1.0f } } });
        picks.SetViewport(-float(x[i] & ~7u), -32, 64, 64);
        picks.SetScissor(0, 0, 8, 8);
        picks.SetPipeline(pick);
        picks.SetRootConstant({ constants, 12 });
        picks.DrawIndirect(indirect, 0, 2, &countBuffer, i * sizeof(uint32_t));
        picks.EndRendering();
        picks.SetPipeline(readPick);
        picks.SetRootConstant({ ids.GetSrvIndex(), result.GetUavIndex(), x[i] & 7u, 0 });
        picks.Read(ids);
        picks.Write(result);
        picks.Dispatch(1, 1, 1);
        picks.CopyBuffer(readback, i * 8, result, 0, 8);
    }
    context.Wait(context.Submit(picks));
    EXPECT_EQ(pixels[0], 0u);
    EXPECT_EQ(pixels[1], 9u);
    EXPECT_EQ(pixels[2], 1u);
    EXPECT_EQ(pixels[3], 15u);
    EXPECT_EQ(pixels[5], 0u); // Background has no generation.
    EXPECT_EQ(pixels[6], 1u);
    EXPECT_EQ(pixels[7], 15u);
    EXPECT_EQ(pixels[9], 0u);  // Only draw 0 executed, so draw 1's pixel is empty.
    EXPECT_EQ(pixels[11], 0u); // A zero count also hides draw 0.

    hz::GPUTexture mask = context.CreateTexture({ .Width = 64, .Height = 64, .Format = hz::Format::R8_UNORM,
                                                  .StartState = RESOURCE_STATE_RENDER_TARGET, .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                                  .GetRenderTarget = true });
    hz::GPUTexture depth = context.CreateTexture({ .Width = 64, .Height = 64, .Format = hz::Format::D24_UNORM_S8_UINT,
                                                   .StartState = RESOURCE_STATE_DEPTH_WRITE, .GetRenderTarget = true });
    constants[0] = 1;
    constants[GeometrySelectionSlot] = instances[1].primitive.index;
    constants[GeometrySelectionSlot + 1] = instances[1].primitive.generation;
    constants[4] = instanceBuffer.GetSrvIndex();
    constants[5] = materialBuffer.GetSrvIndex();
    for (float depthValue : { 1.0f, 0.0f })
    {
        hz::CommandList& maskCommands = context.AcquireCommandList();
        maskCommands.Read({ &frame, &instanceBuffer, &materialBuffer, &vertices, &normal, &uv, &draws, &mesh->GetIndexBuffer() });
        maskCommands.Indirect(indirect);
        maskCommands.BeginRendering(
            { .colorAttachments = { { .pTexture = &mask, .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE } },
              .depthAttachment = { .pTexture = &depth, .loadAction = LOAD_ACTION_CLEAR, .ClearValue = { .Depth = depthValue } } });
        maskCommands.SetViewport(0, 0, 64, 64);
        maskCommands.SetScissor(0, 0, 64, 64);
        maskCommands.SetPipeline(maskPipeline);
        maskCommands.SetRootConstant({ constants, 12 });
        maskCommands.DrawIndirect(indirect, 0, 2);
        maskCommands.EndRendering();
        maskCommands.SetPipeline(reader);
        maskCommands.SetRootConstant({ mask.GetSrvIndex(), output.GetUavIndex() });
        maskCommands.Read(mask);
        maskCommands.Write(output);
        maskCommands.Dispatch(1, 1, 1);
        maskCommands.CopyBuffer(readback, 0, output, 0, 32);
        context.Wait(context.Submit(maskCommands));
        EXPECT_EQ(pixels[0], 0u);
        EXPECT_EQ(pixels[4], depthValue > 0.5f ? 255u : 0u);
    }
}

TEST_F(SceneAssetLoaderTest, TracesDxrHitsAndMissesAndUpdatesTopLevelInstances)
{
    hz::RenderContext context({ .pAppName = "DxrPipelineTest", .enableGpuValidation = true });
    if (!context.SupportsRayTracing())
    {
        GTEST_SKIP() << "Selected device does not support DXR pipelines and inline ray queries";
    }
    const char source[] = R"slang(
        cbuffer RootConstant0 { uint topIndex; uint outputIndex; };
        struct Payload { uint value; };
        [shader("raygeneration")] void RayGeneration() {
            RaytracingAccelerationStructure scene = ResourceDescriptorHeap[topIndex];
            RWStructuredBuffer<uint> output = ResourceDescriptorHeap[outputIndex];
            RayDesc ray;
            ray.Origin = float3(DispatchRaysIndex().x * 4.0, 0, -1);
            ray.Direction = float3(0, 0, 1); ray.TMin = 0.001; ray.TMax = 10;
            Payload payload = { 0 };
            TraceRay(scene, RAY_FLAG_NONE, 0xff, 0, 0, 0, ray, payload);
            output[DispatchRaysIndex().x] = payload.value;
        }
        [shader("miss")] void Miss(inout Payload payload) { payload.value = 7; }
        [shader("closesthit")] void ClosestHit(inout Payload payload, BuiltInTriangleIntersectionAttributes attributes) {
            payload.value = 100 + InstanceID() + PrimitiveIndex();
        }
    )slang";
    FileStream stream = {};
    ASSERT_TRUE(OpenStreamFromPath(DirectoryOtherFiles, "dxr-regression.slang", FileModeWrite, &stream));
    const size_t written = WriteToStream(&stream, source, sizeof(source) - 1);
    CloseStream(&stream);
    ASSERT_EQ(written, sizeof(source) - 1);
    hz::GPURayTracingPipeline pipeline =
        context.CreateRayTracingPipeline({ .sourceDirectory = DirectoryOtherFiles,
                                           .pFileName = "dxr-regression.slang",
                                           .pRayGeneration = "RayGeneration",
                                           .missShaders = { "Miss" },
                                           .hitGroups = { { .Name = "TriangleHit", .pClosestHit = "ClosestHit" } },
                                           .payloadSize = 4,
                                           .maxRecursionDepth = 1,
                                           .rootConstantSize = 8 });
    ASSERT_TRUE(pipeline.IsValid());
    const char      incrementSource[] = R"hlsl(
        cbuffer RootConstant0 { uint outputIndex; };
        [numthreads(2,1,1)] void CSMain(uint3 id : SV_DispatchThreadID) {
            RWStructuredBuffer<uint> output = ResourceDescriptorHeap[outputIndex];
            output[id.x] += 1000;
        }
    )hlsl";
    hz::GPUPipeline increment = context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP,
                                                                                              .pSource = incrementSource,
                                                                                              .sourceSize = sizeof(incrementSource) - 1,
                                                                                              .pEntryPoint = "CSMain" } } } });
    ASSERT_TRUE(increment.IsValid());
    const float                             positions[] = { -1, -1, 0, 1, -1, 0, 0, 1, 0 };
    const uint32_t                          indices[] = { 0, 1, 2 };
    hz::GPUBuffer                           vertices = context.CreateBuffer({ .Size = sizeof(positions),
                                                                              .ElementCount = 9,
                                                                              .pInitialData = positions,
                                                                              .initialDataSize = sizeof(positions),
                                                                              .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                                                              .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                                                              .Descriptors = DESCRIPTOR_TYPE_BUFFER_RAW });
    hz::GPUBuffer                           indexBuffer = context.CreateBuffer({ .Size = sizeof(indices),
                                                                                 .ElementCount = 3,
                                                                                 .pInitialData = indices,
                                                                                 .initialDataSize = sizeof(indices),
                                                                                 .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                                                                 .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                                                                 .Descriptors = DESCRIPTOR_TYPE_BUFFER_RAW });
    const hz::AccelerationStructureGeometry geometry = { .pVertexBuffer = &vertices,
                                                         .pIndexBuffer = &indexBuffer,
                                                         .vertexCount = 3,
                                                         .indexCount = 3 };
    hz::GPUAccelerationStructure            bottom = context.CreateAccelerationStructure({ .geometries = { &geometry, 1 } });
    ASSERT_TRUE(bottom.IsValid());
    hz::AccelerationStructureInstance instance = { .pBottom = &bottom,
                                                   .instanceId = 23,
                                                   .Flags = ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE };
    hz::GPUAccelerationStructure      top =
        context.CreateAccelerationStructure({ .Type = ACCELERATION_STRUCTURE_TYPE_TOP,
                                              .Flags = AccelerationStructureBuildFlags(ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE |
                                                                                       ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE),
                                              .instanceCount = 1 });
    ASSERT_TRUE(top.IsValid());
    ASSERT_EQ(top.GetInstanceCount(), 1u);
    hz::GPUBuffer output = context.CreateBuffer({ .Size = 8,
                                                  .ElementCount = 2,
                                                  .StructStride = 4,
                                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                  .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                  .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer readback = context.CreateBuffer({ .Size = 40,
                                                    .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                    .StartState = RESOURCE_STATE_COPY_DEST,
                                                    .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    const auto    validateDevice = [&](const char* phase)
    {
        ID3D12Device* device = nullptr;
        readback.Get()->dx.pResource->GetDevice(IID_PPV_ARGS(&device));
        if (!device)
        {
            return E_FAIL;
        }
        const HRESULT    removed = device->GetDeviceRemovedReason();
        ID3D12InfoQueue* info = nullptr;
        device->QueryInterface(IID_PPV_ARGS(&info));
        if (info)
        {
            for (UINT64 i = 0; i < info->GetNumStoredMessagesAllowedByRetrievalFilter(); ++i)
            {
                SIZE_T Size = 0;
                info->GetMessage(i, nullptr, &Size);
                std::vector<uint8_t> bytes(Size);
                D3D12_MESSAGE*       message = (D3D12_MESSAGE*)bytes.data();
                info->GetMessage(i, message, &Size);
                if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
                {
                    ADD_FAILURE() << phase << ": " << message->pDescription;
                }
                else if (message->Severity == D3D12_MESSAGE_SEVERITY_WARNING)
                {
                    fprintf(stderr, "%s: %s\n", phase, message->pDescription);
                }
            }
            info->ClearStoredMessages();
            info->Release();
        }
        if (FAILED(removed))
        {
            ID3D12DeviceRemovedExtendedData* dred = nullptr;
            if (SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&dred))))
            {
                D3D12_DRED_AUTO_BREADCRUMBS_OUTPUT breadcrumbs = {};
                if (SUCCEEDED(dred->GetAutoBreadcrumbsOutput(&breadcrumbs)))
                {
                    for (const D3D12_AUTO_BREADCRUMB_NODE* node = breadcrumbs.pHeadAutoBreadcrumbNode; node; node = node->pNext)
                    {
                        const UINT completed = node->pLastBreadcrumbValue ? *node->pLastBreadcrumbValue : 0;
                        ADD_FAILURE() << phase << " DRED completed " << completed << '/' << node->BreadcrumbCount;
                        const UINT first = completed > 4 ? completed - 4 : 0;
                        for (UINT i = first; node->pCommandHistory && i < node->BreadcrumbCount && i < completed + 4; ++i)
                        {
                            ADD_FAILURE() << "DRED operation[" << i << "] = " << unsigned(node->pCommandHistory[i]);
                        }
                    }
                }
                D3D12_DRED_PAGE_FAULT_OUTPUT pageFault = {};
                if (SUCCEEDED(dred->GetPageFaultAllocationOutput(&pageFault)))
                {
                    ADD_FAILURE() << phase << " DRED page fault VA: " << std::hex << pageFault.PageFaultVA;
                }
                dred->Release();
            }
        }
        device->Release();
        return removed;
    };
    hz::SubmitHandle submission;
    for (uint32_t pass = 0; pass < 5; ++pass)
    {
        if (pass == 3)
        {
            context.Wait(submission);
        }
        hz::CommandList& commands = context.AcquireCommandList();
        if (!pass)
        {
            commands.BuildAccelerationStructure(bottom);
        }
        if (pass < 3)
        {
            instance.transform[3] = pass ? 4.0f : 0.0f;
            top.SetInstance(0, instance);
            // The third pass repeats the same instance and must preserve the existing TLAS.
            commands.UpdateAccelerationStructure(top);
        }
        else if (pass == 3)
        {
            // Saved TLAS inputs and BLAS references remain valid after their public owner is gone.
            const MemoryTrackingStats before = GetMemoryTrackingStats();
            commands.BuildAccelerationStructure(top, {}, true);
            if (before.TrackingEnabled)
            {
                EXPECT_EQ(GetMemoryTrackingStats().TotalAllocationCount, before.TotalAllocationCount);
            }
        }
        if (pass == 2)
        {
            bottom = {};
        }
        commands.SetPipeline(pipeline);
        commands.SetRootConstant({ top.GetSrvIndex(), output.GetUavIndex() });
        commands.Write(output);
        commands.TraceRays(pipeline, 2, 1, 1);
        commands.SetPipeline(increment);
        commands.SetRootConstant({ output.GetUavIndex() });
        commands.Write(output);
        commands.Dispatch(1, 1, 1);
        commands.CopyBuffer(readback, pass * 8, output, 0, 8);
        if (!pass)
        {
            // A second build in this command list must not overwrite the first trace's instance data.
            instance.transform[3] = 3.0f;
            top.SetInstance(0, instance);
            commands.UpdateAccelerationStructure(top);
        }
        if (pass == 4)
        {
            // Trace-only submission: destruction is safe without an AS dependency declaration or an AS build.
            top = {};
            pipeline = {};
            increment = {};
            output = {};
        }
        submission = context.Submit(commands);
    }
    // Queue several frames through one TLAS, including refit after an earlier trace, before waiting.
    context.Wait(submission);
    ASSERT_EQ(validateDevice("Queued TLAS updates and traces"), S_OK);
    const uint32_t* values = (const uint32_t*)readback.Get()->pCpuMappedAddress;
    ASSERT_NE(values, nullptr);
    for (uint32_t pass = 0; pass < 5; ++pass)
    {
        EXPECT_EQ(values[pass * 2], pass ? 1007u : 1123u);
        EXPECT_EQ(values[pass * 2 + 1], pass ? 1123u : 1007u);
    }
}

static const char kCookbookTextureReadback[] = R"hlsl(
    cbuffer RootConstant0 { uint sourceIndex; uint outputIndex; uint offset; };
    [numthreads(8,8,1)] void CSMain(uint3 id : SV_DispatchThreadID) {
        Texture2D<float4> source = ResourceDescriptorHeap[sourceIndex];
        uint Width,Height; source.GetDimensions(Width,Height);
        if(id.x >= Width || id.y >= Height) return;
        RWStructuredBuffer<float4> output = ResourceDescriptorHeap[outputIndex];
        output[offset + id.y * Width + id.x] = source.Load(int3(id.xy,0));
    }
)hlsl";

static void CheckRendererDevice(ID3D12Resource* resource)
{
    ID3D12Device* device = nullptr;
    ASSERT_EQ(resource->GetDevice(IID_PPV_ARGS(&device)), S_OK);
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
}

TEST_F(SceneAssetLoaderTest, RayTracingReflectionRejectsMaskedAlphaAndKeepsOpaqueHits)
{
    hz::RenderContext context({ .pAppName = "RayTracingReflectionAlphaTest", .enableGpuValidation = true });
    if (!context.SupportsRayTracing())
    {
        GTEST_SKIP() << "Selected device does not support ray tracing pipelines";
    }
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::GPURayTracingPipeline reflection = context.CreateRayTracingPipeline({
        .sourceDirectory = DirectoryOtherFiles,
        .pFileName = "RayTracing/RTReflection.slang",
        .pRayGeneration = "rayGenMain",
        .missShaders = { "missMain" },
        .hitGroups = { { .Name = "ReflectionHit", .pClosestHit = "closestHitMain", .pAnyHit = "anyHitFoliage" } },
        .payloadSize = 16,
        .maxRecursionDepth = 2,
    });
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    hz::GPUPipeline reader =
        context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP,
                                                                      .pSource = kCookbookTextureReadback,
                                                                      .sourceSize = sizeof(kCookbookTextureReadback) - 1,
                                                                      .pEntryPoint = "CSMain" } } } });
    ASSERT_TRUE(reflection.IsValid() && reader.IsValid());
    const auto input = [&](const void* data, uint32_t Size, uint32_t stride = 0)
    {
        return context.CreateBuffer({ .Size = Size,
                                      .ElementCount = stride ? Size / stride : Size / 4,
                                      .StructStride = stride,
                                      .pInitialData = data,
                                      .initialDataSize = Size,
                                      .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                      .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                      .Descriptors = stride ? DESCRIPTOR_TYPE_BUFFER : DESCRIPTOR_TYPE_BUFFER_RAW,
                                      .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    };
    const auto image = [&](hz::Format Format, bool target)
    {
        return context.CreateTexture({ .Width = 1,
                                       .Height = 1,
                                       .Format = Format,
                                       .StartState = target ? RESOURCE_STATE_RENDER_TARGET : RESOURCE_STATE_UNORDERED_ACCESS,
                                       .Descriptors = DescriptorType(DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE),
                                       .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                       .GetRenderTarget = target });
    };
    hz::GPUTexture normal = image(hz::Format::R32G32B32A32_SFLOAT, true), Depth = image(hz::Format::R32_SFLOAT, true);
    hz::GPUTexture alpha = image(hz::Format::R32G32B32A32_SFLOAT, true);
    hz::GPUTexture          noise = image(hz::Format::R32G32_SFLOAT, true);
    hz::GPUTexture result = image(hz::Format::R32G32B32A32_SFLOAT, false);
    hz::GPUSampler sampler = context.CreateSampler();
    const FrameData         camera = { .Eye = Vector4(0, 0, 1, 1) };
    const LightingFrameData lighting = { .LightDirection = Vector4(0, 0, -1, 0) };
    hz::GPUBuffer  frame = input(&camera, sizeof(camera), sizeof(camera)), light = input(&lighting, sizeof(lighting), sizeof(lighting));
    const float    positions[] = { -1, -1, 0.5f, 3, -1, 0.5f, -1, 3, 0.5f };
    // A leading index exercises a uint16 triangle spanning two aligned words.
    const uint16_t indices[] = { UINT16_MAX, 0, 1, 2 };
    const uint32_t indices32[] = { UINT32_MAX, 0, 1, 2 };
    const uint32_t texcoords[] = { 0, 0, 0 };
    hz::GPUBuffer  vertices = input(positions, sizeof(positions)), indexBuffer = input(indices, sizeof(indices));
    hz::GPUBuffer indexBuffer32 = input(indices32, sizeof(indices32));
    hz::GPUBuffer  uv = input(texcoords, sizeof(texcoords));
    hz::GpuMaterialData materials[3];
    for (uint32_t i = 0; i < 3; ++i)
    {
        materials[i].Id = { i, 1 };
        materials[i].BaseColorTexture = i < 2 ? alpha.GetSrvIndex() : UINT32_MAX;
        materials[i].AlphaMode = i == 1 ? 1u : 0u;
        materials[i].EmissiveFactor[i == 2 ? 1 : 0] = 1;
        materials[i].AlphaCutoff = 0.5f;
    }
    hz::GpuTextureData textures[4];
    textures[3] = { .id = { 3, 9 }, .srv = alpha.GetSrvIndex() };
    hz::GpuDrawData drawData[8] = {};
    drawData[5] = { .Material = 0,
                    .Category = 0,
                    .Positions = vertices.GetSrvIndex(),
                    .Normals = uv.GetSrvIndex(),
                    .Texcoords = uv.GetSrvIndex(),
                    .Indices = indexBuffer.GetSrvIndex(),
                    .IndexStride = 2,
                    .FirstIndex = 1,
                    .IndexCount = 3 };
    drawData[6] = drawData[5];
    drawData[6].Material = drawData[6].Category = 1;
    drawData[7] = drawData[5];
    drawData[7].Material = 2;
    hz::GPUBuffer materialBuffer = input(materials, sizeof(materials)), textureBuffer = input(textures, sizeof(textures));
    hz::GPUBuffer                     drawBuffer = input(drawData, sizeof(drawData), sizeof(hz::GpuDrawData));
    hz::AccelerationStructureGeometry geometry = { .pVertexBuffer = &vertices,
                                                   .pIndexBuffer = &indexBuffer,
                                                   .indexOffset = sizeof(uint16_t),
                                                   .vertexCount = 3,
                                                   .indexCount = 3,
                                                   .indexType = INDEX_TYPE_UINT16 };
    hz::GPUAccelerationStructure      opaque = context.CreateAccelerationStructure({ .geometries = { &geometry, 1 } });
    geometry.opaque = false;
    hz::GPUAccelerationStructure      masked = context.CreateAccelerationStructure({ .geometries = { &geometry, 1 } });
    hz::AccelerationStructureInstance background = {
        .pBottom = &opaque,
        .instanceId = 7,
        .Flags = ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE,
    };
    background.transform[11] = 0.5f;
    const hz::AccelerationStructureInstance opaqueInstances[] = {
        { .pBottom = &opaque, .instanceId = 5, .Flags = ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE },
        background,
    };
    const hz::AccelerationStructureInstance maskedInstances[] = {
        { .pBottom = &masked, .instanceId = 6, .Flags = ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE },
        background,
    };
    hz::GPUAccelerationStructure opaqueTop =
        context.CreateAccelerationStructure({ .Type = ACCELERATION_STRUCTURE_TYPE_TOP, .instances = { opaqueInstances, 2 } });
    hz::GPUAccelerationStructure maskedTop =
        context.CreateAccelerationStructure({ .Type = ACCELERATION_STRUCTURE_TYPE_TOP, .instances = { maskedInstances, 2 } });
    hz::GPUAccelerationStructure maskedOnly =
        context.CreateAccelerationStructure({ .Type = ACCELERATION_STRUCTURE_TYPE_TOP, .instances = { maskedInstances, 1 } });
    ASSERT_TRUE(opaque.IsValid() && masked.IsValid() && opaqueTop.IsValid() && maskedTop.IsValid() && maskedOnly.IsValid());
    hz::GPUBuffer output = context.CreateBuffer({ .Size = 16,
                                                  .ElementCount = 1,
                                                  .StructStride = 16,
                                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                  .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                  .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer readback = context.CreateBuffer({ .Size = 16,
                                                    .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                    .StartState = RESOURCE_STATE_COPY_DEST,
                                                    .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    struct ReflectionConstants
    {
        uint32_t frame, lighting, draws, materials, textures, sampler, tlas, normal, Depth, output, noise;
        uint32_t environment = UINT32_MAX, irradiance = UINT32_MAX, brdf = UINT32_MAX, environmentSampler = UINT32_MAX;
        uint32_t shadows = 1, ao = 0, samples = 1, phase = 0, alphaMethod = 1, retraceDepth = 3;
        float    aoRadius = 2, shadowRadius = 0;
    } constants = { frame.GetSrvIndex(),
                    light.GetSrvIndex(),
                    drawBuffer.GetSrvIndex(),
                    materialBuffer.GetSrvIndex(),
                    textureBuffer.GetSrvIndex(),
                    sampler.GetIndex(),
                    0,
                    normal.GetSrvIndex(),
                    Depth.GetSrvIndex(),
                    result.GetUavIndex(),
                    noise.GetSrvIndex() };
    struct AlphaCase
    {
        float textureAlpha;
        float factor;
        bool  hasTexture;
        bool  opaque;
        bool  background;
        float red;
        float green;
    };
    const AlphaCase cases[] = {
        { 0.0f, 1.0f, true, true, true, 1, 0 },    // Opaque geometry accepts even zero texture alpha.
        { 0.25f, 1.0f, true, false, true, 0, 1 },  // A mask hole reveals the green geometry behind it.
        { 0.75f, 1.0f, true, false, true, 1, 0 },  // The solid part of the mask stays red.
        { 0.5f, 1.0f, true, false, true, 1, 0 },   // Alpha equal to the cutoff is accepted.
        { 0.75f, 0.5f, true, false, true, 0, 1 },  // Texture alpha is multiplied by the material factor.
        { 1.0f, 0.25f, false, false, true, 0, 1 }, // Material alpha alone can reject a hit.
        { 0.0f, 0.75f, false, false, true, 1, 0 }, // An absent texture does not affect material alpha.
        { 0.25f, 1.0f, true, false, false, 0, 0 }, // A hole with no geometry behind it reaches the miss shader.
    };
    const uint32_t caseCount = sizeof(cases) / sizeof(cases[0]);
    for (uint32_t caseIndex = 0; caseIndex < 2 * caseCount; ++caseIndex)
    {
        SCOPED_TRACE(caseIndex);
        const AlphaCase& test = cases[caseIndex % caseCount];
        for (hz::GpuDrawData& Draw : drawData)
        {
            Draw.Indices = caseIndex < caseCount ? indexBuffer.GetSrvIndex() : indexBuffer32.GetSrvIndex();
            Draw.IndexStride = caseIndex < caseCount ? 2 : 4;
        }
        ASSERT_TRUE(context.UpdateBuffer(drawBuffer, 0, drawData, sizeof(drawData)));
        materials[1].BaseColorFactor[3] = test.factor;
        materials[1].BaseColorTexture = test.hasTexture ? alpha.GetSrvIndex() : UINT32_MAX;
        ASSERT_TRUE(context.UpdateBuffer(materialBuffer, 0, materials, sizeof(materials)));
        hz::CommandList& commands = context.AcquireCommandList();
        if (!caseIndex)
        {
            commands.BuildAccelerationStructure(opaque);
            commands.BuildAccelerationStructure(masked);
            commands.BuildAccelerationStructure(opaqueTop);
            commands.BuildAccelerationStructure(maskedTop);
            commands.BuildAccelerationStructure(maskedOnly);
        }
        const auto Clear = [&](const hz::GPUTexture& texture, ClearValue value)
        {
            commands.BeginRendering({ .colorAttachments = { { .pTexture = &texture,
                                                              .loadAction = LOAD_ACTION_CLEAR,
                                                              .storeAction = STORE_ACTION_STORE,
                                                              .ClearValue = value } } });
            commands.EndRendering();
        };
        Clear(normal, { .r = 0.5f, .g = 0.5f, .a = 1 });
        Clear(Depth, { .r = 0.2f });
        Clear(noise, { .r = 0.5f, .g = 0.5f });
        Clear(alpha, { .r = 1, .g = 1, .b = 1, .a = test.textureAlpha });
        constants.tlas = test.opaque ? opaqueTop.GetSrvIndex() : test.background ? maskedTop.GetSrvIndex() : maskedOnly.GetSrvIndex();
        commands.SetPipeline(reflection);
        commands.SetRootConstant({ reinterpret_cast<const uint32_t*>(&constants), sizeof(constants) / 4 });
        commands.Read({ &normal, &Depth, &noise, &alpha });
        commands.Write(result);
        commands.Read({ &frame, &light, &drawBuffer, &materialBuffer, &textureBuffer, &vertices, &indexBuffer, &indexBuffer32, &uv });
        commands.TraceRays(reflection, 1, 1, 1);
        commands.SetPipeline(reader);
        commands.SetRootConstant({ result.GetSrvIndex(), output.GetUavIndex(), 0 });
        commands.Read(result);
        commands.Write(output);
        commands.Dispatch(1, 1, 1);
        commands.CopyBuffer(readback, 0, output, 0, 16);
        context.Wait(context.Submit(commands));
        const float* values = (const float*)readback.Get()->pCpuMappedAddress;
        ASSERT_NE(values, nullptr);
        EXPECT_NEAR(values[0], test.red, 1e-5f);
        EXPECT_NEAR(values[1], test.green, 1e-5f);
        EXPECT_NEAR(values[2], 0, 1e-5f);
        EXPECT_FLOAT_EQ(values[3], 1);
    }
    // Verify reflected lighting color as well as emissive hit IDs: a white surface and white light stay neutral.
    LightingFrameData whiteLight = { .LightDirection = Vector4(0, 0, 1, 1), .LightColor = Vector4(1, 1, 1, 1) };
    ASSERT_TRUE(context.UpdateBuffer(light, 0, &whiteLight, sizeof(whiteLight)));
    materials[0].BaseColorTexture = UINT32_MAX;
    materials[0].BaseColorFactor[0] = materials[0].BaseColorFactor[1] = materials[0].BaseColorFactor[2] = 1;
    materials[0].EmissiveFactor[0] = materials[0].EmissiveFactor[1] = materials[0].EmissiveFactor[2] = 0;
    materials[0].MetallicFactor = 0;
    materials[0].RoughnessFactor = 1;
    ASSERT_TRUE(context.UpdateBuffer(materialBuffer, 0, materials, sizeof(materials)));
    constants.tlas = opaqueTop.GetSrvIndex();
    constexpr uint32_t roughnessCodes[] = { 0, 98 };
    // Unit roughness and normal incidence, including Default Lit's directional albedo and multiscattering.
    const float albedo = 1.0f - 1.0266916f / 1.466495f;
    const float specularWeight = 1.0f + 0.04f * (1.0f - albedo) / albedo;
    const float expectedLighting = (1.0f - specularWeight * albedo * 0.04f + specularWeight * 0.04f / 4.0f) / 3.14159265359f;
    for (uint32_t roughness : roughnessCodes)
    {
        hz::CommandList& lit = context.AcquireCommandList();
        lit.BeginRendering({ .colorAttachments = { { .pTexture = &normal,
                                                      .loadAction = LOAD_ACTION_CLEAR,
                                                      .storeAction = STORE_ACTION_STORE,
                                                      .ClearValue = { .r = 0.5f, .g = 0.5f, .b = float(roughness) / 1023.0f,
                                                                      .a = 2.0f / 3.0f } } } });
        lit.EndRendering();
        lit.SetPipeline(reflection);
        lit.SetRootConstant({ reinterpret_cast<const uint32_t*>(&constants), sizeof(constants) / 4 });
        lit.Read({ &normal, &Depth });
        lit.Write(result);
        lit.Read({ &frame, &light, &drawBuffer, &materialBuffer, &vertices, &indexBuffer32, &uv });
        lit.TraceRays(reflection, 1, 1, 1);
        lit.SetPipeline(reader);
        lit.SetRootConstant({ result.GetSrvIndex(), output.GetUavIndex(), 0 });
        lit.Read(result);
        lit.Write(output);
        lit.Dispatch(1, 1, 1);
        lit.CopyBuffer(readback, 0, output, 0, 16);
        context.Wait(context.Submit(lit));
        const float* litColor = (const float*)readback.Get()->pCpuMappedAddress;
        // At pixel (0, 0), frame 0, GGX sampling at roughness 98/255 gives a normalized weight of about 1.024.
        const float expected = expectedLighting * (roughness == 0 ? 1.0f : 1.0238f);
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            EXPECT_NEAR(litColor[channel], expected, 2e-4f) << roughness;
        }
    }
    // A red directional light and a blue point light illuminate the offscreen hit at x=1.25.
    const float             slope = std::tan(0.5f * std::atan(1.25f / 0.3f));
    const hz::GpuLightData  offscreen = { .PositionAndInvRadius = Vector4(1.25f, 0.0f, 0.4f, 5.0f),
                                          .DirectionAndType = Vector4(0, 0, -1, 1),
                                          .Color = Vector4(0, 0, 1, 0) };
    const uint32_t          id = 0;
    const hz::GPUBuffer     offscreenBuffer = input(&offscreen, sizeof(offscreen)), active = input(&id, sizeof(id));
    const LightingFrameData offscreenFrame = { .LightDirection = Vector4(0, 0, 1, 1),
                                               .LightColor = Vector4(1, 0, 0, 1),
                                               .LocalLightsSrv = offscreenBuffer.GetSrvIndex(),
                                               .LocalLightCount = 1,
                                               .ActiveLocalLightsSrv = active.GetSrvIndex() };
    ASSERT_TRUE(context.UpdateBuffer(light, 0, &offscreenFrame, sizeof(offscreenFrame)));
    hz::CommandList& bounce = context.AcquireCommandList();
    bounce.BeginRendering({ .colorAttachments = { { .pTexture = &normal,
                                                    .loadAction = LOAD_ACTION_CLEAR,
                                                    .storeAction = STORE_ACTION_STORE,
                                                    .ClearValue = { .r = 0.5f + 0.5f * slope / (1 + slope), .g = 0.5f } } } });
    bounce.EndRendering();
    bounce.SetPipeline(reflection);
    bounce.SetRootConstants(constants);
    bounce.Read({ &normal, &Depth });
    bounce.Write(result);
    bounce.Read({ &frame, &light, &drawBuffer, &materialBuffer, &vertices, &indexBuffer32, &uv, &offscreenBuffer, &active });
    bounce.TraceRays(
        reflection, 1, 1, 1);
    bounce.SetPipeline(reader);
    bounce.SetRootConstant({ result.GetSrvIndex(), output.GetUavIndex(), 0 });
    bounce.Read(result);
    bounce.Write(output);
    bounce.Dispatch(1, 1, 1);
    bounce.CopyBuffer(readback, 0, output, 0, 16);
    context.Wait(context.Submit(bounce));
    const float* reflected = (const float*)readback.Get()->pCpuMappedAddress;
    EXPECT_GT(reflected[0], 0.0f);
    EXPECT_FLOAT_EQ(reflected[2], 0.0f);

    CheckRendererDevice(output.Get()->dx.pResource);
}

TEST_F(SceneAssetLoaderTest, CookbookRayShadowRejectsMaskedAlphaAndKeepsOpaqueOccluders)
{
    hz::RenderContext context({ .pAppName = "CookbookRayShadowTest", .enableGpuValidation = true });
    if (!context.SupportsRayTracing())
    {
        GTEST_SKIP() << "Selected device does not support inline ray queries";
    }
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::GPUPipeline shadow =
        context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "main" } },
                                                        .sourceDirectory = DirectoryOtherFiles,
                                                        .pFileName = "RayTracing/RTShadowAO.slang" } });
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    hz::GPUPipeline reader =
        context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP,
                                                                      .pSource = kCookbookTextureReadback,
                                                                      .sourceSize = sizeof(kCookbookTextureReadback) - 1,
                                                                      .pEntryPoint = "CSMain" } } } });
    ASSERT_TRUE(shadow.IsValid() && reader.IsValid());
    const auto input = [&](const void* data, uint32_t Size, uint32_t stride = 0)
    {
        return context.CreateBuffer({ .Size = Size,
                                      .ElementCount = stride ? Size / stride : Size / 4,
                                      .StructStride = stride,
                                      .pInitialData = data,
                                      .initialDataSize = Size,
                                      .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                      .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                      .Descriptors = stride ? DESCRIPTOR_TYPE_BUFFER : DESCRIPTOR_TYPE_BUFFER_RAW });
    };
    const auto image = [&](hz::Format Format, bool target)
    {
        return context.CreateTexture({ .Width = 1,
                                       .Height = 1,
                                       .Format = Format,
                                       .StartState = target ? RESOURCE_STATE_RENDER_TARGET : RESOURCE_STATE_UNORDERED_ACCESS,
                                       .Descriptors = DescriptorType(DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE),
                                       .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                       .GetRenderTarget = target });
    };
    hz::GPUTexture normal = image(hz::Format::R32G32B32A32_SFLOAT, true), Depth = image(hz::Format::R32_SFLOAT, true);
    hz::GPUTexture alpha = image(hz::Format::R32G32B32A32_SFLOAT, true), noise = image(hz::Format::R32G32B32A32_SFLOAT, true);
    hz::GPUTexture result = image(hz::Format::R8G8_UNORM, false);
    hz::GPUSampler sampler = context.CreateSampler();
    const FrameData         camera = { .Eye = Vector4(0, 0, -1, 1) };
    const LightingFrameData lighting = { .LightDirection = Vector4(0, 0, -1, 1), .RTShadowEnabled = 1 };
    hz::GPUBuffer  frame = input(&camera, sizeof(camera), sizeof(camera)), light = input(&lighting, sizeof(lighting), sizeof(lighting));
    const float    positions[] = { -1, -1, 0.5f, 3, -1, 0.5f, -1, 3, 0.5f };
    // One uint16 triangle, padded so the production RAW decoder can read its final word.
    const uint16_t indices[] = { 0, 1, 2, 0 };
    const uint32_t texcoords[] = { 0, 0, 0 };
    hz::GPUBuffer  vertices = input(positions, sizeof(positions)), indexBuffer = input(indices, sizeof(indices));
    hz::GPUBuffer  uv = input(texcoords, sizeof(texcoords));
    hz::GpuMaterialData     materials[2];
    for (uint32_t i = 0; i < 2; ++i)
    {
        materials[i].Id = { i, 1 };
        materials[i].BaseColorTexture = alpha.GetSrvIndex();
        materials[i].AlphaMode = i;
        materials[i].AlphaCutoff = 0.5f;
    }
    hz::GpuTextureData textures[4];
    textures[3] = { .id = { 3, 9 }, .srv = alpha.GetSrvIndex() };
    hz::GpuDrawData drawData[7] = {};
    drawData[5] = { .Material = 0,
                    .Category = 0,
                    .Positions = vertices.GetSrvIndex(),
                    .Normals = uv.GetSrvIndex(),
                    .Texcoords = uv.GetSrvIndex(),
                    .Indices = indexBuffer.GetSrvIndex(),
                    .IndexStride = 2,
                    .IndexCount = 3 };
    drawData[6] = drawData[5];
    drawData[6].Material = drawData[6].Category = 1;
    hz::GPUBuffer materialBuffer = input(materials, sizeof(materials)), textureBuffer = input(textures, sizeof(textures));
    hz::GPUBuffer                     drawBuffer = input(drawData, sizeof(drawData), sizeof(hz::GpuDrawData));
    hz::AccelerationStructureGeometry geometry = { .pVertexBuffer = &vertices,
                                                   .pIndexBuffer = &indexBuffer,
                                                   .vertexCount = 3,
                                                   .indexCount = 3,
                                                   .indexType = INDEX_TYPE_UINT16 };
    hz::GPUAccelerationStructure      opaque = context.CreateAccelerationStructure({ .geometries = { &geometry, 1 } });
    geometry.opaque = false;
    hz::GPUAccelerationStructure            masked = context.CreateAccelerationStructure({ .geometries = { &geometry, 1 } });
    const hz::AccelerationStructureInstance instances[] = {
        { .pBottom = &opaque, .instanceId = 5, .Flags = ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE },
        { .pBottom = &masked, .instanceId = 6, .Flags = ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE },
    };
    hz::GPUAccelerationStructure opaqueTop =
        context.CreateAccelerationStructure({ .Type = ACCELERATION_STRUCTURE_TYPE_TOP, .instances = { instances, 1 } });
    hz::GPUAccelerationStructure maskedTop =
        context.CreateAccelerationStructure({ .Type = ACCELERATION_STRUCTURE_TYPE_TOP, .instances = { instances + 1, 1 } });
    ASSERT_TRUE(opaque.IsValid() && masked.IsValid() && opaqueTop.IsValid() && maskedTop.IsValid());
    hz::GPUBuffer output = context.CreateBuffer({ .Size = 16,
                                                  .ElementCount = 1,
                                                  .StructStride = 16,
                                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                  .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                  .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer readback = context.CreateBuffer({ .Size = 16,
                                                    .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                    .StartState = RESOURCE_STATE_COPY_DEST,
                                                    .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    struct ShadowConstants
    {
        uint32_t FrameDataSrv, LightingFrameSrv, DrawsSrv, MaterialsSrv, TexturesSrv, MaterialSampler;
        uint32_t TlasSrv, NormalSrv, DepthSrv, OutputUav, BlueNoiseSrv;
        uint32_t EnvironmentSrv = UINT32_MAX, IrradianceSrv = UINT32_MAX, BrdfLutSrv = UINT32_MAX, EnvironmentSampler = UINT32_MAX;
        uint32_t ShadowsEnabled = 1, AoEnabled = 0, AoSamples = 1, FrameNumber = 0, AlphaTestMethod = 1, RetraceMaxDepth = 3;
        float    AoRadius = 2, ShadowRadius = 0;
    } constants = { frame.GetSrvIndex(),
                    light.GetSrvIndex(),
                    drawBuffer.GetSrvIndex(),
                    materialBuffer.GetSrvIndex(),
                    textureBuffer.GetSrvIndex(),
                    sampler.GetIndex(),
                    0,
                    normal.GetSrvIndex(),
                    Depth.GetSrvIndex(),
                    result.GetUavIndex(),
                    noise.GetSrvIndex() };
    // Three alpha-test modes, then the reference AO path which deliberately forces opaque hits.
    for (uint32_t caseIndex = 0; caseIndex < 12; ++caseIndex)
    {
        SCOPED_TRACE(caseIndex);
        const uint32_t scenario = caseIndex % 3;
        constants.AlphaTestMethod = (caseIndex / 3) % 3;
        constants.ShadowsEnabled = caseIndex < 9;
        constants.AoEnabled = caseIndex >= 9;
        hz::CommandList& commands = context.AcquireCommandList();
        if (!caseIndex)
        {
            commands.BuildAccelerationStructure(opaque);
            commands.BuildAccelerationStructure(masked);
            commands.BuildAccelerationStructure(opaqueTop);
            commands.BuildAccelerationStructure(maskedTop);
        }
        const auto Clear = [&](const hz::GPUTexture& texture, ClearValue value)
        {
            commands.BeginRendering({ .colorAttachments = { { .pTexture = &texture,
                                                              .loadAction = LOAD_ACTION_CLEAR,
                                                              .storeAction = STORE_ACTION_STORE,
                                                              .ClearValue = value } } });
            commands.EndRendering();
        };
        Clear(normal, { .r = 0.5f, .g = 0.5f, .a = 1 }); // Octahedral +Z.
        Clear(Depth, { .r = 0.2f });
        Clear(noise, { .r = 0.5f, .g = 0.5f });
        Clear(alpha, { .a = scenario == 2 ? 0.75f : 0.25f });
        constants.TlasSrv = scenario ? maskedTop.GetSrvIndex() : opaqueTop.GetSrvIndex();
        commands.SetPipeline(shadow);
        commands.SetRootConstant({ reinterpret_cast<const uint32_t*>(&constants), sizeof(constants) / 4 });
        commands.Read({ &normal, &Depth, &noise, &alpha });
        commands.Write(result);
        commands.Read({ &frame, &light, &drawBuffer, &materialBuffer, &textureBuffer, &vertices, &indexBuffer, &uv });
        commands.Dispatch(1, 1, 1);
        commands.SetPipeline(reader);
        commands.SetRootConstant({ result.GetSrvIndex(), output.GetUavIndex(), 0 });
        commands.Read(result);
        commands.Write(output);
        commands.Dispatch(1, 1, 1);
        commands.CopyBuffer(readback, 0, output, 0, 16);
        context.Wait(context.Submit(commands));
        const float* values = (const float*)readback.Get()->pCpuMappedAddress;
        ASSERT_NE(values, nullptr);
        EXPECT_FLOAT_EQ(values[0], constants.AoEnabled || (constants.AlphaTestMethod != 0 && scenario == 1) ? 1.0f : 0.0f);
        EXPECT_FLOAT_EQ(values[1], constants.AoEnabled ? 0.0f : 1.0f);
    }

    // Reuse the same scene to exercise the production raster shadow alpha test as well.
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::GPUPipeline raster =
        context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSIndirect" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSShadow" } },
                                                         .sourceDirectory = DirectoryOtherFiles,
                                                         .pFileName = "Lighting/ShadowMap.slang" },
                                         .Depth = { .depthTest = true, .depthWrite = true, .depthFunc = CMP_LEQUAL },
                                         .depthStencilFormat = hz::Format::D16_UNORM,
                                         .IndirectConstantCount = hz::IndirectDrawCommand::ConstantCount });
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    ASSERT_TRUE(raster.IsValid());
    const hz::RenderInstance identity;
    hz::GPUBuffer            instanceBuffer = input(&identity, sizeof(identity));
    const hz::IndirectDrawCommand arguments[] = { { .DrawId = 5, .VertexCount = 3, .InstanceCount = 1 },
                                                  { .DrawId = 6, .VertexCount = 3, .InstanceCount = 1 } };
    hz::GPUBuffer            indirect = context.CreateBuffer({ .Size = sizeof(arguments),
                                                               .pInitialData = arguments,
                                                               .initialDataSize = sizeof(arguments),
                                                               .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                               .StartState = RESOURCE_STATE_INDIRECT_ARGUMENT,
                                                               .Descriptors = DESCRIPTOR_TYPE_INDIRECT_BUFFER });
    hz::GPUTexture           shadowDepth = context.CreateTexture({ .Width = 1,
                                                                   .Height = 1,
                                                                   .Format = hz::Format::D16_UNORM,
                                                                   .StartState = RESOURCE_STATE_DEPTH_WRITE,
                                                                   .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                                                   .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                                                   .GetRenderTarget = true });
    ASSERT_TRUE(instanceBuffer.IsValid() && indirect.IsValid() && shadowDepth.IsValid());
    for (uint32_t scenario = 0; scenario < 3; ++scenario)
    {
        SCOPED_TRACE(scenario);
        hz::CommandList& commands = context.AcquireCommandList();
        commands.BeginRendering({ .colorAttachments = { { .pTexture = &alpha,
                                                          .loadAction = LOAD_ACTION_CLEAR,
                                                          .storeAction = STORE_ACTION_STORE,
                                                          .ClearValue = { .a = scenario == 2 ? 0.75f : 0.25f } } } });
        commands.EndRendering();
        commands.SetPipeline(raster);
        commands.Read(alpha);
        commands.Read({ &frame, &instanceBuffer, &materialBuffer, &textureBuffer, &drawBuffer, &vertices, &indexBuffer, &uv });
        commands.Indirect(indirect);
        commands.BeginRendering(
            { .depthAttachment = { .pTexture = &shadowDepth,
                                   .loadAction = LOAD_ACTION_CLEAR,
                                   .storeAction = STORE_ACTION_STORE,
                                   .ClearValue = { .Depth = 1 } } });
        commands.SetViewport(0, 0, 1, 1);
        commands.SetScissor(0, 0, 1, 1);
        commands.SetRootConstant({ 0, 0, 0, frame.GetSrvIndex(), instanceBuffer.GetSrvIndex(), materialBuffer.GetSrvIndex(),
                                   textureBuffer.GetSrvIndex(), sampler.GetIndex() });
        commands.SetRootConstant({ drawBuffer.GetSrvIndex() }, 11);
        commands.DrawIndirect(indirect, scenario ? sizeof(arguments[0]) : 0, 1);
        commands.EndRendering();
        commands.SetPipeline(reader);
        commands.SetRootConstant({ shadowDepth.GetSrvIndex(), output.GetUavIndex(), 0 });
        commands.Read(shadowDepth);
        commands.Write(output);
        commands.Dispatch(1, 1, 1);
        commands.CopyBuffer(readback, 0, output, 0, 16);
        context.Wait(context.Submit(commands));
        const float* values = (const float*)readback.Get()->pCpuMappedAddress;
        ASSERT_NE(values, nullptr);
        EXPECT_NEAR(values[0], scenario == 1 ? 1.0f : 0.5f, 2e-5f);
    }
}

TEST_F(SceneAssetLoaderTest, CookbookPpllSortsDepthRejectsOccludedFragmentsAndBoundsOverflow)
{
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::RenderContext context({ .pAppName = "CookbookPpllTest", .enableGpuValidation = true });
    hz::GPUPipeline   gather =
        context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSTransparent" } },
                                                         .sourceDirectory = DirectoryOtherFiles,
                                                         .pFileName = "Geometry/Transparency.slang" },
                                         .Depth = { .depthTest = true, .depthWrite = false, .depthFunc = CMP_LEQUAL },
                                         .depthStencilFormat = hz::Format::D32_SFLOAT });
    const auto compute = [&](const char* entry)
    {
        return context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = entry } },
                                                               .sourceDirectory = DirectoryOtherFiles,
                                                               .pFileName = "Geometry/Transparency.slang" } });
    };
    hz::GPUPipeline Clear = compute("ClearMain"), resolve = compute("ResolveMain");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    hz::GPUPipeline reader =
        context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP,
                                                                      .pSource = kCookbookTextureReadback,
                                                                      .sourceSize = sizeof(kCookbookTextureReadback) - 1,
                                                                      .pEntryPoint = "CSMain" } } } });
    ASSERT_TRUE(gather.IsValid() && Clear.IsValid() && resolve.IsValid() && reader.IsValid());
    const auto input = [&](const void* data, uint32_t Size, uint32_t stride = 0)
    {
        return context.CreateBuffer({ .Size = Size,
                                      .ElementCount = stride ? Size / stride : Size / 4,
                                      .StructStride = stride,
                                      .pInitialData = data,
                                      .initialDataSize = Size,
                                      .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                      .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                      .Descriptors = stride ? DESCRIPTOR_TYPE_BUFFER : DESCRIPTOR_TYPE_BUFFER_RAW });
    };
    const FrameData         camera = { .Eye = Vector4(0, 0, -1, 1), .Near = 0.01f, .Far = 1, .Width = 8, .Height = 8, .PreExposure = 0.25f };
    const LightingFrameData lighting;
    hz::RenderInstance      instances[2];
    instances[0].current = Matrix4::translation(Vector3(0, 0, 0.2f));
    instances[1].current = Matrix4::translation(Vector3(0, 0, 0.7f));
    hz::GpuMaterialData materials[2];
    for (hz::GpuMaterialData& material : materials)
    {
        material.AlphaMode = 2;
        material.BaseColorFactor[3] = 0.5f;
    }
    materials[0].EmissiveFactor[0] = materials[1].EmissiveFactor[1] = 1;
    const float    positions[] = { -1, -1, 0, 3, -1, 0, -1, 3, 0 };
    const uint32_t normals[] = { 0x80008000, 0x80008000, 0x80008000 }, texcoords[] = { 0, 0, 0 };
    hz::GPUBuffer  frame = input(&camera, sizeof(camera), sizeof(camera)), light = input(&lighting, sizeof(lighting), sizeof(lighting));
    hz::GPUBuffer  instanceBuffer = input(instances, sizeof(instances)), materialBuffer = input(materials, sizeof(materials));
    hz::GPUBuffer  vertices = input(positions, sizeof(positions)), normal = input(normals, sizeof(normals)),
                  uv = input(texcoords, sizeof(texcoords));
    hz::GPUSampler sampler = context.CreateSampler();
    const auto     image = [&](hz::Format Format, bool target)
    {
        return context.CreateTexture({ .Width = 8,
                                       .Height = 8,
                                       .Format = Format,
                                       .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                       .Descriptors = (DescriptorType)(DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE),
                                       .GetRenderTarget = target });
    };
    hz::GPUTexture heads = image(hz::Format::R32_UINT, false), result = image(Transparency::ColorFormat, false);
    hz::GPUTexture opaque = image(DeferredLighting::ColorFormat, true);
    hz::GPUTexture Depth = context.CreateTexture(
        { .Width = 8, .Height = 8, .Format = hz::Format::D32_SFLOAT, .StartState = RESOURCE_STATE_DEPTH_WRITE, .GetRenderTarget = true });
    hz::GPUBuffer counters =
        context.CreateBuffer({ .Size = 16,
                               .ElementCount = 4,
                               .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                               .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                               .Descriptors = (DescriptorType)(DESCRIPTOR_TYPE_BUFFER_RAW | DESCRIPTOR_TYPE_RW_BUFFER_RAW) });
    hz::GPUBuffer pixels = context.CreateBuffer({ .Size = 64 * 16,
                                                  .ElementCount = 64,
                                                  .StructStride = 16,
                                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                  .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                  .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer readback = context.CreateBuffer({ .Size = 64 * 16 + 16,
                                                    .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                    .StartState = RESOURCE_STATE_COPY_DEST,
                                                    .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryShaderSources, shaders.string().c_str());
    ClusteredLighting clusters(context);
    hz::FrameResources resources(context);
    hz::FrameUploadBuffer    uploadArena(resources);
    ASSERT_TRUE(resources.BeginFrame());

    LightingFrameData glassFrame;
    // Both lights cover the front glass, on opposite sides of it. Neither reaches the back pane.
    hz::RenderLight   glassLights[2];
    hz::GpuLightData  gpuLights[2];
    const uint32_t    ids[] = { 0, 1 };
    for (uint32_t i = 0; i < 2; ++i)
    {
        const Vector3 pos(0.125f, 0.125f, i ? 0.28f : 0.12f);
        glassLights[i].transform = Matrix4::translation(pos);
        glassLights[i].ready = 1;
        glassLights[i].InfluenceRadius = 0.20f;
        gpuLights[i] = { .PositionAndInvRadius = Vector4(pos, 5), .DirectionAndType = Vector4(0, 0, -1, 1), .Color = Vector4(1, 1, 1, 0) };
    }
    FrameData clusterCamera = camera;
    clusterCamera.ViewProjection.setRow(3, Vector4(0, 0, 1, 0));
    hz::GPUBuffer masks = context.CreateBuffer(ClusteredLighting::GetTileMaskDesc().Resolve(clusterCamera.Width, clusterCamera.Height));
    ASSERT_TRUE(clusters.Prepare(glassFrame, uploadArena, masks, glassLights, ids, clusterCamera));
    std::vector<uint32_t>    glassIndices(std::begin(ids), std::end(ids));
    const hz::Span<uint32_t> glassOrder = clusters.GetLightIndices();
    glassIndices.insert(glassIndices.end(), glassOrder.begin(), glassOrder.end());
    const hz::GPUBuffer     glassBuffer = input(gpuLights, sizeof(gpuLights)),
                            glassIds = input(glassIndices.data(), uint32_t(glassIndices.size() * sizeof(uint32_t)));
    glassFrame.LocalLightsSrv = glassBuffer.GetSrvIndex();
    glassFrame.LocalLightCount = 2;
    glassFrame.ActiveLocalLightsSrv = glassIds.GetSrvIndex();
    const hz::GPUBuffer glassLighting = input(&glassFrame, sizeof(glassFrame), sizeof(glassFrame));
    for (uint32_t scenario = 0; scenario < 5; ++scenario)
    {
        SCOPED_TRACE(scenario);
        const uint32_t Capacity = scenario == 3 ? 1 : 128;
        hz::GPUBuffer  nodes =
            context.CreateBuffer({ .Size = Capacity * 16,
                                   .ElementCount = Capacity * 4,
                                   .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                   .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                   .Descriptors = (DescriptorType)(DESCRIPTOR_TYPE_BUFFER_RAW | DESCRIPTOR_TYPE_RW_BUFFER_RAW) });
        hz::CommandList& commands = context.AcquireCommandList();
        commands.BeginRendering({ .colorAttachments = { { .pTexture = &opaque,
                                                          .loadAction = LOAD_ACTION_CLEAR,
                                                          .storeAction = STORE_ACTION_STORE,
                                                          .ClearValue = { .b = camera.PreExposure, .a = 1 } } } });
        commands.EndRendering();
        uint32_t constants[28];
        for (uint32_t& value : constants)
        {
            value = UINT32_MAX;
        }
        constants[3] = frame.GetSrvIndex();
        constants[4] = instanceBuffer.GetSrvIndex();
        constants[5] = materialBuffer.GetSrvIndex();
        constants[7] = sampler.GetIndex();
        constants[8] = vertices.GetSrvIndex();
        constants[9] = normal.GetSrvIndex();
        constants[10] = uv.GetSrvIndex();
        constants[12] = heads.GetUavIndex();
        constants[13] = counters.GetUavIndex();
        constants[14] = nodes.GetUavIndex();
        constants[15] = Capacity;
        const hz::GPUBuffer& surfaceLighting = scenario == 4 ? glassLighting : light;
        constants[16] = surfaceLighting.GetSrvIndex();
        if (scenario == 4)
        {
            hz::FrameGraph graph(&context);
            ASSERT_TRUE(graph.Begin(clusterCamera.Width, clusterCamera.Height));
            ClusteredLighting::Outputs maskOutput;
            clusters.AddPass(graph,
                             { .Camera = clusterCamera,
                               .TileLightBitMasks = masks,
                               .Lights = glassBuffer,
                               .ActiveLights = glassIds,
                               .ActiveLocalLightCount = glassFrame.LocalLightCount },
                             maskOutput);
            EXPECT_EQ(maskOutput.TileLightBitMasks.Index, graph.Import(masks, true).Index);
            ASSERT_TRUE(graph.Execute(commands));
        }
        commands.SetPipeline(Clear);
        commands.SetRootConstant(constants);
        commands.Write(heads);
        commands.Write(counters);
        commands.Dispatch(1, 1, 1);
        commands.Write(heads);
        commands.Read({ &frame, &surfaceLighting, &instanceBuffer, &materialBuffer, &vertices, &normal, &uv,
                           &glassBuffer, &glassIds, &uploadArena.GetBuffer(), &masks });
        commands.Write({ &counters, &nodes });
        commands.BeginRendering(
            { .depthAttachment = { .pTexture = &Depth,
                                   .loadAction = LOAD_ACTION_CLEAR,
                                   .storeAction = STORE_ACTION_STORE,
                                   .ClearValue = { .Depth = scenario == 2 ? 0.5f : 1.0f } } });
        commands.SetViewport(0, 0, 8, 8);
        commands.SetScissor(0, 0, 8, 8);
        commands.SetPipeline(gather);
        for (uint32_t Draw = 0; Draw < 2; ++Draw)
        {
            constants[0] = constants[1] = scenario == 1 ? 1 - Draw : Draw;
            commands.SetRootConstant(constants);
            commands.Draw(3);
        }
        commands.EndRendering();
        constants[12] = heads.GetSrvIndex();
        constants[14] = nodes.GetSrvIndex();
        constants[23] = opaque.GetSrvIndex();
        constants[24] = constants[25] = constants[27] = 0;
        constants[26] = result.GetUavIndex();
        commands.SetPipeline(resolve);
        commands.SetRootConstant(constants);
        commands.Read({ &heads, &opaque });
        commands.Write(result);
        commands.Read(nodes);
        commands.Write(counters);
        commands.Dispatch(1, 1, 1);
        commands.SetPipeline(reader);
        commands.SetRootConstant({ result.GetSrvIndex(), pixels.GetUavIndex(), 0 });
        commands.Read(result);
        commands.Write(pixels);
        commands.Dispatch(1, 1, 1);
        commands.CopyBuffer(readback, 0, pixels, 0, 64 * 16);
        commands.CopyBuffer(readback, 64 * 16, counters, 0, 16);
        context.Wait(context.Submit(commands));
        const float*    color = (const float*)readback.Get()->pCpuMappedAddress;
        const uint32_t* stats = (const uint32_t*)((const uint8_t*)color + 64 * 16);
        EXPECT_EQ(stats[0], scenario == 2 ? 64u : 128u);
        EXPECT_EQ(stats[1], scenario == 3 ? 127u : 0u);
        EXPECT_EQ(stats[2], 0u);
        double sum[3] = {};
        for (uint32_t pixel = 0; pixel < 64; ++pixel)
        {
            for (uint32_t channel = 0; channel < 3; ++channel)
            {
                sum[channel] += color[pixel * 4 + channel] / camera.PreExposure;
            }
            if (scenario < 3)
            {
                EXPECT_NEAR(color[pixel * 4] / camera.PreExposure, 0.5, 1e-5);
                EXPECT_NEAR(color[pixel * 4 + 1] / camera.PreExposure, scenario == 2 ? 0.0 : 0.25, 1e-5);
                EXPECT_NEAR(color[pixel * 4 + 2] / camera.PreExposure, scenario == 2 ? 0.5 : 0.25, 1e-5);
            }
        }
        if (scenario == 4)
        {
            EXPECT_GT(sum[0], 32.0);
        }
        if (scenario == 3)
        {
            EXPECT_NEAR(sum[0] + sum[1], 0.5, 1e-5);
            EXPECT_NEAR(sum[2], 63.5, 1e-5);
        }
    }
}

TEST_F(SceneAssetLoaderTest, CookbookPostExposureToneMapsAndBloomChainValues)
{
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::RenderContext context({ .pAppName = "CookbookPostTest", .enableGpuValidation = true });
    const auto        compute = [&](const char* file, const char* entry)
    {
        return context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = entry } },
                                                               .sourceDirectory = DirectoryOtherFiles,
                                                               .pFileName = file } });
    };
    hz::GPUPipeline adapt = compute("PostProcess/Luminance.slang", "CSAdapt");
    hz::GPUPipeline histogramPipeline = compute("PostProcess/LuminanceHistogram.slang", "CSMain");
    hz::GPUPipeline downsample = compute("PostProcess/BloomDownsample.slang", "CSMain");
    hz::GPUPipeline upsample = compute("PostProcess/BloomUpsample.slang", "CSMain");
    hz::GPUPipeline tone =
        context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                                                         .sourceDirectory = DirectoryOtherFiles,
                                                         .pFileName = "PostProcess/ToneMap.slang" },
                                         .colorTargets = { { .Format = hz::Format::R32G32B32A32_SFLOAT } } });
    hz::GPUPipeline deferred =
        context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                                                         .sourceDirectory = DirectoryOtherFiles,
                                                         .pFileName = "Lighting/DeferredLighting.slang" },
                                         .colorTargets = { { .Format = DeferredLighting::ColorFormat } } });
    const std::filesystem::path editorShaders = shaders.parent_path().parent_path() / "Editor/Shaders";
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, editorShaders.string().c_str());
    hz::GPUPipeline outline = context.CreateGraphicsPipeline({
        .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" }, { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                        .sourceDirectory = DirectoryOtherFiles, .pFileName = "SelectionOutline.slang" },
        .colorTargets = { { .Format = hz::Format::R32G32B32A32_SFLOAT, .srcFactor = BC_SRC_ALPHA, .dstFactor = BC_ONE_MINUS_SRC_ALPHA } } });
    ASSERT_TRUE(outline.IsValid());
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());

    const char seedSource[] = R"hlsl(
        cbuffer RootConstant0 { uint outputIndex; uint peakX; };
        [numthreads(8,8,1)] void CSMeteringScene(uint3 id : SV_DispatchThreadID) {
            RWTexture2D<float4> output = ResourceDescriptorHeap[outputIndex];
            uint w,h; output.GetDimensions(w,h);
            if(id.x < w && id.y < h) {
                float luminance = id.x < 32 ? 0.0 : id.x == 32 ? 0.125 : id.x == 64 ? 1048576.0 : 1024.0;
                output[id.xy] = float4(luminance.xxx / 1024.0, 1.0);
            }
        }
        [numthreads(6,1,1)] void CSSelectionMask(uint3 id : SV_DispatchThreadID) {
            RWTexture2D<float> output = ResourceDescriptorHeap[outputIndex];
            output[id.xy] = id.x < 3 ? 1.0 : 0.0;
        }
        [numthreads(8,8,1)] void CSMovingPeak(uint3 id : SV_DispatchThreadID) {
            RWTexture2D<float4> output = ResourceDescriptorHeap[outputIndex];
            uint w,h; output.GetDimensions(w,h);
            float3 peak = peakX == 0 ? float3(asfloat(0x7fc00000), 0, 0) : (peakX == 1 ? 270.0 : 135.0).xxx;
            if(id.x < w && id.y < h) output[id.xy] = float4(all(id.xy == uint2(min(peakX, 1u), 0)) ? peak : float3(0,0,0), 1);
        }
    )hlsl";
    const auto helper = [&](const char* source, uint32_t Size, const char* entry)
    {
        return context.CreateComputePipeline(
            { .shaderDesc = {
                  .stages = { { .stage = SHADER_STAGE_COMP, .pSource = source, .sourceSize = Size, .pEntryPoint = entry } } } });
    };

    hz::GPUPipeline seedHistogramInput = helper(seedSource, sizeof(seedSource) - 1, "CSMeteringScene");
    hz::GPUPipeline seedSelection = helper(seedSource, sizeof(seedSource) - 1, "CSSelectionMask");
    hz::GPUPipeline movingPeak = helper(seedSource, sizeof(seedSource) - 1, "CSMovingPeak");
    hz::GPUPipeline reader = helper(kCookbookTextureReadback, sizeof(kCookbookTextureReadback) - 1, "CSMain");
    ASSERT_TRUE(adapt.IsValid() && histogramPipeline.IsValid() && downsample.IsValid() &&
                upsample.IsValid() && tone.IsValid() && seedHistogramInput.IsValid() && movingPeak.IsValid() && reader.IsValid() &&
                deferred.IsValid());
    const auto image = [&](uint32_t Width, uint32_t Height, hz::Format Format)
    {
        return context.CreateTexture({ .Width = Width,
                                       .Height = Height,
                                       .Format = Format,
                                       .StartState = RESOURCE_STATE_RENDER_TARGET,
                                       .Descriptors = (DescriptorType)(DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE),
                                       .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                       .GetRenderTarget = true });
    };
    constexpr hz::Format rgba = hz::Format::R32G32B32A32_SFLOAT, scalar = hz::Format::R32_SFLOAT;
    hz::GPUTexture       source = image(1, 1, rgba), black = image(1, 1, rgba), average = image(1, 1, scalar), mapped = image(1, 1, rgba);
    hz::GPUTexture       histogramInput = image(65, 3, rgba), histogram = image(64, 4, hz::Format::R32_UINT);
    hz::GPUTexture       previous = image(1, 1, scalar), adapted = image(1, 1, scalar);
    hz::GPUTexture       impulse = image(9, 9, rgba), blurred = image(9, 9, PostEffects::BloomFormat);
    hz::GPUSampler       sampler = context.CreateSampler(
        { .AddressU = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressV = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressW = ADDRESS_MODE_CLAMP_TO_EDGE });
    hz::GPUBuffer output = context.CreateBuffer({ .Size = 256 * 16,
                                                  .ElementCount = 256,
                                                  .StructStride = 16,
                                                  .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                  .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                  .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer readback = context.CreateBuffer({ .Size = 256 * 16,
                                                    .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                    .StartState = RESOURCE_STATE_COPY_DEST,
                                                    .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });

    hz::GPUTexture peakSource = image(2, 2, rgba), peakBright = image(1, 1, PostEffects::BloomFormat);
    hz::GPUTexture peakNormal = image(1, 1, rgba), peakBase = image(1, 1, rgba);

    hz::GPUTexture    packedLighting = image(1, 1, DeferredLighting::ColorFormat);
    const FrameData   peakCamera = { .Eye = Vector4(0, 0, 2, 1), .Near = 0.01f, .Far = 2, .Width = 1, .Height = 1, .PreExposure = 1e-5f };
    LightingFrameData peakLight;
    peakLight.LightDirection = Vector4(0, 0, -1, 100000);
    const auto Upload = [&](const void* data, uint32_t Size)
    {
        return context.CreateBuffer({ .Size = Size,
                                      .ElementCount = 1,
                                      .StructStride = Size,
                                      .pInitialData = data,
                                      .initialDataSize = Size,
                                      .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                      .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                      .Descriptors = DESCRIPTOR_TYPE_BUFFER });
    };
    hz::GPUBuffer    peakFrame = Upload(&peakCamera, sizeof(peakCamera)), peakLighting = Upload(&peakLight, sizeof(peakLight));
    hz::GpuLightData lights[] = {
        { .PositionAndInvRadius = Vector4(0.0f), .DirectionAndType = Vector4(0, 0, -1, 0), .Color = Vector4(1, 0, 0, 0) },
        { .PositionAndInvRadius = Vector4(0.0f, 0.0f, 1.18f, 0.01f),
          .DirectionAndType = Vector4(0, 0, -1, 1),
          .Color = Vector4(0, 1, 0, 0) },
        { .PositionAndInvRadius = Vector4(0.0f, 0.0f, 1.18f, 0.01f),
          .DirectionAndType = Vector4(0, 0, -1, 2),
          .Color = Vector4(0, 0, 1, 0),
          .SpotAngles = float2(0.5f, 4.0f) },
        { .PositionAndInvRadius = Vector4(0.0f, 0.0f, 1.18f, 4.0f),
          .DirectionAndType = Vector4(0, 0, -1, 1),
          .Color = Vector4(10, 10, 10, 0) },
        { .PositionAndInvRadius = Vector4(0.0f, 0.0f, 1.18f, 0.01f),
          .DirectionAndType = Vector4(1, 0, 0, 2),
          .Color = Vector4(10, 10, 10, 0),
          .SpotAngles = float2(0.5f, 4.0f) },
        { .DirectionAndType = Vector4(0, 0, -1, 0), .Color = Vector4(10, 10, 10, 0) },
        { .DirectionAndType = Vector4(0, 0, -1, 0), .Color = Vector4(10, 10, 10, 0) },
    };
    const hz::GPUBuffer lightList = context.CreateBuffer({ .Size = sizeof(lights),
                                                           .ElementCount = TF_ARRAY_COUNT(lights) * (sizeof(hz::GpuLightData) / sizeof(uint32_t)),
                                                           .pInitialData = lights,
                                                           .initialDataSize = sizeof(lights),
                                                           .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                                           .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                                           .Descriptors = DESCRIPTOR_TYPE_BUFFER_RAW });
    const uint32_t activeLights[] = { 4, 0, 2, 1, 3, 5 };
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryShaderSources, shaders.string().c_str());
    ClusteredLighting clusters(context);
    hz::FrameResources resources(context);
    hz::FrameUploadBuffer    uploadArena(resources);
    ASSERT_TRUE(resources.BeginFrame());

    LightingFrameData localFrame = { .LightDirection = Vector4(0, 0, -1, 1), .LightColor = Vector4(1, 0, 0, 1) };
    hz::RenderLight   sourceLights[TF_ARRAY_COUNT(lights)];
    for (uint32_t i = 0; i < TF_ARRAY_COUNT(lights); ++i)
    {
        sourceLights[i].Type = hz::LightType(int(float(lights[i].DirectionAndType.getW())));
        sourceLights[i].transform = Matrix4::translation(lights[i].PositionAndInvRadius.getXYZ());
        const float invRadius = lights[i].PositionAndInvRadius.getW();
        sourceLights[i].InfluenceRadius = invRadius > 0 ? 1.0f / invRadius : 0;
        sourceLights[i].ready = 1;
    }
    FrameData clusterCamera = peakCamera;
    clusterCamera.PreExposure = 1.0f;
    const hz::GPUBuffer localCamera = Upload(&clusterCamera, sizeof(clusterCamera));
    clusterCamera.ViewProjection.setRow(3, Vector4(0, 0, 1, 0));
    hz::GPUBuffer masks = context.CreateBuffer(ClusteredLighting::GetTileMaskDesc().Resolve(clusterCamera.Width, clusterCamera.Height));
    ASSERT_TRUE(clusters.Prepare(localFrame, uploadArena, masks, sourceLights, activeLights, clusterCamera));
    std::vector<uint32_t>    localIndices = { 4, 2, 1, 3 };
    const uint32_t           localCount = uint32_t(localIndices.size());
    const hz::Span<uint32_t> localOrder = clusters.GetLightIndices();
    localIndices.insert(localIndices.end(), localOrder.begin(), localOrder.end());
    const uint32_t      localIndexBytes = uint32_t(localIndices.size() * sizeof(uint32_t));
    const hz::GPUBuffer activeLightList = context.CreateBuffer({ .Size = localIndexBytes,
                                                                 .ElementCount = uint32_t(localIndices.size()),
                                                                 .pInitialData = localIndices.data(),
                                                                 .initialDataSize = localIndexBytes,
                                                                 .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                                                 .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                                                 .Descriptors = DESCRIPTOR_TYPE_BUFFER_RAW });
    ASSERT_TRUE(lightList.IsValid() && activeLightList.IsValid());
    localFrame.LocalLightsSrv = lightList.GetSrvIndex();
    localFrame.LocalLightCount = localCount;
    localFrame.ActiveLocalLightsSrv = activeLightList.GetSrvIndex();
    const hz::GPUBuffer localLighting = Upload(&localFrame, sizeof(localFrame));
    hz::CommandList& commands = context.AcquireCommandList();
    const auto       Clear = [&](const hz::GPUTexture& texture, float value)
    {
        commands.BeginRendering({ .colorAttachments = { { .pTexture = &texture,
                                                          .loadAction = LOAD_ACTION_CLEAR,
                                                          .storeAction = STORE_ACTION_STORE,
                                                          .ClearValue = { .r = value, .g = value, .b = value, .a = 1 } } } });
        commands.EndRendering();
    };
    Clear(source, 1.2f);
    Clear(black, 0);
    Clear(average, 0.18f);
    const auto read = [&](const hz::GPUTexture& texture, uint32_t offset)
    {
        commands.SetPipeline(reader);
        commands.SetRootConstant({ texture.GetSrvIndex(), output.GetUavIndex(), offset });
        commands.Read(texture);
        commands.Write(output);
        commands.Dispatch((texture.GetWidth() + 7) / 8, (texture.GetHeight() + 7) / 8, 1);
    };
    struct ToneConstants
    {
        uint32_t source, average, bloom, sampler, mode;
        float    exposure = 1, bloomStrength = 0, maxWhite = 2, P = 1, a = 1.05f, m = 0.1f, l = 0.8f, c = 3, b = 0, compression = 0.8f,
              desaturation = 0.15f;
        uint32_t outputMode = 0, encodeSRGB = 0;
        float    paperWhite = 200, peak = 1000;
    } toneConstants = { source.GetSrvIndex(), average.GetSrvIndex(), black.GetSrvIndex(), sampler.GetIndex(), 0 };
    for (uint32_t mode = 0; mode < 4; ++mode)
    {
        commands.Read({ &source, &average, &black });
        commands.BeginRendering(
            { .colorAttachments = { { .pTexture = &mapped, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } });
        commands.SetViewport(0, 0, 1, 1);
        commands.SetScissor(0, 0, 1, 1);
        commands.SetPipeline(tone);
        toneConstants.mode = mode;
        commands.SetRootConstant({ (const uint32_t*)&toneConstants, sizeof(toneConstants) / 4 });
        commands.Draw(3);
        commands.EndRendering();
        read(mapped, mode);
    }
    hz::GPUTexture selection = image(6, 1, scalar), outlined = image(6, 1, rgba);
    commands.SetPipeline(seedSelection);
    commands.SetRootConstant({ selection.GetUavIndex() });
    commands.Write(selection);
    commands.Dispatch(1, 1, 1);
    Clear(outlined, 1.2f);
    commands.Read(selection);
    commands.BeginRendering(
        { .colorAttachments = { { .pTexture = &outlined, .loadAction = LOAD_ACTION_LOAD, .storeAction = STORE_ACTION_STORE } } });
    commands.SetViewport(0, 0, 6, 1);
    commands.SetScissor(0, 0, 6, 1);
    commands.SetPipeline(outline);
    commands.SetRootConstant({ selection.GetSrvIndex(), sampler.GetIndex(), 0, 0, 0, 0 });
    commands.Draw(3);
    commands.EndRendering();
    read(outlined, 190);



    // Normal incidence, white dielectric, specular 8/16. Test the smooth limit and a rough lobe as well as the HDR peak.
    hz::FrameGraph graph(&context);
    ASSERT_TRUE(graph.Begin(clusterCamera.Width, clusterCamera.Height));
    ClusteredLighting::Outputs maskOutput;
    clusters.AddPass(graph,
                     { .Camera = clusterCamera,
                       .TileLightBitMasks = masks,
                       .Lights = lightList,
                       .ActiveLights = activeLightList,
                       .ActiveLocalLightCount = localCount },
                     maskOutput);
    EXPECT_EQ(maskOutput.TileLightBitMasks.Index, graph.Import(masks, true).Index);
    ASSERT_TRUE(graph.Execute(commands));
    constexpr uint32_t roughnessCodes[] = { 0, 51, 255, 255, 0 };
    constexpr uint32_t lightingOffsets[] = { 182, 15, 183, 184, 186 };
    uint32_t           peakConstants[15];
    for (uint32_t& value : peakConstants)
    {
        value = UINT32_MAX;
    }
    peakConstants[0] = peakFrame.GetSrvIndex();
    peakConstants[1] = peakLighting.GetSrvIndex();
    peakConstants[2] = black.GetSrvIndex();
    peakConstants[3] = peakNormal.GetSrvIndex();
    peakConstants[4] = peakBase.GetSrvIndex();
    peakConstants[5] = average.GetSrvIndex();
    for (uint32_t probe = 0; probe < TF_ARRAY_COUNT(roughnessCodes); ++probe)
    {
        commands.BeginRendering({ .colorAttachments = { { .pTexture = &peakNormal,
                                                          .loadAction = LOAD_ACTION_CLEAR,
                                                          .storeAction = STORE_ACTION_STORE,
                                                          .ClearValue = { .r = .5f,
                                                                          .g = .5f,
                                                                          .b = float(roughnessCodes[probe]) / 1023.0f,
                                                                          .a = 2.0f / 3.0f } },
                                                        { .pTexture = &peakBase,
                                                          .loadAction = LOAD_ACTION_CLEAR,
                                                          .storeAction = STORE_ACTION_STORE,
                                                          .ClearValue = { .r = 1, .g = 1, .b = 1, .a = 0 } } } });
        commands.EndRendering();
        const hz::GPUBuffer& lighting = probe == 3 ? localLighting : peakLighting;
        const hz::GPUBuffer& camera = probe >= 3 ? localCamera : peakFrame;
        peakConstants[0] = camera.GetSrvIndex();
        peakConstants[1] = lighting.GetSrvIndex();
        commands.SetPipeline(deferred);
        commands.Read({ &black, &average, &peakNormal, &peakBase });
        commands.Read({ &camera, &lighting, &lightList, &activeLightList, &uploadArena.GetBuffer(),
                           &masks });
        commands.BeginRendering(
            { .colorAttachments = { { .pTexture = &packedLighting, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } });
        commands.SetViewport(0, 0, 1, 1);
        commands.SetScissor(0, 0, 1, 1);
        commands.SetRootConstant(peakConstants);
        commands.Draw(3);
        commands.EndRendering();
        read(packedLighting, lightingOffsets[probe]);
    }
    const auto buildHistogram = [&](const hz::GPUTexture& input)
    {
        commands.SetPipeline(histogramPipeline);
        commands.SetRootConstant({ input.GetSrvIndex(), histogram.GetUavIndex(), std::bit_cast<uint32_t>(1024.0f) });
        commands.Read(input);
        commands.Write(histogram);
        commands.Dispatch(histogram.GetHeight(), 1, 1);
    };
    const hz::GPUBuffer exposureScale = context.CreateBuffer({ .Size = sizeof(float), .ElementCount = 1, .StructStride = sizeof(float),
        .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY, .StartState = RESOURCE_STATE_UNORDERED_ACCESS, .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    const auto adaptExposure = [&](bool historyValid, float seconds, uint32_t offset)
    {

        const uint32_t bindings[] = { commands.Read(&histogram), commands.Write(&adapted),
                                      commands.Read(historyValid ? &previous : nullptr), std::bit_cast<uint32_t>(seconds),
                                      commands.Write(exposureScale), std::bit_cast<uint32_t>(2.0f) };
        commands.SetPipeline(adapt);
        commands.SetRootConstant(bindings);
        commands.Dispatch(1, 1, 1);
        read(adapted, offset);
    };
    buildHistogram(black);
    adaptExposure(false, 0.0f, 8);
    commands.SetPipeline(seedHistogramInput);
    commands.SetRootConstant({ histogramInput.GetUavIndex() });
    commands.Write(histogramInput);
    commands.Dispatch(9, 1, 1);
    buildHistogram(histogramInput);
    adaptExposure(false, 0.0f, 12);
    Clear(previous, 128.0f);
    adaptExposure(true, 1.0f / 3.0f, 13);
    Clear(previous, 8192.0f);
    adaptExposure(true, 1.0f, 14);
    Clear(previous, 512.0f);
    adaptExposure(true, 1.0f / 60.0f, 9);
    struct DownsampleConstants
    {
        uint32_t input, output, sampler, adapted, threshold, autoExposure;
        float    exposure;
    };
    struct UpsampleConstants
    {
        uint32_t down, input, output, sampler;
    };
    // Bloom chain: the 2x2 box keeps a constant, and the tent upsample adds it back on top of its own level.
    hz::GPUTexture bloomSmall = image(4, 4, PostEffects::BloomFormat), bloomWide = image(9, 9, PostEffects::BloomFormat);
    Clear(impulse, 2.0f);
    Clear(bloomWide, 1.0f);
    const DownsampleConstants boxConstants = { impulse.GetSrvIndex(), bloomSmall.GetUavIndex(), sampler.GetIndex(),
                                               average.GetSrvIndex(), 0, 0, 1 };
    commands.SetPipeline(downsample);
    commands.SetRootConstant({ (const uint32_t*)&boxConstants, sizeof(boxConstants) / 4 });
    commands.Read({ &impulse, &average });
    commands.Write(bloomSmall);
    commands.Dispatch(1, 1, 1);
    const UpsampleConstants tentConstants = { bloomWide.GetSrvIndex(), bloomSmall.GetSrvIndex(), blurred.GetUavIndex(), sampler.GetIndex() };
    commands.SetPipeline(upsample);
    commands.SetRootConstant({ (const uint32_t*)&tentConstants, sizeof(tentConstants) / 4 });
    commands.Read({ &bloomWide, &bloomSmall });
    commands.Write(blurred);
    commands.Dispatch(1, 1, 1);
    read(blurred, 16);
    // Real output shader: retain the HDR shoulder for gray 1.2 above paper white.
    toneConstants.mode = 0;
    toneConstants.paperWhite = 203;
    toneConstants.peak = 1000;
    for (uint32_t mode = 1; mode <= 2; ++mode)
    {
        toneConstants.outputMode = mode;
        commands.SetPipeline(tone);
        commands.Read({ &source, &average, &black });
        commands.BeginRendering(
            { .colorAttachments = { { .pTexture = &mapped, .loadAction = LOAD_ACTION_DONTCARE, .storeAction = STORE_ACTION_STORE } } });
        commands.SetViewport(0, 0, 1, 1);
        commands.SetScissor(0, 0, 1, 1);
        commands.SetRootConstant({ reinterpret_cast<const uint32_t*>(&toneConstants), sizeof(toneConstants) / 4 });
        commands.Draw(3);
        commands.EndRendering();
        read(mapped, 177 + mode);
    }
    // A 2x2 footprint is one box step: a 270 texel keeps a quarter and the soft knee passes 66.5; a NaN texel is dropped.
    for (uint32_t x = 0; x < 3; ++x)
    {
        commands.SetPipeline(movingPeak);
        commands.SetRootConstant({ peakSource.GetUavIndex(), x });
        commands.Write(peakSource);
        commands.Dispatch(1, 1, 1);
        const DownsampleConstants movingConstants = { peakSource.GetSrvIndex(), peakBright.GetUavIndex(), sampler.GetIndex(),
                                                      average.GetSrvIndex(), 1, 1, x == 2 ? 2.0f : 1.0f };
        commands.SetPipeline(downsample);
        commands.SetRootConstant({ (const uint32_t*)&movingConstants, sizeof(movingConstants) / 4 });
        commands.Read({ &peakSource, &average });
        commands.Write(peakBright);
        commands.Dispatch(1, 1, 1);
        read(peakBright, x == 2 ? 185 : 180 + x);
    }
    // Two wide levels would already saturate R11G11B10 if accumulated before exposure.
    Clear(peakSource, 49152.0f);
    const DownsampleConstants bright = { peakSource.GetSrvIndex(), peakBright.GetUavIndex(), sampler.GetIndex(), average.GetSrvIndex(),
                                         1, 0, 1.0f / 1024.0f };
    commands.SetPipeline(downsample);
    commands.SetRootConstants(bright);
    commands.Read({ &peakSource, &average });
    commands.Write(peakBright);
    commands.Dispatch(1, 1, 1);
    const hz::GPUTexture combined = image(1, 1, PostEffects::BloomFormat);
    commands.SetPipeline(upsample);
    commands.SetRootConstant({ peakBright.GetSrvIndex(), peakBright.GetSrvIndex(), combined.GetUavIndex(), sampler.GetIndex() });
    commands.Read(peakBright);
    commands.Write(combined);
    commands.Dispatch(1, 1, 1);
    read(combined, 189);
    Clear(peakSource, 1000000.0f);
    const DownsampleConstants overflow = { peakSource.GetSrvIndex(), peakBright.GetUavIndex(), sampler.GetIndex(), average.GetSrvIndex(), 0, 0, 1 };
    commands.SetPipeline(downsample);
    commands.SetRootConstants(overflow);
    commands.Read({ &peakSource, &average });
    commands.Write(peakBright);
    commands.Dispatch(1, 1, 1);
    read(peakBright, 187);

    commands.CopyBuffer(readback, 0, output, 0, 256 * 16);
    commands.CopyBuffer(readback, 188 * 16, exposureScale, 0, sizeof(float));

    context.Wait(context.Submit(commands));
    const float* values = (const float*)readback.Get()->pCpuMappedAddress;
    ASSERT_NE(values, nullptr);
    EXPECT_NEAR(values[188 * 4], 2.0f * 0.18f / values[9 * 4], 1e-8f);
    for (uint32_t channel = 0; channel < 3; ++channel)
    {
        EXPECT_FLOAT_EQ(values[185 * 4 + channel], values[181 * 4 + channel]);
        EXPECT_FLOAT_EQ(values[189 * 4 + channel], 94.0f);
    }
    for (uint32_t x = 0; x < 2; ++x)
    {
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            EXPECT_FLOAT_EQ(values[(180 + x) * 4 + channel], x == 0 ? 0.0f : 66.0f) << x;
        }
    }
    // Cookbook shared/Tonemap.h reference goldens: gray 1.2, white 2 and default Uchimura/PBR-neutral controls, linear SDR.
    const double golden[] = { 1.2, 0.7090909090909091, 0.9839406668663332, 0.91 };
    for (uint32_t mode = 0; mode < 4; ++mode)
    {
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            EXPECT_NEAR(values[mode * 4 + channel], golden[mode], 2e-5) << mode;
        }
    }
    EXPECT_FLOAT_EQ(values[8 * 4], std::exp2(-10.0f));
    // Offline double goldens: shoulder -> 242.58323517119788 nits; ST2084 PQ and nits/80 respectively.
    const double hdrGolden[] = { 0.5993841391362755, 3.0322904396399735 };
    for (uint32_t mode = 0; mode < 2; ++mode)
    {
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            EXPECT_NEAR(values[(178 + mode) * 4 + channel], hdrGolden[mode], 2e-5) << mode << ":" << channel;
        }
    }
    // At normal incidence the grazing term is zero. Evaluate the analytic directional albedo in double precision.
    const double f0 = 0.08 * 8.0 / 16.0, pi = 3.141592653589793;
    for (uint32_t probe = 0; probe < TF_ARRAY_COUNT(roughnessCodes); ++probe)
    {
        if (probe == 4)
        {
            for (uint32_t channel = 0; channel < 3; ++channel)
            {
                EXPECT_FLOAT_EQ(values[186 * 4 + channel], channel == 2 ? 64512.0f : 65024.0f);
                EXPECT_FLOAT_EQ(values[187 * 4 + channel], channel == 2 ? 64512.0f : 65024.0f);
            }
            continue;
        }
        const double roughness = roughnessCodes[probe] / 255.0;
        const double albedo = roughness > 0.0 ? 1.0 - std::pow(roughness, 1.0 / roughness) * ((roughness + 0.0266916) / 1.466495)
                                             : 1.0;
        const double specularWeight = 1.0 + f0 * (1.0 - albedo) / albedo;
        const double diffuseWeight = 1.0 - specularWeight * albedo * f0;
        const double alphaSquared = std::fmax(std::pow(roughness, 4), 2e-6);
        // The last probe has 1 lux of each RGB primary from the directional, point and spot lights.
        const double illuminance = probe >= 3 ? 1.0 : 100000.0;
        const double expected = illuminance * (diffuseWeight / pi + specularWeight * f0 / (4.0 * pi * alphaSquared));
        for (uint32_t channel = 0; channel < 3; ++channel)
        {
            const float value = values[lightingOffsets[probe] * 4 + channel] / (probe == 3 ? 1.0f : peakCamera.PreExposure);
            EXPECT_TRUE(std::isfinite(value));
            EXPECT_NEAR(value, expected, expected / (channel == 2 ? 32.0 : 64.0)) << roughness;
        }
    }
    for (uint32_t x = 0; x < 6; ++x)
    {
        const float* color = values + (190 + x) * 4;
        const bool edge = x == 1 || x == 2;
        EXPECT_NEAR(color[0], edge ? 1.0f : 1.2f, 1e-5f);
        EXPECT_NEAR(color[1], edge ? 0.32f : 1.2f, 1e-5f);
        EXPECT_NEAR(color[2], edge ? 0.02f : 1.2f, 1e-5f);
    }
    EXPECT_GT(values[15 * 4] / peakCamera.PreExposure, 65504.0f);
    EXPECT_NEAR(values[12 * 4], 1024.0f, 0.01f); // Black background and both outliers are excluded.
    EXPECT_NEAR(values[13 * 4], 256.0f, 0.01f);
    EXPECT_NEAR(values[14 * 4], 4096.0f, 0.05f);
    EXPECT_NEAR(values[9 * 4], 512.0f * std::exp2(3.0f / (60.0f * 1.5f)), 0.01f);
    // 2x2 box of 2.0 plus a 3x3 tent of 2.0 on top of a level cleared to 1.0 is 3.0 at every texel.
    for (uint32_t y = 0; y < 9; ++y)
    {
        for (uint32_t x = 0; x < 9; ++x)
        {
            for (uint32_t channel = 0; channel < 3; ++channel)
            {
                EXPECT_NEAR(values[(16 + y * 9 + x) * 4 + channel], 3.0f, 2e-5) << x << "," << y;
            }
        }
    }
}

TEST_F(SceneAssetLoaderTest, RendererMaskUsesReferenceDitherAndDistanceCutoffWhileOpaqueIgnoresAlpha)
{
    hz::RenderContext           context({ .pAppName = "RendererMaskAlphaTest", .enableGpuValidation = true });
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    uint32_t normalDDS[36] = {};
    normalDDS[0] = 0x20534444; // DDS magic.
    normalDDS[1] = 124;
    normalDDS[2] = 0x81007;
    normalDDS[3] = normalDDS[4] = 4;
    normalDDS[5] = 16;
    normalDDS[19] = 32;
    normalDDS[20] = 4;
    normalDDS[21] = 0x32495441; // ATI2 / BC5_UNORM.
    normalDDS[27] = 0x1000;
    normalDDS[32] = normalDDS[34] = 0x8080; // Both BC4 blocks decode to 128/255; the texture has no Z channel.
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    FileStream normalStream = {};
    ASSERT_TRUE(OpenStreamFromPath(DirectoryOtherFiles, "normal-bc5.dds", FileModeWrite, &normalStream));
    const size_t normalBytes = WriteToStream(&normalStream, normalDDS, sizeof(normalDDS));
    CloseStream(&normalStream);
    ASSERT_EQ(normalBytes, sizeof(normalDDS));
    hz::GPUTexture normalMap = context.LoadTexture(DirectoryOtherFiles, "normal-bc5.dds");
    ASSERT_TRUE(normalMap.IsValid());
    ASSERT_EQ(normalMap.GetFormat(), hz::Format::DXBC5_UNORM);
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::GPUPipeline geometry =
        context.CreateGraphicsPipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_VERT, .pEntryPoint = "VSMain" },
                                                                     { .stage = SHADER_STAGE_FRAG, .pEntryPoint = "PSMain" } },
                                                         .sourceDirectory = DirectoryOtherFiles,
                                                         .pFileName = "Geometry/Geometry.slang" },
                                         .colorTargets = { { .Format = hz::Format::R8G8B8A8_UNORM },
                                                           { .Format = hz::Format::R8G8B8A8_UNORM },
                                                           { .Format = hz::Format::R8G8B8A8_UNORM },
                                                           { .Format = hz::Format::R8G8B8A8_UNORM } } });
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, directory.string().c_str());
    hz::GPUPipeline reader =
        context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP,
                                                                      .pSource = kCookbookTextureReadback,
                                                                      .sourceSize = sizeof(kCookbookTextureReadback) - 1,
                                                                      .pEntryPoint = "CSMain" } } } });
    ASSERT_TRUE(geometry.IsValid() && reader.IsValid());
    const auto input = [&](const void* data, uint32_t Size, uint32_t stride = 0)
    {
        return context.CreateBuffer({ .Size = Size,
                                      .ElementCount = stride ? Size / stride : Size / 4,
                                      .StructStride = stride,
                                      .pInitialData = data,
                                      .initialDataSize = Size,
                                      .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                      .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                      .Descriptors = stride ? DESCRIPTOR_TYPE_BUFFER : DESCRIPTOR_TYPE_BUFFER_RAW,
                                      .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    };
    const auto image = [&](hz::Format Format)
    {
        return context.CreateTexture({ .Width = 4,
                                       .Height = 4,
                                       .Format = Format,
                                       .StartState = RESOURCE_STATE_RENDER_TARGET,
                                       .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                       .Flags = TEXTURE_CREATION_FLAG_FORCE_2D,
                                       .GetRenderTarget = true });
    };
    hz::GPUTexture alpha = image(hz::Format::R32G32B32A32_SFLOAT), targets[4];
    for (hz::GPUTexture& target : targets)
    {
        target = image(hz::Format::R8G8B8A8_UNORM);
    }
    const FrameData          camera = { .Eye = Vector4(0, 0, 2, 1) };
    const hz::RenderInstance instance;
    hz::GpuMaterialData      material;
    material.BaseColorTexture = alpha.GetSrvIndex();
    material.NormalTexture = normalMap.GetSrvIndex();
    material.AlphaCutoff = .5f;
    const hz::GpuTextureData   texture[] = { { .id = { 0, 9 }, .srv = alpha.GetSrvIndex() },
                                             { .id = { 1, 9 }, .srv = normalMap.GetSrvIndex() } };
    // Production vertex storage: float3 positions, oct-normal uint, and packed half2 UV.
    const float                positions[] = { -1, -1, .5f, 3, -1, .5f, -1, 3, .5f };
    const uint32_t             normals[] = { 0x80008000, 0x80008000, 0x80008000 };
    const uint32_t             nearUV[] = { 0, 0x00003000, 0x30000000 }; // half(.125): fwidth(uv.x)=1/64 in the 4x4 viewport.
    const uint32_t             farUV[] = { 0, 0x00004800, 0x48000000 };  // half(8): fwidth(uv.x)=1, cutoff becomes .5/32.
    hz::GPUBuffer              frame = input(&camera, sizeof(camera), sizeof(camera)), instances = input(&instance, sizeof(instance));
    hz::GPUBuffer              materials = input(&material, sizeof(material)), textures = input(&texture, sizeof(texture));
    hz::GPUBuffer              vertices = input(positions, sizeof(positions)), normal = input(normals, sizeof(normals)),
                  uv = input(nearUV, sizeof(nearUV));
    hz::GPUSampler sampler = context.CreateSampler();
    hz::GPUBuffer  output = context.CreateBuffer({ .Size = 16 * 16,
                                                   .ElementCount = 16,
                                                   .StructStride = 16,
                                                   .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                   .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                   .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    hz::GPUBuffer  readback = context.CreateBuffer({ .Size = 2 * 16 * 16,
                                                     .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                     .StartState = RESOURCE_STATE_COPY_DEST,
                                                     .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    struct Case
    {
        uint32_t mode;
        float    alpha;
        bool     distant;
        uint32_t coverage;
    };
    const Case cases[] = { { 0, 0, false, 16 }, { 1, 0, false, 0 }, { 1, 1, false, 16 }, { 1, .75f, false, 8 }, { 1, .25f, true, 7 } };
    for (const Case& scenario : cases)
    {
        SCOPED_TRACE(::testing::Message() << scenario.mode << ":" << scenario.alpha << ":" << scenario.distant);
        material.AlphaMode = scenario.mode;
        ASSERT_TRUE(context.UpdateBuffer(materials, 0, &material, sizeof(material)));
        ASSERT_TRUE(context.UpdateBuffer(uv, 0, scenario.distant ? farUV : nearUV, sizeof(nearUV)));
        hz::CommandList& commands = context.AcquireCommandList();
        commands.BeginRendering({ .colorAttachments = { { .pTexture = &alpha,
                                                          .loadAction = LOAD_ACTION_CLEAR,
                                                          .storeAction = STORE_ACTION_STORE,
                                                          .ClearValue = { .r = 1, .g = 1, .b = 1, .a = scenario.alpha } } } });
        commands.EndRendering();
        commands.SetPipeline(geometry);
        commands.Read({ &alpha, &normalMap });
        commands.Read({ &frame, &instances, &materials, &textures, &vertices, &normal, &uv });
        commands.BeginRendering(
            { .colorAttachments = { { .pTexture = &targets[0], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
                                    { .pTexture = &targets[1], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
                                    { .pTexture = &targets[2], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE },
                                    { .pTexture = &targets[3], .loadAction = LOAD_ACTION_CLEAR, .storeAction = STORE_ACTION_STORE } } });
        commands.SetViewport(0, 0, 4, 4);
        commands.SetScissor(0, 0, 4, 4);
        uint32_t constants[27] = {};
        constants[3] = frame.GetSrvIndex();
        constants[4] = instances.GetSrvIndex();
        constants[5] = materials.GetSrvIndex();
        constants[6] = textures.GetSrvIndex();
        constants[7] = sampler.GetIndex();
        constants[8] = vertices.GetSrvIndex();
        constants[9] = normal.GetSrvIndex();
        constants[10] = uv.GetSrvIndex();
        commands.SetRootConstant(constants);
        commands.Draw(3);
        commands.EndRendering();
        commands.SetPipeline(reader);
        commands.SetRootConstant({ targets[2].GetSrvIndex(), output.GetUavIndex(), 0 });
        commands.Read(targets[2]);
        commands.Write(output);
        commands.Dispatch(1, 1, 1);
        commands.CopyBuffer(readback, 0, output, 0, 16 * 16);
        commands.SetRootConstant({ targets[1].GetSrvIndex(), output.GetUavIndex(), 0 });
        commands.Read(targets[1]);
        commands.Write(output);
        commands.Dispatch(1, 1, 1);
        commands.CopyBuffer(readback, 16 * 16, output, 0, 16 * 16);
        context.Wait(context.Submit(commands));
        const float* pixels = (const float*)readback.Get()->pCpuMappedAddress;
        ASSERT_NE(pixels, nullptr);
        uint32_t coverage = 0;
        for (uint32_t i = 0; i < 16; ++i)
        {
            EXPECT_TRUE(pixels[i * 4] == 0.0f || pixels[i * 4] == 1.0f);
            coverage += pixels[i * 4] > .5f ? 1u : 0u;
            if (pixels[i * 4] > .5f)
            {
                // A flat BC5 map must remain +Z (oct-encoded near .5/.5), not flip to -Z because sampled B is zero.
                EXPECT_NEAR(pixels[64 + i * 4], .5f, 1.0f / 255.0f);
                EXPECT_NEAR(pixels[64 + i * 4 + 1], .5f, 1.0f / 255.0f);
            }
        }
        EXPECT_EQ(coverage, scenario.coverage);
    }
}

TEST_F(SceneAssetLoaderTest, RendererTemporalResolveGTAOAndDenoiseRespectSceneDepth)
{
    const std::filesystem::path shaders =
        std::filesystem::absolute(std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Source/Shaders/Renderer");
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, shaders.string().c_str());
    hz::RenderContext context({ .pAppName = "RendererTemporalAndGTAOTest", .enableGpuValidation = true });
    const auto pipeline = [&](const char* file, const char* entry)
    {
        return context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = entry } },
                                                                .sourceDirectory = DirectoryOtherFiles,
                                                                .pFileName = file } });
    };
    const hz::GPUPipeline temporal = pipeline("PostProcess/TemporalAA.slang", "CSMain");
    const hz::GPUPipeline horizon = pipeline("Lighting/GTAO.slang", "CSMain");
    const hz::GPUPipeline upsample = pipeline("Lighting/GTAO.slang", "BlurMain");
    const hz::GPUPipeline denoise = pipeline("ScreenSpaceDenoise/SSDReflectionSpatialAccumulation.slang", "main");
    ASSERT_TRUE(temporal.IsValid() && horizon.IsValid() && upsample.IsValid() && denoise.IsValid());
    // Resolve each nested shader through the same runtime source path as Renderer.
    const char* accumulationShaders[] = {
        "ScreenSpaceDenoise/SSDShadowAOTemporalAccumulation.slang",
        "ScreenSpaceDenoise/SSDShadowAOSpatialAccumulation.slang",
        "ScreenSpaceDenoise/SSDReflectionTemporalAccumulation.slang",
    };
    for (const char* file : accumulationShaders)
    {
        ASSERT_TRUE(pipeline(file, "main").IsValid()) << file;
    }
    ASSERT_TRUE(pipeline("ScreenSpaceDenoise/SSDDepthHistory.slang", "CSCopyDepth").IsValid());

    static constexpr char supportSource[] = R"(
        cbuffer RootConstant0 { uint A; uint B; uint C; uint D; uint E; };
        [numthreads(8,8,1)] void Seed(uint3 id : SV_DispatchThreadID) {
            RWTexture2D<float3> color = ResourceDescriptorHeap[A];
            RWTexture2D<float> depth = ResourceDescriptorHeap[B];
            RWTexture2D<float4> motion = ResourceDescriptorHeap[C];
            RWTexture2D<float4> history = ResourceDescriptorHeap[D];
            RWTexture2D<float4> normals = ResourceDescriptorHeap[E];
            color[id.xy] = id.y < 2 ? 0.0 : (id.x / 8.0).xxx;
            depth[id.xy] = id.y == 7 ? 1.0 : id.x >= 4 ? 0.35 : 0.65;
            motion[id.xy] = float4(0, 8.0 / 255.0, 128.0 / 255.0, 0);
            float h = id.y == 0 ? 1.0 / 262144.0 : 0.25;
            history[id.xy] = float4(h.xxx, id.x == 1 ? 32.0 : 512.0);
            normals[id.xy] = float4(1, 1, 51.0 / 1023.0, 0);
        }
        [numthreads(1,1,1)] void Read() {
            Texture2D<float4> temporal = ResourceDescriptorHeap[A];
            Texture2D<float4> ao = ResourceDescriptorHeap[B];
            RWStructuredBuffer<float4> output = ResourceDescriptorHeap[C];
            Texture2D<float4> filtered = ResourceDescriptorHeap[D];
            output[0] = float4(temporal.Load(int3(3, 3, 0)).r, temporal.Load(int3(1, 3, 0)).r,
                               temporal.Load(int3(3, 7, 0)).a, ao.Load(int3(3, 7, 0)).r);
            output[1] = float4(ao.Load(int3(3, 3, 0)).r, ao.Load(int3(7, 3, 0)).r,
                               filtered.Load(int3(3, 3, 0)).r, filtered.Load(int3(3, 7, 0)).a);
            output[2] = float4(temporal.Load(int3(3, 0, 0)).rgb, temporal.Load(int3(3, 3, 0)).a);
        }
    )";
    const auto supportPipeline = [&](const char* entry)
    {
        return context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP,
                                                                              .pSource = supportSource,
                                                                              .sourceSize = sizeof(supportSource) - 1,
                                                                              .pEntryPoint = entry } } } });
    };
    const hz::GPUPipeline seed = supportPipeline("Seed");
    const hz::GPUPipeline read = supportPipeline("Read");
    ASSERT_TRUE(seed.IsValid() && read.IsValid());

    const auto image = [&](uint32_t size, hz::Format format = hz::Format::R32G32B32A32_SFLOAT)
    {
        return context.CreateTexture({ .Width = size,
                                       .Height = size,
                                       .Format = format,
                                       .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                       .Descriptors = (DescriptorType)(DESCRIPTOR_TYPE_TEXTURE | DESCRIPTOR_TYPE_RW_TEXTURE),
                                       .Flags = TEXTURE_CREATION_FLAG_FORCE_2D });
    };
    const hz::GPUTexture color = image(8, DeferredLighting::ColorFormat), depth = image(8, hz::Format::R32_SFLOAT), motion = image(8),
                         history = image(8, TemporalAA::HistoryFormat), normals = image(8), resolved = image(8, TemporalAA::HistoryFormat),
                         halfAO = image(4, GTAO::TargetFormat), ao = image(8, GTAO::TargetFormat);
    const hz::GPUSampler sampler =
        context.CreateSampler({ .AddressU = ADDRESS_MODE_CLAMP_TO_EDGE, .AddressV = ADDRESS_MODE_CLAMP_TO_EDGE });
    // Homogeneous scaling leaves screen positions unchanged and exercises a clip W beyond FP16's finite range.
    const FrameData frame = { .ViewProjection = Matrix4::identity() * 262144.0f, .PreviousViewProjection = Matrix4::identity() * 262144.0f,
                              .InverseViewProjection = Matrix4::identity() * (1.0f / 262144.0f), .Eye = Vector4(0, 0, -2, 1),
                              .InvPreviousPreExposure = 2.0f };
    const hz::GPUBuffer frameBuffer = context.CreateBuffer({ .Size = sizeof(frame),
                                                             .ElementCount = 1,
                                                             .StructStride = sizeof(frame),
                                                             .pInitialData = &frame,
                                                             .initialDataSize = sizeof(frame),
                                                             .usage = RESOURCE_MEMORY_USAGE_CPU_TO_GPU,
                                                             .StartState = RESOURCE_STATE_SHADER_RESOURCE,
                                                             .Descriptors = DESCRIPTOR_TYPE_BUFFER });
    const hz::GPUBuffer output = context.CreateBuffer({ .Size = 48,
                                                         .ElementCount = 3,
                                                         .StructStride = 16,
                                                         .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                                         .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                                         .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER });
    const hz::GPUBuffer readback = context.CreateBuffer({ .Size = 48,
                                                           .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                           .StartState = RESOURCE_STATE_COPY_DEST,
                                                           .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
    hz::CommandList& commands = context.AcquireCommandList();
    commands.SetPipeline(seed);
    commands.SetRootConstant({ color.GetUavIndex(), depth.GetUavIndex(), motion.GetUavIndex(), history.GetUavIndex(), normals.GetUavIndex() });
    commands.Write({ &color, &depth, &motion, &history, &normals });
    commands.Dispatch(1, 1, 1);
    commands.SetPipeline(temporal);
    commands.SetRootConstant({ color.GetSrvIndex(), UINT32_MAX, depth.GetSrvIndex(), motion.GetSrvIndex(), frameBuffer.GetSrvIndex(),
                               history.GetSrvIndex(), resolved.GetUavIndex(), sampler.GetIndex(), 0, 0, 0, 0 });
    commands.Read({ &color, &depth, &motion, &history });
    commands.Write(resolved);
    commands.Read(frameBuffer);
    commands.Dispatch(1, 1, 1);
    commands.SetPipeline(horizon);
    commands.SetRootConstant({ frameBuffer.GetSrvIndex(), depth.GetSrvIndex(), normals.GetSrvIndex(), UINT32_MAX, halfAO.GetUavIndex(),
                               std::bit_cast<uint32_t>(2.0f) });
    commands.Read({ &depth, &normals });
    commands.Write(halfAO);
    commands.Read(frameBuffer);
    commands.Dispatch(1, 1, 1);
    commands.SetPipeline(upsample);
    commands.SetRootConstant({ UINT32_MAX, depth.GetSrvIndex(), normals.GetSrvIndex(), halfAO.GetSrvIndex(), ao.GetUavIndex(), 0 });
    commands.Read({ &depth, &normals, &halfAO });
    commands.Write(ao);
    commands.Dispatch(1, 1, 1);
    commands.SetPipeline(denoise);
    commands.SetRootConstant({ frameBuffer.GetSrvIndex(), resolved.GetSrvIndex(), UINT32_MAX, depth.GetSrvIndex(), UINT32_MAX,
                               normals.GetSrvIndex(), history.GetUavIndex(), 0, 0, 0, std::bit_cast<uint32_t>(0.01f), 0, UINT32_MAX });
    commands.Read({ &resolved, &depth, &normals });
    commands.Write(history);
    commands.Read(frameBuffer);
    commands.Dispatch(1, 1, 1);
    commands.SetPipeline(read);
    commands.SetRootConstant({ resolved.GetSrvIndex(), ao.GetSrvIndex(), output.GetUavIndex(), history.GetSrvIndex() });
    commands.Read({ &resolved, &ao, &history });
    commands.Write(output);
    commands.Dispatch(1, 1, 1);
    commands.CopyBuffer(readback, 0, output, 0, 48);
    context.Wait(context.Submit(commands));
    const float* values = (const float*)readback.Get()->pCpuMappedAddress;
    EXPECT_NEAR(values[0], 0.4875f, 1.0f / 4096.0f); // Accepted history after exposure correction, stored in FP16.
    EXPECT_NEAR(values[1], 0.125f, 1e-4f);  // Depth mismatch.
    EXPECT_FLOAT_EQ(values[2], 0.0f);       // Sky has no history depth.
    EXPECT_FLOAT_EQ(values[3], 1.0f);       // Sky has no occlusion.
    EXPECT_GE(values[4], 0.0f);
    EXPECT_LT(values[4], values[5]);      // The nearer ledge occludes the back plane.
    EXPECT_NEAR(values[6], 0.445833f, 2.0f / 4096.0f); // Two FP16 writes through resolve and filtering.
    EXPECT_FLOAT_EQ(values[7], 0.0f);
    EXPECT_FLOAT_EQ(values[8], 0.0f); // A black neighborhood clips even a sub-epsilon positive history.
    EXPECT_FLOAT_EQ(values[11] * values[11], 262144.0f);

    // Feed the typed outputs to a separate graph node. Compare AO to the direct dispatch and TAA to a first-frame resolve.
    const float expectedBack = values[4], expectedFront = values[5];
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryShaderSources, shaders.string().c_str());
    GTAO           aoPass(context);
    TemporalAA     taaPass(context);
    hz::FrameGraph graph(&context);
    ASSERT_TRUE(graph.Begin(color.GetWidth(), color.GetHeight()));
    const hz::BufferSrv         inputFrame = { &frameBuffer, frameBuffer.GetSrvIndex() };
    const hz::FrameGraphTexture sceneDepth = graph.Import(depth);
    GTAO::Outputs               occlusion;
    TemporalAA::Outputs         antialiased;
    hz::CVar*                   radius = hz::GetCVar("r.GTAO.Radius");
    ASSERT_NE(radius, nullptr);
    const float savedRadius = radius->GetFloat();
    ASSERT_TRUE(radius->Set(2.0f));
    aoPass.AddPass(graph, { .Frame = inputFrame, .Depth = sceneDepth, .Normal = graph.Import(normals) }, occlusion);
    EXPECT_TRUE(radius->Set(savedRadius));
    taaPass.AddPass(
        graph,
        { .Frame = inputFrame, .Sampler = sampler, .Color = graph.Import(color), .Depth = sceneDepth, .Motion = graph.Import(motion) },
        antialiased);
    ASSERT_TRUE(occlusion.Occlusion.IsValid() && antialiased.Color.IsValid());
    EXPECT_FALSE(graph.HasHistory(antialiased.Color));

    struct ProbeBindings
    {
        uint32_t Color, Occlusion, Output, Filtered;
    };
    hz::FrameGraphPass         probe = graph.AddPass("Read typed outputs");
    const hz::FrameGraphBuffer resultBuffer = graph.Import(output, true);
    probe.Read(antialiased.Color);
    probe.Read(occlusion.Occlusion);
    probe.Write(resultBuffer);
    const hz::FrameGraphTexture filtered = probe.Read(&history);
    probe.Execute(
        [&read, antialiased, occlusion, resultBuffer, filtered](hz::CommandList& cmd, const hz::PassResources& resources)
        {
            const ProbeBindings bindings = { .Color = resources.GetSrv(antialiased.Color),
                                             .Occlusion = resources.GetSrv(occlusion.Occlusion),
                                             .Output = resources.GetUav(resultBuffer),
                                             .Filtered = resources.GetSrv(filtered) };
            cmd.SetPipeline(read);
            cmd.SetRootConstants(bindings);
            cmd.Dispatch(1);
        });
    hz::CommandList& graphCommands = context.AcquireCommandList();
    ASSERT_TRUE(graph.Execute(graphCommands));
    graphCommands.CopyBuffer(readback, 0, output, 0, 48);
    context.Wait(context.Submit(graphCommands));
    const float* result = static_cast<const float*>(readback.Get()->pCpuMappedAddress);
    EXPECT_FLOAT_EQ(result[0], 0.375f);
    EXPECT_FLOAT_EQ(result[3], 1.0f);
    EXPECT_FLOAT_EQ(result[4], expectedBack);
    EXPECT_FLOAT_EQ(result[5], expectedFront);
    EXPECT_FLOAT_EQ(result[11] * result[11], 262144.0f);
}

extern void initWindowClass();
extern void exitWindowClass();

TEST_F(SceneAssetLoaderTest, PresentsFixedSizeSceneViewAcrossWindowResize)
{
    const std::filesystem::path root = std::filesystem::path(__FILE__).parent_path().parent_path().parent_path();
    if (!std::filesystem::exists(root / "Assets/Cookbook/immenstadter_horn_2k_prefilter.ktx") ||
        !std::filesystem::exists(root / "Examples/Renderer/Assets/blue_noise_128x128x64.dds"))
    {
        GTEST_SKIP() << "Renderer environment and blue noise assets required";
    }
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryShaderSources, (root / "Source/Shaders/Renderer").string().c_str());
    SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryTextures, root.string().c_str());

    initWindowClass();
    WindowDesc window = { .WindowedRect = { 0, 0, 640, 480 }, .ClientRect = { 0, 0, 640, 480 }, .Hidden = true };
    OpenWindow("SceneRendererTest", &window);
    {
        hz::RenderContext context({ .pAppName = "SceneRendererTest",
                                    .windowHandle = window.Handle,
                                    .Width = 640,
                                    .Height = 480,
                                    .imageCount = 2,
                                    .colorFormat = hz::Format::B8G8R8A8_SRGB,
                                    .colorSpace = COLOR_SPACE_SDR_SRGB,
                                    .enableGpuValidation = true });
        hz::AssetCatalog  catalog;
        hz::AssetManager  assets(catalog, &context);
        hz::TypeRegistry  types;
        ASSERT_TRUE(types.RegisterBuiltins());
        hz::World  world(types);
        hz::Entity camera = world.CreatePersistentEntity();
        hz::Camera lens{};
        Matrix4    pose = Matrix4::identity();
        ASSERT_TRUE(world.SetComponent(camera, hz::SceneTypes::camera, &lens));
        ASSERT_TRUE(world.SetComponent(camera, hz::SceneTypes::localMatrix, &pose));
        hz::PointLightComponent local;
        hz::Entity              emitter = world.CreatePersistentEntity();
        Matrix4                 lightPose = Matrix4::translation(Vector3(0, 0, -3));
        ASSERT_TRUE(world.SetComponent(emitter, hz::SceneTypes::pointLight, &local));
        ASSERT_TRUE(world.SetComponent(emitter, hz::SceneTypes::localMatrix, &lightPose));
        hz::RenderScene scene(world, assets);
        scene.Update();
        hz::SceneRenderer* renderer = hz::InitSceneRenderer(context, scene, assets,
                                                            { .Prefiltered = "Assets/Cookbook/immenstadter_horn_2k_prefilter.ktx",
                                                              .Irradiance = "Assets/Cookbook/immenstadter_horn_2k_irradiance.ktx",
                                                              .BrdfLut = "Assets/Cookbook/brdfLUT.ktx",
                                                              .BlueNoise = "Examples/Renderer/Assets/blue_noise_128x128x64.dds" });
        ASSERT_NE(renderer, nullptr);
        const hz::GPUTexture target = context.CreateTexture({ .Width = 1280,
                                                              .Height = 720,
                                                              .Format = context.GetColorFormat(),
                                                              .StartState = RESOURCE_STATE_RENDER_TARGET,
                                                              .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                                              .GetRenderTarget = true });
        const hz::RenderView view = { .Camera = scene.FindCamera(camera), .Target = &target, .PresentToWindow = true };
        EXPECT_TRUE(hz::RenderSceneView(*renderer, view, 1.0f / 60));
        ASSERT_TRUE(context.Resize(900, 600));
        EXPECT_TRUE(hz::RenderSceneView(*renderer, view, 1.0f / 60));
        const hz::GPUTexture thumbnail = context.CreateTexture({ .Width = 256,
                                                                 .Height = 192,
                                                                 .Format = hz::Format::R16G16B16A16_SFLOAT,
                                                                 .StartState = RESOURCE_STATE_RENDER_TARGET,
                                                                 .Descriptors = DESCRIPTOR_TYPE_TEXTURE,
                                                                 .GetRenderTarget = true });
        const hz::Entity     other = world.CreatePersistentEntity();
        ASSERT_TRUE(world.SetComponent(other, hz::SceneTypes::camera, &lens));
        ASSERT_TRUE(world.SetComponent(other, hz::SceneTypes::localMatrix, &pose));
        scene.Update();
        const hz::RenderView views[] = { { .Camera = scene.FindCamera(other), .Target = &thumbnail }, view };
        SetResourceDirectoryPath(&fileSystem, MountProject, DirectoryOtherFiles, (root / "Tests/Scene").string().c_str());
        struct Probe
        {
            hz::GPUPipeline Pipeline;
            hz::GPUBuffer   Results;
        } probe = { context.CreateComputePipeline({ .shaderDesc = { .stages = { { .stage = SHADER_STAGE_COMP, .pEntryPoint = "CSMain" } },
                                                                    .sourceDirectory = DirectoryOtherFiles,
                                                                    .pFileName = "RenderViewTests.slang" } }),
                    context.CreateBuffer({ .Size = 12,
                                           .ElementCount = 3,
                                           .StructStride = 4,
                                           .usage = RESOURCE_MEMORY_USAGE_GPU_ONLY,
                                           .StartState = RESOURCE_STATE_UNORDERED_ACCESS,
                                           .Descriptors = DESCRIPTOR_TYPE_RW_BUFFER }) };
        ASSERT_TRUE(probe.Pipeline.IsValid());
        const hz::RenderOverlay probeView = { .UserData = &probe,
                                              .Record = [](void* user, hz::RenderContext&, hz::CommandList& cmd, const hz::GPUTexture&,
                                                           hz::BufferSrv frame, const hz::SceneView&, const hz::GpuDrawList&,
                                                           const hz::GPUSampler&, bool, float, float)
                                              {
                                                  Probe& probe = *static_cast<Probe*>(user);
                                                  cmd.SetPipeline(probe.Pipeline);
                                                  cmd.SetRootConstant({ frame.Index, probe.Results.GetUavIndex() });
                                                  cmd.Read(frame);
                                                  cmd.Write(probe.Results);
                                                  cmd.Dispatch(1, 1, 1);
                                              } };
        const hz::GPUBuffer readback = context.CreateBuffer({ .Size = 12,
                                                              .usage = RESOURCE_MEMORY_USAGE_GPU_TO_CPU,
                                                              .StartState = RESOURCE_STATE_COPY_DEST,
                                                              .Flags = BUFFER_CREATION_FLAG_PERSISTENT_MAP_BIT });
        const auto          expectView = [&](uint32_t width, uint32_t height, float preExposure)
        {
            hz::CommandList& cmd = context.AcquireCommandList();
            cmd.CopyBuffer(readback, 0, probe.Results, 0, 12);
            context.Wait(context.Submit(cmd));
            const uint32_t* dimensions = static_cast<const uint32_t*>(readback.Get()->pCpuMappedAddress);
            EXPECT_EQ(dimensions[0], width);
            EXPECT_EQ(dimensions[1], height);
            EXPECT_NEAR(std::bit_cast<float>(dimensions[2]), preExposure, 1e-3f);
        };
        EXPECT_TRUE(hz::RenderSceneViews(*renderer, views, 1.0f / 60, probeView));
        expectView(1280, 720, 1.0f);
        const hz::RenderView windowViews[] = { views[0], { .Camera = view.Camera } };
        EXPECT_TRUE(hz::RenderSceneViews(*renderer, windowViews, 1.0f / 60, probeView));
        expectView(900, 600, 1.0f);
        EXPECT_TRUE(hz::RenderSceneView(*renderer, views[0], 1.0f / 60, probeView));
        // This dark view has a completed measurement at the histogram floor (2^-10).
        expectView(256, 192, 0.18f * 1024.0f);
        const hz::RenderView cut = { .Camera = view.Camera, .Target = &thumbnail };
        EXPECT_TRUE(hz::RenderSceneView(*renderer, cut, 1.0f / 60, probeView));
        expectView(256, 192, 1.0f);

        hz::CVar* effects[] = { hz::GetCVar("r.TAA"),
                                hz::GetCVar("r.GTAO"),
                                hz::GetCVar("r.Bloom"),
                                hz::GetCVar("r.Transparency"),
                                hz::GetCVar("r.ClusteredLighting"),
                                hz::GetCVar("r.FrameGraph.Aliasing"),
                                hz::GetCVar("r.FrameGraph.AsyncCompute") };
        bool      saved[TF_ARRAY_COUNT(effects)];
        for (uint32_t i = 0; i < TF_ARRAY_COUNT(effects); ++i)
        {
            ASSERT_NE(effects[i], nullptr);
            saved[i] = effects[i]->GetBool();
        }
        for (bool enabled : { true, false, true })
        {
            for (hz::CVar* effect : effects)
            {
                EXPECT_TRUE(effect->Set(enabled));
            }
            EXPECT_TRUE(hz::RenderSceneView(*renderer, cut, 1.0f / 60, probeView));
            expectView(256, 192, 0.18f * 1024.0f);
        }
        for (uint32_t i = 0; i < TF_ARRAY_COUNT(effects); ++i)
        {
            EXPECT_TRUE(effects[i]->Set(saved[i]));
        }
        if (context.SupportsRayTracing())
        {
            hz::CVar* hybrid = hz::GetCVar("r.RayTracing.HybridReflections");
            ASSERT_NE(hybrid, nullptr);
            const bool previous = hybrid->GetBool();
            EXPECT_TRUE(hybrid->Set(true));
            // Store the packed scene color, then consume its history with the next frame's exposure.
            EXPECT_TRUE(hz::RenderSceneView(*renderer, cut, 1.0f / 60));
            EXPECT_TRUE(hz::RenderSceneView(*renderer, cut, 1.0f / 60));
            EXPECT_TRUE(hybrid->Set(false));
            hz::CVar* reflections = hz::GetCVar("r.RayTracing.Reflections");
            hz::CVar* ao = hz::GetCVar("r.RayTracing.AO");
            ASSERT_NE(reflections, nullptr);
            ASSERT_NE(ao, nullptr);
            const bool oldReflections = reflections->GetBool(), oldAO = ao->GetBool();
            EXPECT_TRUE(reflections->Set(true));
            EXPECT_TRUE(ao->Set(true));
            EXPECT_TRUE(hz::RenderSceneView(*renderer, cut, 1.0f / 60));
            EXPECT_TRUE(reflections->Set(false));
            EXPECT_TRUE(hz::RenderSceneView(*renderer, cut, 1.0f / 60));
            hz::CVar* shadows = hz::GetCVar("r.RayTracing.Shadows");
            hz::CVar* dump = hz::GetCVar("r.FrameGraph.Dump");
            ASSERT_NE(shadows, nullptr);
            ASSERT_NE(dump, nullptr);
            const bool oldShadows = shadows->GetBool();
            const auto renderGraph = [&]()
            {
                EXPECT_TRUE(dump->Set(true));
                const std::filesystem::path cwd = std::filesystem::current_path();
                std::filesystem::current_path(directory);
                EXPECT_TRUE(hz::RenderSceneView(*renderer, cut, 1.0f / 60));
                std::filesystem::current_path(cwd);
                std::ifstream file(directory / "FrameGraph.html");
                EXPECT_TRUE(file.is_open());
                return std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
            };
            EXPECT_TRUE(shadows->Set(false));
            EXPECT_TRUE(ao->Set(false));
            EXPECT_TRUE(reflections->Set(true));
            const std::string reflectionOnly = renderGraph();
            EXPECT_NE(reflectionOnly.find("Renderer.RT.ReflectionHistory"), std::string::npos);
            EXPECT_EQ(reflectionOnly.find("Renderer.RT.ShadowAO"), std::string::npos);
            EXPECT_EQ(reflectionOnly.find("Renderer.RT.DenoiseScratch"), std::string::npos);

            EXPECT_TRUE(reflections->Set(false));
            hz::DirectionalLightComponent sun;
            sun.Common.Base.CastRaytracedShadow = hz::RayTracedShadow::Enabled;
            const hz::Entity sunlight = world.CreatePersistentEntity();
            EXPECT_TRUE(world.SetComponent(sunlight, hz::SceneTypes::directionalLight, &sun));
            EXPECT_TRUE(world.SetComponent(sunlight, hz::SceneTypes::localMatrix, &pose));
            scene.Update();
            const std::string forcedShadows = renderGraph();
            EXPECT_NE(forcedShadows.find("Renderer.RT.ShadowAO"), std::string::npos);
            EXPECT_EQ(forcedShadows.find("Renderer.RT.ReflectionHistory"), std::string::npos);
            EXPECT_TRUE(shadows->Set(oldShadows));
            EXPECT_TRUE(reflections->Set(oldReflections));
            EXPECT_TRUE(ao->Set(oldAO));
            EXPECT_TRUE(hybrid->Set(previous));
        }
        context.WaitIdle();
        CheckRendererDevice(target.Get()->dx.pResource);
        hz::ExitSceneRenderer(renderer);
    }
    ClosePlatformWindow(&window);
    exitWindowClass();
}
