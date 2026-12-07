#ifndef __SWAPCHAIN_H__
#define __SWAPCHAIN_H__
#include "Inc/Render/Texture.h"
#include "Render/RenderConstants.h"
#include "D3DResource.h"
#include "RHI/DX12/D3DTextureView.h"
#include <d3dx12.h>
#include <wrl/client.h>
#include <dxgi1_6.h>


namespace Ailu
{
	namespace RHI::DX12
	{
		class StreamlineRuntime;

        struct D3DSwapchainInitializer
        {
            DXGI_SWAP_CHAIN_DESC1 _swapchain_desc;
            EALGFormat _format;
            ID3D12Device *_device;
            Window* _window;
            ID3D12CommandQueue *_command_queue;
            IDXGIFactory6 *_factory;
            IDXGIFactory6 *_proxy_factory = nullptr;
            StreamlineRuntime *_streamline_runtime = nullptr;
            bool _is_fullscreen = false;
            Vector<D3D12_CPU_DESCRIPTOR_HANDLE> _rtvs;
        };

        class D3DSwapchainTexture : public Render::SwapchainTexture
        {
        public:
            D3DSwapchainTexture(D3DSwapchainInitializer &initializer);
            virtual ~D3DSwapchainTexture();
            RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
            bool BindTextureView(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
            bool IsTextureViewValid(RHI::ViewHandle handle) const final;
            RHI::TextureDesc GetPhysicalTextureDesc() const final { return _physical_desc; }
            Render::NativeHandle NativeResource() final
            {
                auto metadata_lock = LockMetadata();
                return {Render::RendererAPI::ERenderAPI::kDirectX12,
                        _back_buffers.empty() ? nullptr : _back_buffers[_cur_backbuf_index].Get()};
            }
            void Resize(u16 w, u16 h) final;
            void PreparePresent(Render::RHICommandBuffer *cmd) final;
            void Present() final;
            void RequireState(Render::RHICommandBuffer *rhi_cmd, Render::EResourceState state,
                              u32 sub_res = Render::kTotalSubRes) final;
            void UavBarrier(Render::RHICommandBuffer *rhi_cmd) final;
            D3D12_CPU_DESCRIPTOR_HANDLE *TargetCPUHandle(Render::RHICommandBuffer *cmd);
            D3D12_CPU_DESCRIPTOR_HANDLE *TargetCPUHandle(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle);
            u8 GetCurrentBackBufferIndex() final
            { 
                return static_cast<u8>(_swapchain->GetCurrentBackBufferIndex());
            };
        private:
            Microsoft::WRL::ComPtr<IDXGISwapChain3> _swapchain;
            Microsoft::WRL::ComPtr<IDXGISwapChain3> _native_swapchain;
            bool _is_streamline_proxy = false;
            Vector<D3DResource> _back_buffers;
            Vector<D3D12_CPU_DESCRIPTOR_HANDLE> _rtvs;
            D3DTextureViewCache _view_cache;
            RHI::TextureDesc _physical_desc;
            ID3D12Device *_device;
            Window *_window;
        };
	}
}


#endif// !__SWAPCHAIN_H_-
