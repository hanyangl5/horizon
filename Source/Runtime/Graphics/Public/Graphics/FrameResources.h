/* Copyright (c) 2026 Horizon */
#pragma once

#include "Core/IContainer.h"
#include "Graphics/RenderContext.h"

namespace hz
{
class FrameResources;

// A frame resource may be rebound to another live timeline. Its bound timeline must outlive its use.
template<typename T>
class FrameResource
{
    friend class FrameResources;
    struct Entry
    {
        T        Value{};
        uint64_t Recording = 0;
    };
    const FrameResources* Owner = nullptr;
    Array<Entry>          Values;
};

// One submission timeline shared by scene data and every view recorded into the frame.
class FrameResources
{
public:
    static constexpr uint32_t DefaultFrameCount = 3;
    explicit FrameResources(RenderContext& Context, uint32_t FrameCount = DefaultFrameCount);
    FrameResources(const FrameResources&) = delete;
    FrameResources& operator=(const FrameResources&) = delete;

    bool BeginFrame(bool Wait = true);
    void EndFrame(SubmitHandle Submission);
    void CancelFrame();

    template<typename T>
    T& Get(FrameResource<T>& Resource) const
    {
        ASSERT(Open);
        if (Resource.Owner != this)
        {
            Resource.Values.Clear();
            Resource.Values.Resize(Submissions.Size());
            Resource.Owner = this;
        }
        Resource.Values[Current].Recording = Recording;
        return Resource.Values[Current].Value;
    }

    // Finds the newest use of this resource within the retained submissions.
    template<typename T>
    const T* GetLastCompleted(const FrameResource<T>& Resource) const
    {
        if (Resource.Owner == this)
        {
            for (uint32_t Age = 1; Age <= Submissions.Size(); ++Age)
            {
                const uint32_t         Index = (Current + Submissions.Size() - Age) % Submissions.Size();
                const FrameSubmission& Frame = Submissions[Index];
                if (Frame.Handle.IsValid() && Resource.Values[Index].Recording == Frame.Recording && Context.IsComplete(Frame.Handle))
                {
                    return &Resource.Values[Index].Value;
                }
            }
        }
        return nullptr;
    }

private:
    friend class FrameUploadBuffer;
    struct FrameSubmission
    {
        SubmitHandle Handle;
        uint64_t     Recording = 0;
    };

    RenderContext&         Context;
    Array<FrameSubmission> Submissions;
    uint32_t               Current = 0;
    uint64_t               Recording = 0;
    bool                   Open = false;
};
} // namespace hz
