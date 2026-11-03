#pragma once

#include "Framework/Platform/Api.h"
#include "RHI/Types/CommandTypes.h"
#include <span>

namespace Ailu::Render { class RHICommandBuffer; }
namespace Ailu::RHI::DX12 { class D3DContext; }

namespace Ailu::RHI
{
    // One production graphics queue. Values are submission fence values, never frame slots or per-window fences.
    class AILU_API RHIQueue final
    {
    public:
        RHIQueue(const RHIQueue &) = delete;
        RHIQueue &operator=(const RHIQueue &) = delete;
        EQueueType Type() const { return EQueueType::kGraphics; }
        std::uint64_t Submit(std::span<Render::RHICommandBuffer *const> commands);
        std::uint64_t SubmittedValue() const;
        std::uint64_t CompletedValue() const;
        bool IsComplete(std::uint64_t value) const;
        void Wait(std::uint64_t value);
        void WaitIdle();

    private:
        friend class DX12::D3DContext;
        explicit RHIQueue(DX12::D3DContext &context) : _context(context) {}
        DX12::D3DContext &_context;
    };
}
