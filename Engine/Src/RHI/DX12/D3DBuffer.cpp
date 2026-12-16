#include "Framework/Common/Log.h"
#include "Framework/Common/StringConversion.h"
#include "RHI/DX12/D3DFormat.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DCommandAccess.h"
#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/D3DBufferView.h"
#include "Render/LegacyFormat.h"
#include "Framework/Math/ALMath.hpp"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/DX12/dxhelper.h"
#include "Render/RenderConstants.h"
#include "Render/RenderingData.h"
#include "Framework/Common/Application.h"
#include <cstdlib>
#include <string_view>

#include "pch.h"
using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    namespace
    {
        constexpr D3D12_HEAP_TYPE kUnknownHeapType = static_cast<D3D12_HEAP_TYPE>(0);

        struct VertexNativeBindings final : GeometryNativeBindings
        {
            Vector<D3DResource> _resources;
            Vector<D3D12_HEAP_TYPE> _heap_types;
            Vector<D3D12_VERTEX_BUFFER_VIEW> _views;
            NativeHandle NativeResource(u32 stream = 0u) const final
            {
                return {RendererAPI::ERenderAPI::kDirectX12, stream < _resources.size() ? _resources[stream].Get() : nullptr};
            }
        };

        struct IndexNativeBindings final : GeometryNativeBindings
        {
            D3DResource _resource;
            D3D12_HEAP_TYPE _heap_type = kUnknownHeapType;
            D3D12_INDEX_BUFFER_VIEW _view{};
            NativeHandle NativeResource(u32 stream = 0u) const final
            {
                return {RendererAPI::ERenderAPI::kDirectX12, _resource.Get()};
            }
        };

        inline String DebugResourceName(const char* prefix, const String& name)
        {
            return name.empty() ? std::format("{}_unnamed", prefix) : std::format("{}_{}", prefix, name);
        }



        inline D3D12_HEAP_TYPE GetResourceHeapType(ID3D12Resource *resource)
        {
            if (resource == nullptr)
                return kUnknownHeapType;

            D3D12_HEAP_PROPERTIES heap_properties{};
            D3D12_HEAP_FLAGS heap_flags{};
            return SUCCEEDED(resource->GetHeapProperties(&heap_properties, &heap_flags)) ? heap_properties.Type : kUnknownHeapType;
        }

        inline D3D12_SHADER_RESOURCE_VIEW_DESC CreateRawBufferSrvDesc(u64 byte_size)
        {
            AL_ASSERT_MSG((byte_size % sizeof(u32)) == 0u, "Bindless ByteAddressBuffer requires 4-byte aligned size");

            D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
            srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv_desc.Format = DXGI_FORMAT_R32_TYPELESS;
            srv_desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            srv_desc.Buffer.FirstElement = 0;
            srv_desc.Buffer.NumElements = static_cast<UINT>(byte_size / sizeof(u32));
            srv_desc.Buffer.StructureByteStride = 0u;
            srv_desc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
            return srv_desc;
        }

        inline D3D12_UNORDERED_ACCESS_VIEW_DESC CreateRawBufferUavDesc(u64 byte_size)
        {
            AL_ASSERT_MSG((byte_size % sizeof(u32)) == 0u, "Bindless RWByteAddressBuffer requires 4-byte aligned size");

            D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
            uav_desc.Format = DXGI_FORMAT_R32_TYPELESS;
            uav_desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            uav_desc.Buffer.FirstElement = 0;
            uav_desc.Buffer.NumElements = static_cast<UINT>(byte_size / sizeof(u32));
            uav_desc.Buffer.StructureByteStride = 0u;
            uav_desc.Buffer.CounterOffsetInBytes = 0u;
            uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
            return uav_desc;
        }

        inline void CreateBindlessBufferSrv(ID3D12Device* device, ID3D12Resource* resource, u64 byte_size, i32& bindless_srv_index)
        {
            if (device == nullptr || resource == nullptr)
                return;

            auto& desc_mgr = D3DDescriptorMgr::Get();
            bindless_srv_index = static_cast<i32>(desc_mgr.AllocBindlessSRVIndex());
            auto srv_desc = CreateRawBufferSrvDesc(byte_size);
            desc_mgr.WriteBindlessSRV(bindless_srv_index, resource, srv_desc);
        }

        inline void CreateBindlessBufferUav(ID3D12Device* device, ID3D12Resource* resource, u64 byte_size, i32& bindless_uav_index)
        {
            if (device == nullptr || resource == nullptr)
                return;

            auto& desc_mgr = D3DDescriptorMgr::Get();
            bindless_uav_index = static_cast<i32>(desc_mgr.AllocBindlessUAVIndex());
            auto uav_desc = CreateRawBufferUavDesc(byte_size);
            desc_mgr.WriteBindlessUAV(bindless_uav_index, resource, uav_desc);
        }

        inline void ReleaseBindlessSrvIndex(i32& bindless_srv_index)
        {
            if (bindless_srv_index < 0)
                return;

            D3DDescriptorMgr::Get().ReleaseBindlessSRVIndex(static_cast<u32>(bindless_srv_index));
            bindless_srv_index = -1;
        }

        inline void ReleaseBindlessUavIndex(i32& bindless_uav_index)
        {
            if (bindless_uav_index < 0)
                return;

            D3DDescriptorMgr::Get().ReleaseBindlessUAVIndex(static_cast<u32>(bindless_uav_index));
            bindless_uav_index = -1;
        }
    }

