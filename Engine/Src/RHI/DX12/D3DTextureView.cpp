#include "RHI/DX12/D3DTextureView.h"
#include "RHI/DX12/D3DFormat.h"
#include "RHI/DX12/D3DCommandAccess.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include <stdexcept>

namespace Ailu::RHI::DX12
{
    D3DTextureViewCache::~D3DTextureViewCache() = default;

    const char *BuildTextureViewDesc(ID3D12Device *device, const TextureViewDesc &view, const TextureDesc &resource, NativeTextureViewDesc &native)
    {
        native = {};
        if (const char *error = ValidateTextureViewDesc(view, resource)) return error;
        if (device == nullptr) return "Texture view requires a device";
        FormatCapabilities caps;
        const auto dimension = view._dimension == ETextureViewDimension::kCube || view._dimension == ETextureViewDimension::kCubeArray ?
            ETextureDimension::kCube : resource._dimension;
        const auto aspect = view._type == EViewType::kDepthStencil ? EFormatAspect::kDepth : view._range._aspect;
        if (QueryFormatCapabilities(device, view._format, dimension, aspect, caps) != EFormatStatus::kSuccess)
            return "Texture view format capability query failed";
        if (const char *error = ValidateTextureViewDesc(view, resource, caps)) return error;
        const auto kind = view._type == EViewType::kSampled ? EFormatViewKind::kShaderResource :
            view._type == EViewType::kStorage ? EFormatViewKind::kStorage :
            view._type == EViewType::kColorAttachment ? EFormatViewKind::kRenderTarget : EFormatViewKind::kDepthStencil;
        DXGI_FORMAT format;
        if (ToDxgiViewFormat(resource._format, view._format, kind, view._range._aspect, resource._allow_view_reinterpretation, format) !=
            EFormatStatus::kSuccess)
            return "Texture view format cannot be mapped to DX12";
        const auto &r = view._range;
        const auto plane = r._aspect == EFormatAspect::kStencil ? 1u : 0u;
        if (view._type == EViewType::kSampled)
        {
            auto &d = native._srv;
            d.Format = format;
            d.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            switch (view._dimension)
            {
            case ETextureViewDimension::k1D:
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1D; d.Texture1D = {r._base_mip, r._mip_count, 0}; break;
            case ETextureViewDimension::k1DArray:
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE1DARRAY; d.Texture1DArray = {r._base_mip, r._mip_count, r._base_layer, r._layer_count, 0}; break;
            case ETextureViewDimension::k2D:
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D; d.Texture2D = {r._base_mip, r._mip_count, plane, 0}; break;
            case ETextureViewDimension::k2DArray:
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                d.Texture2DArray = {r._base_mip, r._mip_count, r._base_layer, r._layer_count, plane, 0}; break;
            case ETextureViewDimension::k2DMultisample: d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMS; break;
            case ETextureViewDimension::k2DMultisampleArray:
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DMSARRAY; d.Texture2DMSArray = {r._base_layer, r._layer_count}; break;
            case ETextureViewDimension::kCube:
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE; d.TextureCube = {r._base_mip, r._mip_count, 0}; break;
            case ETextureViewDimension::kCubeArray:
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBEARRAY;
                d.TextureCubeArray = {r._base_mip, r._mip_count, r._base_layer, r._layer_count / 6, 0}; break;
            case ETextureViewDimension::k3D:
                d.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE3D; d.Texture3D = {r._base_mip, r._mip_count, 0}; break;
            }
        }
        else if (view._type == EViewType::kStorage)
        {
            auto &d = native._uav;
            d.Format = format;
            switch (view._dimension)
            {
            case ETextureViewDimension::k1D: d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1D; d.Texture1D.MipSlice = r._base_mip; break;
            case ETextureViewDimension::k1DArray:
                d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE1DARRAY; d.Texture1DArray = {r._base_mip, r._base_layer, r._layer_count}; break;
            case ETextureViewDimension::k2D:
                d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D; d.Texture2D = {r._base_mip, plane}; break;
            case ETextureViewDimension::k2DArray:
                d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2DARRAY; d.Texture2DArray = {r._base_mip, r._base_layer, r._layer_count, plane}; break;
            case ETextureViewDimension::k3D:
                d.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE3D; d.Texture3D = {r._base_mip, view._first_w_slice, view._w_slice_count}; break;
            default: return "Unsupported DX12 storage dimension";
            }
        }
        else if (view._type == EViewType::kColorAttachment)
        {
            auto &d = native._rtv;
            d.Format = format;
            switch (view._dimension)
            {
            case ETextureViewDimension::k1D: d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE1D; d.Texture1D.MipSlice = r._base_mip; break;
            case ETextureViewDimension::k1DArray:
                d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE1DARRAY; d.Texture1DArray = {r._base_mip, r._base_layer, r._layer_count}; break;
            case ETextureViewDimension::k2D: d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D; d.Texture2D = {r._base_mip, plane}; break;
            case ETextureViewDimension::k2DArray:
                d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY; d.Texture2DArray = {r._base_mip, r._base_layer, r._layer_count, plane}; break;
            case ETextureViewDimension::k2DMultisample: d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMS; break;
            case ETextureViewDimension::k2DMultisampleArray:
                d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY; d.Texture2DMSArray = {r._base_layer, r._layer_count}; break;
            case ETextureViewDimension::k3D:
                d.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE3D; d.Texture3D = {r._base_mip, view._first_w_slice, view._w_slice_count}; break;
            default: return "Unsupported DX12 color attachment dimension";
            }
        }
        else
        {
            auto &d = native._dsv;
            d.Format = format;
            switch (view._dimension)
            {
            case ETextureViewDimension::k1D: d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE1D; d.Texture1D.MipSlice = r._base_mip; break;
            case ETextureViewDimension::k1DArray:
                d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE1DARRAY; d.Texture1DArray = {r._base_mip, r._base_layer, r._layer_count}; break;
            case ETextureViewDimension::k2D: d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D; d.Texture2D.MipSlice = r._base_mip; break;
            case ETextureViewDimension::k2DArray:
                d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DARRAY; d.Texture2DArray = {r._base_mip, r._base_layer, r._layer_count}; break;
            case ETextureViewDimension::k2DMultisample: d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMS; break;
            case ETextureViewDimension::k2DMultisampleArray:
                d.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2DMSARRAY; d.Texture2DMSArray = {r._base_layer, r._layer_count}; break;
            default: return "Unsupported DX12 depth attachment dimension";
            }
        }
        return nullptr;
    }

