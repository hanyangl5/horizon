// Bindless resources and parameters shared by the denoise passes.
#pragma once
#include "../Common/Frame.slang"

cbuffer RootConstant0
{
    uint  FrameDataSrv;
    uint  InputSrv;
    uint  HistorySrv;
    uint  DepthSrv;
    uint  PreviousDepthSrv;
    uint  NormalSrv;
    uint  OutputUav;
    uint  HistoryValid;
    float TemporalAlpha;
    float DepthThreshold;
    float PlaneSigma;
    uint  StepWidth;
    uint  MotionSrv;
};
