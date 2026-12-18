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

#pragma once

#include "IGraphics.h"

struct Renderer;
struct Raytracing;
struct Buffer;
struct Texture;
struct Cmd;
struct AccelerationStructure;
struct AccelerationStructureDescBottom;
struct RootSignature;
struct ShaderResource;
struct ID3D12Device5;
struct RaytracingPipeline;

enum AccelerationStructureType : uint32_t
{
    ACCELERATION_STRUCTURE_TYPE_BOTTOM = 0,
    ACCELERATION_STRUCTURE_TYPE_TOP,
};

// Supported by DXR.
enum AccelerationStructureBuildFlags : uint32_t
{
    ACCELERATION_STRUCTURE_BUILD_FLAG_NONE = 0,
    ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_UPDATE = 0x1,
    ACCELERATION_STRUCTURE_BUILD_FLAG_ALLOW_COMPACTION = 0x2,
    ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_TRACE = 0x4,
    ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD = 0x8,
    ACCELERATION_STRUCTURE_BUILD_FLAG_MINIMIZE_MEMORY = 0x10,
    ACCELERATION_STRUCTURE_BUILD_FLAG_PERFORM_UPDATE = 0x20,
};
MAKE_ENUM_FLAG(uint32_t, AccelerationStructureBuildFlags)

enum AccelerationStructureGeometryFlags : uint32_t
{
    ACCELERATION_STRUCTURE_GEOMETRY_FLAG_NONE = 0,
    ACCELERATION_STRUCTURE_GEOMETRY_FLAG_OPAQUE = 0x1,
    ACCELERATION_STRUCTURE_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION = 0x2
};
MAKE_ENUM_FLAG(uint32_t, AccelerationStructureGeometryFlags)

enum AccelerationStructureInstanceFlags : uint32_t
{
    ACCELERATION_STRUCTURE_INSTANCE_FLAG_NONE = 0,
    ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_CULL_DISABLE = 0x1,
    ACCELERATION_STRUCTURE_INSTANCE_FLAG_TRIANGLE_FRONT_COUNTERCLOCKWISE = 0x2,
    ACCELERATION_STRUCTURE_INSTANCE_FLAG_FORCE_OPAQUE = 0x4,
    ACCELERATION_STRUCTURE_INSTANCE_FLAG_FORCE_NON_OPAQUE = 0x8
};
MAKE_ENUM_FLAG(uint32_t, AccelerationStructureInstanceFlags)

struct AccelerationStructureInstanceDesc
{
    AccelerationStructure*             pBottomAS;
    /// Row major affine transform for transforming the vertices in the geometry stored in pAccelerationStructure
    float                              transform[12];
    /// User defined instanced ID which can be queried in the shader
    uint32_t                           instanceID;
    uint32_t                           instanceMask;
    uint32_t                           instanceContributionToHitGroupIndex;
    AccelerationStructureInstanceFlags Flags;
};

struct AccelerationStructureGeometryDesc
{
    Buffer*                            pVertexBuffer;
    Buffer*                            pIndexBuffer;
    uint64_t                           vertexOffset;
    uint32_t                           vertexCount;
    uint32_t                           vertexStride;
    hz::Format                         vertexFormat;
    uint64_t                           indexOffset;
    uint32_t                           indexCount;
    IndexType                          indexType;
    AccelerationStructureGeometryFlags Flags;
};
/************************************************************************/
//	  Bottom Level Structures define the geometry data such as vertex buffers, index buffers
//	  Top Level Structures define the instance data for the geometry such as instance matrix, instance ID, ...
// #descCount - Number of geometries or instances in this structure
/************************************************************************/
struct AccelerationStructureDescBottom
{
    /// Number of geometries / instances in thie acceleration structure
    uint32_t                           descCount;
    /// Array of geometries in the bottom level acceleration structure
    AccelerationStructureGeometryDesc* pGeometryDescs;
};

