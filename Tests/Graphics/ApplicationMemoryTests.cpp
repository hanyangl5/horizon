#include <gtest/gtest.h>
#include <string.h>

#include "Application/ICameraController.h"
#include "Application/IUI.h"
#include "Platform/IOperatingSystem.h"
#include <ThirdParty/imgui/imgui.h>

#define IMEMORY_FROM_HEADER
#include "Core/IMemory.h"

TEST(ApplicationMemoryTest, CameraControllersMaintainInitialPoseAndReleaseStorage)
{
    const MemoryTrackingStats before = GetMemoryTrackingStats();
    const Vector3             position(1.0f, 2.0f, 3.0f);
    const Vector3             target(1.0f, 2.0f, 4.0f);
    for (ICameraController* camera : { InitFpsCameraController(position, target), InitGuiCameraController(position, target) })
    {
        camera->Update(0.016f);
        EXPECT_FLOAT_EQ(camera->GetViewPosition().getX(), 1.0f);
        EXPECT_FLOAT_EQ(camera->GetViewPosition().getY(), 2.0f);
        EXPECT_FLOAT_EQ(camera->GetViewPosition().getZ(), 3.0f);
        ExitCameraController(camera);
    }
    EXPECT_EQ(GetMemoryTrackingStats().LiveAllocationCount, before.LiveAllocationCount);
}

#if defined(_WINDOWS) && defined(ENABLE_FORGE_UI)
extern WindowDesc* gWindow;
extern void        initWindowClass();
extern void        exitWindowClass();
extern bool        platformInitUserInterface();
extern void        platformExitUserInterface();

TEST(ApplicationMemoryTest, DrawDataReusesBuffersAndReleasesTheSnapshot)
{
    WindowDesc  window = {};
    WindowDesc* previousWindow = gWindow;
    gWindow = &window;
    initWindowClass();
    ImGuiMemAllocFunc previousAlloc;
    ImGuiMemFreeFunc  previousFree;
    void*             previousUser;
    ImGui::GetAllocatorFunctions(&previousAlloc, &previousFree, &previousUser);
    ASSERT_TRUE(platformInitUserInterface());
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = { 320, 240 };
    unsigned char* pixels = nullptr;
    int            width, height;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
    io.Fonts->SetTexID(1);
    ImGui::NewFrame();
    ImGui::GetBackgroundDrawList()->AddRectFilled({ 0, 0 }, { 64, 64 }, IM_COL32_WHITE);
    ImGui::Render();

    const MemoryTrackingStats before = GetMemoryTrackingStats();
    UserInterfaceDrawData*    data = addUIDrawData();
    uiPopulateDrawData(data);
    EXPECT_GT(data->vertexCount, 0u);
    EXPECT_GT(data->indexCount, 0u);
    EXPECT_GT(data->numDrawCommands, 0u);
    if (data->numDrawCommands)
    {
        const UserInterfaceDrawCommand& last = data->drawCommands[data->numDrawCommands - 1];
        EXPECT_EQ(last.vertexCount, data->vertexCount);
        EXPECT_EQ(last.indexCount, data->indexCount);
        EXPECT_EQ(last.textureId, 1u);
    }
    const unsigned char*      vertices = data->vertexBufferData;
    const unsigned char*      indices = data->indexBufferData;
    const MemoryTrackingStats populated = GetMemoryTrackingStats();
    uiPopulateDrawData(data);
    EXPECT_EQ(data->vertexBufferData, vertices);
    EXPECT_EQ(data->indexBufferData, indices);
    EXPECT_EQ(GetMemoryTrackingStats().TotalAllocationCount, populated.TotalAllocationCount);
    removeUIDrawData(data);
    EXPECT_EQ(GetMemoryTrackingStats().LiveAllocationCount, before.LiveAllocationCount);
    EXPECT_EQ(GetMemoryTrackingStats().LiveRequestedBytes, before.LiveRequestedBytes);

    data = addUIDrawData();
    ImGui::NewFrame();
    ImGui::GetBackgroundDrawList()->AddRectFilled({ 0, 0 }, { 64, 64 }, IM_COL32_WHITE);
    ImGui::GetForegroundDrawList()->AddRectFilled({ 64, 64 }, { 96, 96 }, IM_COL32_WHITE);
    uiPopulateDrawData(data);
    const ImDrawData* source = ImGui::GetDrawData();
    EXPECT_EQ(source->CmdListsCount, 2);
    uint32_t vertexOffset = 0, indexOffset = 0, commandOffset = 0;
    for (const ImDrawList* list : source->CmdLists)
    {
        EXPECT_EQ(memcmp(data->vertexBufferData + vertexOffset * data->vertexSize, list->VtxBuffer.Data,
                         list->VtxBuffer.Size * sizeof(ImDrawVert)),
                  0);
        EXPECT_EQ(
            memcmp(data->indexBufferData + indexOffset * data->indexSize, list->IdxBuffer.Data, list->IdxBuffer.Size * sizeof(ImDrawIdx)),
            0);
        commandOffset += list->CmdBuffer.Size;
        if (commandOffset && commandOffset <= data->numDrawCommands)
        {
            const UserInterfaceDrawCommand& last = data->drawCommands[commandOffset - 1];
            EXPECT_EQ(last.vertexCount, list->VtxBuffer.Size);
            EXPECT_EQ(last.indexCount, list->IdxBuffer.Size);
        }
        vertexOffset += list->VtxBuffer.Size;
        indexOffset += list->IdxBuffer.Size;
    }
    EXPECT_EQ(data->numDrawCommands, commandOffset);
    EXPECT_EQ(data->vertexCount, vertexOffset);
    EXPECT_EQ(data->indexCount, indexOffset);

    ImGui::NewFrame();
    uiPopulateDrawData(data);
    EXPECT_EQ(data->numDrawCommands, 0u);
    EXPECT_EQ(data->vertexCount, 0u);
    EXPECT_EQ(data->indexCount, 0u);
    removeUIDrawData(data);

    platformExitUserInterface();
    ImGui::SetAllocatorFunctions(previousAlloc, previousFree, previousUser);
    exitWindowClass();
    gWindow = previousWindow;
}
#endif
