#include "RHI/DX12/D3DSampler.h"
#include "RHI/DX12/D3DStaticSamplers.h"
#include "RHI/DX12/D3DDebugMessageCapture.h"
#include <Windows.h>
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace Ailu::RHI;
using namespace Ailu::RHI::DX12;

namespace
{
    using Color = std::array<float, 4>;
    constexpr unsigned kOutputCapacity = 512;

    void CheckHr(HRESULT result)
    {
        if (FAILED(result)) throw std::runtime_error("HRESULT=" + std::to_string(static_cast<unsigned>(result)));
    }

    struct Results
    {
        unsigned _checks = 0, _failures = 0, _gpu_queries = 0;
        std::ofstream _tests;
        void Expect(bool passed, const std::string &label)
        {
            ++_checks;
            if (!passed) ++_failures;
            _tests << (passed ? "PASS " : "FAIL ") << label << std::endl;
        }
    };

    struct DebugLog
    {
        std::atomic<unsigned> _errors{0};
        std::mutex _mutex;
        std::ofstream _stream;
        static void CALLBACK Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR message, void *data)
        {
            auto &log = *static_cast<DebugLog *>(data);
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++log._errors;
            std::lock_guard lock(log._mutex);
            log._stream << static_cast<unsigned>(severity) << ',' << static_cast<unsigned>(id) << ',' << message << std::endl;
        }
    };

    Color Texel(unsigned mip, int x, int y)
    {
        const float value = 0.1f + 0.3f * mip + 0.05f * x + 0.025f * y;
        return {value, 0.25f + value * 0.5f, 0.75f - value * 0.25f, 1.0f};
    }

    bool AddressTexel(int &position, int width, EAddressMode mode)
    {
        if (mode == EAddressMode::kBorder && (position < 0 || position >= width)) return false;
        if (mode == EAddressMode::kRepeat) position = (position % width + width) % width;
        else if (mode == EAddressMode::kMirror)
        {
            position = (position % (width * 2) + width * 2) % (width * 2);
            if (position >= width) position = width * 2 - 1 - position;
        }
        else position = std::clamp(position, 0, width - 1);
        return true;
    }

    Color SampleMip(const SamplerDesc &desc, unsigned mip, float u, float v, bool linear, bool compare, float reference)
    {
        if (desc._address_u == EAddressMode::kMirrorOnce) u = std::abs(u);
        if (desc._address_v == EAddressMode::kMirrorOnce) v = std::abs(v);
        const int width = 4 >> mip;
        const auto fetch = [&](int x, int y)
        {
            const bool inside_u = AddressTexel(x, width, desc._address_u);
            const bool inside_v = AddressTexel(y, width, desc._address_v);
            Color value = inside_u && inside_v ? Texel(mip, x, y) : desc._border_color;
            if (compare)
            {
                const float depth = inside_u && inside_v ? 0.2f + 0.2f * x : desc._border_color[0];
                bool pass = false;
                switch (desc._compare_func)
                {
                    case ECompareFunc::kLess: pass = reference < depth; break;
                    case ECompareFunc::kLessEqual: pass = reference <= depth; break;
                    case ECompareFunc::kGreater: pass = reference > depth; break;
                    case ECompareFunc::kGreaterEqual: pass = reference >= depth; break;
                    case ECompareFunc::kEqual: pass = reference == depth; break;
                    case ECompareFunc::kNotEqual: pass = reference != depth; break;
                    case ECompareFunc::kNever: break;
                    case ECompareFunc::kAlways: pass = true; break;
                }
                value.fill(pass ? 1.0f : 0.0f);
            }
            return value;
        };
        if (!linear) return fetch(static_cast<int>(std::floor(u * width)), static_cast<int>(std::floor(v * width)));
        const float x = u * width - 0.5f, y = v * width - 0.5f;
        const int left = static_cast<int>(std::floor(x)), top = static_cast<int>(std::floor(y));
        const float fraction_x = x - left, fraction_y = y - top;
        const auto a = fetch(left, top), b = fetch(left + 1, top), c = fetch(left, top + 1), d = fetch(left + 1, top + 1);
        Color result{};
        for (unsigned channel = 0; channel < 4; ++channel)
            result[channel] = (a[channel] * (1 - fraction_x) + b[channel] * fraction_x) * (1 - fraction_y) +
                              (c[channel] * (1 - fraction_x) + d[channel] * fraction_x) * fraction_y;
        return result;
    }

    // Independent texture-coordinate/LOD oracle: no production converter or native bit encoding is used here.
    Color SampleOracle(const SamplerDesc &desc, float u, float v, float requested_lod, bool compare = false, float reference = 0.4f)
    {
        const float unclamped = std::clamp(requested_lod, desc._min_lod, desc._max_lod);
        const bool linear = (unclamped <= 0 ? desc._mag_filter : desc._min_filter) == EFilter::kLinear;
        const float lod = compare ? 0.0f : std::clamp(unclamped, 0.0f, 2.0f);
        if (desc._mip_filter == EMipmapFilter::kPoint || compare)
            return SampleMip(desc, static_cast<unsigned>(std::floor(lod + 0.5f)), u, v, linear, compare, reference);
        const unsigned low = static_cast<unsigned>(std::floor(lod)), high = std::min(low + 1, 2u);
        const float fraction = lod - low;
        const auto a = SampleMip(desc, low, u, v, linear, compare, reference), b = SampleMip(desc, high, u, v, linear, compare, reference);
        Color result{};
        for (unsigned channel = 0; channel < 4; ++channel) result[channel] = a[channel] * (1 - fraction) + b[channel] * fraction;
        return result;
    }

    struct Query
    {
        std::string _label;
        SamplerHandle _sampler;
        unsigned _mode = 0, _static_slot = 0;
        float _u = 0.43f, _v = 0.61f, _lod = 0, _gradient_x = 0.0625f, _gradient_y = 0.0625f, _compare = 0.4f;
        Color _expected{};
        int _parity_index = -1;
    };

    class GpuFixture
    {
    public:
        explicit GpuFixture(ID3D12Device *device, const std::filesystem::path &shader) : _device(device)
        {
            D3D12_COMMAND_QUEUE_DESC queue_desc{};
            CheckHr(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&_queue)));
            CheckHr(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&_allocator)));
            CheckHr(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, _allocator.Get(), nullptr, IID_PPV_ARGS(&_command)));
            CheckHr(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_completion)));
            CheckHr(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_gate)));
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
            heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            heap_desc.NumDescriptors = 2;
            heap_desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            CheckHr(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&_srv_heap)));
            D3D12_DESCRIPTOR_RANGE ranges[3]{};
            ranges[0] = {D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0};
            ranges[1] = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1, 0, 1, 0};
            ranges[2] = {D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER, 1, 0, 2, 0};
            D3D12_ROOT_PARAMETER parameters[5]{};
            for (unsigned index = 0; index < 3; ++index)
            {
                parameters[index].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
                parameters[index].DescriptorTable = {1, &ranges[index]};
            }
            parameters[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            parameters[3].Descriptor.ShaderRegister = 0;
            parameters[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
            parameters[4].Constants = {0, 0, 9};
            const auto &static_samplers = GetStaticSamplers();
            D3D12_ROOT_SIGNATURE_DESC root_desc{};
            root_desc.NumParameters = 5;
            root_desc.pParameters = parameters;
            root_desc.NumStaticSamplers = static_cast<unsigned>(static_samplers.size());
            root_desc.pStaticSamplers = static_samplers.data();
            ComPtr<ID3DBlob> serialized, errors;
            const auto serialized_result = D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors);
            if (FAILED(serialized_result) && errors) std::cerr << static_cast<const char *>(errors->GetBufferPointer());
            CheckHr(serialized_result);
            CheckHr(device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&_root)));
            ComPtr<ID3DBlob> bytecode;
            const auto compile_result = D3DCompileFromFile(shader.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, "Main", "cs_5_1",
                                                         D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &bytecode, &errors);
            if (FAILED(compile_result) && errors) std::cerr << static_cast<const char *>(errors->GetBufferPointer());
            CheckHr(compile_result);
            D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline{};
            pipeline.pRootSignature = _root.Get();
            pipeline.CS = {bytecode->GetBufferPointer(), bytecode->GetBufferSize()};
            CheckHr(device->CreateComputePipelineState(&pipeline, IID_PPV_ARGS(&_pipeline)));
            _output = Buffer(kOutputCapacity * sizeof(Color), D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                             D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            _readback = Buffer(kOutputCapacity * sizeof(Color), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            UploadTexture(false);
            UploadTexture(true);
            Submit(false);
            CheckHr(_allocator->Reset());
            CheckHr(_command->Reset(_allocator.Get(), _pipeline.Get()));
        }

        void Record(D3DSamplerCache &cache, const std::vector<Query> &queries)
        {
            if (queries.size() > kOutputCapacity) throw std::runtime_error("Too many GPU queries");
            ID3D12DescriptorHeap *heaps[]{_srv_heap.Get(), cache.GetSamplerHeap()};
            _command->SetDescriptorHeaps(2, heaps);
            _command->SetComputeRootSignature(_root.Get());
            _command->SetPipelineState(_pipeline.Get());
            _command->SetComputeRootDescriptorTable(0, _srv_heap->GetGPUDescriptorHandleForHeapStart());
            _command->SetComputeRootUnorderedAccessView(3, _output->GetGPUVirtualAddress());
            const unsigned stride = _device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);
            for (unsigned index = 0; index < queries.size(); ++index)
            {
                const auto &query = queries[index];
                auto sampler = cache.GetSamplerHeap()->GetGPUDescriptorHandleForHeapStart();
                sampler.ptr += static_cast<UINT64>(cache.ResolveSamplerIndex(query._sampler)) * stride;
                _command->SetComputeRootDescriptorTable(1, sampler);
                _command->SetComputeRootDescriptorTable(2, sampler);
                const std::array<std::uint32_t, 9> constants = {query._mode, query._static_slot, index, FloatBits(query._u), FloatBits(query._v),
                    FloatBits(query._lod), FloatBits(query._gradient_x), FloatBits(query._gradient_y), FloatBits(query._compare)};
                _command->SetComputeRoot32BitConstants(4, static_cast<unsigned>(constants.size()), constants.data(), 0);
                _command->Dispatch(1, 1, 1);
            }
            Transition(_output.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            _command->CopyResource(_readback.Get(), _output.Get());
        }

        void Submit(bool block)
        {
            CheckHr(_command->Close());
            if (block) CheckHr(_queue->Wait(_gate.Get(), 1));
            ID3D12CommandList *commands[]{_command.Get()};
            _queue->ExecuteCommandLists(1, commands);
            CheckHr(_queue->Signal(_completion.Get(), ++_fence_value));
            if (!block) Complete();
        }

        bool IsPending() const { return _completion->GetCompletedValue() < _fence_value; }
        void OpenGate() { CheckHr(_gate->Signal(1)); }
        void Complete()
        {
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!event) throw std::runtime_error("CreateEvent failed");
            const auto result = _completion->SetEventOnCompletion(_fence_value, event);
            if (FAILED(result)) { CloseHandle(event); CheckHr(result); }
            const auto wait = WaitForSingleObject(event, 30000);
            CloseHandle(event);
            if (wait != WAIT_OBJECT_0) throw std::runtime_error("GPU completion timeout");
        }

        void Analyze(const std::vector<Query> &queries, Results &results, const std::filesystem::path &output)
        {
            const D3D12_RANGE range{0, queries.size() * sizeof(Color)};
            Color *values = nullptr;
            CheckHr(_readback->Map(0, &range, reinterpret_cast<void **>(&values)));
            std::ofstream csv(output / "gpu-samples.csv");
            csv << "query,label,r,g,b,a,expected_r,expected_g,expected_b,expected_a,oracle_pass,parity_index,parity_pass\n";
            for (unsigned index = 0; index < queries.size(); ++index)
            {
                const auto &query = queries[index];
                bool match = true, parity = true;
                for (unsigned channel = 0; channel < 4; ++channel)
                {
                    match &= std::isfinite(values[index][channel]) && std::abs(values[index][channel] - query._expected[channel]) < 0.004f;
                    if (query._parity_index >= 0) parity &= std::abs(values[index][channel] - values[query._parity_index][channel]) < 0.00001f;
                }
                results.Expect(match, query._label + " independent GPU numeric oracle");
                if (query._parity_index >= 0) results.Expect(parity, query._label + " static/dynamic GPU parity");
                csv << index << ',' << query._label;
                for (float value : values[index]) csv << ',' << value;
                for (float value : query._expected) csv << ',' << value;
                csv << ',' << match << ',' << query._parity_index << ',' << parity << '\n';
            }
            results._gpu_queries = static_cast<unsigned>(queries.size());
            std::ofstream binary(output / "gpu-samples.bin", std::ios::binary);
            binary.write(reinterpret_cast<const char *>(values), range.End);
            const D3D12_RANGE written{0, 0};
            _readback->Unmap(0, &written);
        }

    private:
        static std::uint32_t FloatBits(float value) { std::uint32_t bits; std::memcpy(&bits, &value, sizeof(bits)); return bits; }
        ComPtr<ID3D12Resource> Buffer(UINT64 size, D3D12_HEAP_TYPE heap_type, D3D12_RESOURCE_STATES state,
                                     D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
        {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = heap_type;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width = size;
            desc.Height = 1;
            desc.DepthOrArraySize = desc.MipLevels = 1;
            desc.SampleDesc.Count = 1;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            desc.Flags = flags;
            ComPtr<ID3D12Resource> resource;
            CheckHr(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource)));
            return resource;
        }
        void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
            _command->ResourceBarrier(1, &barrier);
        }
        void UploadTexture(bool depth)
        {
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width = desc.Height = 4;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = depth ? 1 : 3;
            desc.Format = depth ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32G32B32A32_FLOAT;
            desc.SampleDesc.Count = 1;
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            ComPtr<ID3D12Resource> texture;
            CheckHr(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COPY_DEST,
                                                     nullptr, IID_PPV_ARGS(&texture)));
            std::array<D3D12_PLACED_SUBRESOURCE_FOOTPRINT, 3> footprints{};
            UINT64 size = 0;
            _device->GetCopyableFootprints(&desc, 0, desc.MipLevels, 0, footprints.data(), nullptr, nullptr, &size);
            auto upload = Buffer(size, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
            std::byte *mapped = nullptr;
            const D3D12_RANGE empty{0, 0};
            CheckHr(upload->Map(0, &empty, reinterpret_cast<void **>(&mapped)));
            for (unsigned mip = 0; mip < desc.MipLevels; ++mip)
            {
                const auto &footprint = footprints[mip];
                for (unsigned y = 0; y < footprint.Footprint.Height; ++y)
                    for (unsigned x = 0; x < footprint.Footprint.Width; ++x)
                    {
                        const auto value = Texel(mip, x, y);
                        const float depth_value = 0.2f + 0.2f * x;
                        const unsigned bytes = depth ? sizeof(float) : sizeof(Color);
                        std::memcpy(mapped + footprint.Offset + y * footprint.Footprint.RowPitch + x * bytes,
                                    depth ? static_cast<const void *>(&depth_value) : static_cast<const void *>(value.data()), bytes);
                    }
            }
            upload->Unmap(0, nullptr);
            for (unsigned mip = 0; mip < desc.MipLevels; ++mip)
            {
                D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
                source.pResource = upload.Get();
                source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                source.PlacedFootprint = footprints[mip];
                destination.pResource = texture.Get();
                destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                destination.SubresourceIndex = mip;
                _command->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            }
            Transition(texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = desc.Format;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = desc.MipLevels;
            auto cpu = _srv_heap->GetCPUDescriptorHandleForHeapStart();
            if (depth) cpu.ptr += _device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            _device->CreateShaderResourceView(texture.Get(), &srv, cpu);
            _textures.emplace_back(std::move(texture));
            _uploads.emplace_back(std::move(upload));
        }
        ID3D12Device *_device;
        ComPtr<ID3D12CommandQueue> _queue;
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _command;
        ComPtr<ID3D12Fence> _completion, _gate;
        ComPtr<ID3D12DescriptorHeap> _srv_heap;
        ComPtr<ID3D12RootSignature> _root;
        ComPtr<ID3D12PipelineState> _pipeline;
        ComPtr<ID3D12Resource> _output, _readback;
        std::vector<ComPtr<ID3D12Resource>> _textures, _uploads;
        UINT64 _fence_value = 0;
    };

    void TestStaticSamplerAbi(Results &results)
    {
        // Independent pre-M6 root-signature palette. Inactive native fields are part of the serialized ABI too.
        constexpr std::array<D3D12_STATIC_SAMPLER_DESC, 8> kLegacySamplers = {{
            {D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_WRAP,
             D3D12_TEXTURE_ADDRESS_MODE_WRAP, 0.0f, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE,
             0.0f, D3D12_FLOAT32_MAX, 0, 0, D3D12_SHADER_VISIBILITY_ALL},
            {D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
             D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 0.0f, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE,
             0.0f, D3D12_FLOAT32_MAX, 1, 0, D3D12_SHADER_VISIBILITY_ALL},
            {D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_BORDER, D3D12_TEXTURE_ADDRESS_MODE_BORDER,
             D3D12_TEXTURE_ADDRESS_MODE_BORDER, 0.0f, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK,
             0.0f, D3D12_FLOAT32_MAX, 2, 0, D3D12_SHADER_VISIBILITY_ALL},
            {D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_WRAP,
             D3D12_TEXTURE_ADDRESS_MODE_WRAP, 0.0f, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE,
             0.0f, D3D12_FLOAT32_MAX, 3, 0, D3D12_SHADER_VISIBILITY_ALL},
            {D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
             D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 0.0f, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE,
             0.0f, D3D12_FLOAT32_MAX, 4, 0, D3D12_SHADER_VISIBILITY_ALL},
            {D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_BORDER, D3D12_TEXTURE_ADDRESS_MODE_BORDER,
             D3D12_TEXTURE_ADDRESS_MODE_BORDER, 0.0f, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE,
             0.0f, D3D12_FLOAT32_MAX, 5, 0, D3D12_SHADER_VISIBILITY_ALL},
            {D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT, D3D12_TEXTURE_ADDRESS_MODE_BORDER, D3D12_TEXTURE_ADDRESS_MODE_BORDER,
             D3D12_TEXTURE_ADDRESS_MODE_BORDER, 0.0f, 16, D3D12_COMPARISON_FUNC_LESS, D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK,
             0.0f, D3D12_FLOAT32_MAX, 6, 0, D3D12_SHADER_VISIBILITY_ALL},
            {D3D12_FILTER_ANISOTROPIC, D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_CLAMP,
             D3D12_TEXTURE_ADDRESS_MODE_CLAMP, 0.0f, 16, D3D12_COMPARISON_FUNC_LESS_EQUAL, D3D12_STATIC_BORDER_COLOR_OPAQUE_WHITE,
             0.0f, D3D12_FLOAT32_MAX, 7, 0, D3D12_SHADER_VISIBILITY_ALL}
        }};
        const auto &samplers = GetStaticSamplers();
        results.Expect(samplers.size() == kLegacySamplers.size(), "SMP-06 fixed static palette legacy ABI count");
        if (samplers.size() != kLegacySamplers.size()) return;
        for (unsigned index = 0; index < samplers.size(); ++index)
        {
            const auto &actual = samplers[index];
            const auto &expected = kLegacySamplers[index];
            const auto label = "SMP-06 fixed static palette legacy ABI s" + std::to_string(index) + " ";
            results.Expect(actual.Filter == expected.Filter, label + "Filter");
            results.Expect(actual.AddressU == expected.AddressU, label + "AddressU");
            results.Expect(actual.AddressV == expected.AddressV, label + "AddressV");
            results.Expect(actual.AddressW == expected.AddressW, label + "AddressW");
            results.Expect(actual.MipLODBias == expected.MipLODBias, label + "MipLODBias");
            results.Expect(actual.MaxAnisotropy == expected.MaxAnisotropy, label + "MaxAnisotropy including inactive values");
            results.Expect(actual.ComparisonFunc == expected.ComparisonFunc, label + "ComparisonFunc including inactive values");
            results.Expect(actual.BorderColor == expected.BorderColor, label + "BorderColor including inactive values");
            results.Expect(actual.MinLOD == expected.MinLOD, label + "MinLOD");
            results.Expect(actual.MaxLOD == expected.MaxLOD, label + "MaxLOD");
            results.Expect(actual.ShaderRegister == expected.ShaderRegister, label + "ShaderRegister");
            results.Expect(actual.RegisterSpace == expected.RegisterSpace, label + "RegisterSpace");
            results.Expect(actual.ShaderVisibility == expected.ShaderVisibility, label + "ShaderVisibility");
        }
        D3D12_ROOT_SIGNATURE_DESC root{};
        root.NumStaticSamplers = static_cast<unsigned>(samplers.size());
        root.pStaticSamplers = samplers.data();
        ComPtr<ID3DBlob> actual_bytes, expected_bytes;
        CheckHr(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &actual_bytes, nullptr));
        root.pStaticSamplers = kLegacySamplers.data();
        CheckHr(D3D12SerializeRootSignature(&root, D3D_ROOT_SIGNATURE_VERSION_1, &expected_bytes, nullptr));
        results.Expect(actual_bytes->GetBufferSize() == expected_bytes->GetBufferSize() &&
                       std::memcmp(actual_bytes->GetBufferPointer(), expected_bytes->GetBufferPointer(), actual_bytes->GetBufferSize()) == 0,
                       "SMP-06 fixed static palette root-signature serialized bytes match pre-M6 ABI");
    }

    void AddQueries(D3DSamplerCache &cache, std::vector<Query> &queries, Results &results, const std::filesystem::path &output)
    {
        std::ofstream dump(output / "native-samplers.csv");
        dump << "label,index,filter,address_u,address_v,address_w,max_anisotropy,comparison,mip_bias,min_lod,max_lod,border_r,border_g,border_b,border_a\n";
        const auto add = [&](const std::string &label, const SamplerDesc &desc, unsigned mode = 0, float u = 0.43f, float v = 0.61f,
                             float lod = 0.0f, float gradient = 0.0625f, float reference = 0.4f)
        {
            const auto handle = cache.GetOrCreateSampler(desc);
            const auto native = cache.GetNativeSamplerDesc(handle);
            dump << label << ',' << cache.ResolveSamplerIndex(handle) << ',' << native.Filter << ',' << native.AddressU << ',' << native.AddressV
                 << ',' << native.AddressW << ',' << native.MaxAnisotropy << ',' << native.ComparisonFunc << ',' << native.MipLODBias << ','
                 << native.MinLOD << ',' << native.MaxLOD;
            for (float channel : native.BorderColor) dump << ',' << channel;
            dump << '\n';
            const float actual_lod = mode == 1 ? std::log2(4.0f * gradient) + desc._mip_lod_bias : lod;
            queries.push_back({label, handle, mode, 0, u, v, lod, gradient, gradient, reference,
                               SampleOracle(desc, u, v, actual_lod, mode == 2, reference), -1});
            return static_cast<int>(queries.size() - 1);
        };
        // Filter bits are checked against the eight literal native constants, independently of production encoding.
        constexpr D3D12_FILTER kFilterMatrix[]{D3D12_FILTER_MIN_MAG_MIP_POINT, D3D12_FILTER_MIN_MAG_POINT_MIP_LINEAR,
            D3D12_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT, D3D12_FILTER_MIN_POINT_MAG_MIP_LINEAR,
            D3D12_FILTER_MIN_LINEAR_MAG_MIP_POINT, D3D12_FILTER_MIN_LINEAR_MAG_POINT_MIP_LINEAR,
            D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT, D3D12_FILTER_MIN_MAG_MIP_LINEAR};
        for (unsigned bits = 0; bits < 8; ++bits)
        {
            SamplerDesc desc;
            desc._min_filter = (bits & 4) ? EFilter::kLinear : EFilter::kPoint;
            desc._mag_filter = (bits & 2) ? EFilter::kLinear : EFilter::kPoint;
            desc._mip_filter = (bits & 1) ? EMipmapFilter::kLinear : EMipmapFilter::kPoint;
            const auto handle = cache.GetOrCreateSampler(desc);
            results.Expect(cache.GetNativeSamplerDesc(handle).Filter == kFilterMatrix[bits], "SMP-01 literal filter " + std::to_string(bits));
            add("SMP-01-mag-" + std::to_string(bits), desc, 1);
            add("SMP-01-min-" + std::to_string(bits), desc, 1, 0.43f, 0.61f, 0, 0.375f);
            add("SMP-01-mip-" + std::to_string(bits), desc, 0, 0.43f, 0.61f, 0.25f);
        }
        for (unsigned anisotropy : {1u, 4u, 16u})
        {
            SamplerDesc desc;
            desc._max_anisotropy = anisotropy;
            const auto handle = cache.GetOrCreateSampler(desc);
            const auto native = cache.GetNativeSamplerDesc(handle);
            results.Expect(native.MaxAnisotropy == anisotropy && native.Filter ==
                           (anisotropy == 1 ? D3D12_FILTER_MIN_MAG_MIP_LINEAR : D3D12_FILTER_ANISOTROPIC), "SMP-02 anisotropy " + std::to_string(anisotropy));
            add("SMP-02-aniso-" + std::to_string(anisotropy), desc, 0, 0.375f, 0.375f);
        }
        for (const auto comparison : {ECompareFunc::kLess, ECompareFunc::kLessEqual, ECompareFunc::kGreater})
        {
            SamplerDesc desc;
            desc._compare_enabled = true;
            desc._compare_func = comparison;
            desc._mip_filter = EMipmapFilter::kPoint;
            const auto native = cache.GetNativeSamplerDesc(cache.GetOrCreateSampler(desc));
            const auto expected = comparison == ECompareFunc::kLess ? D3D12_COMPARISON_FUNC_LESS :
                comparison == ECompareFunc::kLessEqual ? D3D12_COMPARISON_FUNC_LESS_EQUAL : D3D12_COMPARISON_FUNC_GREATER;
            results.Expect(native.ComparisonFunc == expected && native.Filter == D3D12_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT,
                           "SMP-03 native comparison " + std::to_string(static_cast<unsigned>(comparison)));
            add("SMP-03-PCF-" + std::to_string(static_cast<unsigned>(comparison)), desc, 2, 0.49f, 0.49f);
            add("SMP-03-center-" + std::to_string(static_cast<unsigned>(comparison)), desc, 2, 0.375f, 0.375f);
            add("SMP-03-reverseZ-" + std::to_string(static_cast<unsigned>(comparison)), desc, 2, 0.75f, 0.5f, 0, 0.0625f, 0.7f);
        }
        constexpr EAddressMode kAddresses[]{EAddressMode::kRepeat, EAddressMode::kMirror, EAddressMode::kClamp,
                                             EAddressMode::kBorder, EAddressMode::kMirrorOnce};
        constexpr D3D12_TEXTURE_ADDRESS_MODE kNativeAddresses[]{D3D12_TEXTURE_ADDRESS_MODE_WRAP, D3D12_TEXTURE_ADDRESS_MODE_MIRROR,
            D3D12_TEXTURE_ADDRESS_MODE_CLAMP, D3D12_TEXTURE_ADDRESS_MODE_BORDER, D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE};
        for (unsigned address = 0; address < 5; ++address)
        {
            SamplerDesc desc;
            desc._min_filter = desc._mag_filter = EFilter::kPoint;
            desc._mip_filter = EMipmapFilter::kPoint;
            desc._address_u = desc._address_v = desc._address_w = kAddresses[address];
            desc._border_color = {0.125f, 0.5f, 0.875f, 1.0f};
            const auto native = cache.GetNativeSamplerDesc(cache.GetOrCreateSampler(desc));
            results.Expect(native.AddressU == kNativeAddresses[address] && native.AddressV == kNativeAddresses[address] &&
                           native.AddressW == kNativeAddresses[address], "SMP-04 address native " + std::to_string(address));
            for (float coordinate : {-1.125f, -0.125f, 1.125f, 2.125f})
            {
                add("SMP-04-U-" + std::to_string(address) + "-" + std::to_string(coordinate), desc, 0, coordinate, 0.125f);
                add("SMP-04-V-" + std::to_string(address) + "-" + std::to_string(coordinate), desc, 0, 0.125f, coordinate);
            }
        }
        for (float bias : {-1.0f, 0.0f, 1.0f})
        {
            SamplerDesc desc;
            desc._mip_lod_bias = bias;
            add("SMP-05-bias-" + std::to_string(bias), desc, 1, 0.5f, 0.5f, 0, 0.5f);
        }
        for (const auto interval : {std::array<float, 2>{0, 0}, std::array<float, 2>{1, 1}, std::array<float, 2>{0.25f, 1.25f}})
        {
            SamplerDesc desc;
            desc._min_lod = interval[0];
            desc._max_lod = interval[1];
            add("SMP-05-minlod-" + std::to_string(interval[0]), desc, 0, 0.5f, 0.5f, -2);
            add("SMP-05-maxlod-" + std::to_string(interval[1]), desc, 0, 0.5f, 0.5f, 5);
        }
        for (unsigned slot = 0; slot < 8; ++slot)
        {
            SamplerDesc desc;
            desc._address_u = desc._address_v = desc._address_w = slot % 3 == 0 ? EAddressMode::kRepeat :
                slot % 3 == 1 ? EAddressMode::kClamp : EAddressMode::kBorder;
            if (slot >= 3 && slot <= 5) { desc._min_filter = desc._mag_filter = EFilter::kPoint; desc._mip_filter = EMipmapFilter::kPoint; }
            if (slot == 5) desc._border_color = {1, 1, 1, 1};
            if (slot == 6)
            {
                desc._compare_enabled = true;
                desc._compare_func = ECompareFunc::kLess;
                desc._mip_filter = EMipmapFilter::kPoint;
                desc._address_u = desc._address_v = desc._address_w = EAddressMode::kBorder;
                desc._border_color = {0, 0, 0, 1};
            }
            if (slot == 7) { desc._max_anisotropy = 16; desc._address_u = desc._address_v = desc._address_w = EAddressMode::kClamp; }
            for (float u : {0.375f, 1.125f})
            {
                const int dynamic_index = add("SMP-06-dynamic-" + std::to_string(slot) + "-" + std::to_string(u), desc,
                                              slot == 6 ? 2 : 0, u, 0.375f);
                auto query = queries[dynamic_index];
                query._label = "SMP-06-static-" + std::to_string(slot) + "-" + std::to_string(u);
                query._mode = 3;
                query._static_slot = slot;
                query._parity_index = dynamic_index;
                queries.emplace_back(std::move(query));
            }
        }
        if (cache.GetSamplerCapabilities()._min_max_filtering)
        {
            for (const auto reduction : {ESamplerReduction::kMinimum, ESamplerReduction::kMaximum})
            {
                SamplerDesc desc;
                desc._reduction_mode = reduction;
                desc._min_lod = desc._max_lod = 0;
                const int index = add("SMP-10-reduction-" + std::to_string(static_cast<unsigned>(reduction)), desc, 0, 0.5f, 0.5f);
                const auto a = Texel(0, 1, 1), b = Texel(0, 2, 1), c = Texel(0, 1, 2), d = Texel(0, 2, 2);
                for (unsigned channel = 0; channel < 4; ++channel)
                    queries[index]._expected[channel] = reduction == ESamplerReduction::kMinimum ?
                        std::min({a[channel], b[channel], c[channel], d[channel]}) : std::max({a[channel], b[channel], c[channel], d[channel]});
            }
        }
    }

    std::size_t CollisionHash(const SamplerDesc &) { return 1; }

    void TestCache(ID3D12Device *device, D3DSamplerCache &cache, Results &results)
    {
        D3DSamplerCache collisions(device, CollisionHash);
        SamplerDesc first, second;
        second._address_u = EAddressMode::kClamp;
        const auto a = collisions.GetOrCreateSampler(first), b = collisions.GetOrCreateSampler(second);
        results.Expect(a != b && collisions.ResolveSamplerIndex(a) != collisions.ResolveSamplerIndex(b), "SMP-07 constant-hash distinct samplers");
        results.Expect(collisions.GetOrCreateSampler(first) == a && collisions.GetOrCreateSampler(second) == b &&
                       collisions.GetSamplerCount() == 2, "SMP-07 exact equality resolves hash collisions");
        std::atomic<unsigned> mismatches{0};
        std::vector<std::thread> workers;
        for (unsigned worker = 0; worker < 4; ++worker)
            workers.emplace_back([&]
            {
                for (unsigned iteration = 0; iteration < 1000; ++iteration)
                    if (collisions.GetOrCreateSampler(first) != a || collisions.GetOrCreateSampler(second) != b) ++mismatches;
            });
        for (auto &worker : workers) worker.join();
        results.Expect(mismatches == 0 && collisions.GetSamplerCount() == 2, "SMP-07 concurrent constant-hash cache lookup preserves identity");
        bool foreign = false, invalid = false;
        try { cache.ResolveSamplerIndex(a); } catch (const std::exception &) { foreign = true; }
        try { cache.ResolveSamplerIndex({}); } catch (const std::exception &) { invalid = true; }
        results.Expect(foreign && invalid, "SMP-07 invalid and foreign cache handles rejected");
        const auto previous_count = cache.GetSamplerCount();
        std::vector<SamplerDesc> invalid_descriptions;
        SamplerDesc desc;
        desc._mip_lod_bias = std::numeric_limits<float>::quiet_NaN(); invalid_descriptions.push_back(desc);
        desc = {}; desc._max_lod = std::numeric_limits<float>::infinity(); invalid_descriptions.push_back(desc);
        desc = {}; desc._min_lod = 2; desc._max_lod = 1; invalid_descriptions.push_back(desc);
        desc = {}; desc._border_color[0] = std::numeric_limits<float>::quiet_NaN(); invalid_descriptions.push_back(desc);
        desc = {}; desc._mip_filter = EMipmapFilter::kNone; invalid_descriptions.push_back(desc);
        desc = {}; desc._max_anisotropy = 0; invalid_descriptions.push_back(desc);
        desc = {}; desc._max_anisotropy = 17; invalid_descriptions.push_back(desc);
        desc = {}; desc._max_anisotropy = 4; desc._min_filter = EFilter::kPoint; invalid_descriptions.push_back(desc);
        desc = {}; desc._address_u = static_cast<EAddressMode>(255); invalid_descriptions.push_back(desc);
        desc = {}; desc._compare_enabled = true; desc._reduction_mode = ESamplerReduction::kMinimum; invalid_descriptions.push_back(desc);
        desc = {}; desc._mip_lod_bias = 16; invalid_descriptions.push_back(desc);
        desc = {}; desc._address_u = EAddressMode::kBorder; desc._border_color[0] = -0.25f; invalid_descriptions.push_back(desc);
        desc = {}; desc._address_u = EAddressMode::kBorder; desc._border_color[0] = 1.25f; invalid_descriptions.push_back(desc);
        for (unsigned index = 0; index < invalid_descriptions.size(); ++index)
        {
            bool rejected = false;
            try { cache.GetOrCreateSampler(invalid_descriptions[index]); } catch (const std::exception &) { rejected = true; }
            results.Expect(rejected && cache.GetSamplerCount() == previous_count, "SMP-05 invalid request leaves cache unchanged " + std::to_string(index));
        }
        desc = {}; desc._address_u = EAddressMode::kBorder; desc._border_color = {0.2f, 0.3f, 0.4f, 1};
        bool rejected_static = false;
        try { ToD3D12StaticSampler(desc, 0); } catch (const std::exception &) { rejected_static = true; }
        results.Expect(rejected_static, "SMP-04 static sampler rejects arbitrary border without silent substitution");
        SamplerDesc zero;
        const auto positive = cache.GetOrCreateSampler(zero);
        zero._mip_lod_bias = -0.0f;
        zero._compare_func = ECompareFunc::kLess;
        zero._border_color = {1, 0.5f, 0.25f, 1};
        results.Expect(cache.GetOrCreateSampler(zero) == positive, "SMP-07 signed zero and dormant fields share canonical identity");
    }
}

