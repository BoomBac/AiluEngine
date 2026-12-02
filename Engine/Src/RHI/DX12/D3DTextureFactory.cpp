#include "RHI/DX12/D3DTextureFactory.h"
#include "RHI/DX12/D3DFormat.h"

namespace Ailu::RHI::DX12
{
    const char *BuildTextureResourceDesc(ID3D12Device *device, const TextureDesc &desc, D3D12_RESOURCE_DESC &native_desc)
    {
        native_desc = {};
        if (device == nullptr) return "Texture creation requires a device";
        if (const auto error = ValidateTextureDesc(desc)) return error;
        const auto &info = GetFormatInfo(desc._format);
        const auto aspect = HasAnyFlags(info._aspects, EFormatAspect::kDepth) ? EFormatAspect::kDepth : EFormatAspect::kColor;
        FormatCapabilities capabilities;
        const auto dimension = desc._cube_compatible ? ETextureDimension::kCube : desc._dimension;
        const auto status = QueryFormatCapabilities(device, desc._format, dimension, aspect, capabilities);
        if (status != EFormatStatus::kSuccess) return "Texture format/dimension capability query failed or is unsupported";
        if (const auto error = ValidateTextureDesc(desc, capabilities)) return error;
        if (desc._sample_count > 1 && !HasAnyFlags(desc._usage, ETextureUsage::kColorAttachment | ETextureUsage::kDepthStencilAttachment))
            return "DX12 multisampled textures require attachment creation usage";
        DXGI_FORMAT typed_format;
        if (ToDxgiFormat(desc._format, typed_format) != EFormatStatus::kSuccess) return "Texture typed format cannot be mapped exactly";
        D3D12_FEATURE_DATA_FORMAT_SUPPORT support{typed_format};
        if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)))) return "Texture format capability query failed";
        if (desc._mip_levels > 1 && (support.Support1 & D3D12_FORMAT_SUPPORT1_MIP) == 0) return "Texture format does not support mip chains";
        if (desc._sample_count > 1 && HasAnyFlags(desc._usage, ETextureUsage::kSampled))
        {
            DXGI_FORMAT srv_format;
            if (ToDxgiViewFormat(desc._format, desc._format, EFormatViewKind::kShaderResource, aspect, false, srv_format) != EFormatStatus::kSuccess)
                return "Multisampled texture shader view cannot be mapped exactly";
            D3D12_FEATURE_DATA_FORMAT_SUPPORT srv_support{srv_format};
            if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &srv_support, sizeof(srv_support))))
                return "Multisampled texture shader view capability query failed";
            if ((srv_support.Support1 & D3D12_FORMAT_SUPPORT1_MULTISAMPLE_LOAD) == 0) return "Texture format does not support multisampled shader loads";
        }
        // DX12 requires block-compressed top-level extents to be a multiple of the block size. Tail mips may be smaller.
        if (info._is_compressed && ((desc._extent._width % info._block_width) != 0 || (desc._extent._height % info._block_height) != 0))
            return "DX12 compressed texture top-level extent must be block aligned";
        DXGI_FORMAT format;
        if (ToDxgiResourceFormat(desc._format, desc._allow_view_reinterpretation, format) != EFormatStatus::kSuccess)
            return "Texture resource format cannot be mapped exactly";
        native_desc.Dimension = desc._dimension == ETextureDimension::k1D ? D3D12_RESOURCE_DIMENSION_TEXTURE1D :
            (desc._dimension == ETextureDimension::k3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D);
        native_desc.Width = desc._extent._width;
        native_desc.Height = desc._extent._height;
        native_desc.DepthOrArraySize = static_cast<UINT16>(desc._dimension == ETextureDimension::k3D ? desc._extent._depth : desc._array_layers);
        native_desc.MipLevels = static_cast<UINT16>(desc._mip_levels);
        native_desc.Format = format;
        native_desc.SampleDesc.Count = desc._sample_count;
        native_desc.SampleDesc.Quality = 0;
        native_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        native_desc.Flags = D3D12_RESOURCE_FLAG_NONE;
        if (HasAnyFlags(desc._usage, ETextureUsage::kStorage)) native_desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        if (HasAnyFlags(desc._usage, ETextureUsage::kColorAttachment)) native_desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (HasAnyFlags(desc._usage, ETextureUsage::kDepthStencilAttachment)) native_desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
        return nullptr;
    }

    TextureCreationResult CreateCommittedTexture(ID3D12Device *device, const TextureDesc &desc, D3D12_RESOURCE_STATES initial_state,
                                                 const D3D12_CLEAR_VALUE *optimized_clear, ID3D12Resource **resource)
    {
        if (resource == nullptr) return {"Texture creation requires an output address", E_INVALIDARG};
        *resource = nullptr;
        D3D12_RESOURCE_DESC native_desc;
        if (const auto error = BuildTextureResourceDesc(device, desc, native_desc)) return {error, E_INVALIDARG};
        if (optimized_clear != nullptr)
        {
            const bool depth = HasAnyFlags(desc._usage, ETextureUsage::kDepthStencilAttachment);
            if (!depth && !HasAnyFlags(desc._usage, ETextureUsage::kColorAttachment))
                return {"Optimized clear requires attachment creation usage", E_INVALIDARG};
            DXGI_FORMAT clear_format;
            if (ToDxgiFormat(desc._format, clear_format) != EFormatStatus::kSuccess || clear_format != optimized_clear->Format)
                return {"Optimized clear format must match the typed attachment format", E_INVALIDARG};
        }
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = 1;
        heap.VisibleNodeMask = 1;
        const auto result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &native_desc, initial_state, optimized_clear,
                                                           IID_PPV_ARGS(resource));
        return {FAILED(result) ? "DX12 texture allocation failed" : nullptr, result};
    }

    TextureCreationResult CreateTextureResource(ID3D12Device *device, const TextureDesc &desc, D3D12_RESOURCE_STATES initial_state,
                                                 const D3D12_CLEAR_VALUE *optimized_clear, D3DGpuMemoryAllocator &allocation_owner,
                                                 GpuResourceIdentity identity, bool allow_placed, const DxgiVideoMemoryStats *budget,
                                                 ID3D12Resource **resource)
    {
        if (resource == nullptr) return {"Texture creation requires an output address", E_INVALIDARG};
        *resource = nullptr;

        D3D12_RESOURCE_DESC native_desc;
        if (const auto error = BuildTextureResourceDesc(device, desc, native_desc)) return {error, E_INVALIDARG};
        if (optimized_clear != nullptr)
        {
            const bool depth = HasAnyFlags(desc._usage, ETextureUsage::kDepthStencilAttachment);
            if (!depth && !HasAnyFlags(desc._usage, ETextureUsage::kColorAttachment))
                return {"Optimized clear requires attachment creation usage", E_INVALIDARG};
            DXGI_FORMAT clear_format;
            if (ToDxgiFormat(desc._format, clear_format) != EFormatStatus::kSuccess || clear_format != optimized_clear->Format)
                return {"Optimized clear format must match the typed attachment format", E_INVALIDARG};
        }

        const bool is_rtds = (native_desc.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)) != 0;
        const bool is_multisampled = native_desc.SampleDesc.Count > 1u;
        if (!is_rtds && !is_multisampled && allow_placed)
        {
            const D3DGpuResourceRequest request{native_desc, EGpuHeapClass::kTexture, initial_state, optimized_clear,
                                                identity._resource_object_id, identity._owner_object_id};
            auto created = allocation_owner.CreateResource(request, budget);
            if (!created)
                return {created._error ? created._error : "DX12 texture allocator returned no native resource",
                        FAILED(created._native_result) ? created._native_result : E_FAIL, created._allocation};

            TextureCreationResult result{nullptr, S_OK, created._allocation};
            *resource = created._resource.Detach();
            return result;
        }

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = 1;
        heap.VisibleNodeMask = 1;
        ComPtr<ID3D12Resource> committed_resource;
        const HRESULT create_result = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &native_desc, initial_state,
                                                                       optimized_clear, IID_PPV_ARGS(committed_resource.GetAddressOf()));
        if (FAILED(create_result)) return {"DX12 texture allocation failed", create_result};

        const auto fallback_reason = is_multisampled ? EGpuFallbackReason::kMSAA :
            (is_rtds ? EGpuFallbackReason::kRTDS : EGpuFallbackReason::kDisabled);
        const HRESULT tag_result = allocation_owner.TagCommittedResource(committed_resource.Get(), fallback_reason, identity);
        if (FAILED(tag_result)) return {"DX12 committed texture allocation tagging failed", tag_result};

        GpuAllocationInfo allocation;
        if (!allocation_owner.TryGetAllocationInfo(committed_resource.Get(), allocation))
            return {"DX12 committed texture allocation metadata is unavailable", E_FAIL};

        TextureCreationResult result{nullptr, S_OK, allocation};
        *resource = committed_resource.Detach();
        return result;
    }

    TextureCreationResult CreateTextureResource(ID3D12Device *device, const TextureDesc &desc, D3D12_RESOURCE_STATES initial_state,
                                                 const D3D12_CLEAR_VALUE *optimized_clear, D3DGpuMemoryAllocator &allocation_owner,
                                                 bool allow_placed, const DxgiVideoMemoryStats *budget, ID3D12Resource **resource)
    {
        return CreateTextureResource(device, desc, initial_state, optimized_clear, allocation_owner, GpuResourceIdentity{},
                                     allow_placed, budget, resource);
    }
}
