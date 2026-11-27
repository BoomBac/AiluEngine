#include "Render/ShaderArtifact.h"
#include "Render/LightTransport/PathIntegrator.h"
#include "Framework/Common/Utils.h"

#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <bit>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using Ailu::Render::ComputeShaderVariantArtifact;
using Ailu::Render::EShaderArtifactInvalidReason;
using Ailu::String;
using Ailu::Vector;
namespace ShaderArtifactSerializer = Ailu::Render::ShaderArtifactSerializer;
using namespace Ailu::Render::LightTransport;

namespace
{
    constexpr uint32_t kSampleCount = 64u;
    constexpr uint32_t kProfileCount = 2u;
    constexpr uint32_t kPathModeCount = kProfileCount;
    constexpr uint32_t kReceiverPointCount = 4u;
    constexpr uint32_t kReceiverModeCount = 3u;
    constexpr uint32_t kWordsPerRecord = 24u;
    constexpr uint32_t kRecordCount = 1u + kSampleCount * (kProfileCount + kReceiverPointCount * kReceiverModeCount);
    constexpr uint32_t kOutputWordCount = kRecordCount * kWordsPerRecord;
    constexpr uint32_t kTriangleCount = 4u;
    constexpr uint32_t kTriangleStride = 14u * sizeof(float);
    constexpr uint32_t kSeed = 0x2468ace0u;
    constexpr uint32_t kStableId = 0x13579bdu;
    constexpr uint32_t kMaxDepth = 2u;
    constexpr float kToleranceAbsolute = 2e-5f;
    constexpr float kToleranceRelative = 2e-4f;

    struct GpuContext
    {
        ComPtr<ID3D12Device> _device;
        ComPtr<ID3D12CommandQueue> _queue;
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _command_list;
        ComPtr<ID3D12Fence> _fence;
        ComPtr<ID3D12Resource> _triangle_buffer;
        ComPtr<ID3D12Resource> _triangle_upload;
        ComPtr<ID3D12Resource> _output_buffer;
        ComPtr<ID3D12Resource> _readback_buffer;
        ComPtr<ID3D12DescriptorHeap> _descriptor_heap;
        ComPtr<ID3D12RootSignature> _root_signature;
        ComPtr<ID3D12PipelineState> _pipeline;
        ComPtr<ID3D12StateObject> _dxr_pipeline;
        ComPtr<ID3D12Resource> _shader_table;
        ComPtr<ID3D12Resource> _dxr_vertices;
        ComPtr<ID3D12Resource> _blas;
        ComPtr<ID3D12Resource> _tlas;
        ComPtr<ID3D12Resource> _blas_scratch;
        ComPtr<ID3D12Resource> _tlas_scratch;
        ComPtr<ID3D12Resource> _instances;
        bool _use_dxr = false;
        UINT _srv_table = UINT_MAX;
        UINT _uav_table = UINT_MAX;
        UINT _descriptor_increment = 0u;
        UINT64 _fence_value = 0u;
        UINT _dxr_tier = 0u;
        std::wstring _adapter_name;
    };

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void CheckHr(HRESULT result, const char *operation)
    {
        if (FAILED(result))
            throw std::runtime_error(std::string(operation) + " failed: " + std::to_string(static_cast<uint32_t>(result)));
    }

    std::vector<uint8_t> ReadFile(const fs::path &path)
    {
        std::ifstream file(path, std::ios::binary);
        Require(file.good(), "path probe shader artifact is missing; run LightTransportCompileProbe first");
        file.seekg(0, std::ios::end);
        const auto size = file.tellg();
        Require(size > 0, "path probe shader artifact is empty");
        std::vector<uint8_t> bytes(static_cast<size_t>(size));
        file.seekg(0, std::ios::beg);
        file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(file.good() || file.eof(), "could not read path probe shader artifact");
        return bytes;
    }