struct AccelerationStructureDescTop
{
    uint32_t                           descCount;
    // Omit when each build supplies its own instance buffer.
    AccelerationStructureInstanceDesc* pInstanceDescs;
};

struct AccelerationStructureDesc
{
    AccelerationStructureType       Type;
    AccelerationStructureBuildFlags Flags;
    union
    {
        AccelerationStructureDescBottom bottom;
        AccelerationStructureDescTop    top;
    };
};

struct RaytracingBuildASDesc
{
    AccelerationStructure* pAccelerationStructure;
    bool                   issueRWBarrier;
    bool                   Update = false;
    Buffer*                pInstanceBuffer = nullptr;
    uint32_t               instanceCount = UINT32_MAX;
};

FORGE_RENDERER_API bool FORGE_CALLCONV initRaytracing(Renderer* pRenderer, Raytracing** ppRaytracing);
FORGE_RENDERER_API void FORGE_CALLCONV removeRaytracing(Renderer* pRenderer, Raytracing* pRaytracing);

/// pScratchBufferSize - Holds the Size of scratch buffer to be passed to cmdBuildAccelerationStructure
FORGE_RENDERER_API void FORGE_CALLCONV     addAccelerationStructure(Raytracing* pRaytracing, const AccelerationStructureDesc* pDesc,
                                                                    AccelerationStructure** ppAccelerationStructure);
FORGE_RENDERER_API uint32_t FORGE_CALLCONV getAccelerationStructureSrvIndex(const AccelerationStructure* pAccelerationStructure);
FORGE_RENDERER_API void FORGE_CALLCONV removeAccelerationStructure(Raytracing* pRaytracing, AccelerationStructure* pAccelerationStructure);
/// Free the scratch memory allocated by acceleration structure after it has been built completely
/// Does not free acceleration structure
FORGE_RENDERER_API void FORGE_CALLCONV removeAccelerationStructureScratch(Raytracing*            pRaytracing,
                                                                          AccelerationStructure* pAccelerationStructure);

FORGE_RENDERER_API void FORGE_CALLCONV cmdBuildAccelerationStructure(Cmd* pCmd, Raytracing* pRaytracing, RaytracingBuildASDesc* pDesc);

struct RaytracingInstanceData
{
    float    transform[12];
    uint32_t instanceIdAndMask;
    uint32_t hitGroupAndFlags;
    uint64_t address;
};
static_assert(sizeof(RaytracingInstanceData) == 64);

struct RaytracingHitGroupDesc
{
    const char* Name;
    const char* pClosestHit;
    const char* pAnyHit;
    const char* pIntersection;
};

struct RaytracingPipelineDesc
{
    const void*                   pLibrary;
    uint64_t                      librarySize;
    const char*                   pRayGeneration;
    const char* const*            ppMissShaders;
    uint32_t                      missShaderCount;
    const RaytracingHitGroupDesc* pHitGroups;
    uint32_t                      hitGroupCount;
    uint32_t                      payloadSize;
    uint32_t                      attributeSize;
    uint32_t                      maxRecursionDepth;
    uint32_t                      rootConstantSize;
};
FORGE_RENDERER_API uint64_t FORGE_CALLCONV       getAccelerationStructureGpuAddress(const AccelerationStructure*);
FORGE_RENDERER_API void FORGE_CALLCONV           addRaytracingPipeline(Raytracing*, const RaytracingPipelineDesc*, RaytracingPipeline**);
FORGE_RENDERER_API void FORGE_CALLCONV           removeRaytracingPipeline(Raytracing*, RaytracingPipeline*);
FORGE_RENDERER_API RootSignature* FORGE_CALLCONV getRaytracingPipelineRootSignature(RaytracingPipeline*);
FORGE_RENDERER_API void FORGE_CALLCONV           cmdBindRaytracingPipeline(Cmd*, RaytracingPipeline*);
FORGE_RENDERER_API void FORGE_CALLCONV           cmdTraceRays(Cmd*, RaytracingPipeline*, uint32_t Width, uint32_t Height, uint32_t Depth);