//----------------------------------------------------------------D3DGPUBuffer------------------------------------------------------------------------
#pragma region D3DGPUBuffer
    D3DGPUBuffer::D3DGPUBuffer(const Render::BufferCreateDesc &desc) : GPUBuffer(desc)
    {
        _mem_size = _resource_desc._size;
    }

    D3DGPUBuffer::D3DGPUBuffer(const RHI::BufferDesc &desc) : GPUBuffer(desc)
    {
        _mem_size = _resource_desc._size;
    }

    D3D12_GPU_VIRTUAL_ADDRESS D3DGPUBuffer::GetGPUVirtualAddress(const D3DCommandBuffer *command) const
    {
        const auto &resource = command ? command->ResolveBufferResource(this) : _p_d3d_res;
        return resource ? resource->GetGPUVirtualAddress() : 0;
    }

    static BufferCreationResult CreateOwnedBuffer(D3DContext &context, const Render::GpuResource &owner,
                                                  const RHI::BufferDesc &desc, D3DResource &resource)
    {
        owner.FreezeAllocationOwner();
        const GpuResourceIdentity identity{owner.ID(), owner.AllocationOwnerId()};
        ComPtr<ID3D12Resource> replacement;
        const bool eligible = desc._memory == RHI::EMemoryUsage::kGpuOnly &&
            !HasAnyFlags(desc._usage, RHI::EBufferUsage::kAccelerationStructure);
        auto *allocator_for_creation = context.GpuMemoryAllocatorForCreation();
        const bool allow_placed = eligible && allocator_for_creation != nullptr;
        const auto budget = allow_placed ? context.QueryDxgiVideoMemoryStats() : DxgiVideoMemoryStats{};
        const auto result = CreateBufferResource(context.GetDevice(), desc, context.GpuMemoryAllocator(), identity, allow_placed,
                                                 allow_placed ? &budget : nullptr, replacement.GetAddressOf());
        if (!result)
        {
            if (result._native_result == E_INVALIDARG) throw std::invalid_argument(result._error);
            ThrowIfFailed(result._native_result);
        }
        resource = D3DResource(std::move(replacement), 1u);
        return result;
    }

    D3DResource D3DGPUBuffer::ApplyUploadVersion(const Render::BufferDataVersion &version) const
    {
        if (_resource_desc._memory != RHI::EMemoryUsage::kCpuUpload || version._size > _resource_desc._size || !version._upload._cpu_ptr)
            throw std::invalid_argument("Invalid CPU upload buffer version");
        auto &context = static_cast<D3DContext &>(GraphicsContext::Get());
        // Each recording owns its immutable version. Concurrent lists never replace the shared owner's base resource.
        D3DResource resource;
        CreateOwnedBuffer(context, *this, _resource_desc, resource);
        const D3D12_RANGE no_read{0, 0};
        void *mapped = nullptr;
        ThrowIfFailed(resource->Map(0, &no_read, &mapped));
        memcpy(mapped, version._upload._cpu_ptr, version._size);
        const D3D12_RANGE written{0, version._size};
        resource->Unmap(0, &written);
        SetDebugResourceName(resource.Get(), DebugResourceName("upload", _name));
        return resource;
    }
    D3DGPUBuffer::~D3DGPUBuffer()
    {
        ClearBufferViews();
        ReleaseBindlessSrvIndex(_bindless_srv_index);
        ReleaseBindlessUavIndex(_bindless_uav_index);
    }
    void D3DGPUBuffer::ClearBufferViews()
    {
        std::lock_guard lock(_view_mutex);
        for (auto &view : _views) D3DDescriptorMgr::Get().Free(std::move(view->_allocation));
        _views.clear();
        _view_buckets.clear();
    }
    const D3DGPUBuffer::BufferViewEntry *D3DGPUBuffer::FindBufferView(RHI::ViewHandle handle) const
    {
        if (!handle.IsValid() || handle._view_index >= _views.size()) return nullptr;
        const auto *view = _views[handle._view_index].get();
        if (view->_handle != handle || Handle()._index != handle._resource_index || Handle()._generation != handle._resource_generation) return nullptr;
        const auto version = (static_cast<u64>(_p_d3d_res._state_id._index) << 32u) | _p_d3d_res._state_id._generation;
        return version == handle._resource_version ? view : nullptr;
    }
    bool D3DGPUBuffer::IsBufferViewValid(RHI::ViewHandle handle) const
    {
        std::lock_guard lock(_view_mutex);
        return FindBufferView(handle) != nullptr;
    }
    bool D3DGPUBuffer::TryGetBufferViewDesc(RHI::ViewHandle handle, RHI::BufferViewDesc &desc) const
    {
        std::lock_guard lock(_view_mutex);
        const auto *view = FindBufferView(handle);
        if (!view) return false;
        desc = view->_desc;
        return true;
    }
    size_t D3DGPUBuffer::GetBufferViewCount() const
    {
        std::lock_guard lock(_view_mutex);
        return _views.size();
    }
#if defined(_DEBUG)
    void D3DGPUBuffer::DebugForceBufferViewHashCollisions(bool enabled)
    {
        std::lock_guard lock(_view_mutex);
        _force_view_hash_collisions = enabled;
        _view_buckets.clear();
        for (size_t index = 0; index < _views.size(); ++index)
        {
            const auto &view = *_views[index];
            const auto hash = enabled ? 0 : RHI::CanonicalBufferViewHash(view._desc);
            _view_buckets[hash].push_back(index);
        }
    }
