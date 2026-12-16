#include "RHI/DX12/D3DDeviceTexture.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/DX12/D3DTextureFactory.h"
#include "RHI/DX12/dxhelper.h"
#include <stdexcept>

namespace Ailu::RHI::DX12
{
    D3DDeviceTexture::D3DDeviceTexture(const RHI::TextureDesc &desc)
    {
        _pool_key._resource = desc;
        if (const auto *error = ValidateTextureDesc(_pool_key._resource)) throw std::invalid_argument(error);
        const auto &physical = _pool_key._resource;
        _width = static_cast<u16>(physical._extent._width);
        _height = static_cast<u16>(physical._extent._height);
        _mipmap_count = static_cast<u16>(physical._mip_levels);
        _is_srgb = GetFormatInfo(physical._format)._is_srgb;
        _is_random_access = HasAnyFlags(physical._usage, RHI::ETextureUsage::kStorage);
        FromPixelFormat(physical._format, _pixel_format);
        _pixel_size = GetPixelByteSize(_pixel_format);
        if (physical._dimension == RHI::ETextureDimension::k3D) _dimension = Render::ETextureDimension::kTex3D;
        else if (physical._cube_compatible)
            _dimension = physical._array_layers == 6u ? Render::ETextureDimension::kCube : Render::ETextureDimension::kCubeArray;
        else if (physical._dimension == RHI::ETextureDimension::k2D)
            _dimension = physical._array_layers == 1u ? Render::ETextureDimension::kTex2D : Render::ETextureDimension::kTex2DArray;
        // The legacy Render metadata has no 1D identity; the physical description remains authoritative.
    }

    void D3DDeviceTexture::UploadImpl(Render::GraphicsContext *ctx, Render::RHICommandBuffer *cmd, Render::UploadParams *params)
    {
        FreezeAllocationOwner();
        const GpuResourceIdentity identity{ID(), AllocationOwnerId()};
        auto *context = static_cast<D3DContext *>(ctx);
        auto *device = context->GetDevice();
        ComPtr<ID3D12Resource> replacement;
        const bool has_attachment = HasAnyFlags(_pool_key._resource._usage,
                                                RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kDepthStencilAttachment);
        const bool eligible = !has_attachment && _pool_key._resource._sample_count == 1u;
        auto *allocator_for_creation = context->GpuMemoryAllocatorForCreation();
        const bool allow_placed = eligible && allocator_for_creation != nullptr;
        const auto budget = allow_placed ? context->QueryDxgiVideoMemoryStats() : DxgiVideoMemoryStats{};
        const auto result = CreateTextureResource(device, _pool_key._resource, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                  context->GpuMemoryAllocator(), identity, allow_placed,
                                                  allow_placed ? &budget : nullptr, replacement.GetAddressOf());
        if (!result)
        {
            if (result._native_result == E_INVALIDARG) throw std::invalid_argument(result._error);
            ThrowIfFailed(result._native_result);
        }
        const auto native_desc = replacement->GetDesc();
        const u32 layers = native_desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? 1u : native_desc.DepthOrArraySize;
        const u32 subresource_count = native_desc.MipLevels * layers * D3D12GetFormatPlaneCount(device, native_desc.Format);
        // Allocate successfully before invalidating the old views and physical version.
        _view_cache.Clear();
        _resource = D3DResource(std::move(replacement), subresource_count);
        Render::GpuResource::UploadImpl(ctx, cmd, params);
    }

    void D3DDeviceTexture::Release()
    {
        _view_cache.Clear();
        _resource.Reset();
        Render::Texture::Release();
    }

    void D3DDeviceTexture::RequireState(Render::RHICommandBuffer *cmd, Render::EResourceState state, u32 sub_res)
    {
        static_cast<D3DCommandBuffer *>(cmd)->RequireState(_resource, state, sub_res);
    }

    void D3DDeviceTexture::UavBarrier(Render::RHICommandBuffer *cmd)
    {
        static_cast<D3DCommandBuffer *>(cmd)->UavBarrier(_resource);
    }

    RHI::ViewHandle D3DDeviceTexture::GetOrCreateTextureView(const RHI::TextureViewDesc &desc)
    {
        auto *device = static_cast<D3DContext *>(Render::g_pGfxContext)->GetDevice();
        return _view_cache.GetOrCreate(device, _resource, _pool_key._resource, Handle(), desc)->_handle;
    }

    bool D3DDeviceTexture::BindTextureView(Render::RHICommandBuffer *cmd, RHI::ViewHandle handle, u16 slot, bool compute)
    {
        if (!IsTextureViewValid(handle)) return false;
        return _view_cache.Bind(handle, _resource, static_cast<D3DCommandBuffer *>(cmd), slot, compute);
    }

    bool D3DDeviceTexture::IsTextureViewValid(RHI::ViewHandle handle) const
    {
        return handle._resource_index == Handle()._index && handle._resource_generation == Handle()._generation &&
               _view_cache.Find(handle, _resource) != nullptr;
    }

    bool D3DDeviceTexture::TryGetTextureViewDesc(RHI::ViewHandle handle, RHI::TextureViewDesc &desc) const
    {
        if (!IsTextureViewValid(handle)) return false;
        const auto *entry = _view_cache.Find(handle, _resource);
        if (entry == nullptr) return false;
        desc = entry->_desc;
        return true;
    }

    void D3DDeviceTexture::BindImpl(Render::RHICommandBuffer *, const Render::BindParams &)
    {
        throw std::invalid_argument("Device textures require an explicit typed ViewHandle for binding");
    }
}
