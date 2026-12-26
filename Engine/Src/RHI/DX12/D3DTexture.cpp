#include "Framework/Common/Log.h"
#include <limits>
#include <cstring>
#include <algorithm>
#include "Framework/Common/StringConversion.h"
#include "pch.h"
#include "RHI/DX12/D3DFormat.h"
#include "Render/LegacyFormat.h"
#include "RHI/DX12/D3DTexture.h"
#include "RHI/DX12/D3DTextureFactory.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Application.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/DX12/D3DShader.h"
#include "RHI/DX12/dxhelper.h"
#ifdef DEAR_IMGUI
#include "Render/ImGuiRenderer.h"
#include "Ext/imgui/imgui.h"
#include <stdexcept>
#endif

using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    namespace
    {
        inline String DebugTextureName(const char* prefix, const String& name)
        {
            return name.empty() ? std::format("{}_unnamed", prefix) : std::format("{}_{}", prefix, name);
        }



    }

    static EViewType LegacyTextureViewType(Texture::ETextureViewType type)
    {
        switch (type)
        {
        case Texture::ETextureViewType::kSRV: return EViewType::kSampled;
        case Texture::ETextureViewType::kUAV: return EViewType::kStorage;
        case Texture::ETextureViewType::kRTV: return EViewType::kColorAttachment;
        case Texture::ETextureViewType::kDSV: return EViewType::kDepthStencil;
        default: throw std::invalid_argument("Invalid legacy texture view type");
        }
    }

    static void BindMipmapOutputs(ComputeShader *shader, ComputeShaderKernelId kernel, Texture *texture, const char *prefix,
                                  u16 first_mip, u16 mip_count, ECubemapFace face = ECubemapFace::kUnknown)
    {
        // All reflected slots need legal views, even when NumMipLevels makes their shader writes inactive.
        for (u16 output = 0; output < 4; ++output)
            shader->SetTexture(kernel, String(prefix) + std::to_string(output + 1u), texture, face,
                               first_mip + std::min<u16>(output, mip_count - 1u));
    }

    ViewHandle D3DTexture2D::GetOrCreateTextureView(const RHI::TextureViewDesc &desc)
    {
        return _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc)->_handle;
    }

    bool D3DTexture2D::BindTextureView(RHICommandBuffer *cmd, ViewHandle handle, u16 slot, bool compute)
    {
        if (!IsTextureViewValid(handle)) return false;
        return _view_cache.Bind(handle, _p_d3dres, static_cast<D3DCommandBuffer *>(cmd), slot, compute);
    }

    bool D3DTexture2D::TryGetTextureViewDesc(ViewHandle handle, RHI::TextureViewDesc &desc) const
    {
        if (!IsTextureViewValid(handle)) return false;
        const auto *entry = _view_cache.Find(handle, _p_d3dres);
        if (!entry) return false;
        desc = entry->_desc;
        return true;
    }
    bool D3DTexture2D::IsTextureViewValid(ViewHandle handle) const
    {
        return handle._resource_index == Handle()._index && handle._resource_generation == Handle()._generation &&
               _view_cache.Find(handle, _p_d3dres) != nullptr;
    }

    ViewHandle D3DCubeMap::GetOrCreateTextureView(const RHI::TextureViewDesc &desc)
    {
        return _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc)->_handle;
    }

    bool D3DCubeMap::BindTextureView(RHICommandBuffer *cmd, ViewHandle handle, u16 slot, bool compute)
    {
        if (!IsTextureViewValid(handle)) return false;
        return _view_cache.Bind(handle, _p_d3dres, static_cast<D3DCommandBuffer *>(cmd), slot, compute);
    }

    bool D3DCubeMap::TryGetTextureViewDesc(ViewHandle handle, RHI::TextureViewDesc &desc) const
    {
        if (!IsTextureViewValid(handle)) return false;
        const auto *entry = _view_cache.Find(handle, _p_d3dres);
        if (!entry) return false;
        desc = entry->_desc;
        return true;
    }
    bool D3DCubeMap::IsTextureViewValid(ViewHandle handle) const
    {
        return handle._resource_index == Handle()._index && handle._resource_generation == Handle()._generation &&
               _view_cache.Find(handle, _p_d3dres) != nullptr;
    }

    ViewHandle D3DTexture3D::GetOrCreateTextureView(const RHI::TextureViewDesc &desc)
    {
        return _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc)->_handle;
    }

    bool D3DTexture3D::BindTextureView(RHICommandBuffer *cmd, ViewHandle handle, u16 slot, bool compute)
    {
        if (!IsTextureViewValid(handle)) return false;
        return _view_cache.Bind(handle, _p_d3dres, static_cast<D3DCommandBuffer *>(cmd), slot, compute);
    }

    bool D3DTexture3D::TryGetTextureViewDesc(ViewHandle handle, RHI::TextureViewDesc &desc) const
    {
        if (!IsTextureViewValid(handle)) return false;
        const auto *entry = _view_cache.Find(handle, _p_d3dres);
        if (!entry) return false;
        desc = entry->_desc;
        return true;
    }
    bool D3DTexture3D::IsTextureViewValid(ViewHandle handle) const
    {
        return handle._resource_index == Handle()._index && handle._resource_generation == Handle()._generation &&
               _view_cache.Find(handle, _p_d3dres) != nullptr;
    }

    ViewHandle D3DRenderTexture::GetOrCreateTextureView(const RHI::TextureViewDesc &desc)
    {
        return _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc)->_handle;
    }

    bool D3DRenderTexture::BindTextureView(RHICommandBuffer *cmd, ViewHandle handle, u16 slot, bool compute)
    {
        if (!IsTextureViewValid(handle)) return false;
        return _view_cache.Bind(handle, _p_d3dres, static_cast<D3DCommandBuffer *>(cmd), slot, compute);
    }

    bool D3DRenderTexture::TryGetTextureViewDesc(ViewHandle handle, RHI::TextureViewDesc &desc) const
    {
        if (!IsTextureViewValid(handle)) return false;
        const auto *entry = _view_cache.Find(handle, _p_d3dres);
        if (!entry) return false;
        desc = entry->_desc;
        return true;
    }
    bool D3DRenderTexture::IsTextureViewValid(ViewHandle handle) const
    {
        return handle._resource_index == Handle()._index && handle._resource_generation == Handle()._generation &&
               _view_cache.Find(handle, _p_d3dres) != nullptr;
    }

    static EPixelFormat RequirePixelFormat(EALGFormat legacy_format)
    {
        EPixelFormat format;
        const auto status = ToPixelFormat(legacy_format, format);
        if (status != EFormatStatus::kSuccess)
        {
            LOG_ERROR("Texture format {} rejected: {}", static_cast<u16>(legacy_format), GetFormatStatusName(status));
            throw std::invalid_argument("Unsupported texture pixel format");
        }
        return format;
    }

    static ETextureFormat RequireLegacyTextureFormat(ETextureFormat format)
    {
        RequirePixelFormat(ConvertTextureFormatToPixelFormat(format));
        return format;
    }

    static DXGI_FORMAT TextureViewFormat(EALGFormat legacy_format, EFormatViewKind kind)
    {
        const auto format = RequirePixelFormat(legacy_format);
        const auto aspects = GetFormatInfo(format)._aspects;
        const auto aspect = kind == EFormatViewKind::kDepthStencil ? aspects :
            (HasAnyFlags(aspects, EFormatAspect::kDepth) ? EFormatAspect::kDepth : EFormatAspect::kColor);
        DXGI_FORMAT native_format;
        const auto status = ToDxgiViewFormat(format, format, kind, aspect, false, native_format);
        if (status != EFormatStatus::kSuccess)
        {
            LOG_ERROR("Texture view format {} rejected: {}", static_cast<u16>(legacy_format), GetFormatStatusName(status));
            throw std::invalid_argument("Incompatible texture view format");
        }
        return native_format;
    }


    static D3D12_RESOURCE_DESC CreateOwnedTextureResource(D3DContext &context, const Render::GpuResource &owner,
                                                          const RHI::TextureDesc &desc, const D3D12_CLEAR_VALUE *clear,
                                                          D3DResource &resource)
    {
        owner.FreezeAllocationOwner();
        const GpuResourceIdentity identity{owner.ID(), owner.AllocationOwnerId()};
        ComPtr<ID3D12Resource> replacement;
        const bool has_attachment = HasAnyFlags(desc._usage, RHI::ETextureUsage::kColorAttachment | RHI::ETextureUsage::kDepthStencilAttachment);
        const bool eligible = !has_attachment && desc._sample_count == 1u;
        auto *allocator_for_creation = context.GpuMemoryAllocatorForCreation();
        const bool allow_placed = eligible && allocator_for_creation != nullptr;
        const auto budget = allow_placed ? context.QueryDxgiVideoMemoryStats() : DxgiVideoMemoryStats{};
        const auto result = CreateTextureResource(context.GetDevice(), desc, D3D12_RESOURCE_STATE_COMMON, clear,
                                                  context.GpuMemoryAllocator(), identity, allow_placed,
                                                  allow_placed ? &budget : nullptr, replacement.GetAddressOf());
        if (!result)
        {
            LOG_ERROR("Texture creation rejected: {} (HRESULT {})", result._error, static_cast<u32>(result._native_result));
            if (result._native_result == E_INVALIDARG) throw std::invalid_argument(result._error);
            ThrowIfFailed(result._native_result);
        }
        resource._resource = std::move(replacement);
        return resource->GetDesc();
    }

    static u16 GetTextureSizePower2Info(const std::tuple<u16, u16> &size)
    {
        auto [w, h] = size;
        if (w % 2 == 0 && h % 2 == 0) return 0;
        else if (w % 2 != 0 && h % 2 == 0) return 1;
        else if (w % 2 == 0 && h % 2 != 0) return 2;
        else return 3;
    }

    static u16 CalculateSubResourceNum(ID3D12Device* device,const D3D12_RESOURCE_DESC& desc)
    {
        UINT planeCount = D3D12GetFormatPlaneCount(device, desc.Format);
        UINT arraySize = (desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE3D)
                        ? 1
                        : desc.DepthOrArraySize;
        return (u16)(desc.MipLevels * arraySize * planeCount);
    }

    static bool CalculateTextureDataLayout(EALGFormat legacy_format, u16 width, u16 height, u64 &row_pitch, u64 &slice_pitch)
    {
        EPixelFormat format;
        FormatFootprint footprint;
        if (ToPixelFormat(legacy_format, format) != EFormatStatus::kSuccess ||
            CalculateFormatFootprint(format, width, height, 1, footprint) != EFormatStatus::kSuccess)
            return false;
        row_pitch = footprint._row_pitch;
        slice_pitch = footprint._slice_pitch;
        return true;
    }
