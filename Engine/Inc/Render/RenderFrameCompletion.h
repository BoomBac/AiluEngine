#pragma once
#include "Render/RenderFrameTicket.h"
#include "Render/Texture.h"
#include <atomic>
#include <stdexcept>

namespace Ailu::Render
{
    // One frame-owned record shared by the terminal packet, its native callback and CPU completion.
    struct FrameSubmissionCompletion
    {
        explicit FrameSubmissionCompletion(FrameTicket ticket) : _ticket(ticket) {}
        AILU_API ~FrameSubmissionCompletion();
        void PublishSubmittedFence(u64 fence)
        {
            if (fence == 0u || fence == ~u64(0))
                throw std::runtime_error("Terminal did not submit a valid queue fence");
            u64 expected = 0u;
            if (!_submitted_fence.compare_exchange_strong(expected, fence, std::memory_order_release, std::memory_order_relaxed))
                throw std::logic_error("Terminal queue fence was published twice");
        }
        const FrameTicket _ticket;
        std::atomic<u64> _submitted_fence{0u};
        Vector<RTHandle> _standalone_rts;
        std::atomic<bool> _cpu_completed{false};
    };
}
