#pragma once

#include "Core/IMath.h"
#include <stdint.h>

#include "Renderer/GeometryBindings.h"

// Matches FrameData in Common/Frame.slang.
struct FrameData
{
    Matrix4  ViewProjection = Matrix4::identity();
    Matrix4  PreviousViewProjection = Matrix4::identity();
    Matrix4  InverseViewProjection = Matrix4::identity();
    Vector4  Eye = Vector4(0, 0, 0, 1);
    float    Near = 0, Far = 0;
    uint32_t Width = 0, Height = 0;
    float    PreExposure = 1, InvPreviousPreExposure = 1;
};
static_assert(offsetof(FrameData, PreExposure) == 224 && sizeof(FrameData) == 240);