    static std::uint64_t TextureResourceVersion(const D3DResource &resource)
    {
        return (static_cast<std::uint64_t>(resource._state_id._index) << 32) | resource._state_id._generation;
    }

    static const char *ValidateTextureViewResource(ID3D12Device *device, const D3DResource &resource, const TextureDesc &desc)
    {
        if (device == nullptr) return "Texture view requires a device";
        Microsoft::WRL::ComPtr<ID3D12Device> resource_device;
        Microsoft::WRL::ComPtr<IUnknown> expected_identity;
        Microsoft::WRL::ComPtr<IUnknown> actual_identity;
        if (FAILED(resource->GetDevice(IID_PPV_ARGS(&resource_device))) || FAILED(device->QueryInterface(IID_PPV_ARGS(&expected_identity))) ||
            FAILED(resource_device.As(&actual_identity)) || expected_identity.Get() != actual_identity.Get())
            return "Texture view device does not own the native resource";
        const auto native = resource->GetDesc();
        const auto dimension = desc._dimension == ETextureDimension::k1D ? D3D12_RESOURCE_DIMENSION_TEXTURE1D :
            desc._dimension == ETextureDimension::k3D ? D3D12_RESOURCE_DIMENSION_TEXTURE3D : D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        const auto depth_or_layers = desc._dimension == ETextureDimension::k3D ? desc._extent._depth : desc._array_layers;
        DXGI_FORMAT format;
        if (ToDxgiResourceFormat(desc._format, desc._allow_view_reinterpretation, format) != EFormatStatus::kSuccess ||
            native.Dimension != dimension || native.Format != format || native.Width != desc._extent._width || native.Height != desc._extent._height ||
            native.DepthOrArraySize != depth_or_layers || native.MipLevels != desc._mip_levels || native.SampleDesc.Count != desc._sample_count)
            return "Texture physical description does not match the native allocation";
        if ((HasAnyFlags(desc._usage, ETextureUsage::kStorage) && (native.Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) == 0) ||
            (HasAnyFlags(desc._usage, ETextureUsage::kColorAttachment) && (native.Flags & D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET) == 0) ||
            (HasAnyFlags(desc._usage, ETextureUsage::kDepthStencilAttachment) && (native.Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) == 0) ||
            (HasAnyFlags(desc._usage, ETextureUsage::kSampled) && (native.Flags & D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE) != 0))
            return "Texture physical creation usage is not supported by the native allocation";
        return nullptr;
    }

