#include "Framework/Common/StringConversion.h"
#include "Framework/Math/ALMath.hpp"
#include "Render/ShaderArtifact.h"

#include <Windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "Res/Shaders/hlsl/light_transport/shared_math.hlsli"
#include "Res/Shaders/hlsl/light_transport/opaque_bsdf.hlsli"

namespace fs = std::filesystem;
using namespace Ailu;
using namespace Ailu::Render;
using Microsoft::WRL::ComPtr;
using namespace Ailu::Render::LightTransport;

namespace
{
    constexpr size_t kOutputCount = 29u;
    constexpr uint32_t kSeed = 0x12345678u;

    struct GpuContext
    {
        ComPtr<ID3D12Device> _device;
        ComPtr<ID3D12CommandQueue> _queue;
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _command_list;
        ComPtr<ID3D12Fence> _fence;
        ComPtr<ID3D12Resource> _output;
        ComPtr<ID3D12Resource> _readback;
        ComPtr<ID3D12DescriptorHeap> _descriptor_heap;
        ComPtr<ID3D12RootSignature> _root_signature;
        ComPtr<ID3D12PipelineState> _pipeline;
        UINT _root_table_index = UINT_MAX;
        UINT _dxr_tier = 0u;
        UINT64 _fence_value = 0u;
        WString _adapter_name;
    };

    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void CheckHr(HRESULT result, const char *operation)
    {
        if (FAILED(result)) throw std::runtime_error(std::string(operation) + " failed: " + std::to_string(static_cast<uint32_t>(result)));
    }