#pragma region D3DTexture2D
    //----------------------------------------------------------------------------D3DTexture2DNew-----------------------------------------------------------------------
    D3DTexture2D::D3DTexture2D(const Render::TextureDesc &initializer) : D3DTexture2D(Render::MakeTextureCreateDesc(initializer))
    {
    }
    D3DTexture2D::D3DTexture2D(const Render::TextureCreateDesc &initializer) : Texture2D(initializer)
    {
    }

    void D3DTexture2D::ReCreate(const Render::TextureDesc &initializer)
    {
        ReCreate(Render::MakeTextureCreateDesc(initializer));
    }
    void D3DTexture2D::ReCreate(const Render::TextureCreateDesc &initializer)
    {
        Texture2D::ReCreate(initializer);
    }

    D3DTexture2D::~D3DTexture2D()
    {
        auto metadata_lock = LockMetadata();
        ReleaseNativeData();
    }

    void D3DTexture2D::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto d3d_ctx = static_cast<D3DContext *>(ctx);
        auto p_device = d3d_ctx->GetDevice();
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        auto p_cmdlist = d3dcmd->NativeCmdList();
        if (auto *region = dynamic_cast<Texture2DRegionUploadParams *>(params))
        {
            if (rhi_cmd == nullptr || !_p_d3dres.Get() || region->_mipmap != 0u ||
                region->_width == 0u || region->_height == 0u || region->_mipmap >= _mipmap_count)
                throw std::invalid_argument("Texture2D region upload has no compatible existing resource");
            const auto texture_desc = _p_d3dres.Get()->GetDesc();
            if (texture_desc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || texture_desc.DepthOrArraySize != 1u ||
                texture_desc.SampleDesc.Count != 1u)
                throw std::invalid_argument("Texture2D region upload supports only single-sample, non-array 2D textures");
            const u64 mip_width = std::max<u64>(1u, texture_desc.Width >> region->_mipmap);
            const u64 mip_height = std::max<u64>(1u, texture_desc.Height >> region->_mipmap);
            if (region->_x > mip_width || region->_width > mip_width - region->_x ||
                region->_y > mip_height || region->_height > mip_height - region->_y)
                throw std::out_of_range("Texture2D region upload exceeds the existing native mip extent");

            auto upload_desc = texture_desc;
            upload_desc.Width = region->_width;
            upload_desc.Height = region->_height;
            upload_desc.DepthOrArraySize = 1u;
            upload_desc.MipLevels = 1u;
            upload_desc.SampleDesc.Count = 1u;
            upload_desc.SampleDesc.Quality = 0u;
            upload_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            upload_desc.Flags = D3D12_RESOURCE_FLAG_NONE;
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT row_count = 0u;
            UINT64 row_size = 0u;
            UINT64 upload_size = 0u;
            p_device->GetCopyableFootprints(&upload_desc, 0u, 1u, 0u, &footprint, &row_count, &row_size, &upload_size);
            if (row_count != region->_height || row_size == 0u || region->_source_row_pitch < row_size ||
                static_cast<u64>(region->_source_row_pitch) * (region->_height - 1u) + row_size > region->_bytes.size())
                throw std::invalid_argument("Texture2D region upload source does not cover its copy footprint");

            CD3DX12_HEAP_PROPERTIES upload_heap(D3D12_HEAP_TYPE_UPLOAD);
            const auto buffer_desc = CD3DX12_RESOURCE_DESC::Buffer(upload_size);
            ComPtr<ID3D12Resource> upload_resource;
            ThrowIfFailed(p_device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(upload_resource.GetAddressOf())));
            SetDebugResourceName(upload_resource.Get(), DebugTextureName("tex2d_region_upload", _name));
            void *mapped = nullptr;
            const D3D12_RANGE read_range{0u, 0u};
            ThrowIfFailed(upload_resource->Map(0u, &read_range, &mapped));
            const auto *source = region->_bytes.data();
            auto *destination = static_cast<u8 *>(mapped) + footprint.Offset;
            for (u16 row = 0u; row < region->_height; ++row)
                memcpy(destination + static_cast<u64>(row) * footprint.Footprint.RowPitch,
                       source + static_cast<u64>(row) * region->_source_row_pitch, static_cast<size_t>(row_size));
            upload_resource->Unmap(0u, nullptr);

            d3dcmd->RequireState(_p_d3dres, EResourceState::kCopyDest, region->_mipmap);
            D3D12_TEXTURE_COPY_LOCATION source_location{};
            source_location.pResource = upload_resource.Get();
            source_location.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source_location.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION destination_location{};
            destination_location.pResource = _p_d3dres.Get();
            destination_location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination_location.SubresourceIndex = region->_mipmap;
            p_cmdlist->CopyTextureRegion(&destination_location, region->_x, region->_y, 0u, &source_location, nullptr);
            constexpr auto shader_resource_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            d3dcmd->RequireState(_p_d3dres, D3DConvertUtils::ToALResState(shader_resource_state), region->_mipmap);
            d3dcmd->RetainResource(upload_resource.Get());
            return;
        }
        //ComPtr<ID3D12Resource> pTextureGPU;

        const auto physical_desc = _pool_key._resource;
        D3D12_RESOURCE_DESC textureDesc = {};
        bool is_data_filed = false;
        for (const auto &fill: _is_data_filled)
        {
            if (fill)
            {
                is_data_filed = true;
                break;
            }
        }
        CD3DX12_HEAP_PROPERTIES heap_prop(D3D12_HEAP_TYPE_DEFAULT);
        textureDesc = CreateOwnedTextureResource(*d3d_ctx, *this, physical_desc, nullptr, _p_d3dres);
        _views.clear(); // Keep the previous version intact when validation/allocation fails.
        _view_cache.Clear();
        SetDebugResourceName(_p_d3dres.Get(), DebugTextureName("tex2d", _name));
        _p_d3dres._subresource_count = CalculateSubResourceNum(p_device, textureDesc);
        _p_d3dres.ResetStateId();
        if (is_data_filed)
        {
            ComPtr<ID3D12Resource> pTextureUpload;
            const u32 subresourceCount = textureDesc.DepthOrArraySize * textureDesc.MipLevels;
            const UINT64 uploadBufferSize = GetRequiredIntermediateSize(_p_d3dres.Get(), 0, subresourceCount);
            heap_prop.Type = D3D12_HEAP_TYPE_UPLOAD;
            auto upload_buf_desc = CD3DX12_RESOURCE_DESC::Buffer(uploadBufferSize);
            ThrowIfFailed(p_device->CreateCommittedResource(&heap_prop, D3D12_HEAP_FLAG_NONE, &upload_buf_desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                            nullptr, IID_PPV_ARGS(pTextureUpload.GetAddressOf())));
            ThrowIfFailed(d3d_ctx->GpuMemoryAllocator().TagCommittedResource(
                pTextureUpload.Get(), EGpuFallbackReason::kUpload, GpuResourceIdentity{ID(), AllocationOwnerId()}));
            SetDebugResourceName(pTextureUpload.Get(), DebugTextureName("tex2d_upload", _name));
            Vector<D3D12_SUBRESOURCE_DATA> subres_datas = {};
            const auto &imported_pixel_data = ImportedPixelData();
            const auto &imported_subresources = ImportedSubresources();
            const bool has_imported_data = !imported_subresources.empty();
            AL_ASSERT(!has_imported_data || imported_subresources.size() == _mipmap_count);
            for (size_t i = 0; i < _mipmap_count; i++)
            {
                D3D12_SUBRESOURCE_DATA subdata{};
                if (has_imported_data)
                {
                    const auto &source = imported_subresources[i];
                    AL_ASSERT(source._offset <= imported_pixel_data.size());
                    AL_ASSERT(source._size <= imported_pixel_data.size() - source._offset);
                    auto [cur_mip_width, cur_mip_height] = CalculateMipSize(_width, _height, static_cast<u16>(i));
                    u64 row_pitch = 0u;
                    u64 slice_pitch = 0u;
                    const bool is_layout_valid = CalculateTextureDataLayout(_pixel_format, cur_mip_width, cur_mip_height,
                                                                            row_pitch, slice_pitch);
                    AL_ASSERT(is_layout_valid);
                    AL_ASSERT(source._size == slice_pitch);
                    subdata.pData = imported_pixel_data.data() + source._offset;
                    subdata.RowPitch = static_cast<LONG_PTR>(row_pitch);
                    subdata.SlicePitch = static_cast<LONG_PTR>(slice_pitch);
                }
                else
                {
                    auto [cur_mip_width, cur_mip_height] = CalculateMipSize(_width, _height, static_cast<u16>(i));
                    subdata.pData = _pixel_data[i];
                    subdata.RowPitch = _pixel_size * cur_mip_width;
                    subdata.SlicePitch = subdata.RowPitch * cur_mip_height;
                }
                subres_datas.emplace_back(subdata);
            }
            d3dcmd->RequireState(_p_d3dres, EResourceState::kCopyDest);
            UpdateSubresources(p_cmdlist, _p_d3dres.Get(), pTextureUpload.Get(), 0, 0, subresourceCount, subres_datas.data());
            constexpr auto shader_resource_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            d3dcmd->RequireState(_p_d3dres, D3DConvertUtils::ToALResState(shader_resource_state));
            d3dcmd->RetainResource(pTextureUpload.Get());
        }
        {
            auto *main_view = _view_cache.GetOrCreate(p_device, _p_d3dres, _pool_key._resource, Handle(), Render::DefaultTextureViewDesc(_pool_key));
            _views[kMainSRVIndex] = main_view;
            auto &desc_mgr = D3DDescriptorMgr::Get();
            const auto &srv_desc = main_view->_native._srv;

            if (_bindless_srv_index >= 0)
            {
                desc_mgr.ReleaseBindlessSRVIndex(_bindless_srv_index);
                _bindless_srv_index = -1;
            }
            _bindless_srv_index = desc_mgr.AllocBindlessSRVIndex();
            desc_mgr.WriteBindlessSRV(_bindless_srv_index, _p_d3dres.Get(), srv_desc);
            CreateView(ETextureViewType::kSRV, 0);
            if (_is_random_access)
            {
                D3D12_UNORDERED_ACCESS_VIEW_DESC slice_uav_desc{};
                slice_uav_desc.Format = TextureViewFormat(_pixel_format, EFormatViewKind::kStorage);
                slice_uav_desc.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
                if (_bindless_uav_index >= 0)
                {
                    desc_mgr.ReleaseBindlessUAVIndex(_bindless_uav_index);
                    _bindless_uav_index = -1;
                }
                _bindless_uav_index = desc_mgr.AllocBindlessUAVIndex();
                desc_mgr.WriteBindlessUAV(_bindless_uav_index, _p_d3dres.Get(), slice_uav_desc);
            }
            Texture2D::CreateView();
        }
    }

    void D3DTexture2D::Release()
    {
        FlushBeforeMutation();
        auto metadata_lock = LockMetadata();
        ReleaseNativeData();
    }

    void D3DTexture2D::ReleaseNativeData()
    {
        ReleaseCpuData();
        _p_d3dres.Reset();
        _views.clear();
        _view_cache.Clear();
        if (_bindless_srv_index >= 0)
        {
            D3DDescriptorMgr::Get().ReleaseBindlessSRVIndex(_bindless_srv_index);
            _bindless_srv_index = -1;
        }
        if (_bindless_uav_index >= 0)
        {
            D3DDescriptorMgr::Get().ReleaseBindlessUAVIndex(_bindless_uav_index);
            _bindless_uav_index = -1;
        }
    }

    void D3DTexture2D::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->RequireState(_p_d3dres, state, sub_res);
    }

    void D3DTexture2D::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams &params)
    {
        const auto &bp = params._params._texture_binder;
        if (_views.contains(bp._view_idx))
        {
            auto *cmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
            GpuResource::BindImpl(rhi_cmd, params);
            const auto *view = _views[bp._view_idx];
            const bool compute = params._is_compute_pipeline || view->_desc._type == EViewType::kStorage;
            if (!_view_cache.Bind(view->_handle, _p_d3dres, cmd, params._slot, compute)) AL_ASSERT(false);
        }
    }

    void D3DTexture2D::CreateView(ETextureViewType view_type, u16 mipmap, u16 array_slice)
    {
        if (!_p_d3dres) return;
        auto desc = Render::DefaultTextureViewDesc(_pool_key, LegacyTextureViewType(view_type));
        desc._range._base_mip = mipmap;
        desc._range._mip_count = 1;
        desc._range._base_layer = array_slice;
        desc._range._layer_count = 1;
        const auto index = CalculateViewIndex(view_type, mipmap, array_slice);
        _views[index] = _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc);
    }

    TextureHandle D3DTexture2D::GetView(ETextureViewType view_type, u16 mipmap, u16 array_slice) const
    {
        u16 idx = CalculateViewIndex(view_type, mipmap, array_slice);
        if (_views.contains(idx)) { return D3DDescriptorMgr::Get().GetImguiHandle(_views.at(idx)->_gpu_alloc, _p_d3dres).ptr; }
        else return 0;
    }

    void D3DTexture2D::ReleaseView(ETextureViewType view_type, u16 mipmap, u16 array_slice)
    {
        u16 idx = CalculateViewIndex(view_type, mipmap, array_slice);
        _views.erase(idx);
    }

    void D3DTexture2D::Name(const String &new_name)
    {
        auto metadata_lock = LockMetadata();
        GpuResource::Name(new_name);
        if (_p_d3dres)
            _p_d3dres->SetName(ToWChar(new_name).c_str());
    }

    void D3DTexture2D::UavBarrier(RHICommandBuffer *rhi_cmd)
    {
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->UavBarrier(_p_d3dres);
    }

    void D3DTexture2D::GenerateMipmap()
    {
        if (_mipmap_count <= 1) return;
        auto cmd = CommandBufferPool::Get("MipmapGen2D");
        auto s_mipmap_gen = GraphicsContext::Get().MipmapShader();
        if (s_mipmap_gen == nullptr)
            return;
        const ComputeShaderKernelId s_mipmap_gen_2d_kernel = s_mipmap_gen->FindKernel("MipmapGen2D");
        s_mipmap_gen->SetInt("SrcMipLevel", 0);
        s_mipmap_gen->SetInt("NumMipLevels", std::min<u16>(_mipmap_count - 1u, 4u));
        s_mipmap_gen->SetBool("IsSRGB", sRGB());
        auto [mip1w, mip1h] = CalculateMipSize(_width, _height, 1);
        s_mipmap_gen->SetInt("SrcDimension", GetTextureSizePower2Info(CalculateMipSize(_width, _height, 0)));
        s_mipmap_gen->SetVector("TexelSize", Vector4f(1.0f / (float) mip1w, 1.0f / (float) mip1h, 0.0f, 0.0f));
        s_mipmap_gen->SetTexture(s_mipmap_gen_2d_kernel, "SrcMip", this, ECubemapFace::kUnknown, 0);
        BindMipmapOutputs(s_mipmap_gen.get(), s_mipmap_gen_2d_kernel, this, "OutMip", 1u,
                          std::min<u16>(_mipmap_count - 1u, 4u));
        //static_cast<D3DComputeShader*>(_p_mipmapgen_cs0.get())->BindImpl(cmd, 32, 32, 1);
        //保证线程数和第一级输出的mipmap像素数一一对应
        cmd->Dispatch(s_mipmap_gen.get(), s_mipmap_gen_2d_kernel, mip1w / 8, mip1h / 8, 1);
        if (_mipmap_count > 5)
        {
            auto [mip5w, mip5h] = CalculateMipSize(_width, _height, 5);
            s_mipmap_gen->SetInt("SrcMipLevel", 4);
            s_mipmap_gen->SetInt("NumMipLevels", std::min<u16>(_mipmap_count - 5, 4));
            s_mipmap_gen->SetInt("SrcDimension", GetTextureSizePower2Info(CalculateMipSize(_width, _height, 4)));
            s_mipmap_gen->SetBool("IsSRGB", sRGB());
            s_mipmap_gen->SetVector("TexelSize", Vector4f(1.0f / (float) mip5w, 1.0f / (float) mip5h, 0.0f, 0.0f));
            s_mipmap_gen->SetTexture(s_mipmap_gen_2d_kernel, "SrcMip", this, ECubemapFace::kUnknown, 4);
            BindMipmapOutputs(s_mipmap_gen.get(), s_mipmap_gen_2d_kernel, this, "OutMip", 5u,
                              std::min<u16>(_mipmap_count - 5u, 4u));
            cmd->Dispatch(s_mipmap_gen.get(), s_mipmap_gen_2d_kernel, std::max(mip5w / 8, 1), std::max(mip5h / 8, 1), 1);
        }
        if (_mipmap_count > 9)
        {
            auto [mip9w, mip9h] = CalculateMipSize(_width, _height, 9);
            s_mipmap_gen->SetInt("SrcMipLevel", 8);
            s_mipmap_gen->SetInt("NumMipLevels", std::min<u16>(_mipmap_count - 9, 4));
            s_mipmap_gen->SetInt("SrcDimension", GetTextureSizePower2Info(CalculateMipSize(_width, _height, 8)));
            s_mipmap_gen->SetBool("IsSRGB", sRGB());
            s_mipmap_gen->SetVector("TexelSize", Vector4f(1.0f / (float) mip9w, 1.0f / (float) mip9h, 0.0f, 0.0f));
            s_mipmap_gen->SetTexture(s_mipmap_gen_2d_kernel, "SrcMip", this, ECubemapFace::kUnknown, 8);
            BindMipmapOutputs(s_mipmap_gen.get(), s_mipmap_gen_2d_kernel, this, "OutMip", 9u,
                              std::min<u16>(_mipmap_count - 9u, 4u));
            cmd->Dispatch(s_mipmap_gen.get(), s_mipmap_gen_2d_kernel, std::max(mip9w / 8, 1), std::max(mip9h / 8, 1), 1);
        }
        // Leave the generated chain in a shader-resource state for the next caller.
        cmd->RequireState(this, D3DConvertUtils::ToALResState(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
        GraphicsContext::Get().ExecuteCommandBuffer(cmd);
        CommandBufferPool::Release(cmd);
    }
#pragma endregion
    //----------------------------------------------------------------------------D3DTexture2DNew-----------------------------------------------------------------------

#pragma region D3DCubeMap
    //----------------------------------------------------------------------------D3DCubeMap----------------------------------------------------------------------------
    D3DCubeMap::D3DCubeMap(u16 width, bool mipmap_chain, ETextureFormat format, bool linear, bool random_access)
        : CubeMap(width, mipmap_chain, RequireLegacyTextureFormat(format), linear, random_access)
    {
    }

    D3DCubeMap::~D3DCubeMap() = default;

    void D3DCubeMap::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto d3d_ctx = static_cast<D3DContext *>(ctx);
        auto p_device = d3d_ctx->GetDevice();
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        auto p_cmdlist = d3dcmd->NativeCmdList();
        //ComPtr<ID3D12Resource> pTextureGPU;
        ComPtr<ID3D12Resource> pTextureUpload;
        const auto physical_desc = _pool_key._resource;
        D3D12_RESOURCE_DESC textureDesc = {};
        CD3DX12_HEAP_PROPERTIES heap_prop(D3D12_HEAP_TYPE_DEFAULT);
        textureDesc = CreateOwnedTextureResource(*d3d_ctx, *this, physical_desc, nullptr, _p_d3dres);
        _views.clear(); // Keep the previous version intact when validation/allocation fails.
        _view_cache.Clear();
        SetDebugResourceName(_p_d3dres.Get(), DebugTextureName("cubemap", _name));
        const u32 subresourceCount = textureDesc.DepthOrArraySize * textureDesc.MipLevels;
        const UINT64 uploadBufferSize = GetRequiredIntermediateSize(_p_d3dres.Get(), 0, subresourceCount);
        heap_prop.Type = D3D12_HEAP_TYPE_UPLOAD;
        auto upload_buf_desc = CD3DX12_RESOURCE_DESC::Buffer(uploadBufferSize);
        ThrowIfFailed(p_device->CreateCommittedResource(&heap_prop, D3D12_HEAP_FLAG_NONE, &upload_buf_desc, D3D12_RESOURCE_STATE_GENERIC_READ,
                                                        nullptr, IID_PPV_ARGS(pTextureUpload.GetAddressOf())));
        SetDebugResourceName(pTextureUpload.Get(), DebugTextureName("cubemap_upload", _name));
        Vector<D3D12_SUBRESOURCE_DATA> cubemap_datas;
        cubemap_datas.reserve(subresourceCount);
        for (int j = 0; j < 6; ++j)
        {
            for (int i = 0; i < textureDesc.MipLevels; ++i)
            {
                const auto [mip_width, mip_height] = CalculateMipSize(_width, _height, static_cast<u16>(i));
                u64 row_pitch = 0u;
                u64 slice_pitch = 0u;
                if (!CalculateTextureDataLayout(_pixel_format, mip_width, mip_height, row_pitch, slice_pitch))
                    throw std::invalid_argument("CubeMap upload mip byte footprint is invalid");
                D3D12_SUBRESOURCE_DATA subdata;
                subdata.pData = _pixel_data[j * textureDesc.MipLevels + i];
                subdata.RowPitch = static_cast<LONG_PTR>(row_pitch);
                subdata.SlicePitch = static_cast<LONG_PTR>(slice_pitch);
                cubemap_datas.emplace_back(subdata);
            }
        }
        _p_d3dres._subresource_count = CalculateSubResourceNum(p_device, textureDesc);
        _p_d3dres.ResetStateId();
        d3dcmd->RequireState(_p_d3dres, EResourceState::kCopyDest);
        UpdateSubresources(p_cmdlist, _p_d3dres.Get(), pTextureUpload.Get(), 0, 0, subresourceCount, cubemap_datas.data());
        constexpr auto shader_resource_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                                D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        d3dcmd->RequireState(_p_d3dres, D3DConvertUtils::ToALResState(shader_resource_state));
        d3dcmd->RetainResource(pTextureUpload.Get());
        //Main srv
        {
            auto *main_view = _view_cache.GetOrCreate(p_device, _p_d3dres, _pool_key._resource, Handle(), Render::DefaultTextureViewDesc(_pool_key));
            _views[kMainSRVIndex] = main_view;
        }
        for (u16 face = 1; face <= 6; face++)
        {
            if (_is_random_access) CreateView(ETextureViewType::kUAV, (ECubemapFace) face, 0);
            // CubeMap inherits Texture's empty CreateView(); build every explicit face/mip SRV here while upload owns the view map.
            for (u16 mip = 0u; mip < _mipmap_count; ++mip)
                CreateView(ETextureViewType::kSRV, static_cast<ECubemapFace>(face), mip);
        }
        CubeMap::CreateView();
    }

    void D3DCubeMap::CreateView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice)
    {
        if (!_p_d3dres) return;
        auto desc = Render::DefaultTextureViewDesc(_pool_key, LegacyTextureViewType(view_type));
        desc._range._base_mip = mipmap;
        desc._range._mip_count = 1;
        if (face == ECubemapFace::kUnknown) return;
        desc._dimension = ETextureViewDimension::k2DArray;
        desc._range._base_layer = array_slice * 6u + static_cast<u16>(face) - 1u;
        desc._range._layer_count = 1;
        const auto index = CalculateViewIndex(view_type, face, mipmap, array_slice);
        _views[index] = _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc);
    }

    TextureHandle D3DCubeMap::GetView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice) const
    {
        u16 idx = CalculateViewIndex(view_type, face, mipmap, array_slice);
        if (_views.contains(idx)) { return D3DDescriptorMgr::Get().GetImguiHandle(_views.at(idx)->_gpu_alloc, _p_d3dres).ptr; }
        else return 0;
    }

    void D3DCubeMap::ReleaseView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice)
    {
        u16 idx = CalculateViewIndex(view_type, face, mipmap, array_slice);
        _views.erase(idx);
    }

    void D3DCubeMap::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->RequireState(_p_d3dres, state, sub_res);
    }

    void D3DCubeMap::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams &params)
    {
        const auto &bp = params._params._texture_binder;
        if (_views.contains(bp._view_idx))
        {
            auto *cmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
            GpuResource::BindImpl(rhi_cmd, params);
            const auto *view = _views[bp._view_idx];
            const bool compute = params._is_compute_pipeline || view->_desc._type == EViewType::kStorage;
            if (!_view_cache.Bind(view->_handle, _p_d3dres, cmd, params._slot, compute)) AL_ASSERT(false);
        }
    }

    void D3DCubeMap::UavBarrier(RHICommandBuffer *rhi_cmd)
    {
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->UavBarrier(_p_d3dres);
    }
