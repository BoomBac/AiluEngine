#pragma once

#include "Framework/Platform/Api.h"
#include <cstdint>
#include <memory>

namespace Ailu { class Window; }
namespace Ailu::Render { class Texture; }
namespace Ailu::RHI::DX12 { class D3DContext; }

namespace Ailu::RHI
{
    // Window lifecycle is owner-thread-only and requires a quiescent frontend. Resize requests apply at the existing frame boundary.
    // Borrowed backbuffers must be released before resize/unregister; recording retains their native resources until the submission fence.
    class AILU_API RHISwapchain final
    {
    public:
        RHISwapchain(const RHISwapchain &) = delete;
        RHISwapchain &operator=(const RHISwapchain &) = delete;
        void RegisterWindow(Window &window);
        void UnregisterWindow(Window &window);
        std::uint32_t Count() const;
        std::shared_ptr<Render::Texture> Backbuffer(Window &window) const;
        void RequestResize(void *window_handle, std::uint32_t width, std::uint32_t height);
        void ApplyPendingResizes();
        void Present();

    private:
        friend class DX12::D3DContext;
        explicit RHISwapchain(DX12::D3DContext &context) : _context(context) {}
        DX12::D3DContext &_context;
    };
}