    ComPtr<ID3D12Resource> CreateBuffer(ID3D12Device *device, UINT64 size, D3D12_HEAP_TYPE heap_type,
                                        D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = heap_type;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = 1u;
        desc.DepthOrArraySize = 1u;
        desc.MipLevels = 1u;
        desc.SampleDesc.Count = 1u;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = flags;
        ComPtr<ID3D12Resource> resource;
        CheckHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                               IID_PPV_ARGS(&resource)), "CreateCommittedResource");
        return resource;
    }

    bool SelectDevice(GpuContext &context, bool require_dxr = false)
    {
        ComPtr<IDXGIFactory7> factory;
        CheckHr(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)), "CreateDXGIFactory2");
        for (UINT index = 0u;; ++index)
        {
            ComPtr<IDXGIAdapter4> adapter;
            const HRESULT enum_result = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                                              IID_PPV_ARGS(&adapter));
            if (enum_result == DXGI_ERROR_NOT_FOUND) break;
            CheckHr(enum_result, "EnumAdapterByGpuPreference");
            DXGI_ADAPTER_DESC3 adapter_desc{};
            if (FAILED(adapter->GetDesc3(&adapter_desc)) || (adapter_desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE) != 0u) continue;
            ComPtr<ID3D12Device> device;
            if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) continue;
            D3D12_FEATURE_DATA_SHADER_MODEL shader_model{D3D_SHADER_MODEL_6_1};
            if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shader_model, sizeof(shader_model))) ||
                shader_model.HighestShaderModel < D3D_SHADER_MODEL_6_1) continue;
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))))
                context._dxr_tier = static_cast<UINT>(options5.RaytracingTier);
            if (require_dxr && context._dxr_tier == 0u) continue;
            context._adapter_name = adapter_desc.Description;
            context._device = std::move(device);
            return true;
        }
        if (require_dxr) return false;
        throw std::runtime_error("no hardware D3D12 adapter supports Shader Model 6.1");
    }

    UINT FindResourceTable(const Vector<Ailu::u8> &root_signature_blob, D3D12_DESCRIPTOR_RANGE_TYPE type, UINT shader_register)
    {
        ComPtr<ID3D12VersionedRootSignatureDeserializer> deserializer;
        CheckHr(D3D12CreateVersionedRootSignatureDeserializer(root_signature_blob.data(), root_signature_blob.size(),
                                                              IID_PPV_ARGS(&deserializer)),
                "D3D12CreateVersionedRootSignatureDeserializer");
        const D3D12_VERSIONED_ROOT_SIGNATURE_DESC *desc = deserializer->GetUnconvertedRootSignatureDesc();
        Require(desc != nullptr, "path probe root signature descriptor is missing");
        auto matches = [type, shader_register](const D3D12_DESCRIPTOR_RANGE1 &range)
        {
            return range.RangeType == type && range.BaseShaderRegister == shader_register && range.RegisterSpace == 0u;
        };
        if (desc->Version == D3D_ROOT_SIGNATURE_VERSION_1_1)
        {
            for (UINT parameter_index = 0u; parameter_index < desc->Desc_1_1.NumParameters; ++parameter_index)
            {
                const auto &parameter = desc->Desc_1_1.pParameters[parameter_index];
                if (parameter.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) continue;
                const auto &table = parameter.DescriptorTable;
                for (UINT range_index = 0u; range_index < table.NumDescriptorRanges; ++range_index)
                    if (matches(table.pDescriptorRanges[range_index])) return parameter_index;
            }
        }
        else if (desc->Version == D3D_ROOT_SIGNATURE_VERSION_1_0)
        {
            for (UINT parameter_index = 0u; parameter_index < desc->Desc_1_0.NumParameters; ++parameter_index)
            {
                const auto &parameter = desc->Desc_1_0.pParameters[parameter_index];
                if (parameter.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) continue;
                const auto &table = parameter.DescriptorTable;
                for (UINT range_index = 0u; range_index < table.NumDescriptorRanges; ++range_index)
                {
                    const auto &range = table.pDescriptorRanges[range_index];
                    if (range.RangeType == type && range.BaseShaderRegister == shader_register && range.RegisterSpace == 0u)
                        return parameter_index;
                }
            }
        }
        throw std::runtime_error("path probe root signature is missing a t0/u0 descriptor table");
    }

    void CreatePipeline(GpuContext &context, const ComputeShaderVariantArtifact &artifact)
    {
        CheckHr(context._device->CreateRootSignature(0u, artifact._root_signature_blob.data(),
                                                     artifact._root_signature_blob.size(),
                                                     IID_PPV_ARGS(&context._root_signature)), "CreateRootSignature");
        context._srv_table = FindResourceTable(artifact._root_signature_blob,
                                               D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0u);
        context._uav_table = FindResourceTable(artifact._root_signature_blob,
                                               D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0u);
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = context._root_signature.Get();
        desc.CS = {artifact._compute_shader._byte_code.data(), artifact._compute_shader._byte_code.size()};
        CheckHr(context._device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&context._pipeline)),
                "CreateComputePipelineState");
    }

    std::array<float, 14u> MakeTriangle(float z, bool ceiling, uint32_t triangle_index)
    {
        constexpr float kExtent = 1.0f;
        const std::array<std::array<float, 3u>, 4u> corners = {{
            {{-kExtent, -kExtent, z}}, {{kExtent, -kExtent, z}},
            {{kExtent, kExtent, z}}, {{-kExtent, kExtent, z}}
        }};
        const std::array<std::array<uint32_t, 3u>, 2u> floor_indices = {{{{0u, 1u, 2u}}, {{0u, 2u, 3u}}}};
        const std::array<std::array<uint32_t, 3u>, 2u> ceiling_indices = {{{{0u, 2u, 1u}}, {{0u, 3u, 2u}}}};
        const uint32_t face_triangle = triangle_index % 2u;
        const auto &indices = ceiling ? ceiling_indices : floor_indices;
        std::array<float, 14u> values{};
        size_t offset = 0u;
        for (uint32_t vertex = 0u; vertex < 3u; ++vertex)
        {
            const auto &point = corners[indices[face_triangle][vertex]];
            for (float component : point) values[offset++] = component;
        }
        values[offset++] = 0.7f;
        values[offset++] = 0.15f;
        values[offset++] = 0.05f;
        values[offset++] = 0.5f;
        values[offset++] = 0.0f;
        return values;
    }

    std::vector<std::array<float, 14u>> MakeTriangles()
    {
        return {MakeTriangle(1.0f, true, 0u), MakeTriangle(1.0f, true, 1u),
                MakeTriangle(0.0f, false, 2u), MakeTriangle(0.0f, false, 3u)};
    }

    void BuildCpuOracle(CpuTraceScene &scene, CpuTransportSceneAccess &access)
    {
        const auto packed_triangles = MakeTriangles();
        std::vector<CpuTraceTriangle> triangles(kTriangleCount);
        for (uint32_t triangle_index = 0u; triangle_index < kTriangleCount; ++triangle_index)
        {
            const auto &packed = packed_triangles[triangle_index];
            auto &triangle = triangles[triangle_index];
            triangle._positions[0] = float3(packed[0], packed[1], packed[2]);
            triangle._positions[1] = float3(packed[3], packed[4], packed[5]);
            triangle._positions[2] = float3(packed[6], packed[7], packed[8]);
            const float3 normal = LT_Normalize(LT_Cross(triangle._positions[1] - triangle._positions[0],
                                                       triangle._positions[2] - triangle._positions[0]));
            triangle._normals[0] = normal;
            triangle._normals[1] = normal;
            triangle._normals[2] = normal;
            triangle._material_index = 0u;
            triangle._triangle_index = triangle_index;
        }

        CpuTraceMaterial material;
        material._albedo = float3(0.7f, 0.15f, 0.05f);
        material._roughness = 0.5f;
        material._metallic = 0.0f;
        const std::array<CpuTraceMaterial, 1u> materials = {material};
        CpuTraceSceneInput input;
        input._triangles = triangles;
        input._materials = materials;
        input._lights = {};
        input._snapshot_revision = 0x4c545f4d355f5052ull;
        String error;
        Require(scene.Build(input, error), "CPU parity fixture builds its immutable triangle scene");
        Require(BuildCpuTransportSceneAccess(scene, float3(0.25f, 0.5f, 1.0f), true, access, error),
                "CPU parity fixture creates transport access with the constant environment");
    }

    void CreateResources(GpuContext &context)
    {
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_COMPUTE;
        CheckHr(context._device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&context._queue)), "CreateCommandQueue");
        CheckHr(context._device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_COMPUTE, IID_PPV_ARGS(&context._allocator)),
                "CreateCommandAllocator");
        CheckHr(context._device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_COMPUTE, context._allocator.Get(), nullptr,
                                                   IID_PPV_ARGS(&context._command_list)), "CreateCommandList");
        CheckHr(context._device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&context._fence)), "CreateFence");

        const auto triangles = MakeTriangles();
        const UINT64 triangle_bytes = kTriangleCount * kTriangleStride;
        context._triangle_buffer = CreateBuffer(context._device.Get(), triangle_bytes, D3D12_HEAP_TYPE_DEFAULT,
                                                D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
        context._triangle_upload = CreateBuffer(context._device.Get(), triangle_bytes, D3D12_HEAP_TYPE_UPLOAD,
                                                D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ);
        D3D12_RANGE no_read{0u, 0u};
        void *mapped = nullptr;
        CheckHr(context._triangle_upload->Map(0u, &no_read, &mapped), "Map triangle upload");
        std::memcpy(mapped, triangles.data(), static_cast<size_t>(triangle_bytes));
        context._triangle_upload->Unmap(0u, nullptr);

        const UINT64 output_bytes = UINT64(kOutputWordCount) * sizeof(uint32_t);
        context._output_buffer = CreateBuffer(context._device.Get(), output_bytes, D3D12_HEAP_TYPE_DEFAULT,
                                              D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        context._readback_buffer = CreateBuffer(context._device.Get(), output_bytes, D3D12_HEAP_TYPE_READBACK,
                                                D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);

        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap_desc.NumDescriptors = 2u;
        heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        CheckHr(context._device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&context._descriptor_heap)),
                "CreateDescriptorHeap");
        context._descriptor_increment = context._device->GetDescriptorHandleIncrementSize(heap_desc.Type);

        D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
        srv.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv.Format = DXGI_FORMAT_UNKNOWN;
        srv.Buffer.NumElements = kTriangleCount;
        srv.Buffer.StructureByteStride = kTriangleStride;
        D3D12_CPU_DESCRIPTOR_HANDLE cpu_handle = context._descriptor_heap->GetCPUDescriptorHandleForHeapStart();
        context._device->CreateShaderResourceView(context._triangle_buffer.Get(), &srv, cpu_handle);
        cpu_handle.ptr += context._descriptor_increment;
        D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
        uav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        uav.Format = DXGI_FORMAT_UNKNOWN;
        uav.Buffer.NumElements = kOutputWordCount;
        uav.Buffer.StructureByteStride = sizeof(uint32_t);
        context._device->CreateUnorderedAccessView(context._output_buffer.Get(), nullptr, &uav, cpu_handle);
    }