    D3DTextureViewInfo *D3DTextureViewCache::GetOrCreate(ID3D12Device *device, const D3DResource &resource, const TextureDesc &resource_desc,
                                                       Render::GpuResourceHandle owner, const TextureViewDesc &view,
                                                       D3D12_CPU_DESCRIPTOR_HANDLE imported_attachment)
    {
        if (!resource) throw std::invalid_argument("Cannot create a texture view before resource allocation");
        if (!owner.IsValid() || owner._generation == 0) throw std::invalid_argument("Texture view requires a valid resource owner generation");
        if (const char *error = ValidateTextureViewDesc(view, resource_desc)) throw std::invalid_argument(error);
        if (const char *error = ValidateTextureViewResource(device, resource, resource_desc)) throw std::invalid_argument(error);
        const auto desc = NormalizeTextureViewDesc(view, resource_desc);
        const auto device_id = reinterpret_cast<std::uintptr_t>(device);
        const auto version = TextureResourceVersion(resource);
        if (version == 0) throw std::invalid_argument("Texture view requires a published native resource version");
        const auto hash = _force_hash_collisions ? 0u : CanonicalTextureViewHash(desc);
        std::lock_guard lock(_mutex);
        const auto [begin, end] = _entries.equal_range(hash);
        for (auto it = begin; it != end; ++it)
        {
            const auto &entry = *it->second;
            if (entry._handle._device_id == device_id && entry._handle._resource_index == owner._index &&
                entry._handle._resource_generation == owner._generation && entry._handle._resource_version == version &&
                CanonicalTextureViewEqual(entry._desc, desc))
            {
                if (!CanonicalTextureEqual(entry._resource_desc, resource_desc))
                    throw std::invalid_argument("Texture physical description changed without native resource recreation");
                return it->second.get();
            }
        }
        static std::atomic<std::uint64_t> s_next_texture_view_index{0};
        const auto view_index = s_next_texture_view_index.fetch_add(1, std::memory_order_relaxed);
        if (view_index >= UINT32_MAX) throw std::overflow_error("Texture view identity exhausted");
        auto entry = std::make_unique<D3DTextureViewInfo>();
        if (const char *error = BuildTextureViewDesc(device, desc, resource_desc, entry->_native)) throw std::invalid_argument(error);
        entry->_desc = desc;
        entry->_resource_desc = resource_desc;
        entry->_resource = resource._resource;
        entry->_handle = {device_id, owner._index, owner._generation, version, static_cast<std::uint32_t>(view_index)};
        entry->_view_type = desc._type == EViewType::kSampled ? 0u : desc._type == EViewType::kStorage ? 1u :
            desc._type == EViewType::kColorAttachment ? 2u : 3u;
        auto &mgr = D3DDescriptorMgr::Get();
        if (desc._type == EViewType::kSampled || desc._type == EViewType::kStorage)
        {
            entry->_gpu_alloc = mgr.AllocGPU(1u);
            const auto [cpu_handle, gpu_handle] = entry->_gpu_alloc.At(0);
            entry->_cpu_handle = cpu_handle;
            entry->_gpu_handle = gpu_handle;
            if (desc._type == EViewType::kSampled) device->CreateShaderResourceView(resource.Get(), &entry->_native._srv, cpu_handle);
            else device->CreateUnorderedAccessView(resource.Get(), nullptr, &entry->_native._uav, cpu_handle);
            entry->_gpu_alloc.MarkWritten();
        }
        else
        {
            if (imported_attachment.ptr != 0) entry->_cpu_handle = imported_attachment;
            else
            {
                const auto heap_type = desc._type == EViewType::kColorAttachment ? D3D12_DESCRIPTOR_HEAP_TYPE_RTV : D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
                entry->_cpu_alloc = mgr.AllocCPU(1u, heap_type);
                entry->_cpu_handle = entry->_cpu_alloc.At(0);
            }
            if (desc._type == EViewType::kColorAttachment) device->CreateRenderTargetView(resource.Get(), &entry->_native._rtv, entry->_cpu_handle);
            else device->CreateDepthStencilView(resource.Get(), &entry->_native._dsv, entry->_cpu_handle);
        }
        auto result = entry.get();
        const auto inserted = _entries.emplace(hash, std::move(entry));
        try { _views_by_index.emplace(result->_handle._view_index, result); }
        catch (...)
        {
            _entries.erase(inserted);
            throw;
        }
        return result;
    }

