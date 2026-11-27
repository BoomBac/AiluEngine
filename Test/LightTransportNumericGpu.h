#pragma once

// Test-only fixed-input dispatch with an optional native cube fixture; no Engine runtime, AS or production scene claims.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace LightingNumericGpu
{
    using Microsoft::WRL::ComPtr;
    using Record = std::array<float, 4>;

    struct CubeInput
    {
        unsigned _resolution = 0u;
        std::vector<Record> _texels;
    };

    inline void Require(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    inline void CheckHr(HRESULT status, const char *operation)
    {
        if (FAILED(status))
            throw std::runtime_error(std::string(operation) + " HRESULT=" + std::to_string(static_cast<unsigned>(status)));
    }

    inline std::vector<unsigned char> ReadFile(const std::filesystem::path &path)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        Require(file.good(), "numeric probe DXIL is missing");
        const auto length = file.tellg();
        Require(length > 0, "numeric probe DXIL is empty");
        std::vector<unsigned char> result(static_cast<size_t>(length));
        file.seekg(0);
        file.read(reinterpret_cast<char *>(result.data()), static_cast<std::streamsize>(result.size()));
        Require(file.good(), "numeric probe DXIL could not be read");
        return result;
    }

    class Device
    {
    public:
        Device()
        {
            ComPtr<ID3D12Debug> debug;
            if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
                debug->EnableDebugLayer();
            ComPtr<IDXGIFactory7> factory;
            CheckHr(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
            for (UINT index = 0u;; ++index)
            {
                ComPtr<IDXGIAdapter4> adapter;
                const HRESULT status = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
                if (status == DXGI_ERROR_NOT_FOUND)
                    break;
                CheckHr(status, "EnumAdapterByGpuPreference");
                DXGI_ADAPTER_DESC3 desc{};
                CheckHr(adapter->GetDesc3(&desc), "GetDesc3");
                if ((desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE) != 0u)
                    continue;
                ComPtr<ID3D12Device> candidate;
                if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&candidate))))
                    continue;
                D3D12_FEATURE_DATA_SHADER_MODEL model{D3D_SHADER_MODEL_6_3};
                if (FAILED(candidate->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &model, sizeof(model))) ||
                    model.HighestShaderModel < D3D_SHADER_MODEL_6_3)
                    continue;
                D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
                const bool supports_dxr = SUCCEEDED(candidate->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) &&
                                          options.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED;
                if (!_device || supports_dxr)
                {
                    _device = candidate;
                    _adapter_name = desc.Description;
                    _dxr_tier = supports_dxr ? unsigned(options.RaytracingTier) : 0u;
                }
                if (supports_dxr)
                    break;
            }
            Require(_device != nullptr, "no hardware D3D12 SM6.3 device");
        }

        ID3D12Device *Get() const { return _device.Get(); }
        unsigned DxrTier() const { return _dxr_tier; }
        const std::wstring &AdapterName() const { return _adapter_name; }

        unsigned DebugErrorCount() const
        {
            ComPtr<ID3D12InfoQueue> info;
            if (FAILED(_device.As(&info)))
                return 0u;
            unsigned errors = 0u;
            for (UINT64 index = 0u; index < info->GetNumStoredMessages(); ++index)
            {
                SIZE_T size = 0u;
                CheckHr(info->GetMessage(index, nullptr, &size), "GetMessage size");
                std::vector<unsigned char> storage(size);
                auto *message = reinterpret_cast<D3D12_MESSAGE *>(storage.data());
                CheckHr(info->GetMessage(index, message, &size), "GetMessage");
                if (message->Severity == D3D12_MESSAGE_SEVERITY_ERROR || message->Severity == D3D12_MESSAGE_SEVERITY_CORRUPTION)
                    ++errors;
            }
            return errors;
        }

    private:
        ComPtr<ID3D12Device> _device;
        std::wstring _adapter_name;
        unsigned _dxr_tier = 0u;
    };

    inline ComPtr<ID3D12Resource> Buffer(ID3D12Device *device, UINT64 size, D3D12_HEAP_TYPE heap_type,
                                       D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = heap_type;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1u;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = flags;
        ComPtr<ID3D12Resource> resource;
        CheckHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource)), "Create buffer");
        return resource;
    }

    inline std::vector<Record> Dispatch(const Device &selected_device, const std::vector<unsigned char> &dxil, bool dxr, unsigned count,
                                        const CubeInput *cube = nullptr, unsigned work_items = 0u)
    {
        auto *device = selected_device.Get();
        D3D12_DESCRIPTOR_RANGE cube_range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1u, 0u, 0u, 0u};
        D3D12_ROOT_PARAMETER parameters[2]{};
        parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameters[0].Descriptor = {0u, 0u};
        parameters[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameters[1].DescriptorTable = {1u, &cube_range};
        parameters[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        sampler.MaxAnisotropy = 1u;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC root_desc{cube ? 2u : 1u, parameters, cube ? 1u : 0u, cube ? &sampler : nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> root_blob, errors;
        CheckHr(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors), "Serialize root signature");
        ComPtr<ID3D12RootSignature> root;
        CheckHr(device->CreateRootSignature(0u, root_blob->GetBufferPointer(), root_blob->GetBufferSize(), IID_PPV_ARGS(&root)), "Create root signature");
        ComPtr<ID3D12PipelineState> compute_pipeline;
        ComPtr<ID3D12StateObject> ray_pipeline;
        ComPtr<ID3D12Resource> shader_table;
        if (!dxr)
        {
            D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
            desc.pRootSignature = root.Get();
            desc.CS = {dxil.data(), dxil.size()};
            CheckHr(device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&compute_pipeline)), "Create compute pipeline");
        }
        else
        {
            Require(selected_device.DxrTier() != 0u, "DXR numeric lane requires hardware DXR");
            D3D12_EXPORT_DESC entry{L"ProbeRayGen", nullptr, D3D12_EXPORT_FLAG_NONE};
            D3D12_DXIL_LIBRARY_DESC library{{dxil.data(), dxil.size()}, 1u, &entry};
            D3D12_RAYTRACING_SHADER_CONFIG shader_config{0u, 0u};
            D3D12_RAYTRACING_PIPELINE_CONFIG pipeline_config{1u};
            ID3D12RootSignature *global_root = root.Get();
            D3D12_STATE_SUBOBJECT subobjects[] = {{D3D12_STATE_SUBOBJECT_TYPE_DXIL_LIBRARY, &library},
                {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_SHADER_CONFIG, &shader_config},
                {D3D12_STATE_SUBOBJECT_TYPE_RAYTRACING_PIPELINE_CONFIG, &pipeline_config},
                {D3D12_STATE_SUBOBJECT_TYPE_GLOBAL_ROOT_SIGNATURE, &global_root}};
            D3D12_STATE_OBJECT_DESC desc{D3D12_STATE_OBJECT_TYPE_RAYTRACING_PIPELINE, UINT(std::size(subobjects)), subobjects};
            ComPtr<ID3D12Device5> ray_device;
            CheckHr(device->QueryInterface(IID_PPV_ARGS(&ray_device)), "Query DXR device");
            CheckHr(ray_device->CreateStateObject(&desc, IID_PPV_ARGS(&ray_pipeline)), "Create raygen numeric pipeline");
            ComPtr<ID3D12StateObjectProperties> properties;
            CheckHr(ray_pipeline.As(&properties), "Query shader identifiers");
            const void *identifier = properties->GetShaderIdentifier(L"ProbeRayGen");
            Require(identifier != nullptr, "raygen numeric export is missing");
            shader_table = Buffer(device, 64u, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            void *mapped = nullptr;
            const D3D12_RANGE empty{0u, 0u};
            CheckHr(shader_table->Map(0u, &empty, &mapped), "Map raygen shader table");
            std::memset(mapped, 0, 64u);
            std::memcpy(mapped, identifier, D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES);
            shader_table->Unmap(0u, nullptr);
        }

        ComPtr<ID3D12CommandQueue> queue;
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        CheckHr(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)), "Create queue");
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> commands;
        CheckHr(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)), "Create allocator");
        CheckHr(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&commands)), "Create command list");
        const UINT64 size = UINT64(count) * sizeof(Record);
        auto output = Buffer(device, size, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        auto readback = Buffer(device, size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        ComPtr<ID3D12Resource> cube_texture, cube_upload;
        ComPtr<ID3D12DescriptorHeap> cube_heap;
        if (cube)
        {
            Require(!dxr && cube->_resolution > 0u && cube->_texels.size() == size_t(6u) * cube->_resolution * cube->_resolution,
                    "invalid native cube fixture");
            D3D12_RESOURCE_DESC texture_desc{};
            texture_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            texture_desc.Width = texture_desc.Height = cube->_resolution;
            texture_desc.DepthOrArraySize = 6u;
            texture_desc.MipLevels = 1u;
            texture_desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
            texture_desc.SampleDesc.Count = 1u;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            CheckHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &texture_desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                     nullptr, IID_PPV_ARGS(&cube_texture)), "Create native cube");
            std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 6> footprints{};
            UINT64 upload_size = 0u;
            device->GetCopyableFootprints(&texture_desc, 0u, 6u, 0u, footprints.data(), nullptr, nullptr, &upload_size);
            cube_upload = Buffer(device, upload_size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            unsigned char *mapped = nullptr;
            const D3D12_RANGE empty{0u, 0u};
            CheckHr(cube_upload->Map(0u, &empty, reinterpret_cast<void **>(&mapped)), "Map native cube upload");
            for (UINT face = 0u; face < 6u; ++face)
            {
                for (UINT y = 0u; y < cube->_resolution; ++y)
                    std::memcpy(mapped + footprints[face].Offset + y * footprints[face].Footprint.RowPitch,
                                cube->_texels.data() + (size_t(face) * cube->_resolution + y) * cube->_resolution,
                                size_t(cube->_resolution) * sizeof(Record));
            }
            cube_upload->Unmap(0u, nullptr);
            for (UINT face = 0u; face < 6u; ++face)
            {
                D3D12_TEXTURE_COPY_LOCATION source{}, target{};
                source.pResource = cube_upload.Get();
                source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                source.PlacedFootprint = footprints[face];
                target.pResource = cube_texture.Get();
                target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                target.SubresourceIndex = face;
                commands->CopyTextureRegion(&target, 0u, 0u, 0u, &source, nullptr);
            }
            D3D12_RESOURCE_BARRIER cube_barrier{};
            cube_barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            cube_barrier.Transition = {cube_texture.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                       D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
            commands->ResourceBarrier(1u, &cube_barrier);
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            heap_desc.NumDescriptors = 1u;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            CheckHr(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&cube_heap)), "Create cube descriptor heap");
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = texture_desc.Format;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURECUBE;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.TextureCube.MipLevels = 1u;
            device->CreateShaderResourceView(cube_texture.Get(), &srv, cube_heap->GetCPUDescriptorHandleForHeapStart());
        }
        commands->SetComputeRootSignature(root.Get());
        commands->SetComputeRootUnorderedAccessView(0u, output->GetGPUVirtualAddress());
        if (cube)
        {
            ID3D12DescriptorHeap *heaps[]{cube_heap.Get()};
            commands->SetDescriptorHeaps(1u, heaps);
            commands->SetComputeRootDescriptorTable(1u, cube_heap->GetGPUDescriptorHandleForHeapStart());
        }
        if (!dxr)
        {
            commands->SetPipelineState(compute_pipeline.Get());
            commands->Dispatch(((work_items ? work_items : count) + 63u) / 64u, 1u, 1u);
        }
        else
        {
            ComPtr<ID3D12GraphicsCommandList4> ray_commands;
            CheckHr(commands.As(&ray_commands), "Query DXR command list");
            ray_commands->SetPipelineState1(ray_pipeline.Get());
            D3D12_DISPATCH_RAYS_DESC desc{};
            desc.RayGenerationShaderRecord = {shader_table->GetGPUVirtualAddress(), 64u};
            desc.Width = count;
            desc.Height = desc.Depth = 1u;
            ray_commands->DispatchRays(&desc);
        }
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {output.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE};
        commands->ResourceBarrier(1u, &barrier);
        commands->CopyResource(readback.Get(), output.Get());
        CheckHr(commands->Close(), "Close command list");
        ID3D12CommandList *lists[]{commands.Get()};
        queue->ExecuteCommandLists(1u, lists);
        ComPtr<ID3D12Fence> fence;
        CheckHr(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "Create fence");
        CheckHr(queue->Signal(fence.Get(), 1u), "Signal completion");
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Require(event != nullptr, "CreateEventW failed");
        const HRESULT event_status = fence->SetEventOnCompletion(1u, event);
        if (FAILED(event_status))
        {
            CloseHandle(event);
            CheckHr(event_status, "Set completion event");
        }
        const DWORD wait_status = WaitForSingleObject(event, 30000u);
        CloseHandle(event);
        Require(wait_status == WAIT_OBJECT_0, "numeric GPU queue timeout");
        const D3D12_RANGE range{0u, SIZE_T(size)};
        Record *mapped = nullptr;
        CheckHr(readback->Map(0u, &range, reinterpret_cast<void **>(&mapped)), "Map numeric readback");
        std::vector<Record> values(mapped, mapped + count);
        const D3D12_RANGE empty{0u, 0u};
        readback->Unmap(0u, &empty);
        return values;
    }
}