#include "LightTransportPathDxr.h"

    std::vector<uint32_t> Dispatch(GpuContext &context)
    {
        CheckHr(context._command_list->Close(), "Close initial command list");
        CheckHr(context._allocator->Reset(), "Reset command allocator");
        CheckHr(context._command_list->Reset(context._allocator.Get(), context._pipeline.Get()), "Reset command list");
        context._command_list->CopyBufferRegion(context._triangle_buffer.Get(), 0u, context._triangle_upload.Get(),
                                                0u, kTriangleCount * kTriangleStride);
        D3D12_RESOURCE_BARRIER barriers[2]{};
        barriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[0].Transition = {context._triangle_buffer.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                  D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        barriers[1].UAV.pResource = context._output_buffer.Get();
        context._command_list->ResourceBarrier(2u, barriers);
        if (context._use_dxr) BuildDxrScene(context);

        ID3D12DescriptorHeap *heaps[] = {context._descriptor_heap.Get()};
        context._command_list->SetDescriptorHeaps(1u, heaps);
        context._command_list->SetComputeRootSignature(context._root_signature.Get());
        const D3D12_GPU_DESCRIPTOR_HANDLE heap_start = context._descriptor_heap->GetGPUDescriptorHandleForHeapStart();
        D3D12_GPU_DESCRIPTOR_HANDLE srv_handle = heap_start;
        D3D12_GPU_DESCRIPTOR_HANDLE uav_handle = heap_start;
        uav_handle.ptr += context._descriptor_increment;
        context._command_list->SetComputeRootDescriptorTable(context._srv_table, srv_handle);
        context._command_list->SetComputeRootDescriptorTable(context._uav_table, uav_handle);
        if (context._use_dxr)
        {
            ComPtr<ID3D12GraphicsCommandList4> ray_list;
            CheckHr(context._command_list.As(&ray_list), "Query DXR command list");
            ray_list->SetPipelineState1(context._dxr_pipeline.Get());
            ray_list->SetComputeRootShaderResourceView(2u, context._tlas->GetGPUVirtualAddress());
            D3D12_DISPATCH_RAYS_DESC rays{};
            const UINT64 table_address = context._shader_table->GetGPUVirtualAddress();
            rays.RayGenerationShaderRecord = {table_address, D3D12_SHADER_IDENTIFIER_SIZE_IN_BYTES};
            rays.MissShaderTable = {table_address + 64u, 32u, 32u};
            rays.HitGroupTable = {table_address + 128u, 32u, 32u};
            rays.Width = kSampleCount;
            rays.Height = rays.Depth = 1u;
            ray_list->DispatchRays(&rays);
        }
        else context._command_list->Dispatch(1u, 1u, 1u);

        D3D12_RESOURCE_BARRIER output_barrier{};
        output_barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        output_barrier.Transition = {context._output_buffer.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                                     D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE};
        context._command_list->ResourceBarrier(1u, &output_barrier);
        context._command_list->CopyBufferRegion(context._readback_buffer.Get(), 0u, context._output_buffer.Get(),
                                                0u, UINT64(kOutputWordCount) * sizeof(uint32_t));
        CheckHr(context._command_list->Close(), "Close dispatch command list");
        ID3D12CommandList *command_lists[] = {context._command_list.Get()};
        context._queue->ExecuteCommandLists(1u, command_lists);
        CheckHr(context._queue->Signal(context._fence.Get(), ++context._fence_value), "Signal GPU fence");
        HANDLE event_handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Require(event_handle != nullptr, "could not create GPU fence event");
        const HRESULT event_result = context._fence->SetEventOnCompletion(context._fence_value, event_handle);
        const DWORD wait_result = SUCCEEDED(event_result) ? WaitForSingleObject(event_handle, 30000u) : WAIT_FAILED;
        CloseHandle(event_handle);
        CheckHr(event_result, "SetEventOnCompletion");
        Require(wait_result == WAIT_OBJECT_0, "path probe compute dispatch timed out");
        CheckHr(context._device->GetDeviceRemovedReason(), "GetDeviceRemovedReason");

        std::vector<uint32_t> output(kOutputWordCount);
        D3D12_RANGE read_range{0u, static_cast<SIZE_T>(output.size() * sizeof(uint32_t))};
        void *mapped = nullptr;
        CheckHr(context._readback_buffer->Map(0u, &read_range, &mapped), "Map path probe readback");
        std::memcpy(output.data(), mapped, output.size() * sizeof(uint32_t));
        D3D12_RANGE no_write{0u, 0u};
        context._readback_buffer->Unmap(0u, &no_write);
        return output;
    }

    float FloatValue(uint32_t bits)
    {
        return std::bit_cast<float>(bits);
    }

    void CompareVector(const float *cpu_values, const std::vector<uint32_t> &gpu_output, size_t gpu_word,
                       double &max_abs_error)
    {
        for (uint32_t channel = 0u; channel < 3u; ++channel)
        {
            const float cpu_value = cpu_values[channel];
            const float gpu_value = FloatValue(gpu_output[gpu_word + channel]);
            const float tolerance = kToleranceAbsolute + kToleranceRelative * std::abs(cpu_value);
            const float absolute_error = std::abs(cpu_value - gpu_value);
            if (!std::isfinite(cpu_value) || !std::isfinite(gpu_value) || absolute_error > tolerance)
            {
                throw std::runtime_error("CPU/GPU sample mismatch channel=" + std::to_string(channel) +
                    " cpu=" + std::to_string(cpu_value) + " gpu=" + std::to_string(gpu_value) +
                    " abs_error=" + std::to_string(absolute_error) + " tolerance=" + std::to_string(tolerance));
            }
            max_abs_error = std::max(max_abs_error, static_cast<double>(absolute_error));
        }
    }

    double StandardError(double sum, double sum_squared, uint32_t sample_count)
    {
        if (sample_count < 2u) return 0.0;
        const double count = static_cast<double>(sample_count);
        const double mean = sum / count;
        const double sample_variance = std::max(0.0, (sum_squared - count * mean * mean) / (count - 1.0));
        return std::sqrt(sample_variance / count);
    }

    float3 ReceiverPosition(uint32_t receiver_index)
    {
        switch (receiver_index)
        {
        case 0u: return float3(0.0f, 0.0f, 0.0f);
        case 1u: return float3(0.95f, 0.0f, 0.0f);
        case 2u: return float3(0.0f, 0.0f, -0.25f);
        default: return float3(1.1f, 0.0f, 0.0f);
        }
    }

    void ValidateAndWrite(const fs::path &path, const GpuContext &context, const std::vector<uint32_t> &output,
                          const CpuTransportSceneAccess &cpu_access, double gpu_dispatch_fence_ms)
    {
        Require(output[1] == 2u && output[2] == 1u, "fixed primary ray hits the expected opaque ceiling triangle");
        Require(output[3] == 1u, "fixed primary ray hits the expected front face");
        Require(std::abs(FloatValue(output[0]) - 0.5f) < 1e-5f, "fixed primary ray t matches the CPU fixture");
        Require(std::abs(FloatValue(output[4]) - 0.025f) < 1e-4f &&
                std::abs(FloatValue(output[5]) - 0.525f) < 1e-4f,
                "fixed primary ray barycentrics match the interior CPU oracle");

        CpuTraceRay primary_ray;
        primary_ray._origin = float3(0.05f, 0.1f, 0.5f);
        primary_ray._direction = float3(0.0f, 0.0f, 1.0f);
        primary_ray._t_min = 1e-5f;
        primary_ray._t_max = 10000.0f;
        const CpuTransportPathHit cpu_hit = TraceClosest(cpu_access, primary_ray);
        Require(cpu_hit._type == CpuTransportHitType::kSurface && cpu_hit._trace_hit._source_triangle_index == output[2] &&
                cpu_hit._trace_hit._front_face && std::abs(cpu_hit._t - FloatValue(output[0])) < 1e-5f &&
                std::abs(cpu_hit._trace_hit._barycentrics.x - FloatValue(output[4])) < 1e-4f &&
                std::abs(cpu_hit._trace_hit._barycentrics.y - FloatValue(output[5])) < 1e-4f,
                "CPU BVH and GPU software traversal agree on primary triangle, t, face, and barycentrics");

        std::array<std::array<double, 3u>, kProfileCount> gpu_sums{};
        std::array<std::array<double, 3u>, kProfileCount> gpu_sums_squared{};
        std::array<std::array<double, 3u>, kProfileCount> cpu_sums{};
        std::array<std::array<double, 3u>, kProfileCount> cpu_sums_squared{};
        std::array<double, kProfileCount> max_abs_errors{};
        std::array<uint32_t, kProfileCount> nonzero_samples{};
        std::array<uint32_t, kProfileCount> two_scatter_samples{};
        std::ofstream report(path, std::ios::out | std::ios::trunc);
        Require(report.good(), "could not create path probe GPU results JSON");
        report << "{\n  \"adapter\": \"";
        for (wchar_t character : context._adapter_name) report << (character < 128 ? char(character) : '?');
        report << "\",\n  \"dxr_tier\": " << context._dxr_tier
               << ",\n  \"validation\": \"" << (context._use_dxr ? "DXR AS/TraceRay/DispatchRays numeric readback" :
                   "D3D12 compute numeric dispatch/readback with software triangle-buffer traversal") << "\",\n"
               << "  \"production_bvh_used\": false,\n  \"color_bleed_fixture\": true,\n"
               << "  \"gpu_dispatch_and_fence_ms\": " << gpu_dispatch_fence_ms << ",\n"
               << "  \"sample_count\": " << kSampleCount << ",\n  \"stable_id\": " << kStableId
               << ",\n  \"seed\": " << kSeed << ",\n  \"max_depth\": " << kMaxDepth
               << ",\n  \"primary_hit\": {\"kind\": " << output[1] << ", \"surface_token\": " << output[2]
               << ", \"front_face\": " << output[3] << ", \"t\": " << FloatValue(output[0])
               << ", \"barycentrics\": [" << FloatValue(output[4]) << ", " << FloatValue(output[5])
               << "]},\n"
               << "  \"profiles\": {\n";
        const std::array<const char *, kProfileCount> profile_names = {"lambert", "opaque_ggx"};
        for (uint32_t profile = 0u; profile < kProfileCount; ++profile)
        {
            report << "    \"" << profile_names[profile] << "\": {\"samples\": [\n";
            for (uint32_t sample = 0u; sample < kSampleCount; ++sample)
            {
                const size_t record = 1u + profile * kSampleCount + sample;
                const size_t word = record * kWordsPerRecord;
                const float radiance[3] = {FloatValue(output[word]), FloatValue(output[word + 1u]),
                                           FloatValue(output[word + 2u])};
                const float direct[3] = {FloatValue(output[word + 3u]), FloatValue(output[word + 4u]),
                                         FloatValue(output[word + 5u])};
                const float indirect[3] = {FloatValue(output[word + 6u]), FloatValue(output[word + 7u]),
                                           FloatValue(output[word + 8u])};
                for (uint32_t channel = 0u; channel < 3u; ++channel)
                {
                    Require(std::isfinite(radiance[channel]) && std::isfinite(direct[channel]) &&
                            std::isfinite(indirect[channel]), "path integrator output is finite");
                    gpu_sums[profile][channel] += radiance[channel];
                    gpu_sums_squared[profile][channel] += double(radiance[channel]) * radiance[channel];
                    if (radiance[channel] > 0.0f) ++nonzero_samples[profile];
                }
                if (output[word + 9u] >= 2u) ++two_scatter_samples[profile];
                CpuPathIntegratorSettings cpu_settings;
                cpu_settings._mode = ECpuPathIntegratorMode::kPathRadiance;
                cpu_settings._profile = profile == 0u ? ECpuIrradianceProfile::kLambertReference
                                                       : ECpuIrradianceProfile::kOpaqueGgxSingleSurfaceScatter;
                cpu_settings._seed = kSeed;
                cpu_settings._sample_begin = sample;
                cpu_settings._sample_count = 1u;
                cpu_settings._max_scatter_depth = kMaxDepth;
                cpu_settings._max_distance = 10000.0f;
                cpu_settings._ray_offset = 1e-4f;
                cpu_settings._environment_nee = false;
                const CpuPathIntegratorResult cpu_result = IntegratePathRadiance(cpu_access, primary_ray,
                                                                                  kStableId, cpu_settings);
                Require(cpu_result._success && cpu_result._sample_count == 1u,
                        "CPU shared path API returns each fixed parity sample");
                const float cpu_radiance[3] = {cpu_result._radiance.x, cpu_result._radiance.y, cpu_result._radiance.z};
                const float cpu_direct[3] = {cpu_result._direct_radiance.x, cpu_result._direct_radiance.y,
                                             cpu_result._direct_radiance.z};
                const float cpu_indirect[3] = {cpu_result._indirect_radiance.x, cpu_result._indirect_radiance.y,
                                               cpu_result._indirect_radiance.z};
                CompareVector(cpu_radiance, output, word, max_abs_errors[profile]);
                CompareVector(cpu_direct, output, word + 3u, max_abs_errors[profile]);
                CompareVector(cpu_indirect, output, word + 6u, max_abs_errors[profile]);
                for (uint32_t channel = 0u; channel < 3u; ++channel)
                {
                    cpu_sums[profile][channel] += cpu_radiance[channel];
                    cpu_sums_squared[profile][channel] += double(cpu_radiance[channel]) * cpu_radiance[channel];
                }
                Require(cpu_result._scatter_count == output[word + 9u],
                        "CPU and GPU fixed samples use the same scatter budget");
                Require(cpu_result._final_rng_state == output[word + 10u],
                        "CPU and GPU fixed samples finish at the same RNG state");
                Require(output[word + 11u] == 2u, "path sample primary ray hits a surface");
                Require(output[word + 13u] == 1u && std::abs(FloatValue(output[word + 14u]) - 0.5f) < 1e-5f,
                        "path sample retains primary front-face and t information");
                Require(std::abs(radiance[0] - direct[0] - indirect[0]) < kToleranceAbsolute &&
                        std::abs(radiance[1] - direct[1] - indirect[1]) < kToleranceAbsolute &&
                        std::abs(radiance[2] - direct[2] - indirect[2]) < kToleranceAbsolute,
                        "direct and indirect partitions sum to full radiance");
                report << "      {\"sample_index\": " << sample << ", \"radiance\": [" << radiance[0] << ", "
                       << radiance[1] << ", " << radiance[2] << "], \"direct\": [" << direct[0] << ", "
                       << direct[1] << ", " << direct[2] << "], \"indirect\": [" << indirect[0] << ", "
                       << indirect[1] << ", " << indirect[2] << "], \"scatter_count\": " << output[word + 9u]
                       << ", \"final_rng\": " << output[word + 10u] << ", \"first_hit_albedo\": ["
                       << FloatValue(output[word + 15u]) << ", " << FloatValue(output[word + 16u]) << ", "
                       << FloatValue(output[word + 17u]) << "], \"first_hit_normal\": ["
                       << FloatValue(output[word + 18u]) << ", " << FloatValue(output[word + 19u]) << ", "
                       << FloatValue(output[word + 20u]) << "], \"coverage\": " << FloatValue(output[word + 21u])
                       << "}" << (sample + 1u == kSampleCount ? "\n" : ",\n");
            }
            report << "    ], \"spp\": " << kSampleCount << ", \"seed\": " << kSeed
                   << ", \"gpu_mean_radiance\": [" << gpu_sums[profile][0] / kSampleCount << ", "
                   << gpu_sums[profile][1] / kSampleCount << ", " << gpu_sums[profile][2] / kSampleCount
                   << "], \"cpu_mean_radiance\": [" << cpu_sums[profile][0] / kSampleCount << ", "
                   << cpu_sums[profile][1] / kSampleCount << ", " << cpu_sums[profile][2] / kSampleCount
                   << "], \"gpu_stderr\": [" << StandardError(gpu_sums[profile][0], gpu_sums_squared[profile][0], kSampleCount)
                   << ", " << StandardError(gpu_sums[profile][1], gpu_sums_squared[profile][1], kSampleCount) << ", "
                   << StandardError(gpu_sums[profile][2], gpu_sums_squared[profile][2], kSampleCount)
                   << "], \"cpu_stderr\": [" << StandardError(cpu_sums[profile][0], cpu_sums_squared[profile][0], kSampleCount)
                   << ", " << StandardError(cpu_sums[profile][1], cpu_sums_squared[profile][1], kSampleCount) << ", "
                   << StandardError(cpu_sums[profile][2], cpu_sums_squared[profile][2], kSampleCount)
                   << "], \"max_abs_error\": " << max_abs_errors[profile]
                   << ", \"nonzero_channel_samples\": " << nonzero_samples[profile]
                   << ", \"two_scatter_samples\": " << two_scatter_samples[profile] << "}"
                   << (profile + 1u == kProfileCount ? "\n" : ",\n");
            Require(nonzero_samples[profile] > 0u, "each BSDF profile produces nonzero escaped environment radiance");
            Require(two_scatter_samples[profile] > 0u, "each BSDF profile reaches two shared integrator scatters");
        }
        report << "  },\n  \"receiver_modes\": {\n";
        const std::array<const char *, kReceiverModeCount> receiver_mode_names = {
            "direct_irradiance", "full_irradiance", "single_bounce_indirect"};
        const std::array<const char *, kReceiverPointCount> receiver_point_names = {
            "interior", "near_edge", "occluded", "outside"};
        for (uint32_t mode_index = 0u; mode_index < kReceiverModeCount; ++mode_index)
        {
            report << "    \"" << receiver_mode_names[mode_index] << "\": {\n";
            for (uint32_t receiver_index = 0u; receiver_index < kReceiverPointCount; ++receiver_index)
            {
                std::array<double, 3u> gpu_sum{};
                std::array<double, 3u> gpu_sum_squared{};
                std::array<double, 3u> cpu_sum{};
                std::array<double, 3u> cpu_sum_squared{};
                double max_abs_error = 0.0;
                uint32_t nonzero_samples = 0u;
                const CpuIrradianceReceiver receiver{ReceiverPosition(receiver_index),
                    float3(0.0f, 0.0f, 1.0f), float3(0.0f, 0.0f, 1.0f), 0u};
                report << "      \"" << receiver_point_names[receiver_index] << "\": {\"samples\": [\n";
                for (uint32_t sample = 0u; sample < kSampleCount; ++sample)
                {
                    const size_t record = 1u + kPathModeCount * kSampleCount +
                        (mode_index * kReceiverPointCount + receiver_index) * kSampleCount + sample;
                    const size_t word = record * kWordsPerRecord;
                    const float gpu_radiance[3] = {FloatValue(output[word]), FloatValue(output[word + 1u]),
                                                   FloatValue(output[word + 2u])};
                    const float gpu_direct[3] = {FloatValue(output[word + 3u]), FloatValue(output[word + 4u]),
                                                 FloatValue(output[word + 5u])};
                    const float gpu_indirect[3] = {FloatValue(output[word + 6u]), FloatValue(output[word + 7u]),
                                                   FloatValue(output[word + 8u])};
                    float cpu_radiance[3]{};
                    float cpu_direct[3]{};
                    float cpu_indirect[3]{};
                    uint32_t cpu_scatter_count = 0u;
                    uint32_t cpu_rng_state = 0u;
                    if (mode_index < 2u)
                    {
                        CpuPathIntegratorSettings settings;
                        settings._mode = mode_index == 0u ? ECpuPathIntegratorMode::kDirectIrradiance
                                                          : ECpuPathIntegratorMode::kFullIrradiance;
                        settings._profile = ECpuIrradianceProfile::kLambertReference;
                        settings._seed = kSeed;
                        settings._sample_begin = sample;
                        settings._sample_count = 1u;
                        settings._max_scatter_depth = 2u;
                        settings._max_distance = 10000.0f;
                        settings._ray_offset = 1e-4f;
                        settings._environment_nee = true;
                        const CpuPathIntegratorResult result = IntegrateSurfaceIrradiance(
                            cpu_access, receiver, kStableId, settings);
                        Require(result._success && result._sample_count == 1u,
                                "CPU receiver irradiance API returns the fixed point sample");
                        cpu_radiance[0] = result._irradiance.x;
                        cpu_radiance[1] = result._irradiance.y;
                        cpu_radiance[2] = result._irradiance.z;
                        cpu_direct[0] = result._direct_irradiance.x;
                        cpu_direct[1] = result._direct_irradiance.y;
                        cpu_direct[2] = result._direct_irradiance.z;
                        cpu_indirect[0] = result._indirect_irradiance.x;
                        cpu_indirect[1] = result._indirect_irradiance.y;
                        cpu_indirect[2] = result._indirect_irradiance.z;
                        cpu_scatter_count = result._scatter_count;
                        cpu_rng_state = result._final_rng_state;
                    }
                    else
                    {
                        CpuIrradianceSettings settings;
                        settings._profile = ECpuIrradianceProfile::kLambertReference;
                        settings._seed = kSeed;
                        settings._sample_begin = sample;
                        settings._sample_count = 1u;
                        settings._max_distance = 10000.0f;
                        settings._ray_offset = 1e-4f;
                        settings._environment_nee = false;
                        std::array<CpuTransportDiagnostic, 1u> diagnostics{};
                        const CpuIrradianceResult result = IntegrateSingleBounceIndirect(
                            cpu_access, receiver, kStableId, settings, diagnostics);
                        Require(result._success && result._sample_count == 1u,
                                "CPU M3 single-bounce API returns the fixed point sample");
                        const auto &diagnostic = diagnostics[0];
                        Require(output[word + 10u] == static_cast<uint32_t>(diagnostic._initial_hit._type) &&
                                output[word + 14u] == static_cast<uint32_t>(diagnostic._secondary_hit._type),
                                "CPU and GPU M3 initial/terminal hit classifications match");
                        if (diagnostic._initial_hit._type == CpuTransportHitType::kSurface)
                        {
                            Require(output[word + 11u] == diagnostic._initial_hit._trace_hit._source_triangle_index &&
                                    (output[word + 12u] != 0u) == diagnostic._initial_hit._trace_hit._front_face &&
                                    std::abs(FloatValue(output[word + 13u]) - diagnostic._initial_hit._t) < 1e-4f &&
                                    std::abs(FloatValue(output[word + 21u]) - diagnostic._initial_hit._trace_hit._barycentrics.x) < 1e-4f &&
                                    std::abs(FloatValue(output[word + 22u]) - diagnostic._initial_hit._trace_hit._barycentrics.y) < 1e-4f,
                                    "CPU and GPU M3 initial triangle hit, t, face, and barycentrics match");
                        }
                        cpu_radiance[0] = result._irradiance.x;
                        cpu_radiance[1] = result._irradiance.y;
                        cpu_radiance[2] = result._irradiance.z;
                        cpu_indirect[0] = result._irradiance.x;
                        cpu_indirect[1] = result._irradiance.y;
                        cpu_indirect[2] = result._irradiance.z;
                    }

                    CompareVector(cpu_radiance, output, word, max_abs_error);
                    if (mode_index < 2u)
                    {
                        CompareVector(cpu_direct, output, word + 3u, max_abs_error);
                        CompareVector(cpu_indirect, output, word + 6u, max_abs_error);
                        Require(cpu_scatter_count == output[word + 9u] && cpu_rng_state == output[word + 10u],
                                "CPU and GPU receiver path modes match scatter count and RNG state");
                    }
                    else
                    {
                        CompareVector(cpu_indirect, output, word + 6u, max_abs_error);
                        Require(output[word + 9u] == 1u || output[word + 9u] == 0u,
                                "M3 shared irradiance sample reports a valid result flag");
                    }
                    for (uint32_t channel = 0u; channel < 3u; ++channel)
                    {
                        Require(std::isfinite(gpu_radiance[channel]) && std::isfinite(gpu_direct[channel]) &&
                                std::isfinite(gpu_indirect[channel]), "receiver irradiance sample is finite");
                        gpu_sum[channel] += gpu_radiance[channel];
                        gpu_sum_squared[channel] += double(gpu_radiance[channel]) * gpu_radiance[channel];
                        cpu_sum[channel] += cpu_radiance[channel];
                        cpu_sum_squared[channel] += double(cpu_radiance[channel]) * cpu_radiance[channel];
                        if (gpu_radiance[channel] > 0.0f) ++nonzero_samples;
                    }
                    report << "        {\"sample_index\": " << sample << ", \"irradiance\": ["
                           << gpu_radiance[0] << ", " << gpu_radiance[1] << ", " << gpu_radiance[2]
                           << "], \"direct\": [" << gpu_direct[0] << ", " << gpu_direct[1] << ", "
                           << gpu_direct[2] << "], \"indirect\": [" << gpu_indirect[0] << ", "
                           << gpu_indirect[1] << ", " << gpu_indirect[2] << "]";
                    if (mode_index < 2u)
                        report << ", \"scatter_count\": " << output[word + 9u] << ", \"final_rng\": " << output[word + 10u];
                    else
                        report << ", \"sample_valid\": " << (output[word + 9u] != 0u ? "true" : "false")
                               << ", \"initial_hit_kind\": " << output[word + 10u];
                    report << "}" << (sample + 1u == kSampleCount ? "\n" : ",\n");
                }
                if (mode_index == 2u && receiver_index == 0u)
                    Require(gpu_sum[0] > gpu_sum[1] && gpu_sum[0] > gpu_sum[2],
                            "unit receiver indirect irradiance must show red surface color bleed despite the blue environment");
                report << "      ], \"spp\": " << kSampleCount << ", \"seed\": " << kSeed
                       << ", \"gpu_mean\": [" << gpu_sum[0] / kSampleCount << ", " << gpu_sum[1] / kSampleCount
                       << ", " << gpu_sum[2] / kSampleCount << "], \"cpu_mean\": ["
                       << cpu_sum[0] / kSampleCount << ", " << cpu_sum[1] / kSampleCount << ", "
                       << cpu_sum[2] / kSampleCount << "], \"gpu_stderr\": ["
                       << StandardError(gpu_sum[0], gpu_sum_squared[0], kSampleCount) << ", "
                       << StandardError(gpu_sum[1], gpu_sum_squared[1], kSampleCount) << ", "
                       << StandardError(gpu_sum[2], gpu_sum_squared[2], kSampleCount) << "], \"cpu_stderr\": ["
                       << StandardError(cpu_sum[0], cpu_sum_squared[0], kSampleCount) << ", "
                       << StandardError(cpu_sum[1], cpu_sum_squared[1], kSampleCount) << ", "
                       << StandardError(cpu_sum[2], cpu_sum_squared[2], kSampleCount) << "], \"max_abs_error\": "
                       << max_abs_error << ", \"nonzero_channel_samples\": " << nonzero_samples << "}"
                       << (receiver_index + 1u == kReceiverPointCount ? "\n" : ",\n");
            }
            report << "      }" << (mode_index + 1u == kReceiverModeCount ? "\n" : ",\n");
        }
        report << "  },\n  \"cpu_comparison\": \"pass\",\n  \"dxr_execution\": \""
               << (context._use_dxr ? "pass" : context._dxr_tier == 0u ? "unsupported" : "not run") << "\"\n}\n";
        Require(report.good(), "could not write path probe GPU results");
        (void)kToleranceRelative;
    }
}

