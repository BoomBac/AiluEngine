#pragma once

#include "RHI/DX12/D3DTextureView.h"
#include "Render/Texture.h"

namespace Ailu::RHI::DX12
{
    // Physical Device allocation using the existing registry owner and typed-view lifetime protocol.
    // No legacy default views, CPU pixels or bindless slots are created implicitly.
    class D3DDeviceTexture final : public Render::Texture
    {
    public:
        explicit D3DDeviceTexture(const RHI::TextureDesc &desc);
        ~D3DDeviceTexture() override = default;
        void Release() final;
        RHI::TextureDesc GetPhysicalTextureDesc() const final { return _physical_desc; }
        Render::NativeHandle NativeResource() final { return {Render::RendererAPI::ERenderAPI::kDirectX12, _resource.Get()}; }
        void RequireState(Render::RHICommandBuffer *cmd, Render::EResourceState state, u32 sub_res = Render::kTotalSubRes) final;
        void UavBarrier(Render::RHICommandBuffer *cmd) final;
        RHI::ViewHandle GetOrCreateTextureView(const RHI::TextureViewDesc &desc) final;
        bool BindTextureView(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute) final;
        bool IsTextureViewValid(RHI::ViewHandle handle) const final;
        bool TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const final;

    private:
        void UploadImpl(Render::GraphicsContext *ctx, Render::RHICommandBuffer *cmd, Render::UploadParams *params) final;
        void BindImpl(Render::RHICommandBuffer *cmd, const Render::BindParams &params) final;
        RHI::TextureDesc _physical_desc;
        D3DResource _resource;
        D3DTextureViewCache _view_cache;
    };
}
