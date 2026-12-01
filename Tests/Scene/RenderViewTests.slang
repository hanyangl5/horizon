#include "../../Source/Shaders/Renderer/Common/Frame.slang"

cbuffer RootConstant0
{
    uint FrameIndex, OutputIndex;
};

[numthreads(1, 1, 1)]
void CSMain()
{
    StructuredBuffer<FrameData> Frames = ResourceDescriptorHeap[FrameIndex];
    RWStructuredBuffer<uint> Dimensions = ResourceDescriptorHeap[OutputIndex];
    Dimensions[0] = Frames[0].Width;
    Dimensions[1] = Frames[0].Height;
    Dimensions[2] = asuint(Frames[0].PreExposure);
}