#endif
    const GPUVisibleDescriptorAllocation &D3DGPUBuffer::GetBufferViewDescriptor(RHI::ViewHandle handle) const
    {
        std::lock_guard lock(_view_mutex);
        const auto *view = FindBufferView(handle);
        if (!view) throw std::invalid_argument("Stale or foreign buffer view handle");
        // Tooling borrows this staging allocation only while recreation is quiescent.
        return view->_allocation;
    }
    RHI::ViewHandle D3DGPUBuffer::GetOrCreateBufferView(const RHI::BufferViewDesc &desc, GPUBuffer *counter)
    {
        auto *native_counter = dynamic_cast<D3DGPUBuffer *>(counter);
        if (counter && (!native_counter || desc._counter._resource_index != counter->Handle()._index ||
                        desc._counter._resource_generation != counter->Handle()._generation))
            throw std::invalid_argument("Counter binding identity does not match its resource");
        return GetOrCreateBufferViewInternal(desc, native_counter ? native_counter->Resource() : D3DResource{},
                                             counter ? &counter->GetResourceDesc() : nullptr);
    }
    RHI::ViewHandle D3DGPUBuffer::GetOrCreateBufferViewInternal(const RHI::BufferViewDesc &input, const D3DResource &counter,
                                                              const RHI::BufferDesc *counter_desc)
    {
        std::lock_guard lock(_view_mutex);
        auto *device = static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice();
        if (!Handle().IsValid() || Handle()._generation == 0 || !_p_d3d_res) throw std::logic_error("Buffer view requires a registered native resource");
        const auto desc = RHI::NormalizeBufferViewDesc(input);
        auto hash = RHI::CanonicalBufferViewHash(desc);
#if defined(_DEBUG)
        if (_force_view_hash_collisions) hash = 0;
#endif
        const auto found = _view_buckets.find(hash);
        size_t replacement_index = SIZE_MAX;
        if (found != _view_buckets.end()) for (const auto index : found->second)
        {
            const auto &view = *_views[index];
            if (RHI::CanonicalBufferViewEqual(view._desc, desc) && view._resource._state_id == _p_d3d_res._state_id &&
                view._handle._device_id == reinterpret_cast<uintptr_t>(device) && view._handle._resource_index == Handle()._index &&
                view._handle._resource_generation == Handle()._generation)
            {
                if (view._counter._state_id == counter._state_id) return view._handle;
                // Recreating an external counter refreshes this logical view, rather than retaining every historical native counter.
                if (view._handle._view_generation == UINT64_MAX) throw std::length_error("Buffer view generation exhausted");
                replacement_index = index;
                break;
            }
        }
        BufferViewNativeDesc native;
        if (const char *error = BuildBufferViewDesc(device, desc, _resource_desc, _p_d3d_res.Get(), native, counter_desc, counter.Get()))
            throw std::invalid_argument(error);
        if (replacement_index == SIZE_MAX && _views.size() >= UINT32_MAX) throw std::length_error("Buffer view cache exhausted");
        auto &bucket = _view_buckets[hash];
        auto view = std::make_unique<BufferViewEntry>();
        view->_desc = desc; view->_resource = _p_d3d_res; view->_counter = counter;
        view->_handle = {reinterpret_cast<uintptr_t>(device), Handle()._index, Handle()._generation,
            (static_cast<u64>(_p_d3d_res._state_id._index) << 32u) | _p_d3d_res._state_id._generation,
            static_cast<u32>(replacement_index == SIZE_MAX ? _views.size() : replacement_index)};
        if (replacement_index != SIZE_MAX) view->_handle._view_generation = _views[replacement_index]->_handle._view_generation + 1;
        view->_allocation = D3DDescriptorMgr::Get().AllocGPU(1);
        const auto [cpu, gpu] = view->_allocation.At(0);
        if (desc._type == EBufferViewType::kStorage) device->CreateUnorderedAccessView(_p_d3d_res.Get(), counter.Get(), &native._uav, cpu);
        else if (desc._type == EBufferViewType::kConstant) device->CreateConstantBufferView(&native._cbv, cpu);
        else device->CreateShaderResourceView(desc._mode == EBufferViewMode::kAccelerationStructure ? nullptr : _p_d3d_res.Get(), &native._srv, cpu);
        view->_allocation.MarkWritten();
        const auto handle = view->_handle;
        if (replacement_index != SIZE_MAX)
        {
            auto old_view = std::move(_views[replacement_index]);
            _views[replacement_index] = std::move(view);
            D3DDescriptorMgr::Get().Free(std::move(old_view->_allocation));
            return handle;
        }
        try { bucket.push_back(_views.size()); _views.push_back(std::move(view)); }
        catch (...)
        {
            if (!bucket.empty() && bucket.back() == _views.size()) bucket.pop_back();
            if (view) D3DDescriptorMgr::Get().Free(std::move(view->_allocation));
            throw;
        }
        return handle;
    }
    RHI::BufferViewDesc D3DGPUBuffer::DefaultBufferViewDesc(bool storage) const
    {
        const auto *configured = GetDefaultBufferViewDesc(storage);
        if (configured == nullptr) throw std::invalid_argument("Buffer binding requires an explicit compatible default view");
        auto view = *configured;
        // Only the legacy adapter identifies its private counter through the owner's registry identity.
        // The cache also compares that counter's independent native version; new public requests pass an explicit GPUBuffer owner.
        if (storage && _counter_buffer) view._counter = {Handle()._index, Handle()._generation, 0};
        return view;
    }
    void D3DGPUBuffer::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto *context = static_cast<D3DContext *>(ctx);
        auto *command = static_cast<D3DCommandBuffer *>(rhi_cmd);
        D3DResource replacement;
        const auto creation = CreateOwnedBuffer(*context, *this, _resource_desc, replacement);
        auto *device = context->GetDevice();
        ClearBufferViews();
        _p_d3d_res = std::move(replacement); _counter_buffer.Reset(); _mem_size = creation._allocated_size;
        SetDebugResourceName(_p_d3d_res.Get(), DebugResourceName("buffer", _name));
        _gpu_ptr = _p_d3d_res->GetGPUVirtualAddress();
        ReleaseBindlessSrvIndex(_bindless_srv_index); ReleaseBindlessUavIndex(_bindless_uav_index);
        if (_resource_desc._memory == RHI::EMemoryUsage::kCpuUpload && _initial_data)
        {
            const D3D12_RANGE no_read{0, 0};
            ThrowIfFailed(_p_d3d_res->Map(0, &no_read, &_mapped_data));
            memcpy(_mapped_data, _initial_data, _initial_data_size);
            const D3D12_RANGE written{0, _initial_data_size};
            _p_d3d_res->Unmap(0, &written); _mapped_data = nullptr;
        }
        else if (_resource_desc._memory == RHI::EMemoryUsage::kGpuOnly)
        {
            // Upload() owns LockMetadata: SetData cannot replace this snapshot/owner before the command retains its exact native page.
            const BufferDataVersion version = _current_data_version;
            const auto source_owner = version._persistent_upload ? version.PinUploadOwner() : Ref<GpuResource>{};
            if (version.IsValid() && version._persistent_upload && !source_owner)
                throw std::logic_error("Persistent initial buffer source has no immutable owner");
            const char *diagnostics = std::getenv("AILU_DX12_UPLOAD_DIAGNOSTICS");
            if (diagnostics != nullptr && std::string_view(diagnostics) == "1")
            {
                LOG_INFO("[DX12BufferInitialVersion] owner='{}' command_id={} persistent_source={} source_owner_id={} source_bytes={} "
                         "generation={} requested_bytes={} heap_shadow_bytes={} command_large_bytes={}",
                         _name, command->ID(), static_cast<bool>(source_owner), source_owner ? source_owner->ID() : 0u, version._size,
                         version._generation, _resource_desc._size, _initial_data_size, command->CaptureUploadStats()._large_page_capacity_bytes);
            }
            // Frame-slot versions are consumed by their existing captured bindings, not trusted as a persistent recreation source.
            command->InitializeBufferVersion(this, source_owner ? version : BufferDataVersion{});
        }
        const RHI::BufferDesc counter_desc{sizeof(u32), RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopySource |
            RHI::EBufferUsage::kCopyDestination | RHI::EBufferUsage::kIndirect, RHI::EMemoryUsage::kGpuOnly};
        if (HasCounter())
        {
            CreateOwnedBuffer(*context, *this, counter_desc, _counter_buffer);
            SetDebugResourceName(_counter_buffer.Get(), DebugResourceName("counter", _name));
            command->UploadDataToBuffer(&_counter, sizeof(u32), _counter_buffer, _name);
            if (RHI::HasAnyFlags(_resource_desc._usage, RHI::EBufferUsage::kIndirect))
                command->RequireState(_counter_buffer, EResourceState::kIndirectArgument);
        }
        if (GetDefaultBufferViewDesc(true) != nullptr)
        {
            GetOrCreateBufferViewInternal(DefaultBufferViewDesc(true), _counter_buffer, _counter_buffer ? &counter_desc : nullptr);
            if (_resource_desc._size % sizeof(u32) == 0) CreateBindlessBufferUav(device, _p_d3d_res.Get(), _resource_desc._size, _bindless_uav_index);
        }
        if (GetDefaultBufferViewDesc(false) != nullptr)
        {
            GetOrCreateBufferView(DefaultBufferViewDesc(false));
            if (!RHI::HasAnyFlags(_resource_desc._usage, RHI::EBufferUsage::kAccelerationStructure) &&
                _resource_desc._size % sizeof(u32) == 0)
                CreateBindlessBufferSrv(device, _p_d3d_res.Get(), _resource_desc._size, _bindless_srv_index);
        }
    }
    void D3DGPUBuffer::BindBufferView(RHICommandBuffer *rhi_cmd, RHI::ViewHandle handle, const BindParams &params)
    {
        BindBufferViewImpl(rhi_cmd, handle, params, false);
    }
    void D3DGPUBuffer::BindRootConstantBufferView(RHICommandBuffer *rhi_cmd, RHI::ViewHandle handle, const BindParams &params)
    {
        BindBufferViewImpl(rhi_cmd, handle, params, true);
    }
    void D3DGPUBuffer::BindBufferViewImpl(RHICommandBuffer *rhi_cmd, RHI::ViewHandle handle, const BindParams &params, bool root_constant_buffer)
    {
        auto *command = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        if (!command) throw std::invalid_argument("Buffer view binding requires a DX12 command");
        std::lock_guard lock(_view_mutex);
        const auto *view = FindBufferView(handle);
        if (!view) throw std::invalid_argument("Stale or foreign buffer view handle");
        if (root_constant_buffer && view->_desc._type != EBufferViewType::kConstant)
            throw std::invalid_argument("Root CBV requires a constant buffer view");
        ResourceAccessDesc access;
        access._access = view->_desc._type == EBufferViewType::kStorage ? EAccessType::kStorageRead | EAccessType::kStorageWrite :
            view->_desc._type == EBufferViewType::kConstant ? EAccessType::kUniformRead :
            view->_desc._mode == EBufferViewMode::kAccelerationStructure ? EAccessType::kAccelerationStructureRead : EAccessType::kShaderRead;
        access._stages = EPipelineStage::kAllShaders;
        const auto state = ToTrackedResourceState(access);
        if (_resource_desc._memory == RHI::EMemoryUsage::kCpuUpload)
        {
            // Explicit views bind their creation-time native snapshot. SetData is followed automatically only by the legacy current-version bridge.
            // Wrapper RequireState follows the command-local selection; explicit views retain their creation-time native allocation.
            if (command->HasBufferVersion(this) && command->ResolveBufferResource(this)._state_id != view->_resource._state_id)
                throw std::invalid_argument("Buffer view belongs to another immutable upload version");
            const auto native_state = D3DConvertUtils::FromALResState(state);
            if ((native_state & D3D12_RESOURCE_STATE_GENERIC_READ) != native_state)
                throw std::invalid_argument("CPU upload buffer views require a read-only state");
        }
        else
        {
            if (command->ResolveBufferResource(this)._state_id != view->_resource._state_id)
                throw std::invalid_argument("Buffer view belongs to another native resource version");
            if (RHI::HasAnyFlags(_resource_desc._usage, RHI::EBufferUsage::kAccelerationStructure))
            {
                if (state != EResourceState::kRaytracingAccelerationStructure)
                    throw std::invalid_argument("Acceleration structure views require the fixed native state");
            }
            else command->RequireState(view->_resource, state);
        }
        command->RetainResource(view->_resource.Get());
        // A view owns the exact counter snapshot. A fresh request after counter recreation refreshes the cache slot and invalidates its old handle;
        // already recorded work keeps the old immutable descriptor and exact counter alive until its Fence.
        if (view->_counter) { command->RequireState(view->_counter, EResourceState::kUnorderedAccess); command->RetainResource(view->_counter.Get()); }
        if (root_constant_buffer)
        {
            const auto address = view->_resource->GetGPUVirtualAddress() + view->_desc._offset;
            if (!D3DCommandBuffer::IsRootViewAddressValid(address)) throw std::invalid_argument("Invalid root constant buffer view address");
            if (params._is_compute_pipeline) command->NativeCmdList()->SetComputeRootConstantBufferView(params._slot, address);
            else command->SetGraphicsRootConstantBufferView(params._slot, address);
            return;
        }
        auto &allocation = const_cast<GPUVisibleDescriptorAllocation &>(view->_allocation);
        if (params._is_compute_pipeline) allocation.CommitDescriptorsForDispatch(command, params._slot);
        else allocation.CommitDescriptorsForDraw(command, params._slot);
    }
    void D3DGPUBuffer::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams &params)
    {
        const auto *configured_view = GetDefaultBufferViewDesc(params._is_random_access);
        if (configured_view == nullptr) throw std::invalid_argument("Buffer binding requires an explicit compatible default view");
        GpuResource::BindImpl(rhi_cmd, params);
        const auto desc = DefaultBufferViewDesc(params._is_random_access);
        auto *command = static_cast<D3DCommandBuffer *>(rhi_cmd);
        if (_resource_desc._memory == RHI::EMemoryUsage::kCpuUpload)
        {
            RequireState(rhi_cmd, EResourceState::kAllShaderResource);
            const auto &resource = command->ResolveBufferResource(this);
            BufferViewNativeDesc native;
            auto *device = static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice();
            if (const char *error = BuildBufferViewDesc(device, desc, _resource_desc, resource.Get(), native)) throw std::invalid_argument(error);
            // Legacy binding explicitly selects a command-local immutable version; a public handle never retargets it.
            auto allocation = D3DDescriptorMgr::Get().AllocGPU(1);
            const auto [cpu, gpu] = allocation.At(0);
            device->CreateShaderResourceView(resource.Get(), &native._srv, cpu); allocation.MarkWritten();
            try
            {
                if (params._is_compute_pipeline) allocation.CommitDescriptorsForDispatch(command, params._slot);
                else allocation.CommitDescriptorsForDraw(command, params._slot);
            }
            catch (...) { D3DDescriptorMgr::Get().Free(std::move(allocation)); throw; }
            D3DDescriptorMgr::Get().Free(std::move(allocation));
            return;
        }
        const RHI::BufferDesc counter_desc{sizeof(u32), RHI::EBufferUsage::kStorage, RHI::EMemoryUsage::kGpuOnly};
        const auto handle = GetOrCreateBufferViewInternal(desc, params._is_random_access ? _counter_buffer : D3DResource{},
            params._is_random_access && _counter_buffer ? &counter_desc : nullptr);
        BindBufferView(rhi_cmd, handle, params);
    }
    void D3DGPUBuffer::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        if (d3dcmd == nullptr)
            return;
        const auto &resource = d3dcmd->ResolveBufferResource(this);
        if (resource)
        {
            if (_resource_desc._memory == RHI::EMemoryUsage::kCpuUpload)
            {
                const auto requested = D3DConvertUtils::FromALResState(state);
                if ((requested & D3D12_RESOURCE_STATE_GENERIC_READ) != requested)
                    throw std::invalid_argument("CPU upload buffers have a fixed read-only state");
                d3dcmd->RetainResource(resource.Get());
            }
            else if (_resource_desc._memory == RHI::EMemoryUsage::kCpuReadback)
            {
                if (state != EResourceState::kCopyDest) throw std::invalid_argument("Readback buffers have fixed copy destination state");
                d3dcmd->RetainResource(resource.Get());
            }
            else if (RHI::HasAnyFlags(_resource_desc._usage, RHI::EBufferUsage::kAccelerationStructure))
            {
                if (state != EResourceState::kRaytracingAccelerationStructure)
                    throw std::invalid_argument("Acceleration structure buffers have fixed native state");
                d3dcmd->RetainResource(resource.Get());
            }
            else d3dcmd->RequireState(resource, state, sub_res);
        }
        if (_counter_buffer && (state == EResourceState::kUnorderedAccess ||
                                state == EResourceState::kIndirectArgument))
            d3dcmd->RequireState(_counter_buffer, state, sub_res);
    }

    void D3DGPUBuffer::UavBarrier(RHICommandBuffer *rhi_cmd)
    {
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        d3dcmd->UavBarrier(_p_d3d_res);
        if (_counter_buffer)
            d3dcmd->UavBarrier(_counter_buffer);
    }

    void D3DGPUBuffer::ReadBack(u8 *dst, u32 size)
    {
        if (!dst || RHI::ValidateBufferRange(_resource_desc, 0, size) ||
            !RHI::HasAnyFlags(_resource_desc._usage, RHI::EBufferUsage::kCopySource))
            throw std::invalid_argument("Invalid buffer readback destination/range/usage");
        GraphicsContext::Get().ReadBack(this, dst, size);
    }

    void D3DGPUBuffer::ReadBackAsync(u8 *dst, u32 size, std::function<void()> on_complete)
    {
        if (!dst || RHI::ValidateBufferRange(_resource_desc, 0, size) ||
            !RHI::HasAnyFlags(_resource_desc._usage, RHI::EBufferUsage::kCopySource))
            throw std::invalid_argument("Invalid asynchronous buffer readback destination/range/usage");
        static_cast<D3DContext &>(GraphicsContext::Get()).ReadBackAsync(this, size,
            [dst, size, callback = std::move(on_complete)](u8 *mapped)
            {
                memcpy(dst, mapped, size);
                if (callback) callback();
            });
    }

    void D3DGPUBuffer::Name(const String &name)
    {
        auto metadata_lock = LockMetadata();
        _name = name;
        if (_p_d3d_res)
            _p_d3d_res->SetName(ToWChar(name).c_str());
        if (_counter_buffer)
            _counter_buffer->SetName(ToWChar(std::format("{}_counter",_name)).c_str());
    }
    void D3DGPUBuffer::GetCounter(std::function<void(u32)> callback)
    {
        if (!IsReady() || !_counter_buffer || !callback)
            return;
        static_cast<D3DContext &>(GraphicsContext::Get()).ReadBackAsync(_counter_buffer, 4u, [=](const u8* data){
            callback(*reinterpret_cast<const u32*>(data));
        });
    }
    void D3DGPUBuffer::SetCounter(u32 counter)
    {
        {
            auto metadata_lock = LockMetadata();
            GPUBuffer::SetCounter(counter);
        }
        if (!IsReady())
            return;
        if (!_counter_buffer) throw std::invalid_argument("Buffer has no counter");
        auto cmd = RHICommandBufferPool::Get();
        auto d3dcmd = static_cast<D3DCommandBuffer *>(cmd.get());
        d3dcmd->UploadDataToBuffer(&_counter, sizeof(u32), _counter_buffer, _name);
        GraphicsContext::Get().ExecuteRHICommandBuffer(cmd.get());
        RHICommandBufferPool::Release(cmd);
    }