    D3DTextureViewInfo *D3DTextureViewCache::Find(ViewHandle handle, const D3DResource &resource) const
    {
        std::lock_guard lock(_mutex);
        if (!handle.IsValid() || handle._resource_version != TextureResourceVersion(resource)) return nullptr;
        const auto found = _views_by_index.find(handle._view_index);
        return found != _views_by_index.end() && found->second->_handle == handle ? found->second : nullptr;
    }
    static void RequireTextureViewAccess(const D3DResource &resource, D3DCommandBuffer *cmd, const ResourceAccessDesc &access)
    {
        const auto state = ToTrackedResourceState(access);
        const auto native = resource->GetDesc();
        const auto layers = native.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D ? 1u : native.DepthOrArraySize;
        const auto &range = access._texture_range;
        const auto first_plane = range._aspect == EFormatAspect::kStencil ? 1u : 0u;
        const auto plane_count = HasAnyFlags(range._aspect, EFormatAspect::kDepth) && HasAnyFlags(range._aspect, EFormatAspect::kStencil) ? 2u : 1u;
        for (std::uint32_t plane = first_plane; plane < first_plane + plane_count; ++plane)
            for (std::uint32_t layer = range._base_layer; layer < range._base_layer + range._layer_count; ++layer)
                for (std::uint32_t mip = range._base_mip; mip < range._base_mip + range._mip_count; ++mip)
                    cmd->RequireState(resource, state, mip + layer * native.MipLevels + plane * native.MipLevels * layers);
    }

    bool D3DTextureViewCache::Bind(ViewHandle handle, const D3DResource &resource, D3DCommandBuffer *cmd, std::uint16_t slot, bool compute)
    {
        auto *entry = Find(handle, resource);
        if (entry == nullptr || cmd == nullptr || (entry->_desc._type != EViewType::kSampled && entry->_desc._type != EViewType::kStorage)) return false;
        ResourceAccessDesc access;
        access._access = entry->_desc._type == EViewType::kStorage ? EAccessType::kStorageRead | EAccessType::kStorageWrite : EAccessType::kShaderRead;
        // Preserve the existing full SRV read state; compute selects binding commands, not a narrower resource state or queue.
        access._stages = EPipelineStage::kAllShaders;
        access._texture_range = entry->_desc._range;
        RequireTextureViewAccess(resource, cmd, access);
        cmd->RetainResource(entry->_resource.Get());
        if (compute) entry->_gpu_alloc.CommitDescriptorsForDispatch(cmd, slot);
        else entry->_gpu_alloc.CommitDescriptorsForDraw(cmd, slot);
        return true;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE *D3DTextureViewCache::TargetCPUHandle(ViewHandle handle, const D3DResource &resource, D3DCommandBuffer *cmd)
    {
        auto *entry = Find(handle, resource);
        if (entry == nullptr || cmd == nullptr || (entry->_desc._type != EViewType::kColorAttachment && entry->_desc._type != EViewType::kDepthStencil))
            return nullptr;
        ResourceAccessDesc access;
        const bool color = entry->_desc._type == EViewType::kColorAttachment;
        access._access = color ? EAccessType::kColorAttachmentWrite : EAccessType::kDepthStencilWrite;
        access._stages = color ? EPipelineStage::kColorAttachment : EPipelineStage::kDepthStencil;
        access._texture_range = entry->_desc._range;
        RequireTextureViewAccess(resource, cmd, access);
        cmd->RetainResource(entry->_resource.Get());
        return &entry->_cpu_handle;
    }
    void D3DTextureViewCache::Clear()
    {
        std::lock_guard lock(_mutex);
        _views_by_index.clear();
        _entries.clear();
    }
    std::size_t D3DTextureViewCache::Size() const { std::lock_guard lock(_mutex); return _entries.size(); }
}
