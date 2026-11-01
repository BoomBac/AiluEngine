#include "RHI/DX12/D3DFormat.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DBufferFactory.h"
#include "Render/LegacyBuffer.h"
#include "Framework/Math/ALMath.hpp"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/dxhelper.h"
#include "Render/RenderConstants.h"
#include "Render/RenderingData.h"

#include "pch.h"
using namespace Ailu::Render;

namespace Ailu::RHI::DX12
{
    namespace
    {
        inline String DebugResourceName(const char* prefix, const String& name)
        {
            return name.empty() ? std::format("{}_unnamed", prefix) : std::format("{}_{}", prefix, name);
        }

        inline void NameAndLogResource(ID3D12Resource* resource, const String& name)
        {
            if (resource == nullptr)
                return;
            SetName(resource, ToWChar(name).c_str());
            //LOG_INFO("D3D12 resource created: name={}, ptr={}", name, static_cast<const void*>(resource));
        }

        inline bool IsUploadHeapResource(ID3D12Resource *resource)
        {
            if (resource == nullptr)
                return false;

            D3D12_HEAP_PROPERTIES heap_properties{};
            D3D12_HEAP_FLAGS heap_flags{};
            return SUCCEEDED(resource->GetHeapProperties(&heap_properties, &heap_flags)) &&
                   heap_properties.Type == D3D12_HEAP_TYPE_UPLOAD;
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
    D3DGPUBuffer::D3DGPUBuffer(Render::BufferDesc desc) : GPUBuffer(desc)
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

    static BufferCreationResult CreateOwnedBuffer(ID3D12Device *device, const RHI::BufferDesc &desc, D3DResource &resource)
    {
        ComPtr<ID3D12Resource> replacement;
        const auto result = CreateCommittedBuffer(device, desc, replacement.GetAddressOf());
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
        auto *device = static_cast<D3DContext &>(GraphicsContext::Get()).GetDevice();
        // Each recording owns its immutable version. Concurrent lists never replace the shared owner's base resource.
        D3DResource resource;
        CreateOwnedBuffer(device, _resource_desc, resource);
        const D3D12_RANGE no_read{0, 0};
        void *mapped = nullptr;
        ThrowIfFailed(resource->Map(0, &no_read, &mapped));
        memcpy(mapped, version._upload._cpu_ptr, version._size);
        const D3D12_RANGE written{0, version._size};
        resource->Unmap(0, &written);
        NameAndLogResource(resource.Get(), DebugResourceName("upload", _name));
        return resource;
    }
    D3DGPUBuffer::~D3DGPUBuffer()
    {
        D3DDescriptorMgr::Get().Free(std::move(_srv_alloc));
        D3DDescriptorMgr::Get().Free(std::move(_uav_alloc));
        ReleaseBindlessSrvIndex(_bindless_srv_index);
        ReleaseBindlessUavIndex(_bindless_uav_index);
    }
    void D3DGPUBuffer::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto d3d_conetxt = dynamic_cast<D3DContext *>(ctx);
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        const bool is_with_counter = (_desc._target & EGPUBufferTarget::kCounter) != 0;
        const bool is_structured = (_desc._target & EGPUBufferTarget::kStructured) != 0 || is_with_counter;
        auto p_device = d3d_conetxt->GetDevice();
        if (!is_structured && !(_desc._target & (EGPUBufferTarget::kRaw | EGPUBufferTarget::kRaytraceAS)) &&
            (_desc._is_create_srv || _desc._is_create_uav))
        {
            D3D12_FEATURE_DATA_FORMAT_SUPPORT support{ConvertToDXGIFormat(_desc._format)};
            ThrowIfFailed(p_device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support)));
            if (!(support.Support1 & D3D12_FORMAT_SUPPORT1_BUFFER) ||
                (_desc._is_create_srv && !(support.Support1 & D3D12_FORMAT_SUPPORT1_SHADER_LOAD)) ||
                (_desc._is_create_uav && !(support.Support1 & D3D12_FORMAT_SUPPORT1_TYPED_UNORDERED_ACCESS_VIEW)))
                throw std::invalid_argument("Typed buffer default views are unsupported by the device");
        }
        const auto creation = CreateOwnedBuffer(p_device, _resource_desc, _p_d3d_res);
        _mem_size = creation._allocated_size;
        NameAndLogResource(_p_d3d_res.Get(), DebugResourceName("buffer", _name));
        _gpu_ptr = _p_d3d_res->GetGPUVirtualAddress();
        if (_resource_desc._memory == RHI::EMemoryUsage::kCpuUpload)
        {
            if (_initial_data)
            {
                const D3D12_RANGE no_read{0, 0};
                ThrowIfFailed(_p_d3d_res->Map(0, &no_read, &_mapped_data));
                memcpy(_mapped_data, _initial_data, _initial_data_size);
                const D3D12_RANGE written{0, _initial_data_size};
                _p_d3d_res->Unmap(0, &written);
                _mapped_data = nullptr;
            }
        }
        else if (_resource_desc._memory == RHI::EMemoryUsage::kGpuOnly)
        {
            if (_initial_data) d3dcmd->UploadDataToBuffer(_initial_data, _initial_data_size, _p_d3d_res);
            if (_desc._is_random_write)
            {
                D3DDescriptorMgr::Get().Free(std::move(_uav_alloc));
                _uav_alloc = D3DDescriptorMgr::Get().AllocGPU(1u);
                if (is_with_counter)
                {
                    const RHI::BufferDesc counter_desc{sizeof(u32), RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopySource |
                        RHI::EBufferUsage::kCopyDestination | RHI::EBufferUsage::kIndirect, RHI::EMemoryUsage::kGpuOnly};
                    CreateOwnedBuffer(p_device, counter_desc, _counter_buffer);
                    NameAndLogResource(_counter_buffer.Get(), DebugResourceName("counter", _name));
                    _counter_buffer._subresource_count = 1u;
                    _counter_buffer.ResetStateId();
                    d3dcmd->UploadDataToBuffer(&_counter, sizeof(u32), _counter_buffer);
                    if (_desc._target & EGPUBufferTarget::kIndirectArguments)
                        d3dcmd->RequireState(_counter_buffer, EResourceState::kIndirectArgument);
                }
                if (_desc._is_create_uav)
                {
                    auto [cpu_handle, gpu_handle] = _uav_alloc.At(0);
                    D3D12_UNORDERED_ACCESS_VIEW_DESC uav_desc{};
                    uav_desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
                    uav_desc.Buffer.FirstElement = 0;
                    if (_desc._target & EGPUBufferTarget::kRaw)
                    {
                        uav_desc.Format = DXGI_FORMAT_R32_TYPELESS;
                        uav_desc.Buffer.NumElements = static_cast<UINT>(_resource_desc._size / sizeof(u32));
                        uav_desc.Buffer.StructureByteStride = 0u;
                        uav_desc.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
                        uav_desc.Buffer.CounterOffsetInBytes = 0u;
                    }
                    else
                    {
                        uav_desc.Format = is_structured ? DXGI_FORMAT_UNKNOWN : ConvertToDXGIFormat(_desc._format);
                        uav_desc.Buffer.NumElements = _desc._element_num;
                        uav_desc.Buffer.StructureByteStride = is_structured || is_with_counter ? _desc._element_size : 0u;
                        if (is_with_counter)
                            AL_ASSERT(uav_desc.Buffer.StructureByteStride > 0);
                    }
                    p_device->CreateUnorderedAccessView(_p_d3d_res.Get(), is_with_counter ? _counter_buffer.Get() : nullptr, &uav_desc, cpu_handle);
                    _uav_alloc.MarkWritten();
                    ReleaseBindlessUavIndex(_bindless_uav_index);
                    if (_resource_desc._size % sizeof(u32) == 0)
                        CreateBindlessBufferUav(p_device, _p_d3d_res.Get(), _resource_desc._size, _bindless_uav_index);
                }
            }
        }
        if (_desc._is_create_srv)
        {
            D3DDescriptorMgr::Get().Free(std::move(_srv_alloc));
            _srv_alloc = D3DDescriptorMgr::Get().AllocGPU(1u);
            auto [cpu_handle, gpu_handle] = _srv_alloc.At(0);
            D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
            srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            const bool is_raytracing_as = _desc._target & EGPUBufferTarget::kRaytraceAS;
            if (is_raytracing_as)
            {
                srv_desc.Format = DXGI_FORMAT_UNKNOWN;
                srv_desc.ViewDimension = D3D12_SRV_DIMENSION_RAYTRACING_ACCELERATION_STRUCTURE;
                srv_desc.RaytracingAccelerationStructure.Location = _p_d3d_res->GetGPUVirtualAddress();
            }
            else if (_desc._target & EGPUBufferTarget::kRaw)
            {
                srv_desc.Format = DXGI_FORMAT_R32_TYPELESS;
                srv_desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                srv_desc.Buffer.FirstElement = 0;
                srv_desc.Buffer.NumElements = static_cast<UINT>(_resource_desc._size / sizeof(u32));
                srv_desc.Buffer.StructureByteStride = 0u;
                srv_desc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;
            }
            else
            {
                srv_desc.Format = is_structured ? DXGI_FORMAT_UNKNOWN : ConvertToDXGIFormat(_desc._format);
                srv_desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
                srv_desc.Buffer.FirstElement = 0;
                srv_desc.Buffer.NumElements = _desc._element_num;
                srv_desc.Buffer.StructureByteStride = is_structured || is_with_counter ? _desc._element_size : 0u;
                if (is_with_counter)
                    AL_ASSERT(srv_desc.Buffer.StructureByteStride > 0);
            }
            p_device->CreateShaderResourceView(is_raytracing_as? nullptr : _p_d3d_res.Get(), &srv_desc, cpu_handle);
            _srv_alloc.MarkWritten();

            if (!is_raytracing_as)
            {
                ReleaseBindlessSrvIndex(_bindless_srv_index);
                if (_resource_desc._size % sizeof(u32) == 0)
                    CreateBindlessBufferSrv(p_device, _p_d3d_res.Get(), _resource_desc._size, _bindless_srv_index);
            }
        }
        if (_initial_data != nullptr && _resource_desc._memory != RHI::EMemoryUsage::kCpuUpload)
        {
            AL_FREE(_initial_data);
            _initial_data = nullptr;
            _initial_data_size = 0u;
        }
    }
    void D3DGPUBuffer::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams& params)
    {
        if ((params._is_random_access && !_desc._is_create_uav) || (!params._is_random_access && !_desc._is_create_srv))
            throw std::invalid_argument("Buffer binding requires an explicit compatible default view");
        GpuResource::BindImpl(rhi_cmd, params);
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        RequireState(rhi_cmd, params._is_random_access ? EResourceState::kUnorderedAccess :
                                                          EResourceState::kAllShaderResource);
        GPUVisibleDescriptorAllocation *alloc = params._is_random_access ? &_uav_alloc : &_srv_alloc;
        auto [ch, gh] = alloc->At(0);
        if (params._is_compute_pipeline)
            alloc->CommitDescriptorsForDispatch(d3dcmd, params._slot);
        else
            alloc->CommitDescriptorsForDraw(d3dcmd, params._slot);
    }
    void D3DGPUBuffer::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        if (d3dcmd == nullptr)
            return;
        if (!d3dcmd->HasBufferVersion(this)) d3dcmd->EnsureBufferVersion(this, _current_data_version);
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
        _name = name;
        if (_p_d3d_res)
            _p_d3d_res->SetName(ToWChar(name).c_str());
        if (_counter_buffer)
            _counter_buffer->SetName(ToWChar(std::format("{}_counter",_name)).c_str());
    }
    void D3DGPUBuffer::GetCounter(std::function<void(u32)> callback)
    {
        if (!_is_ready_for_rendering || !_counter_buffer || !callback)
            return;
        static_cast<D3DContext &>(GraphicsContext::Get()).ReadBackAsync(_counter_buffer, 4u, [=](const u8* data){
            callback(*reinterpret_cast<const u32*>(data));
        });
    }
    void D3DGPUBuffer::SetCounter(u32 counter)
    {
        GPUBuffer::SetCounter(counter);
        if (!_is_ready_for_rendering) return;
        if (!_counter_buffer) throw std::invalid_argument("Buffer has no counter");
        auto cmd = RHICommandBufferPool::Get();
        auto d3dcmd = static_cast<D3DCommandBuffer *>(cmd.get());
        d3dcmd->UploadDataToBuffer(&_counter, sizeof(u32), _counter_buffer);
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
    }
    D3DVertexBuffer::~D3DVertexBuffer()
    {
        for (auto& bindless_srv_index : _bindless_srv_indices)
            ReleaseBindlessSrvIndex(bindless_srv_index);
    }
    void D3DVertexBuffer::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        auto *d3d_cmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        if (d3d_cmd == nullptr)
            return;
        // GPU stream versions are selected per recording; never publish a command-local native allocation into shared view storage.
        for (u32 stream = 0u; stream < _vertex_buffers.size(); ++stream)
        {
            if (auto *gpu_stream = GetGpuStream(static_cast<u8>(stream)); gpu_stream != nullptr)
            {
                auto *d3d_stream = static_cast<D3DGPUBuffer *>(gpu_stream);
                d3d_stream->RequireState(rhi_cmd, state, sub_res);
                continue;
            }
            if (_vertex_buffers[stream])
            {
                if (!IsUploadHeapResource(_vertex_buffers[stream].Get())) d3d_cmd->RequireState(_vertex_buffers[stream], state, sub_res);
                else d3d_cmd->RetainResource(_vertex_buffers[stream].Get());
            }
        }
    }

    void D3DVertexBuffer::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams &params)
    {
        auto *d3d_cmd = static_cast<D3DCommandBuffer *>(rhi_cmd);
        RequireState(rhi_cmd, EResourceState::kVertexAndConstantBuffer);

        const auto &layout = *params._params._vb_binder._layout;
        const auto &resolved = ResolveLayout(layout);
        const auto resolve_view = [&](u8 stream)
        {
            auto view = _buffer_views[stream];
            if (auto *gpu_stream = static_cast<D3DGPUBuffer *>(GetGpuStream(stream)))
            {
                view.BufferLocation = gpu_stream->GetGPUVirtualAddress(d3d_cmd);
                view.StrideInBytes = _buffer_layout.GetStride(stream);
                view.SizeInBytes = static_cast<u32>(_stream_data[stream]._size);
            }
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
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto d3d_ctx = dynamic_cast<D3DContext *>(ctx);
        auto d3d_dev = d3d_ctx->GetDevice();
        for (u16 i = 0; i < _stream_data.size(); i++)
        {
            if (auto *gpu_stream = GetGpuStream(static_cast<u8>(i)); gpu_stream != nullptr)
            {
                auto *d3d_gpu_stream = dynamic_cast<D3DGPUBuffer *>(gpu_stream);
                AL_ASSERT(d3d_gpu_stream != nullptr);
                _vertex_buffers[i] = d3d_gpu_stream->Resource();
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
                CreateOwnedBuffer(d3d_dev, physical, _vertex_buffers[stream_index]);
                static_cast<D3DCommandBuffer *>(rhi_cmd)->UploadDataToBuffer(_stream_data[i]._data, _stream_data[i]._size, _vertex_buffers[stream_index]);
            }
            else
            {
                const u8 *initial_data = _stream_data[stream_index]._data;
                const auto previous_resource = _vertex_buffers[stream_index];
                const RHI::BufferDesc physical{_stream_data[i]._size, usage, RHI::EMemoryUsage::kCpuUpload};
                CreateOwnedBuffer(d3d_dev, physical, _vertex_buffers[stream_index]);
                const D3D12_RANGE no_read{0, 0};
                u8 *mapped = nullptr;
                ThrowIfFailed(_vertex_buffers[stream_index]->Map(0, &no_read, reinterpret_cast<void **>(&mapped)));
                if (initial_data) memcpy(mapped, initial_data, _stream_data[i]._size);
                _stream_data[stream_index]._data = mapped;
            }
            NameAndLogResource(_vertex_buffers[stream_index].Get(), std::format("vb_{}_{}", _name, stream_index));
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
    }

    void D3DVertexBuffer::Name(const String &name)
    {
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

    void D3DIndexBuffer::UploadImpl(GraphicsContext *ctx, RHICommandBuffer *rhi_cmd, UploadParams *params)
    {
        GpuResource::UploadImpl(ctx, rhi_cmd, params);
        auto d3d_conetxt = dynamic_cast<D3DContext *>(ctx);
        const u8 *initial_data = _data;
        const auto previous_resource = _index_buf;
        const auto usage = RHI::EBufferUsage::kIndex | RHI::EBufferUsage::kCopySource |
            (_bindless_srv_enabled ? RHI::EBufferUsage::kShaderResource : RHI::EBufferUsage::kNone);
        const RHI::BufferDesc physical{_mem_size, _is_dynamic ? usage : usage | RHI::EBufferUsage::kCopyDestination,
            _is_dynamic ? RHI::EMemoryUsage::kCpuUpload : RHI::EMemoryUsage::kGpuOnly};
        CreateOwnedBuffer(d3d_conetxt->GetDevice(), physical, _index_buf);
        NameAndLogResource(_index_buf.Get(), DebugResourceName("ib", _name));
        if (_is_dynamic)
        {
            const D3D12_RANGE no_read{0, 0};
            ThrowIfFailed(_index_buf->Map(0, &no_read, reinterpret_cast<void **>(&_data)));
            if (initial_data) memcpy(_data, initial_data, _resize_data.empty() ? _mem_size : _resize_data.size());
            _resize_data.clear();
        }
        else if (initial_data)
            static_cast<D3DCommandBuffer *>(rhi_cmd)->UploadDataToBuffer(const_cast<u8 *>(initial_data), _mem_size, _index_buf);

        // Initialize the vertex buffer view.
        _index_buf_view.BufferLocation = _index_buf->GetGPUVirtualAddress();
        _index_buf_view.Format = DXGI_FORMAT_R32_UINT;
        _index_buf_view.SizeInBytes = static_cast<u32>(_mem_size);

        if (_bindless_srv_enabled)
        {
            ReleaseBindlessSrvIndex(_bindless_srv_index);
            CreateBindlessBufferSrv(d3d_conetxt->GetDevice(), _index_buf.Get(), _mem_size, _bindless_srv_index);
        }
        ++_view_version;
    }
    void D3DIndexBuffer::BindImpl(RHICommandBuffer *rhi_cmd, const BindParams& params)
    {
        GpuResource::BindImpl(rhi_cmd, params);
        auto d3dcmd = dynamic_cast<D3DCommandBuffer *>(rhi_cmd);
        RequireState(rhi_cmd, EResourceState::kIndexBuffer);
        d3dcmd->SetIndexBuffer(_index_buf_view);
    }

    void D3DIndexBuffer::RequireState(RHICommandBuffer *rhi_cmd, EResourceState state, u32 sub_res)
    {
        if (!_index_buf) return;
        auto *command = static_cast<D3DCommandBuffer *>(rhi_cmd);
        if (IsUploadHeapResource(_index_buf.Get())) command->RetainResource(_index_buf.Get());
        else command->RequireState(_index_buf, state, sub_res);
    }

    void D3DIndexBuffer::Name(const String &name)
    {
        if (_index_buf)
            _index_buf->SetName(ToWChar(std::format("ib_{}", name).c_str()).c_str());
    }

    void D3DIndexBuffer::Resize(u32 new_size)
    {
        if (_capacity == new_size || !_is_dynamic)
            return;
        if (new_size == 0 || new_size > UINT32_MAX / sizeof(u32)) throw std::invalid_argument("Invalid index buffer capacity");
        const u64 retained_bytes = (std::min)(_mem_size, static_cast<u64>(new_size) * sizeof(u32));
        Vector<u8> initial_data(static_cast<size_t>(new_size) * sizeof(u32));
        if (_data) memcpy(initial_data.data(), _data, retained_bytes);
        _resize_data = std::move(initial_data);
        _data = _resize_data.data();
        _capacity = new_size;
        _count = std::min<u32>(new_size, _count);
        _mem_size = sizeof(u32) * new_size;
        Apply();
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
        _alloc = GpuResourceManager::Get()->Allocate(size);
        if (_alloc._cpu_ptr == nullptr || _alloc._gpu_ptr == 0u) throw std::runtime_error("Constant buffer suballocation failed");
        _mem_size = size;
        _data = reinterpret_cast<u8 *>(_alloc._cpu_ptr);
        _is_ready_for_rendering = true;
    }
    D3DConstantBuffer::~D3DConstantBuffer()
    {
        GpuResourceManager::Get()->Free(std::move(_alloc));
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