#pragma endregion
//----------------------------------------------------------------D3DGPUBuffer------------------------------------------------------------------------
#pragma region D3DVertexBuffer
    D3DVertexBuffer::D3DVertexBuffer(VertexBufferLayout layout) : VertexBuffer(layout)
    {
        u16 stream_count = _buffer_layout.GetStreamCount();
        _buffer_views.resize(stream_count);
        _vertex_buffers.resize(stream_count);
        _vertex_buffer_heap_types.resize(stream_count, kUnknownHeapType);
    }
    D3DVertexBuffer::~D3DVertexBuffer()
    {
        for (auto& bindless_srv_index : _bindless_srv_indices)
            ReleaseBindlessSrvIndex(bindless_srv_index);
    }
    Ref<const GeometryNativeBindings> D3DVertexBuffer::CaptureNativeBindings() const
    {
        if (_native_bindings)
            return _native_bindings;
        auto bindings = MakeRef<VertexNativeBindings>();
        bindings->_resources = _vertex_buffers;
        bindings->_heap_types = _vertex_buffer_heap_types;
        bindings->_views = _buffer_views;
        _native_bindings = std::move(bindings);
        return _native_bindings;
    }
    void D3DVertexBuffer::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        RequireStateSnapshot(rhi_cmd, state, *CaptureBindingSnapshot(), sub_res);
    }
    void D3DVertexBuffer::RequireStateSnapshot(RHICommandBuffer *rhi_cmd, EResourceState state,
                                              const VertexBufferBindingSnapshot &snapshot, u32 sub_res)
    {
        if (rhi_cmd == nullptr)
            return;
        auto *d3d_cmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        d3d_cmd->RetainGeometryBindings(snapshot._native_bindings);
        const auto &native = static_cast<const VertexNativeBindings &>(*snapshot._native_bindings);
        // GPU stream versions are selected per recording; never publish a command-local native allocation into shared view storage.
        for (u32 stream = 0u; stream < snapshot._streams.size(); ++stream)
        {
            if (auto *gpu_stream = snapshot._streams[stream]._gpu_buffer.get(); gpu_stream != nullptr)
            {
                auto *d3d_stream = static_cast<D3DGPUBuffer *>(gpu_stream);
                d3d_cmd->EnsureBufferVersion(d3d_stream, snapshot._streams[stream]._data_version);
                d3d_stream->RequireState(rhi_cmd, state, sub_res);
                continue;
            }
            if (native._resources[stream])
            {
                // Retry unavailable metadata without mutating shared cache during parallel recording.
                const auto heap_type = native._heap_types[stream] == kUnknownHeapType ?
                    GetResourceHeapType(native._resources[stream].Get()) : native._heap_types[stream];
                if (heap_type != D3D12_HEAP_TYPE_UPLOAD)
                    d3d_cmd->RequireState(native._resources[stream], state, sub_res);
            }
        }
    }

    void D3DVertexBuffer::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams &params)
    {
        BindSnapshot(rhi_cmd, params, *CaptureBindingSnapshot());
    }
    void D3DVertexBuffer::BindSnapshot(RHICommandBuffer *rhi_cmd, const BindParams &params, const VertexBufferBindingSnapshot &snapshot)
    {
        TouchUsageFrame(GraphicsContext::Get().GetFrameCount());
        auto *d3d_cmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        RequireStateSnapshot(rhi_cmd, EResourceState::kVertexAndConstantBuffer, snapshot);

        const auto &layout = *params._params._vb_binder._layout;
        const auto &resolved = ResolveLayout(layout);
        const auto &native = static_cast<const VertexNativeBindings &>(*snapshot._native_bindings);
        const auto resolve_view = [&](u8 stream)
        {
            auto view = native._views[stream];
            if (auto *gpu_stream = static_cast<D3DGPUBuffer *>(snapshot._streams[stream]._gpu_buffer.get()))
            {
                view.BufferLocation = gpu_stream->GetGPUVirtualAddress(d3d_cmd);
            }
            view.StrideInBytes = snapshot._streams[stream]._stride;
            view.SizeInBytes = snapshot._streams[stream]._size;
            return view;
        };

        if (resolved._is_slot_contiguous)
        {
            std::array<D3D12_VERTEX_BUFFER_VIEW, 30> views;
            for (u8 i = 0u; i < resolved._binding_count; ++i)
                views[i] = resolve_view(resolved._bindings[i]._stream_index);
            d3d_cmd->SetVertexBuffers(resolved._first_slot, resolved._binding_count, views.data());
            return;
        }

        for (u8 i = 0u; i < resolved._binding_count; ++i)
        {
            const auto &binding = resolved._bindings[i];
            const auto view = resolve_view(binding._stream_index);
            d3d_cmd->SetVertexBuffers(binding._slot, 1u, &view);
        }
    }
    
    void D3DVertexBuffer::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        InvalidateBindingSnapshotCache();
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto d3d_ctx = dynamic_cast<D3DContext *>(ctx);
        auto d3d_dev = d3d_ctx->GetDevice();
        bool has_gpu_copy = false;
        _buffer_layout_indexer.clear();
        for (u16 i = 0; i < _buffer_layout.GetStreamCount(); i++)
        {
            if (auto *gpu_stream = GetGpuStream(static_cast<u8>(i)); gpu_stream != nullptr)
            {
                auto *d3d_gpu_stream = dynamic_cast<D3DGPUBuffer *>(gpu_stream);
                AL_ASSERT(d3d_gpu_stream != nullptr);
                _vertex_buffers[i] = d3d_gpu_stream->Resource();
                _vertex_buffer_heap_types[i] = GetResourceHeapType(_vertex_buffers[i].Get());
                _buffer_views[i].BufferLocation = d3d_gpu_stream->GetGPUVirtualAddress();
                _buffer_views[i].StrideInBytes = _buffer_layout.GetStride(i);
                _buffer_views[i].SizeInBytes = static_cast<u32>(_stream_data[i]._size);
                _buffer_layout_indexer.emplace(_buffer_layout[i]._semantic, static_cast<u8>(i));
                continue;
            }
            if (_stream_data[i]._size == 0) continue;
            const u32 stream_index = i;
            const auto usage = RHI::EBufferUsage::kVertex | RHI::EBufferUsage::kCopySource |
                (_bindless_srv_enabled ? RHI::EBufferUsage::kShaderResource : RHI::EBufferUsage::kNone);
            if (!_stream_data[i]._is_dynamic)
            {
                if (_stream_data[i]._data == nullptr) continue;
                const RHI::BufferDesc physical{_stream_data[i]._size, usage | RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kGpuOnly};
                CreateOwnedBuffer(*d3d_ctx, *this, physical, _vertex_buffers[stream_index]);
                _vertex_buffer_heap_types[stream_index] = GetResourceHeapType(_vertex_buffers[stream_index].Get());
                static_cast<D3DCommandBuffer *>(rhi_cmd)->UploadDataToBuffer(_stream_data[i]._data, _stream_data[i]._size, _vertex_buffers[stream_index], _name);
                has_gpu_copy = true;
            }
            else
            {
                const u8 *initial_data = _owned_stream_data[stream_index].empty()
                    ? _stream_data[stream_index]._data : _owned_stream_data[stream_index].data();
                const auto previous_resource = _vertex_buffers[stream_index];
                const RHI::BufferDesc physical{_stream_data[i]._size, usage, RHI::EMemoryUsage::kCpuUpload};
                CreateOwnedBuffer(*d3d_ctx, *this, physical, _vertex_buffers[stream_index]);
                _vertex_buffer_heap_types[stream_index] = GetResourceHeapType(_vertex_buffers[stream_index].Get());
                const D3D12_RANGE no_read{0, 0};
                u8 *mapped = nullptr;
                ThrowIfFailed(_vertex_buffers[stream_index]->Map(0, &no_read, reinterpret_cast<void **>(&mapped)));
                if (initial_data) memcpy(mapped, initial_data, _stream_data[i]._size);
                _stream_data[stream_index]._data = mapped;
            }
            SetDebugResourceName(_vertex_buffers[stream_index].Get(), std::format("vb_{}_{}", _name, stream_index));
            // Initialize the vertex buffer view.
            _buffer_views[stream_index].BufferLocation = _vertex_buffers[stream_index]->GetGPUVirtualAddress();
            _buffer_views[stream_index].StrideInBytes = _buffer_layout.GetStride(stream_index);
            _buffer_views[stream_index].SizeInBytes = (u32) _stream_data[i]._size;
            _buffer_layout_indexer.emplace(_buffer_layout[stream_index]._semantic, static_cast<u8>(stream_index));

            if (_bindless_srv_enabled)
            {
                ReleaseBindlessSrvIndex(_bindless_srv_indices[stream_index]);
                CreateBindlessBufferSrv(d3d_dev, _vertex_buffers[stream_index].Get(), _stream_data[i]._size,
                                        _bindless_srv_indices[stream_index]);
            }
        }
        ++_view_version;
        _binding_snapshot.reset();
        _native_bindings.reset();
        if (!has_gpu_copy)
            static_cast<D3DCommandBuffer *>(rhi_cmd)->MarkResourceUploadCpuOnly();
    }

    void D3DVertexBuffer::Name(const String &name)
    {
        auto metadata_lock = LockMetadata();
        Object::Name(name);
        for (auto &it: _buffer_layout_indexer)
        {
            if (_vertex_buffers[it.second])
                _vertex_buffers[it.second]->SetName(ToWChar(std::format("vb_{}_{}", name, it.second).c_str()).c_str());
        }
    }