#pragma endregion
    //----------------------------------------------------------------------------D3DCubeMap-----------------------------------------------------------------------------

#pragma region D3DTexture3D
    //----------------------------------------------------------------------------D3D3DTexture-----------------------------------------------------------------------------
    D3DTexture3D::D3DTexture3D(const Render::TextureDesc &initializer) : Texture3D(initializer)
    {
        InitializeMipmapShader();
    }

    D3DTexture3D::D3DTexture3D(const Render::TextureCreateDesc &initializer) : Texture3D(initializer)
    {
        InitializeMipmapShader();
    }

    void D3DTexture3D::InitializeMipmapShader()
    {
        if (_p_mipmapgen_cs0 == nullptr)
        {
            // The owner acquired this demand during bootstrap; recording workers may only copy it.
            _p_mipmapgen_cs0 = GraphicsContext::Get().MipmapShaderReference();
            _p_mipmapgen_cs1 = _p_mipmapgen_cs0;
        }
        const auto p_mipmapgen_cs0_snapshot = _p_mipmapgen_cs0.Get();
        _mipmap_gen_3d_kernel = p_mipmapgen_cs0_snapshot->FindKernel("MipmapGen3D");
    }

    D3DTexture3D::~D3DTexture3D() = default;

    void D3DTexture3D::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto d3d_ctx = static_cast<D3DContext *>(ctx);
        auto p_device = d3d_ctx->GetDevice();
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        auto p_cmdlist = d3dcmd->NativeCmdList();
        //ComPtr<ID3D12Resource> pTextureGPU;

        const auto physical_desc = _pool_key._resource;
        D3D12_RESOURCE_DESC textureDesc = {};
        const bool is_data_filed = std::any_of(_is_data_filled.begin(), _is_data_filled.end(), [](bool filled) { return filled; });
        CD3DX12_HEAP_PROPERTIES heap_prop(D3D12_HEAP_TYPE_DEFAULT);
        textureDesc = CreateOwnedTextureResource(*d3d_ctx, *this, physical_desc, nullptr, _p_d3dres);
        _views.clear(); // Keep the previous version intact when validation/allocation fails.
        _view_cache.Clear();
        SetDebugResourceName(_p_d3dres.Get(), DebugTextureName("tex3d", _name));
        _p_d3dres._subresource_count = CalculateSubResourceNum(p_device, textureDesc);
        _p_d3dres.ResetStateId();
        if (is_data_filed)
        {
            d3dcmd->RequireState(_p_d3dres, EResourceState::kCopyDest);
            // Every mip starts at the backend's placed offset, including 512-byte alignment between small tail mips.
            Vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(_mipmap_count);
            Vector<UINT> row_counts(_mipmap_count);
            Vector<UINT64> row_sizes(_mipmap_count);
            UINT64 uploadBufferSize = 0;
            p_device->GetCopyableFootprints(&textureDesc, 0, _mipmap_count, 0, footprints.data(), row_counts.data(), row_sizes.data(), &uploadBufferSize);

            ComPtr<ID3D12Resource> uploadBuffer;
            heap_prop = CD3DX12_HEAP_PROPERTIES(D3D12_HEAP_TYPE_UPLOAD);

            CD3DX12_RESOURCE_DESC uploadBufferDesc = CD3DX12_RESOURCE_DESC::Buffer(uploadBufferSize);

            ThrowIfFailed(p_device->CreateCommittedResource(
                &heap_prop,
                D3D12_HEAP_FLAG_NONE,
                &uploadBufferDesc,
                D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr,
                IID_PPV_ARGS(&uploadBuffer)));
            SetDebugResourceName(uploadBuffer.Get(), DebugTextureName("tex3d_upload", _name));
            UINT8 *mappedData = nullptr;
            const D3D12_RANGE readRange{0, 0};
            ThrowIfFailed(uploadBuffer->Map(0, &readRange, reinterpret_cast<void **>(&mappedData)));
            for (u32 mip = 0; mip < _mipmap_count; ++mip)
            {
                const auto &footprint = footprints[mip];
                const u64 source_slice_pitch = row_sizes[mip] * row_counts[mip];
                const u64 destination_slice_pitch = static_cast<u64>(footprint.Footprint.RowPitch) * row_counts[mip];
                for (u32 z = 0; z < footprint.Footprint.Depth; ++z)
                {
                    for (u32 y = 0; y < row_counts[mip]; ++y)
                    {
                        memcpy(mappedData + footprint.Offset + z * destination_slice_pitch + static_cast<u64>(y) * footprint.Footprint.RowPitch,
                               _pixel_data[mip] + z * source_slice_pitch + y * row_sizes[mip], static_cast<size_t>(row_sizes[mip]));
                    }
                }
                D3D12_TEXTURE_COPY_LOCATION destLocation = {};
                destLocation.pResource = _p_d3dres.Get();
                destLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                destLocation.SubresourceIndex = mip;

                D3D12_TEXTURE_COPY_LOCATION srcLocation = {};
                srcLocation.pResource = uploadBuffer.Get();
                srcLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;

                srcLocation.PlacedFootprint = footprint;

                p_cmdlist->CopyTextureRegion(&destLocation, 0, 0, 0, &srcLocation, nullptr);
            }
            uploadBuffer->Unmap(0, nullptr);
            constexpr auto shader_resource_state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE |
                                                    D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
            d3dcmd->RequireState(_p_d3dres, D3DConvertUtils::ToALResState(shader_resource_state));
            d3dcmd->RetainResource(uploadBuffer.Get());
        }
        {
            auto *main_view = _view_cache.GetOrCreate(p_device, _p_d3dres, _pool_key._resource, Handle(), Render::DefaultTextureViewDesc(_pool_key));
            _views[kMainSRVIndex] = main_view;
        }
        CreateView(ETextureViewType::kSRV, 0, UINT16_MAX);
        if (_is_random_access) CreateView(ETextureViewType::kUAV, 0, UINT16_MAX);
        Texture3D::CreateView();
    }

    void D3DTexture3D::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams &params)
    {
        const auto &bp = params._params._texture_binder;
        if (_views.contains(bp._view_idx))
        {
            auto *cmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
            GpuResource::BindImpl(rhi_cmd, params);
            const auto *view = _views[bp._view_idx];
            const bool compute = params._is_compute_pipeline || view->_desc._type == EViewType::kStorage;
            if (!_view_cache.Bind(view->_handle, _p_d3dres, cmd, params._slot, compute)) AL_ASSERT(false);
        }
    }

    void D3DTexture3D::CreateView(Texture::ETextureViewType view_type, u16 mipmap, u16 dpeth_slice)
    {
        if (!_p_d3dres) return;
        auto desc = Render::DefaultTextureViewDesc(_pool_key, LegacyTextureViewType(view_type));
        desc._range._base_mip = mipmap;
        desc._range._mip_count = 1;
        if (mipmap >= _pool_key._resource._mip_levels) throw std::invalid_argument("Texture view mip exceeds resource");
        if (view_type == ETextureViewType::kUAV)
        {
            const auto mip_depth = std::max(1u, _pool_key._resource._extent._depth >> mipmap);
            desc._first_w_slice = dpeth_slice == UINT16_MAX ? 0u : dpeth_slice;
            desc._w_slice_count = dpeth_slice == UINT16_MAX ? mip_depth : 1u;
        }
        const auto index = CalculateViewIndex(view_type, mipmap, dpeth_slice == UINT16_MAX ? _depth : dpeth_slice);
        _views[index] = _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc);
    }

    void D3DTexture3D::ReleaseView(Texture::ETextureViewType view_type, u16 mipmap, u16 dpeth_slice)
    {
        dpeth_slice = dpeth_slice == UINT16_MAX ? _depth : dpeth_slice;
        u16 idx = CalculateViewIndex(view_type, mipmap, dpeth_slice);
        _views.erase(idx);
    }

    void D3DTexture3D::Name(const String &new_name)
    {
        auto metadata_lock = LockMetadata();
        GpuResource::Name(new_name);
        if (_p_d3dres)
            _p_d3dres->SetName(ToWChar(new_name).c_str());
    }

    void D3DTexture3D::GenerateMipmap()
    {
        if (_mipmap_count <= 1) return;
        auto cmd = CommandBufferPool::Get("MipmapGen0");
        GenerateMipmap(cmd.get());
        GraphicsContext::Get().ExecuteCommandBuffer(cmd);
        CommandBufferPool::Release(cmd);
    }

    void D3DTexture3D::GenerateMipmap(CommandBuffer *cmd)
    {
        if (_mipmap_count <= 1 || cmd == nullptr) return;
        const auto groups = [](u32 n, u32 group_size) { return (n + group_size - 1u) / group_size; };
        u16 thread_num_x = 0u, thread_num_y = 0u, thread_num_z = 0u;
        const auto p_mipmapgen_cs0_snapshot = _p_mipmapgen_cs0.Get();
        if (!p_mipmapgen_cs0_snapshot || !p_mipmapgen_cs0_snapshot->IsKernelValid(_mipmap_gen_3d_kernel)) return;
        p_mipmapgen_cs0_snapshot->GetThreadNum(_mipmap_gen_3d_kernel, thread_num_x, thread_num_y, thread_num_z);
        if (!thread_num_x || !thread_num_y || !thread_num_z) return;
        p_mipmapgen_cs0_snapshot->SetInt("SrcMipLevel", 0);
        p_mipmapgen_cs0_snapshot->SetInt("NumMipLevels", std::min<u16>(_mipmap_count - 1u, 4u));
        p_mipmapgen_cs0_snapshot->SetInt("SrcDimension", 0);
        p_mipmapgen_cs0_snapshot->SetBool("IsSRGB", false);
        auto [mip1w, mip1h, mip1d] = CalculateMipSize(_width, _height, _depth, 1);
        p_mipmapgen_cs0_snapshot->SetVector("TexelSize", Vector4f(1.0f / (float) mip1w, 1.0f / (float) mip1h, 1.0f / (f32) mip1d, 0.0f));
        p_mipmapgen_cs0_snapshot->SetTexture(_mipmap_gen_3d_kernel, "_SrcMip", this, 0);
        BindMipmapOutputs(p_mipmapgen_cs0_snapshot.get(), _mipmap_gen_3d_kernel, this, "_OutMip", 1u,
                          std::min<u16>(_mipmap_count - 1u, 4u));
        //保证线程数和第一级输出的mipmap像素数一一对应
        cmd->Dispatch(p_mipmapgen_cs0_snapshot.get(), _mipmap_gen_3d_kernel, groups(mip1w, thread_num_x), groups(mip1h, thread_num_y), groups(mip1d, thread_num_z));
        cmd->UavBarrier(this);
        if (_mipmap_count > 5)
        {
            auto [mip5w, mip5h, mip5d] = CalculateMipSize(_width, _height, _depth, 5);
            // Both reductions use the same shader generation in this recorded batch.
            const auto &p_mipmapgen_cs1_snapshot = p_mipmapgen_cs0_snapshot;
            p_mipmapgen_cs1_snapshot->SetInt("SrcMipLevel", 4);
            p_mipmapgen_cs1_snapshot->SetInt("NumMipLevels", std::min<u16>(_mipmap_count - 5, 4));
            p_mipmapgen_cs1_snapshot->SetInt("SrcDimension", 0);
            p_mipmapgen_cs1_snapshot->SetBool("IsSRGB", false);
            p_mipmapgen_cs1_snapshot->SetVector("TexelSize", Vector4f(1.0f / (float) mip5w, 1.0f / (float) mip5h, 1.0f / (f32) mip5d, 0.0f));
            p_mipmapgen_cs1_snapshot->SetTexture(_mipmap_gen_3d_kernel, "_SrcMip", this, 4);
            BindMipmapOutputs(p_mipmapgen_cs1_snapshot.get(), _mipmap_gen_3d_kernel, this, "_OutMip", 5u,
                              std::min<u16>(_mipmap_count - 5u, 4u));
            cmd->Dispatch(p_mipmapgen_cs1_snapshot.get(), _mipmap_gen_3d_kernel, groups(mip5w, thread_num_x), groups(mip5h, thread_num_y), groups(mip5d, thread_num_z));
            // Kept: the dispatch binds this resource as SRV and UAV views at once, so the tracked state after
            // the dispatch is not guaranteed to still be kUnorderedAccess.  Without that guarantee the
            // transition below would be a no-op and the mip writes would stay unordered.
            cmd->UavBarrier(this);
        }
        cmd->RequireState(this, D3DConvertUtils::ToALResState(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
    }

    TextureHandle D3DTexture3D::GetView(Texture::ETextureViewType view_type, u16 mipmap, u16 dpeth_slice) const
    {
        dpeth_slice = dpeth_slice == UINT16_MAX ? _depth : dpeth_slice;
        u16 idx = CalculateViewIndex(view_type, mipmap, dpeth_slice);
        if (_views.contains(idx)) { return D3DDescriptorMgr::Get().GetImguiHandle(_views.at(idx)->_gpu_alloc, _p_d3dres).ptr; }
        else return 0;
    }

    void D3DTexture3D::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->RequireState(_p_d3dres, state, sub_res);
    }

    void D3DTexture3D::UavBarrier(RHICommandBuffer *rhi_cmd)
    {
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->UavBarrier(_p_d3dres);
    }
    //----------------------------------------------------------------------------D3D3DTexture-----------------------------------------------------------------------------
#pragma endregion

#pragma region D3DRenderTexture
    //--------------------------------------------------------------------------D3DRenderTexture---------------------------------------------------------------------------
    D3DRenderTexture::D3DRenderTexture(const Render::TextureDesc &desc)
        : RenderTexture(desc)
    {
    }

    D3DRenderTexture::D3DRenderTexture(const Render::TextureCreateDesc &desc) : RenderTexture(desc)
    {
    }

    D3DRenderTexture::~D3DRenderTexture() 
    { 
        // Registry retirement keeps the texture alive until its GPU fence completes.
        if (_bindless_srv_index >= 0)
            D3DDescriptorMgr::Get().ReleaseBindlessSRVIndex(_bindless_srv_index);
    }

    void D3DRenderTexture::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        const bool is_for_depth = RHI::HasAnyFlags(_pool_key._resource._usage, RHI::ETextureUsage::kDepthStencilAttachment);
        auto p_device = static_cast<D3DContext *>(ctx)->GetDevice();
        const auto physical_desc = _pool_key._resource;
        D3D12_CLEAR_VALUE clear_value{};
        clear_value.Format = TextureViewFormat(_pixel_format, is_for_depth ? EFormatViewKind::kDepthStencil : EFormatViewKind::kRenderTarget);
        if (is_for_depth) clear_value.DepthStencil = {_clear_depth, 0};
        else
            memcpy(clear_value.Color, _clear_color.Data(), sizeof(_clear_color));
        // RenderGraph transient textures are pooled. COMMON is the stable lease boundary for each physical resource.
        _tex_desc = CreateOwnedTextureResource(*static_cast<D3DContext *>(ctx), *this, physical_desc, &clear_value, _p_d3dres);
        _views.clear(); // Keep the previous version intact when validation/allocation fails.
        _view_cache.Clear();
        SetDebugResourceName(_p_d3dres.Get(), DebugTextureName("rt", _name));
        _p_d3dres._subresource_count = CalculateSubResourceNum(p_device, _tex_desc);
        _p_d3dres.ResetStateId();
        u16 view_slice_count = std::max<u16>(1, _slice_num);
        //Main srv
        {
            auto *main_view = _view_cache.GetOrCreate(p_device, _p_d3dres, _pool_key._resource, Handle(),
                                                       Render::DefaultTextureViewDesc(_pool_key, EViewType::kSampled));
            _views[kMainSRVIndex] = main_view;
        }
        if (_dimension == Render::ETextureDimension::kTex2D || _dimension == Render::ETextureDimension::kTex2DArray)
        {
            if (_dimension == Render::ETextureDimension::kTex2D)
            {
                // Camera pre-exposure reads render textures through the bindless Texture2D table.
                auto &desc_mgr = D3DDescriptorMgr::Get();
                if (_bindless_srv_index >= 0)
                {
                    desc_mgr.ReleaseBindlessSRVIndex(_bindless_srv_index);
                    _bindless_srv_index = -1;
                }
                _bindless_srv_index = desc_mgr.AllocBindlessSRVIndex();
                D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
                srv_desc.Format = TextureViewFormat(_pixel_format, EFormatViewKind::kShaderResource);
                srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                srv_desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                srv_desc.Texture2D.MipLevels = _mipmap_count;
                desc_mgr.WriteBindlessSRV(_bindless_srv_index, _p_d3dres.Get(), srv_desc);
            }
            for (u16 i = 0; i < view_slice_count; i++)
            {
                if (is_for_depth) CreateView(ETextureViewType::kDSV, 0, i);
                else CreateView(ETextureViewType::kRTV, 0, i);
                CreateView(ETextureViewType::kSRV, 0, i);
                if (_is_random_access) CreateView(ETextureViewType::kUAV, 0, i);
            }
        }
        else if (_dimension == Render::ETextureDimension::kCube || _dimension == Render::ETextureDimension::kCubeArray)
        {
            for (u16 i = 0; i < view_slice_count; i++)
            {
                for (u16 j = 1; j <= 6; j++)
                {
                    if (is_for_depth) CreateView(ETextureViewType::kDSV, (ECubemapFace) j, 0, i);
                    else CreateView(ETextureViewType::kRTV, (ECubemapFace) j, 0, i);
                    CreateView(ETextureViewType::kSRV, (ECubemapFace) j, 0, i);
                    if (_is_random_access) CreateView(ETextureViewType::kUAV, (ECubemapFace) j, 0, i);
                }
            }
        }
        else { AL_ASSERT(false); }
        RenderTexture::CreateView();
    }

    void D3DRenderTexture::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams &params)
    {
        const auto &bp = params._params._texture_binder;
        if (_views.contains(bp._view_idx))
        {
            auto *cmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
            if (!params._is_compute_pipeline && cmd->IsActiveRenderTarget(this))
            {
                LOG_WARNING("D3DRenderTexture::BindImpl: try to use a render texture: {} as rt and srv at the same time!", _name);
                return;
            }
            GpuResource::BindImpl(rhi_cmd, params);
            const auto *view = _views[bp._view_idx];
            const bool compute = params._is_compute_pipeline || view->_desc._type == EViewType::kStorage;
            if (!_view_cache.Bind(view->_handle, _p_d3dres, cmd, params._slot, compute)) AL_ASSERT(false);
        }
        else { LOG_WARNING("D3DRenderTexture({})::BindImpl: invalid view index", _name); }
    }

    void D3DRenderTexture::CreateView(ETextureViewType view_type, u16 mipmap, u16 array_slice)
    {
        if (!_p_d3dres) return;
        auto desc = Render::DefaultTextureViewDesc(_pool_key, LegacyTextureViewType(view_type));
        desc._range._base_mip = mipmap;
        desc._range._mip_count = 1;
        desc._range._base_layer = array_slice;
        desc._range._layer_count = 1;
        const auto index = CalculateViewIndex(view_type, mipmap, array_slice);
        _views[index] = _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc);
    }

    TextureHandle D3DRenderTexture::GetView(ETextureViewType view_type, u16 mipmap, u16 array_slice) const
    {
        u16 idx = CalculateViewIndex(view_type, mipmap, array_slice);
        if (_views.contains(idx)) { return D3DDescriptorMgr::Get().GetImguiHandle(_views.at(idx)->_gpu_alloc, _p_d3dres).ptr; }
        else return 0;
    }

    void D3DRenderTexture::ReleaseView(ETextureViewType view_type, u16 mipmap, u16 array_slice)
    {
        u16 idx = CalculateViewIndex(view_type, mipmap, array_slice);
        _views.erase(idx);
    }

    void D3DRenderTexture::CreateView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice)
    {
        if (!_p_d3dres) return;
        auto desc = Render::DefaultTextureViewDesc(_pool_key, LegacyTextureViewType(view_type));
        desc._range._base_mip = mipmap;
        desc._range._mip_count = 1;
        if (face == ECubemapFace::kUnknown) return;
        desc._dimension = ETextureViewDimension::k2DArray;
        desc._range._base_layer = array_slice * 6u + static_cast<u16>(face) - 1u;
        desc._range._layer_count = 1;
        const auto index = CalculateViewIndex(view_type, face, mipmap, array_slice);
        _views[index] = _view_cache.GetOrCreate(static_cast<D3DContext *>(g_pGfxContext)->GetDevice(), _p_d3dres, _pool_key._resource, Handle(), desc);
    }

    TextureHandle D3DRenderTexture::GetView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice) const
    {
        u16 idx = CalculateViewIndex(view_type, face, mipmap, array_slice);
        if (_views.contains(idx)) { return D3DDescriptorMgr::Get().GetImguiHandle(_views.at(idx)->_gpu_alloc, _p_d3dres).ptr; }
        else return 0;
    }

    void D3DRenderTexture::ReleaseView(ETextureViewType view_type, ECubemapFace face, u16 mipmap, u16 array_slice)
    {
        u16 idx = CalculateViewIndex(view_type, face, mipmap, array_slice);
        _views.erase(idx);
    }

    void D3DRenderTexture::GenerateMipmap()
    {
        auto cmd = CommandBufferPool::Get("MipmapGen");
        GenerateMipmap(cmd.get());
        // GenerateMipmap(CommandBuffer*) leaves the texture in the shader-resource state for the next use.
        GraphicsContext::Get().ExecuteCommandBuffer(cmd);
        CommandBufferPool::Release(cmd);
    }

    void D3DRenderTexture::GenerateMipmap(CommandBuffer *cmd)
    {
        if (cmd == nullptr)
            return;
        cmd->RequireState(this, D3DConvertUtils::ToALResState(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
        auto s_mipmap_gen = GraphicsContext::Get().MipmapShader();
        if (s_mipmap_gen == nullptr)
            return;
        const ComputeShaderKernelId s_mipmap_gen_2d_kernel = s_mipmap_gen->FindKernel("MipmapGen2D");
        GenerateMipmap(cmd, 0u, std::min<u16>(_mipmap_count > 1u ? _mipmap_count - 1u : 0u, 4u));
        if (_mipmap_count > 5u)
        {
            cmd->RequireState(this, D3DConvertUtils::ToALResState(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
            GenerateMipmap(cmd, 4u, std::min<u16>(_mipmap_count - 5u, 4u));
        }
        cmd->RequireState(this, D3DConvertUtils::ToALResState(D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE));
    }

    void D3DRenderTexture::GenerateMipmap(CommandBuffer *cmd, u16 source_mip, u16 output_mip_count)
    {
        if (cmd == nullptr || source_mip + 1u >= _mipmap_count || output_mip_count == 0u)
            return;

        output_mip_count = std::min<u16>(output_mip_count, 4u);
        output_mip_count = std::min<u16>(output_mip_count, _mipmap_count - source_mip - 1u);
        auto s_mipmap_gen = GraphicsContext::Get().MipmapShader();
        if (s_mipmap_gen == nullptr)
            return;
        const ComputeShaderKernelId s_mipmap_gen_2d_kernel = s_mipmap_gen->FindKernel("MipmapGen2D");
        for (int i = 1; i < 7; i++)
        {
            s_mipmap_gen->SetInt("SrcMipLevel", source_mip);
            s_mipmap_gen->SetInt("NumMipLevels", output_mip_count);
            s_mipmap_gen->SetInt("SrcDimension", 0);
            s_mipmap_gen->SetBool("IsSRGB", false);
            auto [mip1w, mip1h] = CalculateMipSize(_width, _height, source_mip + 1u);
            s_mipmap_gen->SetVector("TexelSize", Vector4f(1.0f / (float) mip1w, 1.0f / (float) mip1h, 0.0f, 0.0f));
            s_mipmap_gen->SetTexture(s_mipmap_gen_2d_kernel, "SrcMip", this, (ECubemapFace) i, source_mip);
            BindMipmapOutputs(s_mipmap_gen.get(), s_mipmap_gen_2d_kernel, this, "OutMip", source_mip + 1u, output_mip_count,
                              static_cast<ECubemapFace>(i));
            //static_cast<D3DComputeShader*>(_p_mipmapgen_cs0.get())->BindImpl(cmd, 32, 32, 1);
            //保证线程数和第一级输出的mipmap像素数一一对应
            cmd->Dispatch(s_mipmap_gen.get(), s_mipmap_gen_2d_kernel, mip1w / 8, mip1h / 8, 1);
        }
    }


    void *D3DRenderTexture::ReadBack(u16 mipmap, u16 array_slice, ECubemapFace face)
    {
        auto *context = dynamic_cast<D3DContext *>(g_pGfxContext);
        if (context == nullptr || !Application::IsMainThread())
        {
            LOG_ERROR("RenderTexture readback requires the active DirectX 12 context and main thread");
            return nullptr;
        }
        context->SyncGpuResourcesForImmediateRecording();
        if (!_p_d3dres || mipmap >= _mipmap_count || _tex_desc.SampleDesc.Count != 1u ||
            HasAnyFlags(GetFormatInfo(_pool_key._resource._format)._aspects, EFormatAspect::kDepth | EFormatAspect::kStencil) ||
            !HasAnyFlags(_pool_key._resource._usage, ETextureUsage::kCopySource))
        {
            LOG_ERROR("RenderTexture readback requires a live single-sample copy-source color texture and a valid mip");
            return nullptr;
        }

        const u32 array_layers = _tex_desc.DepthOrArraySize;
        u64 subresource_index = mipmap;
        switch (_dimension)
        {
        case Render::ETextureDimension::kTex2D:
            if (array_slice != 0u || face != Render::ECubemapFace::kUnknown)
                return nullptr;
            subresource_index = mipmap;
            break;
        case Render::ETextureDimension::kTex2DArray:
            if (face != Render::ECubemapFace::kUnknown || array_slice >= array_layers)
                return nullptr;
            subresource_index = u64(_mipmap_count) * array_slice + mipmap;
            break;
        case Render::ETextureDimension::kCube:
            if (array_slice != 0u || face < Render::ECubemapFace::kPositiveX || face > Render::ECubemapFace::kNegativeZ)
                return nullptr;
            subresource_index = u64(static_cast<u32>(face) - 1u) * _mipmap_count + mipmap;
            break;
        case Render::ETextureDimension::kCubeArray:
            if (array_layers % 6u != 0u || array_slice >= array_layers / 6u ||
                face < Render::ECubemapFace::kPositiveX || face > Render::ECubemapFace::kNegativeZ)
                return nullptr;
            subresource_index = (u64(array_slice) * 6u + static_cast<u32>(face) - 1u) * _mipmap_count + mipmap;
            break;
        default:
            LOG_ERROR("RenderTexture readback does not support this texture dimension");
            return nullptr;
        }
        if (subresource_index >= _p_d3dres._subresource_count)
        {
            LOG_ERROR("RenderTexture readback resolved an invalid D3D12 subresource");
            return nullptr;
        }
        const u32 subresource = static_cast<u32>(subresource_index);

        ID3D12Device *device = context->GetDevice();
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT row_count = 0u;
        UINT64 row_size = 0u;
        UINT64 readback_size = 0u;
        device->GetCopyableFootprints(&_tex_desc, subresource, 1u, 0u, &footprint, &row_count, &row_size, &readback_size);
        if (row_count == 0u || row_size == 0u || footprint.Footprint.RowPitch < row_size || readback_size == 0u ||
            readback_size > std::numeric_limits<size_t>::max() || row_size > std::numeric_limits<size_t>::max() / row_count)
        {
            LOG_ERROR("RenderTexture readback received an invalid D3D12 copy footprint");
            return nullptr;
        }
        const size_t compact_size = static_cast<size_t>(row_size * row_count);

        const CD3DX12_HEAP_PROPERTIES heap_properties(D3D12_HEAP_TYPE_READBACK);
        const CD3DX12_RESOURCE_DESC buffer_desc = CD3DX12_RESOURCE_DESC::Buffer(readback_size);
        Microsoft::WRL::ComPtr<ID3D12Resource> readback;
        if (FAILED(device->CreateCommittedResource(&heap_properties, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   IID_PPV_ARGS(readback.GetAddressOf()))))
        {
            LOG_ERROR("RenderTexture readback buffer allocation failed");
            return nullptr;
        }

        auto command = CommandBufferPool::Get("RenderTexture synchronous readback");
        const auto release_command = [&command]()
        {
            if (command != nullptr)
            {
                CommandBufferPool::Release(command);
                command.reset();
            }
        };
        try
        {
            ID3D12Resource *source = _p_d3dres.Get();
            command->RecordNativeCallback([this, source, readback, footprint, subresource](RHICommandBuffer *recording)
            {
                auto *d3d_command = static_cast<D3DCommandBuffer *>(recording);
                d3d_command->SetRenderTargets(0u, nullptr, nullptr);
                RequireState(recording, EResourceState::kCopySource, subresource);

                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = readback.Get();
                destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                destination.PlacedFootprint = footprint;
                D3D12_TEXTURE_COPY_LOCATION copy_source{};
                copy_source.pResource = source;
                copy_source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                copy_source.SubresourceIndex = subresource;
                d3d_command->RetainResource(readback.Get());
                d3d_command->NativeCmdList()->CopyTextureRegion(&destination, 0u, 0u, 0u, &copy_source, nullptr);
                RequireState(recording, EResourceState::kCommon, subresource);
            });
            context->ExecuteCommandBufferSync(command);
            context->WaitForGpu();
            release_command();
        }
        catch (const std::exception &error)
        {
            release_command();
            LOG_ERROR("RenderTexture readback command failed: {}", error.what());
            return nullptr;
        }
        catch (...)
        {
            release_command();
            LOG_ERROR("RenderTexture readback command failed with an unknown error");
            return nullptr;
        }

        void *result = AL_ALLOC_TAG(EMemoryTag::kTemporary, u8, compact_size);
        if (result == nullptr)
            return nullptr;
        const D3D12_RANGE read_range{0u, static_cast<SIZE_T>(readback_size)};
        const D3D12_RANGE no_write{0u, 0u};
        u8 *mapped = nullptr;
        if (FAILED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&mapped))) || mapped == nullptr)
        {
            AL_FREE(result);
            LOG_ERROR("RenderTexture readback mapping failed");
            return nullptr;
        }
        for (UINT row = 0u; row < row_count; ++row)
            std::memcpy(static_cast<u8 *>(result) + size_t(row) * row_size,
                        mapped + footprint.Offset + size_t(row) * footprint.Footprint.RowPitch, static_cast<size_t>(row_size));
        readback->Unmap(0u, &no_write);
        return result;
    }

    void D3DRenderTexture::ReadBackAsync(std::function<void(void *)> callback, u16 mipmap, u16 array_slice, ECubemapFace face)
    {
        if (!callback)
            throw std::invalid_argument("RenderTexture readback requires a completion callback");
        if (!Application::IsMainThread())
            throw std::logic_error("Legacy RenderTexture callback readback requires the main thread");
        // The old local std::async future blocked on destruction. Keep that completion contract on its actual owner,
        // without borrowing argument-stack references or submitting native work from an unowned background thread.
        callback(ReadBack(mipmap, array_slice, face));
    }

    void D3DRenderTexture::Name(const String &value)
    {
        auto metadata_lock = LockMetadata();
        GpuResource::Name(value);
        if (_p_d3dres)
            _p_d3dres->SetName(ToWChar(value).c_str());
    }

    void D3DRenderTexture::UavBarrier(RHICommandBuffer *rhi_cmd)
    {
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->UavBarrier(_p_d3dres);
    }

    void D3DRenderTexture::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    { 
        auto d3dcmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->RequireState(_p_d3dres, state, sub_res);
    }

    TextureHandle D3DRenderTexture::ColorTexture(u16 view_index)
    {
        if (!_views.contains(view_index)) return 0;
#if defined(DEAR_IMGUI)
        if (!Application::Get().IsOffscreen() && ImGui::GetCurrentContext() != nullptr)
            ImGuiRenderer::Get().RecordImguiUsedTexture(this);
#endif
        return D3DDescriptorMgr::Get().GetImguiHandle(_views[view_index]->_gpu_alloc, _p_d3dres).ptr;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE *D3DRenderTexture::TargetCPUHandle(RHICommandBuffer *cmd, ViewHandle handle)
    {
        if (!IsTextureViewValid(handle)) return nullptr;
        return _view_cache.TargetCPUHandle(handle, _p_d3dres, static_cast<D3DCommandBuffer *>(cmd));
    }

    D3D12_CPU_DESCRIPTOR_HANDLE *D3DRenderTexture::ReadOnlyDepthCPUHandle(RHICommandBuffer *cmd)
    {
        auto desc = RHI::DefaultTextureViewDesc(GetPhysicalTextureDesc(), RHI::EViewType::kDepthStencil);
        desc._read_only_depth_stencil = true;
        return TargetCPUHandle(cmd, GetOrCreateTextureView(desc));
    }

    D3D12_CPU_DESCRIPTOR_HANDLE *D3DRenderTexture::TargetCPUHandle(RHICommandBuffer *cmd, u16 index)
    {
        if (index == 0) { index = _depth_bit > 0 ? kMainDSVIndex : kMainRTVIndex; }
        if (!_views.contains(index)) return nullptr;
        return _view_cache.TargetCPUHandle(_views[index]->_handle, _p_d3dres, static_cast<D3DCommandBuffer *>(cmd));
    }
#pragma endregion
    //----------------------------------------------------------D3DRenderTexture----------------------------------------------------------------------
}// namespace Ailu::RHI::DX12
