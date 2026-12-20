#include "epch.h"
#include "DeferredReleaseQueue.h"

namespace Elixir
{
    DeferredReleaseQueue::DeferredReleaseQueue(const uint32_t frameCount)
      : m_Frames(frameCount) {}

    void DeferredReleaseQueue::Release(std::function<void()> task)
    {
        if (!task)
            return;

        const auto pendingFrames = std::ranges::count(m_Frames, true, &SFrame::Pending);
        if (pendingFrames == 0)
        {
            task();
            return;
        }

        // Every pending frame holds the task, and the last one to complete runs it.
        const auto remaining = CreateRef<size_t>((size_t)pendingFrames);
        const auto release = CreateRef<std::function<void()>>(std::move(task));

        for (auto& frame : m_Frames)
        {
            if (!frame.Pending)
                continue;

            frame.ReleaseQueue.Push([remaining, release]()
            {
                if (--*remaining == 0)
                    (*release)();
            });
        }
    }

    void DeferredReleaseQueue::MarkFramePending(const uint32_t frameIndex)
    {
        if (ValidateFrameIndex(frameIndex))
            m_Frames[frameIndex].Pending = true;
    }

    void DeferredReleaseQueue::FlushFrame(const uint32_t frameIndex)
    {
        if (!ValidateFrameIndex(frameIndex))
            return;

        auto& frame = m_Frames[frameIndex];
        frame.Pending = false;
        frame.ReleaseQueue.Flush();
    }

    void DeferredReleaseQueue::FlushAllFrames()
    {
        // Releases triggered by these tasks must not wait for frames that have completed.
        for (auto& frame : m_Frames)
            frame.Pending = false;

        for (auto& frame : m_Frames)
            frame.ReleaseQueue.Flush();
    }

    bool DeferredReleaseQueue::IsFramePending(const uint32_t frameIndex) const
    {
        return ValidateFrameIndex(frameIndex) && m_Frames[frameIndex].Pending;
    }

    bool DeferredReleaseQueue::ValidateFrameIndex(const uint32_t frameIndex) const
    {
        const bool valid = frameIndex < m_Frames.size();
        EE_CORE_ASSERT(valid, "Frame slot index is out of range.")
        return valid;
    }
}