#pragma endregion

#pragma region D3DIndexBuffer
    //-----------------------------------------------------------------IndexBuffer---------------------------------------------------------------------
    D3DIndexBuffer::D3DIndexBuffer(u32 *indices, u32 count, bool is_dynamic)
        : IndexBuffer(indices, count, is_dynamic)
    {
    }
    D3DIndexBuffer::~D3DIndexBuffer()
    {
        ReleaseBindlessSrvIndex(_bindless_srv_index);
    }
    Ref<const GeometryNativeBindings> D3DIndexBuffer::CaptureNativeBindings() const
    {
        if (_native_bindings)
            return _native_bindings;
        auto bindings = MakeRef<IndexNativeBindings>();
        bindings->_resource = _index_buf;
        bindings->_heap_type = _index_heap_type;
        bindings->_view = _index_buf_view;
        _native_bindings = std::move(bindings);
        return _native_bindings;
    }
    void D3DIndexBuffer::BindSnapshot(RHICommandBuffer *rhi_cmd, const BindParams &params, const IndexBufferBindingSnapshot &snapshot)
    {
        TouchUsageFrame(GraphicsContext::Get().GetFrameCount());
        auto *command = static_cast<D3DCommandBuffer *>(rhi_cmd);
        RequireStateSnapshot(command, EResourceState::kIndexBuffer, snapshot);
        command->SetIndexBuffer(static_cast<const IndexNativeBindings &>(*snapshot._native_bindings)._view);
    }
    void D3DIndexBuffer::RequireStateSnapshot(RHICommandBuffer *rhi_cmd, EResourceState state, const IndexBufferBindingSnapshot &snapshot)
    {
        static_cast<D3DCommandBuffer *>(rhi_cmd)->RetainGeometryBindings(snapshot._native_bindings, true);
        const auto &native = static_cast<const IndexNativeBindings &>(*snapshot._native_bindings);
        if (!native._resource)
            throw std::logic_error("Recorded index buffer snapshot has no native allocation");
        auto *command = static_cast<D3DCommandBuffer *>(rhi_cmd);
        const auto heap_type = native._heap_type == kUnknownHeapType ? GetResourceHeapType(native._resource.Get()) : native._heap_type;
        if (heap_type == D3D12_HEAP_TYPE_UPLOAD)
            command->RetainResource(native._resource.Get());
        else
            command->RequireState(native._resource, state);
    }

    void D3DIndexBuffer::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        InvalidateBindingSnapshotCache();
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto d3d_conetxt = dynamic_cast<D3DContext *>(ctx);
        const u8 *initial_data = _owned_data.empty() ? _data : _owned_data.data();
        const auto previous_resource = _index_buf;
        const auto usage = RHI::EBufferUsage::kIndex | RHI::EBufferUsage::kCopySource |
            (_bindless_srv_enabled ? RHI::EBufferUsage::kShaderResource : RHI::EBufferUsage::kNone);
        const RHI::BufferDesc physical{GetSize(), _is_dynamic ? usage : usage | RHI::EBufferUsage::kCopyDestination,
            _is_dynamic ? RHI::EMemoryUsage::kCpuUpload : RHI::EMemoryUsage::kGpuOnly};
        CreateOwnedBuffer(*d3d_conetxt, *this, physical, _index_buf);
        _index_heap_type = GetResourceHeapType(_index_buf.Get());
        SetDebugResourceName(_index_buf.Get(), DebugResourceName("ib", _name));
        if (_is_dynamic)
        {
            const D3D12_RANGE no_read{0, 0};
            ThrowIfFailed(_index_buf->Map(0, &no_read, reinterpret_cast<void **>(&_data)));
            if (initial_data)
                memcpy(_data, initial_data, GetSize());
        }
        else if (initial_data)
            static_cast<D3DCommandBuffer *>(rhi_cmd)->UploadDataToBuffer(const_cast<u8 *>(initial_data), GetSize(), _index_buf, _name);

        // Initialize the vertex buffer view.
        _index_buf_view.BufferLocation = _index_buf->GetGPUVirtualAddress();
        _index_buf_view.Format = DXGI_FORMAT_R32_UINT;
        _index_buf_view.SizeInBytes = static_cast<u32>(GetSize());
        _binding_snapshot.reset();
        _native_bindings.reset();

        if (_bindless_srv_enabled)
        {
            ReleaseBindlessSrvIndex(_bindless_srv_index);
            CreateBindlessBufferSrv(d3d_conetxt->GetDevice(), _index_buf.Get(), GetSize(), _bindless_srv_index);
        }
        ++_view_version;
        if (_is_dynamic)
            static_cast<D3DCommandBuffer *>(rhi_cmd)->MarkResourceUploadCpuOnly();
    }
    void D3DIndexBuffer::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams& params)
    {
        BindSnapshot(rhi_cmd, params, *CaptureBindingSnapshot());
    }

    void D3DIndexBuffer::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        if (!_index_buf)
            return;
        RequireStateSnapshot(rhi_cmd, state, *CaptureBindingSnapshot());
    }

    void D3DIndexBuffer::Name(const String &name)
    {
        auto metadata_lock = LockMetadata();
        Object::Name(name);
        if (_index_buf)
            _index_buf->SetName(ToWChar(std::format("ib_{}", name).c_str()).c_str());
    }

    void D3DIndexBuffer::Resize(u32 new_size)
    {
        if (_capacity == new_size || !_is_dynamic)
            return;
        if (new_size == 0 || new_size > UINT32_MAX / sizeof(u32))
            throw std::invalid_argument("Invalid index buffer capacity");
        if (!Application::IsMainThread())
            throw std::logic_error("Index buffer resize requires the main thread");
        GraphicsContext::Get().FlushPendingCommands();
        {
            auto metadata_lock = LockMetadata();
            const u64 retained_bytes = (std::min)(GetSize(), static_cast<u64>(new_size) * sizeof(u32));
            Vector<u8> initial_data(static_cast<size_t>(new_size) * sizeof(u32));
            if (!_owned_data.empty())
                memcpy(initial_data.data(), _owned_data.data(), retained_bytes);
            _owned_data = std::move(initial_data);
            _data = _owned_data.data();
            _capacity = new_size;
            _count = std::min<u32>(new_size, _count);
            InvalidateBindingSnapshotCache();
            _mem_size = sizeof(u32) * new_size;
            ++_content_revision;
        }
        ApplySync();
    }