    Vector<u8> ReadArtifact(const fs::path &path)
    {
        std::ifstream file(path, std::ios::binary);
        Require(file.good(), "production shared math package artifact is missing; run LightTransportCompileProbe first");
        file.seekg(0, std::ios::end);
        const auto size = file.tellg();
        Require(size > 0, "production shared math package artifact is empty");
        Vector<u8> bytes(static_cast<size_t>(size));
        file.seekg(0, std::ios::beg);
        file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        Require(file.good() || file.eof(), "could not read production math artifact");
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

    void SelectDevice(GpuContext &context)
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
            DXGI_ADAPTER_DESC3 desc{};
            if (FAILED(adapter->GetDesc3(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG3_SOFTWARE) != 0u) continue;
            ComPtr<ID3D12Device> device;
            if (FAILED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) continue;
            D3D12_FEATURE_DATA_SHADER_MODEL shader_model{D3D_SHADER_MODEL_6_1};
            if (FAILED(device->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shader_model, sizeof(shader_model))) ||
                shader_model.HighestShaderModel < D3D_SHADER_MODEL_6_1) continue;
            D3D12_FEATURE_DATA_D3D12_OPTIONS5 options5{};
            if (SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options5, sizeof(options5))))
                context._dxr_tier = static_cast<UINT>(options5.RaytracingTier);
            context._adapter_name = desc.Description;
            context._device = std::move(device);
            break;
        }
        Require(context._device != nullptr, "no hardware D3D12 adapter supports Shader Model 6.1");
    }

    UINT FindOutputRootParameter(const Vector<u8> &root_signature_blob)
    {
        ComPtr<ID3D12VersionedRootSignatureDeserializer> deserializer;
        CheckHr(D3D12CreateVersionedRootSignatureDeserializer(root_signature_blob.data(), root_signature_blob.size(),
                                                               IID_PPV_ARGS(&deserializer)),
                "D3D12CreateVersionedRootSignatureDeserializer");
        const auto *desc = deserializer->GetUnconvertedRootSignatureDesc();
        Require(desc != nullptr, "shader package root signature has no descriptor");
        auto range_matches = [](const D3D12_DESCRIPTOR_RANGE1 &range)
        {
            return range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV && range.BaseShaderRegister == 0u &&
                   range.RegisterSpace == 0u;
        };
        if (desc->Version == D3D_ROOT_SIGNATURE_VERSION_1_1)
        {
            for (UINT index = 0u; index < desc->Desc_1_1.NumParameters; ++index)
            {
                const auto &parameter = desc->Desc_1_1.pParameters[index];
                if (parameter.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) continue;
                const auto &table = parameter.DescriptorTable;
                for (UINT range_index = 0u; range_index < table.NumDescriptorRanges; ++range_index)
                    if (range_matches(table.pDescriptorRanges[range_index])) return index;
            }
        }
        else if (desc->Version == D3D_ROOT_SIGNATURE_VERSION_1_0)
        {
            for (UINT index = 0u; index < desc->Desc_1_0.NumParameters; ++index)
            {
                const auto &parameter = desc->Desc_1_0.pParameters[index];
                if (parameter.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) continue;
                const auto &table = parameter.DescriptorTable;
                for (UINT range_index = 0u; range_index < table.NumDescriptorRanges; ++range_index)
                {
                    const auto &range = table.pDescriptorRanges[range_index];
                    if (range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_UAV && range.BaseShaderRegister == 0u &&
                        range.RegisterSpace == 0u)
                        return index;
                }
            }
        }
        throw std::runtime_error("package root signature has no UAV u0 descriptor table");
    }

    void CreatePipeline(GpuContext &context, const ComputeShaderVariantArtifact &artifact)
    {
        CheckHr(context._device->CreateRootSignature(0u, artifact._root_signature_blob.data(),
                                                     artifact._root_signature_blob.size(),
                                                     IID_PPV_ARGS(&context._root_signature)), "CreateRootSignature");
        context._root_table_index = FindOutputRootParameter(artifact._root_signature_blob);
        D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
        desc.pRootSignature = context._root_signature.Get();
        desc.CS = {artifact._compute_shader._byte_code.data(), artifact._compute_shader._byte_code.size()};
        CheckHr(context._device->CreateComputePipelineState(&desc, IID_PPV_ARGS(&context._pipeline)),
                "CreateComputePipelineState");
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

        const UINT64 output_size = kOutputCount * sizeof(uint32_t);
        context._output = CreateBuffer(context._device.Get(), output_size, D3D12_HEAP_TYPE_DEFAULT,
                                       D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
                                       D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        context._readback = CreateBuffer(context._device.Get(), output_size, D3D12_HEAP_TYPE_READBACK,
                                         D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);

        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
        heap_desc.NumDescriptors = 1u;
        heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
        CheckHr(context._device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&context._descriptor_heap)), "CreateDescriptorHeap");
        D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
        view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
        view.Format = DXGI_FORMAT_UNKNOWN;
        view.Buffer.NumElements = static_cast<UINT>(kOutputCount);
        view.Buffer.StructureByteStride = sizeof(uint32_t);
        context._device->CreateUnorderedAccessView(context._output.Get(), nullptr, &view,
                                                   context._descriptor_heap->GetCPUDescriptorHandleForHeapStart());
    }

    std::array<uint32_t, kOutputCount> Dispatch(GpuContext &context)
    {
        CheckHr(context._command_list->Close(), "Close command list");
        CheckHr(context._allocator->Reset(), "Reset command allocator");
        CheckHr(context._command_list->Reset(context._allocator.Get(), context._pipeline.Get()), "Reset command list");
        ID3D12DescriptorHeap *heaps[] = {context._descriptor_heap.Get()};
        context._command_list->SetDescriptorHeaps(1u, heaps);
        context._command_list->SetComputeRootSignature(context._root_signature.Get());
        context._command_list->SetComputeRootDescriptorTable(context._root_table_index,
                                                              context._descriptor_heap->GetGPUDescriptorHandleForHeapStart());
        context._command_list->Dispatch(1u, 1u, 1u);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {context._output.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                              D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE};
        context._command_list->ResourceBarrier(1u, &barrier);
        context._command_list->CopyBufferRegion(context._readback.Get(), 0u, context._output.Get(), 0u,
                                                kOutputCount * sizeof(uint32_t));
        CheckHr(context._command_list->Close(), "Close dispatch command list");
        ID3D12CommandList *command_lists[] = {context._command_list.Get()};
        context._queue->ExecuteCommandLists(1u, command_lists);
        CheckHr(context._queue->Signal(context._fence.Get(), ++context._fence_value), "Signal GPU fence");
        HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Require(event != nullptr, "could not create GPU fence event");
        const HRESULT completion_result = context._fence->SetEventOnCompletion(context._fence_value, event);
        const DWORD wait_result = SUCCEEDED(completion_result) ? WaitForSingleObject(event, 30000u) : WAIT_FAILED;
        CloseHandle(event);
        CheckHr(completion_result, "SetEventOnCompletion");
        Require(wait_result == WAIT_OBJECT_0, "GPU compute dispatch timed out");
        CheckHr(context._device->GetDeviceRemovedReason(), "GetDeviceRemovedReason");

        std::array<uint32_t, kOutputCount> output{};
        D3D12_RANGE read_range{0u, sizeof(output)};
        void *mapped = nullptr;
        CheckHr(context._readback->Map(0u, &read_range, &mapped), "Map readback buffer");
        std::memcpy(output.data(), mapped, sizeof(output));
        D3D12_RANGE no_write{0u, 0u};
        context._readback->Unmap(0u, &no_write);
        return output;
    }

    float BitsToFloat(uint32_t value)
    {
        return std::bit_cast<float>(value);
    }

    void Compare(const std::array<uint32_t, kOutputCount> &actual, std::array<float, kOutputCount> &expected)
    {
        uint32_t state = kSeed;
        const uint32_t hash = PcgHash(state);
        const float random = SampleUnit(state);
        const float3 direction = SampleCosineHemisphere(float3(0.0f, 0.0f, 1.0f), float2(0.25f, 0.375f));
        const float pdf = PdfCosineHemisphere(direction.z);
        const float mis = PowerHeuristic(0.25f, 0.5f);
        const float3 fresnel = FresnelSchlick(float3(0.04f, 0.2f, 0.8f), 1.0f, 0.4f);
        const float3 half_vector = Math::Normalize(float3(0.6f, 0.0f, 0.8f));
        const float ggx_distribution = DPathGGX(0.3f, float3(0.0f, 0.0f, 1.0f), half_vector);
        const float ggx_pdf = PdfGGX_VNDF(0.3f, 0.8f, 0.6f, 0.9f);
        const float smith = SmithG1GGX(0.9f, 0.3f);
        const float area_pdf = PdfAreaToSolidAngle(2.0f, 9.0f, 0.5f);
        const float range_attenuation = LightRangeAttenuation(2.0f, 10.0f);
        const float3 ggx = SampleGGX(float3(0.0f, 0.0f, 1.0f), 0.3f, 0.4f, 0.2f);
        const float3 view = Math::Normalize(float3(0.3f, 0.2f, 0.93f));
        const float3 vndf = SampleGGXVndf(float3(0.0f, 0.0f, 1.0f), view, 0.3f, 0.4f, 0.2f);
        const float3 normal(0.0f, 0.0f, 1.0f);
        const OpaqueMaterial material{float3(1.0f, 1.0f, 1.0f), 0.5f, 0.0f};
        const OpaqueBsdfEval evaluation = EvaluateOpaqueBsdf(normal, normal, normal, material);
        const OpaqueBsdfSample sample = SampleOpaqueBsdf(normal, normal, material, 0.99f, 0.25f, 0.25f);
        expected = {static_cast<float>(hash), random, static_cast<float>(state), direction.x, direction.y, direction.z, pdf, mis,
                    fresnel.x, fresnel.y, fresnel.z, ggx_distribution, ggx_pdf, smith, area_pdf, range_attenuation,
                    ggx.x, ggx.y, ggx.z, vndf.x, vndf.y, vndf.z, evaluation._value.x, evaluation._pdf,
                    sample._wi.z, sample._weight.x, sample._pdf, sample._valid ? 1.0f : 0.0f,
                    sample._is_delta ? 1.0f : 0.0f};

        Require(actual[0] == hash, "GPU PCG hash matches the exact CPU uint32 result");
        Require(actual[2] == state, "GPU SampleUnit advances state by the exact CPU PCG result");
        Require(actual[27] == 1u && actual[28] == 0u, "GPU opaque diffuse sample validity and delta flags are correct");
        for (size_t index = 1u; index < kOutputCount; ++index)
        {
            if (index == 2u) continue;
            if (index >= 27u) continue;
            const float gpu_value = BitsToFloat(actual[index]);
            const float cpu_value = expected[index];
            const float tolerance = 2.0e-5f + 2.0e-4f * std::abs(cpu_value);
            Require(std::isfinite(gpu_value) && std::abs(gpu_value - cpu_value) <= tolerance,
                    "GPU shared transport value exceeds the fixed CPU comparison tolerance");
        }
    }

    void WriteReport(const fs::path &path, const GpuContext &context,
                     const std::array<uint32_t, kOutputCount> &actual,
                     const std::array<float, kOutputCount> &expected)
    {
        std::ofstream report(path, std::ios::out | std::ios::trunc);
        Require(report.good(), "could not create GPU math validation report");
        report << "{\n  \"adapter\": \"" << ToChar(context._adapter_name) << "\",\n  \"dxr_tier\": " << context._dxr_tier << ",\n"
               << "  \"validation\": \"compute numeric dispatch/readback; no DXR or image validation\",\n"
               << "  \"values\": [\n";
        uint32_t expected_state = kSeed;
        const uint32_t expected_hash = PcgHash(expected_state);
        SampleUnit(expected_state);
        for (size_t index = 0u; index < kOutputCount; ++index)
        {
            report << "    {\"index\": " << index << ", \"gpu_bits\": " << actual[index] << ", \"cpu_reference\": ";
            if (index == 0u) report << expected_hash;
            else if (index == 2u) report << expected_state;
            else if (index == 27u) report << 1u;
            else if (index == 28u) report << 0u;
            else report << expected[index];
            report << "}" << (index + 1u == kOutputCount ? "\n" : ",\n");
        }
        report << "  ]\n}\n";
        Require(report.good(), "could not write GPU math validation report");
    }
}

int main(int argc, char **argv)
{
    try
    {
        const fs::path output_root = argc > 1 ? fs::path(argv[1]) :
            fs::path("F:/AiluEngine/TestArtifacts/LightTransport_M1_20261126/probe");
        const auto bytes = ReadArtifact(output_root / "light_transport_math_probe.ashader");
        ComputeShaderVariantArtifact artifact;
        EShaderArtifactInvalidReason reason = EShaderArtifactInvalidReason::kNone;
        Require(ShaderArtifactSerializer::Deserialize(bytes, artifact, &reason), "production math artifact deserialization failed");
        Require(!artifact._compute_shader._byte_code.empty() && !artifact._root_signature_blob.empty(),
                "production math artifact has bytecode and root signature");

        GpuContext context;
        SelectDevice(context);
        CreatePipeline(context, artifact);
        CreateResources(context);
        const auto actual = Dispatch(context);
        std::array<float, kOutputCount> expected{};
        Compare(actual, expected);
        WriteReport(output_root / "gpu-numeric.json", context, actual, expected);
        std::cout << "LightTransportMathGpuSmoke PASS adapter=" << ToChar(context._adapter_name)
                  << " compared_values=" << kOutputCount << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportMathGpuSmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