int wmain(int argc, wchar_t **argv)
{
    std::filesystem::path output, shader = std::filesystem::path(__FILE__).replace_extension(".hlsl");
    bool gbv = false;
    for (int index = 1; index < argc; ++index)
    {
        const std::wstring argument = argv[index];
        if (argument == L"--output" && index + 1 < argc) output = argv[++index];
        else if (argument == L"--shader" && index + 1 < argc) shader = argv[++index];
        else if (argument == L"--gbv") gbv = true;
        else return 2;
    }
    if (output.empty()) return 2;
    output = std::filesystem::absolute(output).lexically_normal().make_preferred();
    if (!output.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || std::filesystem::exists(output)) return 2;
    std::filesystem::create_directories(output);
    Results results;
    results._tests.open(output / "tests.log");
    DebugLog log;
    log._stream.open(output / "debug-messages.log");
    ComPtr<ID3D12Device> device;
    std::unique_ptr<D3DDebugMessageCapture> message_capture;
    std::string message_transport = "unavailable";
    bool complete_message_evidence = false;
    bool runtime_failed = false;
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
            if (enumerated == DXGI_ERROR_NOT_FOUND) throw std::runtime_error("No hardware DX12 device");
            CheckHr(enumerated);
            DXGI_ADAPTER_DESC1 desc{};
            CheckHr(adapter->GetDesc1(&desc));
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            {
                std::ofstream environment(output / "device.txt");
                environment << "vendor_id=" << desc.VendorId << "\ndevice_id=" << desc.DeviceId << '\n';
                LARGE_INTEGER version{};
                if (SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &version))) environment << "driver_version=" << version.QuadPart << '\n';
                std::wcout << L"Adapter: " << desc.Description << '\n';
                break;
            }
        }
        message_capture = std::make_unique<D3DDebugMessageCapture>(
            device.Get(), std::make_shared<std::atomic_bool>(false), DebugLog::Message, &log);
        message_transport = message_capture->Transport();
        D3DSamplerCache cache(device.Get());
        TestCache(device.Get(), cache, results);
        TestStaticSamplerAbi(results);
        std::vector<Query> queries;
        AddQueries(cache, queries, results, output);
        GpuFixture fixture(device.Get(), shader);
        fixture.Record(cache, queries);
        fixture.Submit(true);
        try
        {
            results.Expect(fixture.IsPending(), "SMP-08 queue gate proves submitted sampling remains GPU-in-flight");
            for (unsigned index = 0; cache.GetSamplerCount() < D3DSamplerCache::kSamplerCapacity; ++index)
            {
                SamplerDesc fill;
                fill._mip_lod_bias = -15.0f + index * 0.005f;
                cache.GetOrCreateSampler(fill);
            }
            results.Expect(cache.GetSamplerCount() == 2048, "SMP-08 exact immutable sampler capacity reached");
            SamplerDesc overflow;
            overflow._address_u = EAddressMode::kBorder;
            overflow._border_color = {0.1234f, 0.2345f, 0.3456f, 0.4567f};
            bool rejected = false;
            try { cache.GetOrCreateSampler(overflow); } catch (const std::exception &) { rejected = true; }
            results.Expect(rejected && cache.GetSamplerCount() == 2048 && fixture.IsPending(),
                           "SMP-08 overflow rejected while original descriptors remain in-flight");
            results.Expect(cache.GetOrCreateSampler(SamplerDesc{}) == cache.GetOrCreateSampler(SamplerDesc{}), "SMP-08 cache hits still succeed at capacity");
        }
        catch (...)
        {
            fixture.OpenGate();
            fixture.Complete();
            throw;
        }
        fixture.OpenGate();
        fixture.Complete();
        fixture.Analyze(queries, results, output);
        CheckHr(device->GetDeviceRemovedReason());
        std::ofstream(output / "capabilities.json") << "{\"max_anisotropy\":" << cache.GetSamplerCapabilities()._max_anisotropy
            << ",\"min_max_filtering\":" << (cache.GetSamplerCapabilities()._min_max_filtering ? "true" : "false") << ",\"capacity\":2048}\n";
    }
    catch (const std::exception &error)
    {
        runtime_failed = true;
        results._tests << "EXCEPTION " << error.what() << '\n';
        std::cerr << error.what() << '\n';
    }
    if (message_capture)
    {
        try
        {
            message_capture->Finish();
            complete_message_evidence = true;
        }
        catch (const std::exception &error)
        {
            runtime_failed = true;
            results._tests << "MESSAGE_CAPTURE_EXCEPTION " << error.what() << '\n';
            std::cerr << error.what() << '\n';
        }
    }
    const bool failed = runtime_failed || !complete_message_evidence || results._failures != 0 || log._errors.load() != 0;
    std::ofstream(output / "result.json") << "{\"status\":\"" << (failed ? "FAIL" : "PASS") << "\",\"checks\":" << results._checks
        << ",\"failures\":" << results._failures << ",\"debug_errors\":" << (complete_message_evidence ? std::to_string(log._errors.load()) : "null")
        << ",\"observed_debug_errors\":" << log._errors.load()
        << ",\"message_transport\":\"" << message_transport << "\",\"complete_message_evidence\":"
        << (complete_message_evidence ? "true" : "false") << ",\"gpu_queries\":" << results._gpu_queries
        << ",\"runtime_failed\":" << (runtime_failed ? "true" : "false") << ",\"gbv\":" << (gbv ? "true" : "false") << "}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " checks=" << results._checks << " failures=" << results._failures
              << " debug_errors=" << (complete_message_evidence ? std::to_string(log._errors.load()) : "unavailable") << '\n';
    return failed ? 1 : 0;
}
