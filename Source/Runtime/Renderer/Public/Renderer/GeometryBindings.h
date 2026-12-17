#pragma once
#include <stdint.h>

// RootConstant0 slot offsets shared by the geometry-style shaders (Geometry.slang, ShadowMap.slang).
// Indirect commands write DrawId and MeshletIndex in slots 0..1. Direct draws supply instance and material IDs in 0..2.
// The editor reuses the direct vertex stream slots for the selected primitive when drawing indirectly.
constexpr uint32_t GeometrySelectionSlot = 8;
constexpr uint32_t GeometryBindingSlot = 3;
constexpr uint32_t GeometryDrawSlot = 11;