//-----------------------------------------------------------------IndexBuffer---------------------------------------------------------------------
#pragma endregion

//-----------------------------------------------------------------ConstBuffer---------------------------------------------------------------------
//https://maraneshi.github.io/HLSL-ConstantBufferLayoutVisualizer/
#pragma region D3DConstantBuffer
    static u32 CalcConstantBufferByteSize(u32 byte_size)
    {
        return (byte_size + 255) & ~255;
    }

    D3DConstantBuffer::D3DConstantBuffer(u32 size)
    {
        if (size == 0u || size > UINT32_MAX - 255u) throw std::invalid_argument("Invalid constant buffer byte size");
        _requested_size = size;
        size = static_cast<u32>(AlignTo(size, 256));
        _alloc = GpuResourceManager::Get()->Allocate(size, D3D12_HEAP_TYPE_UPLOAD, 256u);
        if (_alloc._cpu_ptr == nullptr || _alloc._gpu_ptr == 0u) throw std::runtime_error("Constant buffer suballocation failed");
        _mem_size = size;
        _data = reinterpret_cast<u8 *>(_alloc._cpu_ptr);
        SetCreatedFence(0u);
    }
    D3DConstantBuffer::~D3DConstantBuffer()
    {
        _alloc.Reset();
    }
    void D3DConstantBuffer::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams& params)
    {
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        if (d3dcmd == nullptr)
            return;
        auto cmd = d3dcmd->NativeCmdList();
        if (!D3DCommandBuffer::IsRootViewAddressValid(_alloc._gpu_ptr))
        {
            LOG_ERROR("[DX12] D3DConstantBuffer::BindImpl rejected slot {} address {:#x} (compute={})",
                      params._slot, static_cast<u64>(_alloc._gpu_ptr), params._is_compute_pipeline);
            return;
        }
        d3dcmd->RetainConstantBufferSlice(_alloc.Lease());
        if (params._is_compute_pipeline)
            cmd->SetComputeRootConstantBufferView(params._slot, _alloc._gpu_ptr);
        else
            d3dcmd->SetGraphicsRootConstantBufferView(params._slot, _alloc._gpu_ptr);
    }
    void D3DConstantBuffer::Reset()
    {
        memset(_alloc._cpu_ptr, 0, _alloc._size);
    }
#pragma endregion
    //-----------------------------------------------------------------ConstBuffer---------------------------------------------------------------------

}// namespace Ailu
