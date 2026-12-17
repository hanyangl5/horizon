/* Copyright (c) 2026 Horizon */
#include "Graphics/RenderContext.h"
#include "Core/IThread.h"
#include "Core/ILog.h"
#include "Profiler/IProfiler.h"
#include <ThirdParty/stb/stb_ds.h>
#include "Core/IMemory.h"

namespace hz
{
// Owned by the original submission slot. Its graphics fence covers all three additional command lists.
struct AsyncComputeBatch
{
    struct List
    {
        CmdPool* Pool = nullptr;
        Cmd*     Handle = nullptr;

        void Init(Renderer* Device, Queue* Target)
        {
            const CmdPoolDesc PoolDesc = { .pQueue = Target };
            addCmdPool(Device, &PoolDesc, &Pool);
            const CmdDesc Desc = { .pPool = Pool };
            addCmd(Device, &Desc, &Handle);
        }
        void Begin(Renderer* Device)
        {
            resetCmdPool(Device, Pool);
            beginCmd(Handle);
        }
        void Exit(Renderer* Device)
        {
            removeCmd(Device, Handle);
            removeCmdPool(Device, Pool);
        }
    };

    List        Compute, Graphics, Tail;
    Semaphore*  Start = nullptr;
    Semaphore*  Done = nullptr;
    CommandList Commands;
    void (*Record)(CommandList&, const void*) = nullptr;
    const void* Data = nullptr;

    static void Run(void* User, uint64_t)
    {
        AsyncComputeBatch& Batch = *static_cast<AsyncComputeBatch*>(User);
        CommandList&       ComputeCommands = Batch.Commands;
        ComputeCommands.Reset(Batch.Compute.Handle, PROFILE_INVALID_TOKEN);
        Batch.Record(ComputeCommands, Batch.Data);
        ComputeCommands.FlushBarriers();
        endCmd(Batch.Compute.Handle);
        ComputeCommands.Clear();
    }
};

bool RenderContext::BeginAsyncCompute(CommandList& Commands, void (*Record)(CommandList&, const void*), const void* Data)
{
    ASSERT(Commands.Device == &CommandObjects && Commands.commandIndex < maxCommandLists && Commands.pCmd && Record);
    CommandResources& Resources = commandResources[Commands.commandIndex];
    if (&Resources.commands != &Commands || Commands.pCmd != Resources.pCmd)
    {
        return false;
    }
    if (!ComputeWorker)
    {
        const ThreadSystemInitDesc Worker = { .threadCount = 1, .threadName = "AsyncCompute" };
        if (!threadSystemInit(&ComputeWorker, &Worker))
        {
            LOGF(Warning, "Compute worker unavailable, using graphics queue");
            return false;
        }
        QueueDesc ComputeDesc = { .Type = QUEUE_TYPE_COMPUTE, .priority = QUEUE_PRIORITY_NORMAL, .Name = "Async Compute" };
        addQueue(pRenderer, &ComputeDesc, &ComputeQueue);
        if (!ComputeQueue)
        {
            threadSystemExit(&ComputeWorker, &gThreadSystemExitDescDefault);
            return false;
        }
    }
    if (!Resources.Async)
    {
        Resources.Async = MemNew(AsyncComputeBatch);
        AsyncComputeBatch& Batch = *Resources.Async;
        Batch.Compute.Init(pRenderer, ComputeQueue);
        Batch.Graphics.Init(pRenderer, pGraphicsQueue);
        Batch.Tail.Init(pRenderer, pGraphicsQueue);
        addSemaphore(pRenderer, &Batch.Start);
        addSemaphore(pRenderer, &Batch.Done);
        Batch.Commands.Device = &CommandObjects;
    }

    Commands.FlushBarriers();
    endCmd(Commands.pCmd);
    AsyncComputeBatch& Batch = *Resources.Async;
    Batch.Compute.Begin(pRenderer);
    Batch.Record = Record;
    Batch.Data = Data;
    threadSystemAddTask(ComputeWorker, AsyncComputeBatch::Run, &Batch);
    Batch.Graphics.Begin(pRenderer);
    Commands.Reset(Batch.Graphics.Handle, gpuProfilerToken);
    return true;
}

void RenderContext::EndAsyncCompute(CommandList& Commands)
{
    ASSERT(Commands.Device == &CommandObjects && Commands.commandIndex < maxCommandLists && Commands.pCmd);
    AsyncComputeBatch& Batch = *commandResources[Commands.commandIndex].Async;
    ASSERT(Commands.pCmd == Batch.Graphics.Handle);
    Commands.FlushBarriers();
    endCmd(Batch.Graphics.Handle);
    threadSystemWaitIdle(ComputeWorker);
    for (uint32_t I = 0; I < (uint32_t)arrlen(Batch.Commands.Uploads); ++I)
    {
        arrpush(Commands.Uploads, Batch.Commands.Uploads[I]);
    }
    arrsetlen(Batch.Commands.Uploads, 0);
    Batch.Record = nullptr;
    Batch.Data = nullptr;
    Batch.Tail.Begin(pRenderer);
    Commands.Reset(Batch.Tail.Handle, gpuProfilerToken);
}

void RenderContext::SubmitAsync(CommandResources& Resources, QueueSubmitDesc& Tail)
{
    AsyncComputeBatch& Batch = *Resources.Async;
    ASSERT(Resources.commands.pCmd == Batch.Tail.Handle);
    const QueueSubmitDesc Preamble = { .ppCmds = &Resources.pCmd,
                                       .ppWaitSemaphores = Tail.ppWaitSemaphores,
                                       .ppSignalSemaphores = &Batch.Start,
                                       .cmdCount = 1,
                                       .waitSemaphoreCount = Tail.waitSemaphoreCount,
                                       .signalSemaphoreCount = 1 };
    queueSubmit(pGraphicsQueue, &Preamble);
    const QueueSubmitDesc Compute = { .ppCmds = &Batch.Compute.Handle,
                                      .ppWaitSemaphores = &Batch.Start,
                                      .ppSignalSemaphores = &Batch.Done,
                                      .cmdCount = 1,
                                      .waitSemaphoreCount = 1,
                                      .signalSemaphoreCount = 1 };
    queueSubmit(ComputeQueue, &Compute);
    const QueueSubmitDesc Graphics = { .ppCmds = &Batch.Graphics.Handle, .cmdCount = 1 };
    queueSubmit(pGraphicsQueue, &Graphics);
    Tail.ppCmds = &Batch.Tail.Handle;
    Tail.ppWaitSemaphores = &Batch.Done;
    Tail.waitSemaphoreCount = 1;
}

void RenderContext::DestroyAsync()
{
    if (!ComputeQueue)
    {
        return;
    }
    threadSystemExit(&ComputeWorker, &gThreadSystemExitDescDefault);
    for (CommandResources& Resources : commandResources)
    {
        if (AsyncComputeBatch* Batch = Resources.Async)
        {
            Batch->Compute.Exit(pRenderer);
            Batch->Graphics.Exit(pRenderer);
            Batch->Tail.Exit(pRenderer);
            removeSemaphore(pRenderer, Batch->Start);
            removeSemaphore(pRenderer, Batch->Done);
            MemDelete(Batch);
            Resources.Async = nullptr;
        }
    }
    removeQueue(pRenderer, ComputeQueue);
    ComputeQueue = nullptr;
}
} // namespace hz
