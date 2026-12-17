#pragma once

#include "Graphics/FrameGraph.h"
#include "Scene/GpuDrawList.h"
#include "Renderer/GeometryBindings.h"

namespace hz
{
struct GpuSkinnedVertices;
}

struct IndirectDrawBuffers
{
    hz::FrameGraphBuffer Counts;
    hz::FrameGraphBuffer Lists[hz::GpuDrawList::MaxLists];
};

struct GeometryConstants
{
    uint32_t FrameDataSrv;
    uint32_t InstancesSrv;
    uint32_t MaterialsSrv;
    uint32_t TexturesSrv;
    uint32_t MaterialSampler;
    uint32_t PositionsSrv, NormalsSrv, TexcoordsSrv;
    uint32_t DrawsSrv;
};

struct GeometryInputs
{
    hz::BufferSrv                    Frame;
    const hz::SceneView&             View;
    const hz::GpuDrawList&           Draws;
    const IndirectDrawBuffers&       DrawCommands;
    hz::Span<hz::GpuSkinnedVertices> Skinned;
};

struct GeometryBuffers
{
    uint32_t             FrameSrv;
    hz::FrameGraphBuffer Instances, Materials, Textures, Draws;

    GeometryConstants GetConstants(const hz::PassResources& Resources, const hz::GPUSampler& Sampler) const;
};

GeometryBuffers ReadGeometry(hz::FrameGraphPass Pass, const GeometryInputs& In, hz::DrawListID List);
