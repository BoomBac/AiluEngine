#include "RHI/DX12/D3DTextureFactory.h"
#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/D3DDebugMessageCapture.h"
#include "RHI/DX12/D3DTextureView.h"
#include "RHI/DX12/D3DBufferView.h"
#include "RHI/DX12/D3DDeviceCaps.h"
#include <Windows.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace Ailu::RHI;
using namespace Ailu::RHI::DX12;

namespace
{
    void CheckHr(HRESULT result)
    {
        if (FAILED(result)) throw std::runtime_error("DX12 operation failed: " + std::to_string(static_cast<unsigned long>(result)));
    }

    struct Results
    {
        unsigned _checks = 0, _failures = 0, _gpu_cases = 0;
        std::ofstream _tests;
        void Expect(bool condition, const std::string &name)
        {
            ++_checks;
            if (!condition) ++_failures;
            _tests << (condition ? "PASS " : "FAIL ") << name << '\n' << std::flush;
            if (!condition) std::cerr << "FAIL " << name << '\n';
        }
    };

    struct DebugLog
    {
        std::atomic<unsigned> _errors = 0;
        std::mutex _mutex;
        std::ofstream _stream;
        static void CALLBACK Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id,
                                     LPCSTR description, void *context)
        {
            auto &log = *static_cast<DebugLog *>(context);
            if (severity == D3D12_MESSAGE_SEVERITY_ERROR || severity == D3D12_MESSAGE_SEVERITY_CORRUPTION) ++log._errors;
            std::lock_guard lock(log._mutex);
            log._stream << static_cast<unsigned>(severity) << ' ' << static_cast<unsigned>(id) << ' ' << description << '\n';
        }
    };

    struct GpuFixture
    {
        ID3D12Device *_device;
        ComPtr<ID3D12CommandQueue> _queue;
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _list;
        ComPtr<ID3D12Fence> _fence;
        UINT64 _fence_value = 0;
        explicit GpuFixture(ID3D12Device *device) : _device(device)
        {
            D3D12_COMMAND_QUEUE_DESC queue{};
            queue.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            CheckHr(device->CreateCommandQueue(&queue, IID_PPV_ARGS(&_queue)));
            CheckHr(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&_allocator)));
            CheckHr(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, _allocator.Get(), nullptr, IID_PPV_ARGS(&_list)));
            CheckHr(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_fence)));
        }
        void Complete()
        {
            CheckHr(_list->Close());
            ID3D12CommandList *lists[] = {_list.Get()};
            _queue->ExecuteCommandLists(1, lists);
            CheckHr(_queue->Signal(_fence.Get(), ++_fence_value));
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (event == nullptr) throw std::runtime_error("Fence event creation failed");
            const auto result = _fence->SetEventOnCompletion(_fence_value, event);
            const auto waited = SUCCEEDED(result) ? WaitForSingleObject(event, 60000) : WAIT_FAILED;
            CloseHandle(event);
            if (FAILED(result) || waited != WAIT_OBJECT_0) throw std::runtime_error("GPU fence wait failed");
            CheckHr(_device->GetDeviceRemovedReason());
            CheckHr(_allocator->Reset());
            CheckHr(_list->Reset(_allocator.Get(), nullptr));
        }
        void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            if (before == after) return;
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
            _list->ResourceBarrier(1, &barrier);
        }
        ComPtr<ID3D12Resource> Buffer(UINT64 size, EMemoryUsage memory, EBufferUsage usage)
        {
            ComPtr<ID3D12Resource> resource;
            const auto created = CreateCommittedBuffer(_device, {size, usage, memory}, resource.GetAddressOf());
            if (!created) throw std::runtime_error(created._error ? created._error : "buffer creation failed");
            return resource;
        }
        ComPtr<ID3D12Resource> Texture(const TextureDesc &desc, D3D12_RESOURCE_STATES state)
        {
            ComPtr<ID3D12Resource> resource;
            const auto created = CreateCommittedTexture(_device, desc, state, nullptr, resource.GetAddressOf());
            if (!created) throw std::runtime_error(created._error ? created._error : "texture creation failed");
            return resource;
        }
    };

    void Write(ID3D12Resource *resource, const void *source, std::size_t size)
    {
        void *mapped = nullptr;
        const D3D12_RANGE no_read{};
        CheckHr(resource->Map(0, &no_read, &mapped));
        std::memcpy(mapped, source, size);
        const D3D12_RANGE written{0, size};
        resource->Unmap(0, &written);
    }

    std::vector<unsigned> Read(ID3D12Resource *resource, std::size_t count)
    {
        std::vector<unsigned> values(count);
        void *mapped = nullptr;
        const D3D12_RANGE range{0, count * sizeof(unsigned)}, no_write{};
        CheckHr(resource->Map(0, &range, &mapped));
        std::memcpy(values.data(), mapped, range.End);
        resource->Unmap(0, &no_write);
        return values;
    }

    struct Shader
    {
        ComPtr<ID3D12RootSignature> _root;
        ComPtr<ID3D12PipelineState> _pipeline;
        Shader(ID3D12Device *device, const char *source, D3D12_DESCRIPTOR_RANGE_TYPE input = D3D12_DESCRIPTOR_RANGE_TYPE_SRV)
        {
            const D3D12_DESCRIPTOR_RANGE range{input, 1, 0, 0, 0};
            D3D12_ROOT_PARAMETER parameters[2]{};
            parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            parameters[0].DescriptorTable = {1, &range};
            parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            parameters[1].Descriptor.ShaderRegister = input == D3D12_DESCRIPTOR_RANGE_TYPE_UAV ? 1 : 0;
            D3D12_STATIC_SAMPLER_DESC sampler{};
            sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
            sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
            sampler.MaxAnisotropy = 1;
            sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            sampler.MaxLOD = D3D12_FLOAT32_MAX;
            const D3D12_ROOT_SIGNATURE_DESC root_desc{2, parameters, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
            ComPtr<ID3DBlob> serialized, errors, bytecode;
            CheckHr(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors));
            CheckHr(device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&_root)));
            const auto compiled = D3DCompile(source, std::strlen(source), "RhiViewIndependentOracle", nullptr, nullptr, "main", "cs_5_1",
                                             D3DCOMPILE_ENABLE_STRICTNESS, 0, &bytecode, &errors);
            if (FAILED(compiled)) throw std::runtime_error(errors ? static_cast<const char *>(errors->GetBufferPointer()) : "shader compile failed");
            D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
            pipeline.pRootSignature = _root.Get();
            pipeline.CS = {bytecode->GetBufferPointer(), bytecode->GetBufferSize()};
            CheckHr(device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&_pipeline)));
        }
    };

    struct Descriptors
    {
        ComPtr<ID3D12DescriptorHeap> _heap;
        UINT _increment = 0;
        Descriptors(ID3D12Device *device, UINT count, D3D12_DESCRIPTOR_HEAP_TYPE type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV)
        {
            D3D12_DESCRIPTOR_HEAP_DESC desc{type, count,
                type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
            CheckHr(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&_heap)));
            _increment = device->GetDescriptorHandleIncrementSize(type);
        }
        D3D12_CPU_DESCRIPTOR_HANDLE Cpu(UINT index = 0) const { return {_heap->GetCPUDescriptorHandleForHeapStart().ptr + index * _increment}; }
        D3D12_GPU_DESCRIPTOR_HANDLE Gpu(UINT index = 0) const { return {_heap->GetGPUDescriptorHandleForHeapStart().ptr + index * _increment}; }
    };

    void Dispatch(GpuFixture &gpu, const Shader &shader, const Descriptors &descriptors, ID3D12Resource *output, UINT index = 0)
    {
        ID3D12DescriptorHeap *heaps[] = {descriptors._heap.Get()};
        gpu._list->SetDescriptorHeaps(1, heaps);
        gpu._list->SetComputeRootSignature(shader._root.Get());
        gpu._list->SetPipelineState(shader._pipeline.Get());
        gpu._list->SetComputeRootDescriptorTable(0, descriptors.Gpu(index));
        gpu._list->SetComputeRootUnorderedAccessView(1, output->GetGPUVirtualAddress());
        gpu._list->Dispatch(1, 1, 1);
    }

    void ExpectOutput(GpuFixture &gpu, ID3D12Resource *output, const std::vector<unsigned> &expected, Results &results, const std::string &name)
    {
        auto readback = gpu.Buffer(expected.size() * 4, EMemoryUsage::kCpuReadback, EBufferUsage::kCopyDestination);
        gpu.Transition(output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu._list->CopyBufferRegion(readback.Get(), 0, output, 0, expected.size() * 4);
        gpu.Complete();
        const auto actual = Read(readback.Get(), expected.size());
        for (std::size_t index = 0; index < expected.size(); ++index)
            results.Expect(actual[index] == expected[index], name + " word " + std::to_string(index) + " actual=" + std::to_string(actual[index]));
        ++results._gpu_cases;
    }

    NativeTextureViewDesc TextureView(ID3D12Device *device, const TextureDesc &resource, const TextureViewDesc &view)
    {
        NativeTextureViewDesc native;
        if (const auto error = BuildTextureViewDesc(device, view, resource, native)) throw std::runtime_error(error);
        return native;
    }

    BufferViewNativeDesc BufferView(ID3D12Device *device, const BufferDesc &resource, ID3D12Resource *allocation, const BufferViewDesc &view,
                                    const BufferDesc *counter_desc = nullptr, ID3D12Resource *counter = nullptr)
    {
        BufferViewNativeDesc native;
        if (const auto error = BuildBufferViewDesc(device, view, resource, allocation, native, counter_desc, counter)) throw std::runtime_error(error);
        return native;
    }

    void TestNativeMappings(GpuFixture &gpu, Results &results)
    {
        TextureDesc resource;
        resource._extent = {16, 16, 1};
        resource._array_layers = 18;
        resource._mip_levels = 5;
        resource._cube_compatible = true;
        auto view = DefaultTextureViewDesc(resource);
        view._range = {EFormatAspect::kColor, 1, 3, 6, 12};
        auto native = TextureView(gpu._device, resource, view);
        results.Expect(native._srv.ViewDimension == D3D12_SRV_DIMENSION_TEXTURECUBEARRAY && native._srv.TextureCubeArray.First2DArrayFace == 6 &&
            native._srv.TextureCubeArray.NumCubes == 2 && native._srv.TextureCubeArray.MostDetailedMip == 1 && native._srv.TextureCubeArray.MipLevels == 3,
            "VIEW-01/02 native cube array mip/face windows");
        view._dimension = ETextureViewDimension::k2DArray;
        view._range = {EFormatAspect::kColor, 2, 2, 5, 7};
        native = TextureView(gpu._device, resource, view);
        results.Expect(native._srv.ViewDimension == D3D12_SRV_DIMENSION_TEXTURE2DARRAY && native._srv.Texture2DArray.FirstArraySlice == 5 &&
            native._srv.Texture2DArray.ArraySize == 7 && native._srv.Texture2DArray.MostDetailedMip == 2 && native._srv.Texture2DArray.MipLevels == 2,
            "VIEW-01/02 native array exact ranges");

        for (const auto format : {EPixelFormat::kD16Unorm, EPixelFormat::kD24UnormS8Uint, EPixelFormat::kD32Float, EPixelFormat::kD32FloatS8Uint})
        {
            resource = {};
            resource._format = format;
            resource._usage = ETextureUsage::kSampled | ETextureUsage::kDepthStencilAttachment;
            view = DefaultTextureViewDesc(resource);
            native = TextureView(gpu._device, resource, view);
            const auto expected = format == EPixelFormat::kD16Unorm ? DXGI_FORMAT_R16_UNORM :
                format == EPixelFormat::kD24UnormS8Uint ? DXGI_FORMAT_R24_UNORM_X8_TYPELESS :
                format == EPixelFormat::kD32Float ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32_FLOAT_X8X24_TYPELESS;
            results.Expect(native._srv.Format == expected && native._srv.Texture2D.PlaneSlice == 0, "VIEW-03 explicit native depth plane mapping");
            if (HasAnyFlags(GetFormatInfo(format)._aspects, EFormatAspect::kStencil))
            {
                view._range._aspect = EFormatAspect::kStencil;
                native = TextureView(gpu._device, resource, view);
                results.Expect(native._srv.Format == (format == EPixelFormat::kD24UnormS8Uint ? DXGI_FORMAT_X24_TYPELESS_G8_UINT :
                    DXGI_FORMAT_X32_TYPELESS_G8X24_UINT) && native._srv.Texture2D.PlaneSlice == 1, "VIEW-03 explicit native stencil plane mapping");
            }
            view = DefaultTextureViewDesc(resource, EViewType::kDepthStencil);
            native = TextureView(gpu._device, resource, view);
            const auto dsv = format == EPixelFormat::kD16Unorm ? DXGI_FORMAT_D16_UNORM : format == EPixelFormat::kD24UnormS8Uint ?
                DXGI_FORMAT_D24_UNORM_S8_UINT : format == EPixelFormat::kD32Float ? DXGI_FORMAT_D32_FLOAT : DXGI_FORMAT_D32_FLOAT_S8X24_UINT;
            results.Expect(native._dsv.Format == dsv && native._dsv.ViewDimension == D3D12_DSV_DIMENSION_TEXTURE2D, "VIEW-03 typed DSV distinct from SRV");
            results.Expect(native._dsv.Flags == D3D12_DSV_FLAG_NONE, "Writable DSV retains default flags");
            view._read_only_depth_stencil = true;
            native = TextureView(gpu._device, resource, view);
            const auto flags = HasAnyFlags(GetFormatInfo(format)._aspects, EFormatAspect::kStencil) ?
                D3D12_DSV_FLAG_READ_ONLY_DEPTH | D3D12_DSV_FLAG_READ_ONLY_STENCIL : D3D12_DSV_FLAG_READ_ONLY_DEPTH;
            results.Expect(native._dsv.Flags == flags && native._dsv.Format == dsv, "Read-only DSV uses explicit native flags");
        }
        resource = {};
        resource._format = EPixelFormat::kRGBA8Unorm;
        resource._allow_view_reinterpretation = true;
        view = DefaultTextureViewDesc(resource);
        view._format = EPixelFormat::kRGBA8UnormSrgb;
        native = TextureView(gpu._device, resource, view);
        results.Expect(native._srv.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, "VIEW-06 explicit mutable sRGB mapping");
        resource._allow_view_reinterpretation = false;
        results.Expect(BuildTextureViewDesc(gpu._device, view, resource, native) && native._srv.Format == DXGI_FORMAT_UNKNOWN,
            "VIEW-06 missing mutable permission rejects and clears output");
        resource = {};
        view = DefaultTextureViewDesc(resource);
        results.Expect(BuildTextureViewDesc(nullptr, view, resource, native) && native._srv.ViewDimension == D3D12_SRV_DIMENSION_UNKNOWN,
            "VIEW-01 null device rejects and clears output");
        resource = {};
        resource._dimension = ETextureDimension::k3D;
        resource._extent = {16, 8, 8};
        resource._mip_levels = 5;
        resource._usage = ETextureUsage::kColorAttachment;
        view = DefaultTextureViewDesc(resource, EViewType::kColorAttachment);
        view._range._base_mip = 1;
        view._first_w_slice = 1;
        view._w_slice_count = 2;
        native = TextureView(gpu._device, resource, view);
        results.Expect(native._rtv.ViewDimension == D3D12_RTV_DIMENSION_TEXTURE3D && native._rtv.Texture3D.MipSlice == 1 &&
            native._rtv.Texture3D.FirstWSlice == 1 && native._rtv.Texture3D.WSize == 2, "VIEW-04 native RTV exact W slice window");

        const BufferDesc buffer_desc{513, EBufferUsage::kUniform, EMemoryUsage::kCpuUpload};
        auto buffer = gpu.Buffer(513, buffer_desc._memory, buffer_desc._usage);
        auto bv = DefaultBufferViewDesc(buffer_desc, EBufferViewType::kConstant);
        bv._offset = 256;
        bv._size = 257;
        auto bn = BufferView(gpu._device, buffer_desc, buffer.Get(), bv);
        results.Expect(bn._cbv.BufferLocation == buffer->GetGPUVirtualAddress() + 256 && bn._cbv.SizeInBytes == 512,
            "VIEW-08 CBV address and tail padding map explicitly");
        bv._offset = 4;
        results.Expect(BuildBufferViewDesc(gpu._device, bv, buffer_desc, buffer.Get(), bn) && bn._cbv.SizeInBytes == 0,
            "VIEW-08 unaligned CBV rejects before native creation");

        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter> warp_adapter;
        ComPtr<ID3D12Device> foreign_device;
        CheckHr(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
        CheckHr(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp_adapter)));
        CheckHr(D3D12CreateDevice(warp_adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&foreign_device)));
        DeviceCaps warp_caps;
        CheckHr(QueryD3D12DeviceCapabilities(foreign_device.Get(), warp_caps));
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 warp_options{};
        CheckHr(foreign_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &warp_options, sizeof(warp_options)));
        const bool warp_rt = warp_options.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
        results._tests << "WARP raytracing_tier=" << warp_options.RaytracingTier << " as=" << warp_caps._supports_acceleration_structure
                       << " pipeline=" << warp_caps._supports_ray_tracing_pipeline << " inline=" << warp_caps._supports_inline_ray_tracing << '\n';
        results.Expect(warp_caps._supports_acceleration_structure == warp_rt && warp_caps._supports_ray_tracing_pipeline == warp_rt &&
            warp_caps._supports_inline_ray_tracing == (warp_options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1),
            "BND-08 software adapter capabilities match its actual native DXR query without assuming lack of support");
        ComPtr<ID3D12Resource> unsupported_as;
        const auto as_created = CreateCommittedBuffer(foreign_device.Get(), {256, EBufferUsage::kAccelerationStructure, EMemoryUsage::kGpuOnly},
                                                       unsupported_as.GetAddressOf());
        results.Expect(warp_rt ? static_cast<bool>(as_created) && unsupported_as != nullptr :
            !as_created && as_created._error != nullptr && !unsupported_as,
            "BND-08 software adapter AS allocation follows queried support, with explicit rejection when unsupported");
        ComPtr<ID3D12Resource> foreign_buffer;
        const auto foreign_created = CreateCommittedBuffer(foreign_device.Get(), buffer_desc, foreign_buffer.GetAddressOf());
        if (!foreign_created) throw std::runtime_error(foreign_created._error);
        bv = DefaultBufferViewDesc(buffer_desc, EBufferViewType::kConstant);
        const auto *foreign_error = BuildBufferViewDesc(gpu._device, bv, buffer_desc, foreign_buffer.Get(), bn);
        results.Expect(foreign_error && std::string(foreign_error) == "Buffer view resource belongs to another device" && bn._cbv.SizeInBytes == 0,
            "VIEW-11 resource from a real second device rejects before descriptor creation");
        const BufferDesc storage_desc{8192, EBufferUsage::kStorage, EMemoryUsage::kGpuOnly};
        auto storage = gpu.Buffer(storage_desc._size, storage_desc._memory, storage_desc._usage);
        ComPtr<ID3D12Resource> foreign_counter;
        const auto counter_created = CreateCommittedBuffer(foreign_device.Get(), storage_desc, foreign_counter.GetAddressOf());
        if (!counter_created) throw std::runtime_error(counter_created._error);
        auto storage_view = DefaultBufferViewDesc(storage_desc, EBufferViewType::kStorage, EBufferViewMode::kStructured);
        storage_view._stride = 4;
        storage_view._counter = {3, 7, 4096};
        foreign_error = BuildBufferViewDesc(gpu._device, storage_view, storage_desc, storage.Get(), bn, &storage_desc, foreign_counter.Get());
        results.Expect(foreign_error && std::string(foreign_error) == "Counter resource belongs to another device" &&
            bn._uav.ViewDimension == D3D12_UAV_DIMENSION_UNKNOWN, "VIEW-11 counter from a real second device rejects before descriptor creation");
    }

    ComPtr<ID3D12Resource> UploadTexture(GpuFixture &gpu, ID3D12Resource *texture, unsigned subresources)
    {
        const auto native = texture->GetDesc();
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(subresources);
        std::vector<UINT> rows(subresources);
        std::vector<UINT64> row_sizes(subresources);
        UINT64 size;
        gpu._device->GetCopyableFootprints(&native, 0, subresources, 0, footprints.data(), rows.data(), row_sizes.data(), &size);
        auto upload = gpu.Buffer(size, EMemoryUsage::kCpuUpload, EBufferUsage::kCopySource);
        void *mapped = nullptr;
        const D3D12_RANGE no_read{};
        CheckHr(upload->Map(0, &no_read, &mapped));
        std::memset(mapped, 0, static_cast<std::size_t>(size));
        for (UINT index = 0; index < subresources; ++index)
        {
            const auto &fp = footprints[index];
            for (UINT z = 0; z < fp.Footprint.Depth; ++z)
                for (UINT y = 0; y < rows[index]; ++y)
                {
                    auto *row = reinterpret_cast<unsigned *>(static_cast<unsigned char *>(mapped) + fp.Offset +
                        (z * rows[index] + y) * fp.Footprint.RowPitch);
                    for (UINT64 x = 0; x < row_sizes[index] / 4; ++x) row[x] = index * 1000 + z * 100 + 11;
                }
            D3D12_TEXTURE_COPY_LOCATION source{}, target{};
            source.pResource = upload.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = fp;
            target.pResource = texture;
            target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            target.SubresourceIndex = index;
            gpu._list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
        }
        upload->Unmap(0, nullptr);
        gpu.Transition(texture, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        return upload;
    }

    void TestTextureSampling(GpuFixture &gpu, Results &results)
    {
        Descriptors descriptors(gpu._device, 8);
        TextureDesc resource;
        resource._format = EPixelFormat::kR32Uint;
        resource._extent = {8, 8, 1};
        resource._mip_levels = 4;
        resource._usage = ETextureUsage::kSampled | ETextureUsage::kCopyDestination;
        auto texture = gpu.Texture(resource, D3D12_RESOURCE_STATE_COPY_DEST);
        auto upload = UploadTexture(gpu, texture.Get(), 4);
        auto view = DefaultTextureViewDesc(resource);
        view._range._base_mip = 1;
        view._range._mip_count = 2;
        auto native = TextureView(gpu._device, resource, view);
        gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu());
        Shader mip_shader(gpu._device,
            "Texture2D<uint> src:register(t0); RWStructuredBuffer<uint> dst:register(u0); [numthreads(1,1,1)] void main(){"
            "uint w,h,n;src.GetDimensions(0,w,h,n);dst[0]=w;dst[1]=h;dst[2]=n;dst[3]=src.Load(int3(0,0,0));dst[4]=src.Load(int3(0,0,1));}");
        auto output = gpu.Buffer(20, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
        gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch(gpu, mip_shader, descriptors, output.Get());
        ExpectOutput(gpu, output.Get(), {4, 4, 2, 1011, 2011}, results, "VIEW-01 restricted mip view independent GPU dimensions/content");

        resource._array_layers = 12;
        resource._cube_compatible = true;
        texture = gpu.Texture(resource, D3D12_RESOURCE_STATE_COPY_DEST);
        upload = UploadTexture(gpu, texture.Get(), 48);
        view = DefaultTextureViewDesc(resource);
        view._dimension = ETextureViewDimension::k2DArray;
        view._range = {EFormatAspect::kColor, 1, 2, 5, 3};
        native = TextureView(gpu._device, resource, view);
        gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu());
        Shader array_shader(gpu._device,
            "Texture2DArray<uint> src:register(t0); RWStructuredBuffer<uint> dst:register(u0); [numthreads(1,1,1)] void main(){"
            "uint w,h,a,n;src.GetDimensions(0,w,h,a,n);dst[0]=w;dst[1]=a;dst[2]=n;"
            "dst[3]=src.Load(int4(0,0,0,0));dst[4]=src.Load(int4(0,0,2,1));}");
        output = gpu.Buffer(20, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
        gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch(gpu, array_shader, descriptors, output.Get());
        ExpectOutput(gpu, output.Get(), {4, 3, 2, 21011, 30011}, results, "VIEW-02 selected face/layer offset and relative mip on GPU");

        resource._format = EPixelFormat::kR32Float;
        // Each face is constant, so cube direction selects a face independently of sampler footprint and edge precision.
        auto cube_texture = gpu.Texture(resource, D3D12_RESOURCE_STATE_COPY_DEST);
        const auto cube_native = cube_texture->GetDesc();
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> fp(48);
        UINT64 total = 0;
        gpu._device->GetCopyableFootprints(&cube_native, 0, 48, 0, fp.data(), nullptr, nullptr, &total);
        auto cube_upload = gpu.Buffer(total, EMemoryUsage::kCpuUpload, EBufferUsage::kCopySource);
        void *mapped = nullptr;
        const D3D12_RANGE no_read{};
        CheckHr(cube_upload->Map(0, &no_read, &mapped));
        for (unsigned sub = 0; sub < 48; ++sub)
        {
            for (unsigned y = 0; y < fp[sub].Footprint.Height; ++y)
            {
                auto *row = reinterpret_cast<float *>(static_cast<unsigned char *>(mapped) + fp[sub].Offset + y * fp[sub].Footprint.RowPitch);
                for (unsigned x = 0; x < fp[sub].Footprint.Width; ++x) row[x] = static_cast<float>(sub + 1);
            }
            D3D12_TEXTURE_COPY_LOCATION source{}, target{};
            source.pResource = cube_upload.Get(); source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; source.PlacedFootprint = fp[sub];
            target.pResource = cube_texture.Get(); target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; target.SubresourceIndex = sub;
            gpu._list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
        }
        cube_upload->Unmap(0, nullptr);
        gpu.Transition(cube_texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        view = DefaultTextureViewDesc(resource);
        view._range = {EFormatAspect::kColor, 1, 2, 6, 6};
        native = TextureView(gpu._device, resource, view);
        gpu._device->CreateShaderResourceView(cube_texture.Get(), &native._srv, descriptors.Cpu());
        Shader cube_shader(gpu._device,
            "TextureCubeArray<float> src:register(t0); SamplerState s:register(s0); RWStructuredBuffer<uint> dst:register(u0);"
            "[numthreads(1,1,1)] void main(){dst[0]=(uint)src.SampleLevel(s,float4(1,0,0,0),0);"
            "dst[1]=(uint)src.SampleLevel(s,float4(-1,0,0,0),0);dst[2]=(uint)src.SampleLevel(s,float4(0,1,0,0),0);"
            "dst[3]=(uint)src.SampleLevel(s,float4(0,-1,0,0),1);dst[4]=(uint)src.SampleLevel(s,float4(0,0,1,0),1);"
            "dst[5]=(uint)src.SampleLevel(s,float4(0,0,-1,0),1);}");
        output = gpu.Buffer(24, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
        gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch(gpu, cube_shader, descriptors, output.Get());
        ExpectOutput(gpu, output.Get(), {26, 30, 34, 39, 43, 47}, results, "VIEW-02 cube array six face directions with base face and mip");

        resource = {};
        resource._dimension = ETextureDimension::k3D;
        resource._format = EPixelFormat::kR32Uint;
        resource._extent = {8, 8, 8};
        resource._mip_levels = 4;
        resource._usage = ETextureUsage::kSampled | ETextureUsage::kStorage | ETextureUsage::kCopyDestination;
        texture = gpu.Texture(resource, D3D12_RESOURCE_STATE_COPY_DEST);
        upload = UploadTexture(gpu, texture.Get(), 4);
        view = DefaultTextureViewDesc(resource);
        view._range._base_mip = 1;
        view._range._mip_count = 2;
        native = TextureView(gpu._device, resource, view);
        gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu());
        Shader volume_shader(gpu._device,
            "Texture3D<uint> src:register(t0); RWStructuredBuffer<uint> dst:register(u0);[numthreads(1,1,1)]void main(){"
            "uint w,h,d,n;src.GetDimensions(0,w,h,d,n);dst[0]=d;dst[1]=n;dst[2]=src.Load(int4(0,0,3,0));dst[3]=src.Load(int4(0,0,1,1));}");
        output = gpu.Buffer(16, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
        gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch(gpu, volume_shader, descriptors, output.Get());
        ExpectOutput(gpu, output.Get(), {4, 2, 1311, 2111}, results, "VIEW-04 volume mip depth and Z sampling");

        view = DefaultTextureViewDesc(resource, EViewType::kStorage);
        view._range._base_mip = 1;
        view._first_w_slice = 1;
        view._w_slice_count = 2;
        native = TextureView(gpu._device, resource, view);
        results.Expect(native._uav.Texture3D.MipSlice == 1 && native._uav.Texture3D.FirstWSlice == 1 && native._uav.Texture3D.WSize == 2,
            "VIEW-04 native W window is independent of array subresource");
        gpu._device->CreateUnorderedAccessView(texture.Get(), nullptr, &native._uav, descriptors.Cpu());
        gpu.Transition(texture.Get(), D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Shader slice_shader(gpu._device,
            "RWTexture3D<uint> src:register(u0);RWStructuredBuffer<uint> dst:register(u1);[numthreads(1,1,1)]void main(){"
            "src[int3(0,0,0)]=777;src[int3(0,0,1)]=888;dst[0]=777;}", D3D12_DESCRIPTOR_RANGE_TYPE_UAV);
        output = gpu.Buffer(4, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
        gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch(gpu, slice_shader, descriptors, output.Get());
        gpu.Transition(texture.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        view = DefaultTextureViewDesc(resource);
        view._range._base_mip = 1;
        view._range._mip_count = 1;
        native = TextureView(gpu._device, resource, view);
        gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu(1));
        Shader inspect_slice(gpu._device,
            "Texture3D<uint> src:register(t0);RWStructuredBuffer<uint> dst:register(u0);[numthreads(1,1,1)]void main(){"
            "dst[0]=src.Load(int4(0,0,0,0));dst[1]=src.Load(int4(0,0,1,0));dst[2]=src.Load(int4(0,0,2,0));dst[3]=src.Load(int4(0,0,3,0));}");
        auto inspected = gpu.Buffer(16, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
        gpu.Transition(inspected.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch(gpu, inspect_slice, descriptors, inspected.Get(), 1);
        ExpectOutput(gpu, inspected.Get(), {1011, 777, 888, 1311}, results, "VIEW-04 W-window writes preserve slices outside view");
    }

    void TestDepthAndMsaa(GpuFixture &gpu, Results &results)
    {
        Descriptors descriptors(gpu._device, 2);
        Descriptors dsvs(gpu._device, 1, D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
        for (const auto format : {EPixelFormat::kD16Unorm, EPixelFormat::kD24UnormS8Uint, EPixelFormat::kD32Float, EPixelFormat::kD32FloatS8Uint})
        {
            TextureDesc resource;
            resource._extent = {4, 4, 1};
            resource._format = format;
            resource._usage = ETextureUsage::kDepthStencilAttachment | ETextureUsage::kSampled;
            auto texture = gpu.Texture(resource, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            auto view = DefaultTextureViewDesc(resource, EViewType::kDepthStencil);
            auto native = TextureView(gpu._device, resource, view);
            gpu._device->CreateDepthStencilView(texture.Get(), &native._dsv, dsvs.Cpu());
            const bool stencil = HasAnyFlags(GetFormatInfo(format)._aspects, EFormatAspect::kStencil);
            gpu._list->ClearDepthStencilView(dsvs.Cpu(), stencil ? D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL : D3D12_CLEAR_FLAG_DEPTH,
                0.25f, 37, 0, nullptr);
            gpu.Transition(texture.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            view = DefaultTextureViewDesc(resource);
            native = TextureView(gpu._device, resource, view);
            gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu());
            Shader depth_shader(gpu._device,
                "Texture2D<float> src:register(t0);RWStructuredBuffer<uint> dst:register(u0);[numthreads(1,1,1)]void main(){"
                "dst[0]=abs(src.Load(int3(1,1,0))-0.25f)<0.00002f?1:0;}");
            auto output = gpu.Buffer(4, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
            gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            Dispatch(gpu, depth_shader, descriptors, output.Get());
            ExpectOutput(gpu, output.Get(), {1}, results, "VIEW-03 depth plane GPU read after typed DSV clear");
            if (stencil)
            {
                view._range._aspect = EFormatAspect::kStencil;
                native = TextureView(gpu._device, resource, view);
                gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu());
                Shader stencil_shader(gpu._device,
                    "Texture2D<uint2> src:register(t0);RWStructuredBuffer<uint> dst:register(u0);"
                    "[numthreads(1,1,1)]void main(){dst[0]=src.Load(int3(1,1,0)).y;}");
                output = gpu.Buffer(4, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
                gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                Dispatch(gpu, stencil_shader, descriptors, output.Get());
                ExpectOutput(gpu, output.Get(), {37}, results, "VIEW-03 stencil plane GPU read independent of depth");
            }
        }
        Descriptors rtvs(gpu._device, 1, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS support{DXGI_FORMAT_R8G8B8A8_UNORM, 4, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
        CheckHr(gpu._device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &support, sizeof(support)));
        results.Expect(support.NumQualityLevels != 0, "VIEW-05 hardware supports four-sample validation fixture");
        if (support.NumQualityLevels)
        {
            TextureDesc resource;
            resource._extent = {4, 4, 1};
            resource._sample_count = 4;
            resource._array_layers = 2;
            resource._usage = ETextureUsage::kSampled | ETextureUsage::kColorAttachment;
            auto texture = gpu.Texture(resource, D3D12_RESOURCE_STATE_RENDER_TARGET);
            auto view = DefaultTextureViewDesc(resource, EViewType::kColorAttachment);
            view._range._base_layer = 1;
            view._range._layer_count = 1;
            auto native = TextureView(gpu._device, resource, view);
            results.Expect(native._rtv.ViewDimension == D3D12_RTV_DIMENSION_TEXTURE2DMSARRAY && native._rtv.Texture2DMSArray.FirstArraySlice == 1,
                "VIEW-05 MSAA array attachment exact selected layer");
            gpu._device->CreateRenderTargetView(texture.Get(), &native._rtv, rtvs.Cpu());
            constexpr float color[]{0.25f, 0.0f, 0.75f, 1.0f};
            gpu._list->ClearRenderTargetView(rtvs.Cpu(), color, 0, nullptr);
            gpu.Transition(texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            view._type = EViewType::kSampled;
            native = TextureView(gpu._device, resource, view);
            gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu());
            Shader msaa_shader(gpu._device,
                "Texture2DMSArray<float4> src:register(t0);RWStructuredBuffer<uint> dst:register(u0);[numthreads(1,1,1)]void main(){"
                "dst[0]=(uint)round(src.Load(int3(1,1,0),0).r*255);dst[1]=(uint)round(src.Load(int3(1,1,0),3).b*255);}");
            auto output = gpu.Buffer(8, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
            gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            Dispatch(gpu, msaa_shader, descriptors, output.Get());
            ExpectOutput(gpu, output.Get(), {64, 191}, results, "VIEW-05 selected MSAA array layer/samples GPU values");
        }
    }

    void TestMutableColor(GpuFixture &gpu, Results &results)
    {
        TextureDesc resource;
        resource._extent = {1, 1, 1};
        resource._allow_view_reinterpretation = true;
        resource._usage = ETextureUsage::kSampled | ETextureUsage::kCopyDestination;
        auto texture = gpu.Texture(resource, D3D12_RESOURCE_STATE_COPY_DEST);
        const auto native_resource = texture->GetDesc();
        results.Expect(native_resource.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS, "VIEW-06 explicit mutable permission allocates typeless color family");
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 size = 0;
        gpu._device->GetCopyableFootprints(&native_resource, 0, 1, 0, &footprint, nullptr, nullptr, &size);
        auto upload = gpu.Buffer(size, EMemoryUsage::kCpuUpload, EBufferUsage::kCopySource);
        void *mapped = nullptr;
        const D3D12_RANGE no_read{};
        CheckHr(upload->Map(0, &no_read, &mapped));
        const unsigned encoded = 0xff808080u;
        std::memcpy(static_cast<unsigned char *>(mapped) + footprint.Offset, &encoded, 4);
        upload->Unmap(0, nullptr);
        D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
        source.pResource = upload.Get(); source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; source.PlacedFootprint = footprint;
        destination.pResource = texture.Get(); destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        gpu._list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        gpu.Transition(texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
        Descriptors descriptors(gpu._device, 2);
        auto view = DefaultTextureViewDesc(resource);
        auto native = TextureView(gpu._device, resource, view);
        gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu());
        view._format = EPixelFormat::kRGBA8UnormSrgb;
        native = TextureView(gpu._device, resource, view);
        gpu._device->CreateShaderResourceView(texture.Get(), &native._srv, descriptors.Cpu(1));
        for (unsigned mode = 0; mode < 2; ++mode)
        {
            // Independent IEC sRGB transfer value at byte 128; tolerance covers implementation precision, not a format substitution.
            const auto source_code = std::string("Texture2D<float4> src:register(t0);RWStructuredBuffer<uint> dst:register(u0);") +
                "[numthreads(1,1,1)]void main(){dst[0]=abs(src.Load(int3(0,0,0)).r-" +
                (mode == 0 ? "0.50196078f" : "0.2158605f") + ")<0.0005f?1:0;}";
            Shader shader(gpu._device, source_code.c_str());
            auto output = gpu.Buffer(4, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
            gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            Dispatch(gpu, shader, descriptors, output.Get(), mode);
            ExpectOutput(gpu, output.Get(), {1}, results, mode == 0 ? "VIEW-06 linear typed view preserves encoded byte value" :
                "VIEW-06 sRGB alternate view applies independent expected transfer");
        }
    }

    void TestBufferSampling(GpuFixture &gpu, Results &results)
    {
        const std::array<unsigned, 16> values{11, 23, 37, 41, 53, 67, 79, 83, 97, 101, 113, 127, 131, 149, 157, 163};
        const BufferDesc resource{sizeof(values), EBufferUsage::kShaderResource, EMemoryUsage::kCpuUpload};
        auto buffer = gpu.Buffer(resource._size, resource._memory, resource._usage);
        Write(buffer.Get(), values.data(), sizeof(values));
        Descriptors descriptors(gpu._device, 1);
        const char *sources[] = {
            "ByteAddressBuffer src:register(t0);RWStructuredBuffer<uint> dst:register(u0);"
            "[numthreads(1,1,1)]void main(){dst[0]=src.Load(0);dst[1]=src.Load(8);}",
            "StructuredBuffer<uint2> src:register(t0);RWStructuredBuffer<uint> dst:register(u0);"
            "[numthreads(1,1,1)]void main(){dst[0]=src[0].x;dst[1]=src[1].x;}",
            "Buffer<uint> src:register(t0);RWStructuredBuffer<uint> dst:register(u0);[numthreads(1,1,1)]void main(){dst[0]=src[0];dst[1]=src[2];}"
        };
        unsigned test_index = 0;
        for (const auto mode : {EBufferViewMode::kRaw, EBufferViewMode::kStructured, EBufferViewMode::kTyped})
        {
            auto view = DefaultBufferViewDesc(resource, EBufferViewType::kShaderResource, mode);
            view._offset = 16;
            view._size = 32;
            if (mode == EBufferViewMode::kStructured) view._stride = 8;
            if (mode == EBufferViewMode::kTyped) view._format = EPixelFormat::kR32Uint;
            const auto native = BufferView(gpu._device, resource, buffer.Get(), view);
            const auto element = mode == EBufferViewMode::kStructured ? 8u : 4u;
            results.Expect(native._srv.Buffer.FirstElement == 16 / element && native._srv.Buffer.NumElements == 32 / element,
                "VIEW-07 native explicit buffer byte range maps to elements");
            gpu._device->CreateShaderResourceView(buffer.Get(), &native._srv, descriptors.Cpu());
            Shader shader(gpu._device, sources[test_index++]);
            auto output = gpu.Buffer(8, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
            gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
            Dispatch(gpu, shader, descriptors, output.Get());
            ExpectOutput(gpu, output.Get(), {53, 79}, results, "VIEW-07 raw/structured/typed nonzero-offset GPU content");
        }
        const BufferDesc constants{513, EBufferUsage::kUniform, EMemoryUsage::kCpuUpload};
        auto uniform = gpu.Buffer(constants._size, constants._memory, constants._usage);
        std::array<unsigned, 128> constant_values{};
        constant_values[64] = 0x13579bdf;
        Write(uniform.Get(), constant_values.data(), sizeof(constant_values));
        auto cv = DefaultBufferViewDesc(constants, EBufferViewType::kConstant);
        cv._offset = 256;
        cv._size = 257;
        const auto cn = BufferView(gpu._device, constants, uniform.Get(), cv);
        gpu._device->CreateConstantBufferView(&cn._cbv, descriptors.Cpu());
        Shader cbv_shader(gpu._device,
            "cbuffer src:register(b0){uint4 value;}RWStructuredBuffer<uint> dst:register(u0);[numthreads(1,1,1)]void main(){dst[0]=value.x;}",
            D3D12_DESCRIPTOR_RANGE_TYPE_CBV);
        auto output = gpu.Buffer(4, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
        gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch(gpu, cbv_shader, descriptors, output.Get());
        ExpectOutput(gpu, output.Get(), {0x13579bdf}, results, "VIEW-08 CBV explicit aligned offset GPU value");

        const BufferDesc storage_desc{64, EBufferUsage::kStorage | EBufferUsage::kCopySource, EMemoryUsage::kGpuOnly};
        const BufferDesc counter_desc{8192, EBufferUsage::kStorage | EBufferUsage::kCopySource | EBufferUsage::kCopyDestination, EMemoryUsage::kGpuOnly};
        auto storage = gpu.Buffer(storage_desc._size, storage_desc._memory, storage_desc._usage);
        auto counter = gpu.Buffer(counter_desc._size, counter_desc._memory, counter_desc._usage);
        const unsigned zero = 0;
        auto counter_upload = gpu.Buffer(4, EMemoryUsage::kCpuUpload, EBufferUsage::kCopySource);
        Write(counter_upload.Get(), &zero, 4);
        gpu.Transition(counter.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        gpu._list->CopyBufferRegion(counter.Get(), 4096, counter_upload.Get(), 0, 4);
        gpu.Transition(counter.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        gpu.Transition(storage.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        auto sv = DefaultBufferViewDesc(storage_desc, EBufferViewType::kStorage, EBufferViewMode::kStructured);
        sv._stride = 4;
        sv._counter = {3, 7, 4096};
        const auto sn = BufferView(gpu._device, storage_desc, storage.Get(), sv, &counter_desc, counter.Get());
        results.Expect(sn._uav.Buffer.CounterOffsetInBytes == 4096 && sn._uav.Buffer.StructureByteStride == 4,
            "VIEW-08 counter offset remains separate from main allocation");
        gpu._device->CreateUnorderedAccessView(storage.Get(), counter.Get(), &sn._uav, descriptors.Cpu());
        Shader append_shader(gpu._device,
            "AppendStructuredBuffer<uint> src:register(u0);RWStructuredBuffer<uint> dst:register(u1);[numthreads(1,1,1)]void main(){"
            "src.Append(0x2468ace0);src.Append(0x13579bdf);dst[0]=1;}", D3D12_DESCRIPTOR_RANGE_TYPE_UAV);
        output = gpu.Buffer(4, EMemoryUsage::kGpuOnly, EBufferUsage::kStorage | EBufferUsage::kCopySource);
        gpu.Transition(output.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        Dispatch(gpu, append_shader, descriptors, output.Get());
        gpu.Transition(storage.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu.Transition(counter.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        auto appended = gpu.Buffer(12, EMemoryUsage::kCpuReadback, EBufferUsage::kCopyDestination);
        gpu._list->CopyBufferRegion(appended.Get(), 0, storage.Get(), 0, 8);
        gpu._list->CopyBufferRegion(appended.Get(), 8, counter.Get(), 4096, 4);
        gpu.Complete();
        results.Expect(Read(appended.Get(), 3) == std::vector<unsigned>{0x2468ace0, 0x13579bdf, 2},
            "VIEW-08 structured append writes data and independent counter at exact native offset");
        ++results._gpu_cases;
        BufferViewNativeDesc rejected;
        sv._counter._offset = UINT64_MAX - 3;
        results.Expect(BuildBufferViewDesc(gpu._device, sv, storage_desc, storage.Get(), rejected, &counter_desc, counter.Get()) &&
            rejected._uav.ViewDimension == D3D12_UAV_DIMENSION_UNKNOWN, "VIEW-08 overflowing counter offset rejects and clears native output");
    }
}

int main(int argc, char **argv)
{
    std::filesystem::path output;
    bool gbv = false;
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument = argv[index];
        if (argument == "--output" && index + 1 < argc) output = argv[++index];
        else if (argument == "--gbv") gbv = true;
        else return 2;
    }
    output = std::filesystem::absolute(output);
    if (!output.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || std::filesystem::exists(output)) return 2;
    std::filesystem::create_directories(output);
    Results results;
    results._tests.open(output / "tests.log");
    DebugLog log;
    log._stream.open(output / "debug-messages.log");
    ComPtr<ID3D12Device> device;
    std::unique_ptr<D3DDebugMessageCapture> message_capture;
    bool runtime_failed = false, complete_message_evidence = false;
    const char *message_transport = "unavailable";
    try
    {
        ComPtr<ID3D12Debug1> debug;
        CheckHr(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        debug->EnableDebugLayer();
        debug->SetEnableGPUBasedValidation(gbv ? TRUE : FALSE);
        ComPtr<IDXGIFactory6> factory;
        CheckHr(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
        for (UINT index = 0;; ++index)
        {
            ComPtr<IDXGIAdapter1> adapter;
            const auto enumerated = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            if (enumerated == DXGI_ERROR_NOT_FOUND) throw std::runtime_error("No hardware DX12 adapter");
            CheckHr(enumerated);
            DXGI_ADAPTER_DESC1 description;
            CheckHr(adapter->GetDesc1(&description));
            if ((description.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            {
                std::wcout << description.Description << '\n';
                std::ofstream(output / "device.txt") << "vendor_id=" << description.VendorId << "\ndevice_id=" << description.DeviceId << '\n';
                break;
            }
        }
        message_capture = std::make_unique<D3DDebugMessageCapture>(device.Get(), std::make_shared<std::atomic_bool>(false), DebugLog::Message, &log);
        message_transport = message_capture->Transport();
        GpuFixture gpu(device.Get());
        TestNativeMappings(gpu, results);
        TestTextureSampling(gpu, results);
        TestDepthAndMsaa(gpu, results);
        TestMutableColor(gpu, results);
        TestBufferSampling(gpu, results);
        gpu.Complete();
        CheckHr(device->GetDeviceRemovedReason());
    }
    catch (const std::exception &error)
    {
        runtime_failed = true;
        results._tests << "EXCEPTION " << error.what() << '\n';
        std::cerr << error.what() << '\n';
    }
    if (message_capture)
    {
        try { message_capture->Finish(); complete_message_evidence = true; }
        catch (const std::exception &error)
        {
            runtime_failed = true;
            results._tests << "EXCEPTION " << error.what() << '\n';
            std::cerr << error.what() << '\n';
        }
    }
    const bool failed = runtime_failed || !complete_message_evidence || results._failures != 0 || log._errors.load() != 0;
    std::ofstream(output / "result.json") << "{\"status\":\"" << (failed ? "FAIL" : "PASS") << "\",\"checks\":" << results._checks
        << ",\"failures\":" << results._failures << ",\"debug_errors\":"
        << (complete_message_evidence ? std::to_string(log._errors.load()) : "null") << ",\"gpu_cases\":" << results._gpu_cases
        << ",\"complete_message_evidence\":" << (complete_message_evidence ? "true" : "false")
        << ",\"message_transport\":\"" << message_transport << '"'
        << ",\"runtime_failed\":" << (runtime_failed ? "true" : "false") << ",\"gbv\":" << (gbv ? "true" : "false")
        << ",\"coverage\":[\"VIEW-01\",\"VIEW-02\",\"VIEW-03\",\"VIEW-04\",\"VIEW-05\",\"VIEW-06\",\"VIEW-07\",\"VIEW-08\"],"
        << "\"production_integration_required\":[\"VIEW-09\",\"VIEW-10\",\"VIEW-11\",\"VIEW-12\"]}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " checks=" << results._checks << " failures=" << results._failures
              << " debug_errors=" << (complete_message_evidence ? std::to_string(log._errors.load()) : "unavailable")
              << " GPU-cases=" << results._gpu_cases << '\n';
    return failed ? 1 : 0;
}