int main(int argc, char **argv)
{
    try
    {
        Require(argc <= 3 && (argc < 3 || std::string(argv[2]) == "--dxr"),
                "usage: LightTransportPathGpuSmoke <probe-directory> [--dxr]");
        const fs::path output_root = argc > 1 ? fs::path(argv[1]) :
            fs::path("F:/AiluEngine/TestArtifacts/LightTransport_M5_20261126");
        const std::vector<uint8_t> bytes = ReadFile(output_root / "light_transport_path_probe.ashader");
        ComputeShaderVariantArtifact artifact;
        EShaderArtifactInvalidReason reason = EShaderArtifactInvalidReason::kNone;
        Require(ShaderArtifactSerializer::Deserialize(bytes, artifact, &reason), "path probe shader artifact deserialization failed");
        Require(!artifact._compute_shader._byte_code.empty() && !artifact._root_signature_blob.empty(),
                "path probe package contains DXIL and root signature");

        GpuContext context;
        SelectDevice(context);
        CreatePipeline(context, artifact);
        CreateResources(context);
        const auto dispatch_begin = std::chrono::steady_clock::now();
        const std::vector<uint32_t> output = Dispatch(context);
        const auto dispatch_end = std::chrono::steady_clock::now();
        std::ofstream raw_output(output_root / "path-gpu-readback.bin", std::ios::binary | std::ios::trunc);
        raw_output.write(reinterpret_cast<const char *>(output.data()),
                         static_cast<std::streamsize>(output.size() * sizeof(uint32_t)));
        Require(raw_output.good(), "write raw path probe readback");
        raw_output.close();
        const double gpu_dispatch_fence_ms = std::chrono::duration<double, std::milli>(
            dispatch_end - dispatch_begin).count();
        CpuTraceScene cpu_scene;
        CpuTransportSceneAccess cpu_access;
        BuildCpuOracle(cpu_scene, cpu_access);
        ValidateAndWrite(output_root / "path-gpu-results.json", context, output, cpu_access, gpu_dispatch_fence_ms);
        ValidateGpuComparisonControls(output, output_root / "path-comparator-controls.json");
        if (argc > 2)
        {
            GpuContext dxr_context;
            if (!SelectDevice(dxr_context, true))
            {
                std::ofstream report(output_root / "path-dxr-results.json");
                report << "{\"status\":\"unsupported\",\"dxr_execution\":\"not run\","
                          "\"reason\":\"no enumerated hardware D3D12 adapter supports DXR\",\"compute_cpu_comparison\":\"pass\"}\n";
                Require(report.good(), "write unsupported DXR report");
                std::cout << "LightTransportPathGpuSmoke DXR UNSUPPORTED; Compute/CPU passed; exit=2\n";
                return 2;
            }
            dxr_context._use_dxr = true;
            CreateDxrPipeline(dxr_context, ReadFile(output_root / "light_transport_path_dxr.dxil"));
            CreateResources(dxr_context);
            const auto dxr_begin = std::chrono::steady_clock::now();
            const auto dxr_output = Dispatch(dxr_context);
            const double dxr_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - dxr_begin).count();
            std::ofstream raw_dxr(output_root / "path-dxr-readback.bin", std::ios::binary);
            raw_dxr.write(reinterpret_cast<const char *>(dxr_output.data()), static_cast<std::streamsize>(dxr_output.size() * sizeof(uint32_t)));
            Require(raw_dxr.good(), "write raw DXR readback");
            ValidateAndWrite(output_root / "path-dxr-results.json", dxr_context, dxr_output, cpu_access, dxr_ms);
            // Both lanes validate all contributions and exact RNG against the same independent CPU oracle.
            WriteGpuLaneComparison(CompareGpuLanes(output, dxr_output), output_root / "path-three-backend-results.json");
        }
        std::cout << "LightTransportPathGpuSmoke PASS adapter=" << std::string(context._adapter_name.begin(),
                      context._adapter_name.end()) << " profiles=" << kProfileCount << " samples=" << kSampleCount
                  << " dxr_tier=" << context._dxr_tier << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportPathGpuSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
