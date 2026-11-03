#include "RHI/DX12/D3DContext.h"

namespace Ailu::RHI
{
    void RHISwapchain::RegisterWindow(Window &window) { _context.RegisterWindowImpl(&window); }
    void RHISwapchain::UnregisterWindow(Window &window) { _context.UnregisterWindowImpl(&window); }
    std::uint32_t RHISwapchain::Count() const { return _context.GetSwapchainCount(); }
    std::shared_ptr<Render::Texture> RHISwapchain::Backbuffer(Window &window) const { return _context.BackbufferImpl(window); }
    void RHISwapchain::RequestResize(void *window_handle, std::uint32_t width, std::uint32_t height)
    { _context.RequestResizeImpl(window_handle, width, height); }
    void RHISwapchain::ApplyPendingResizes() { _context.ApplyPendingResizesImpl(); }
    void RHISwapchain::Present() { _context.PresentFrameImpl(); }
}
namespace Ailu::RHI::DX12
{
    void D3DContext::RegisterWindow(Window *window) { _swapchain_service.RegisterWindow(*window); }
    void D3DContext::UnRegisterWindow(Window *window) { _swapchain_service.UnregisterWindow(*window); }
    void D3DContext::ResizeSwapChain(void *handle, const u32 width, const u32 height) { _swapchain_service.RequestResize(handle, width, height); }
    void D3DContext::ApplyPendingSwapChainResizes() { _swapchain_service.ApplyPendingResizes(); }
    void D3DContext::Present() { _swapchain_service.Present(); }
}
