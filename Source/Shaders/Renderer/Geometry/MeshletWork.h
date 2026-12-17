#pragma once
#ifdef __cplusplus
#include <stdint.h>
#endif

#define MESHLETS_PER_BATCH 64

// DispatchIndirect reads the first three fields. BatchCount can exceed the device limit on GroupsX.
struct MeshletDispatch
{
    uint32_t GroupsX, GroupsY, GroupsZ;
    uint32_t BatchCount;
};

struct MeshletBatch
{
    uint32_t DrawId;
    uint32_t FirstMeshlet;
};

#ifndef __cplusplus
static const uint MaxMeshletGroups = 65535;
static const uint BatchCountOffset = 3 * sizeof(uint);
uint              MeshletBatchOffset(uint Batch) { return sizeof(MeshletDispatch) + Batch * sizeof(MeshletBatch); }
#endif
