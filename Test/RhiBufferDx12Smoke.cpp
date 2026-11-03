#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/D3DDebugMessageCapture.h"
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
            _tests << (condition ? "PASS " : "FAIL ") << name << '\n';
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

    ComPtr<ID3D12Resource> CreateBuffer(ID3D12Device *device, BufferDesc desc, Results &results, const std::string &name)
    {
        ComPtr<ID3D12Resource> resource;
        const auto result = CreateCommittedBuffer(device, desc, resource.GetAddressOf());
        results.Expect(static_cast<bool>(result) && resource != nullptr, name + " allocation");
        if (!result) throw std::runtime_error(name + ": " + (result._error ? result._error : "allocation failed"));
        const auto expected_size = HasAnyFlags(desc._usage, EBufferUsage::kUniform) ? ((desc._size + 255) & ~std::uint64_t{255}) : desc._size;
        results.Expect(resource->GetDesc().Width == expected_size && result._allocated_size == expected_size, name + " allocation width");
        D3D12_HEAP_PROPERTIES heap{};
        D3D12_HEAP_FLAGS flags{};
        CheckHr(resource->GetHeapProperties(&heap, &flags));
        const auto expected_heap = desc._memory == EMemoryUsage::kCpuUpload ? D3D12_HEAP_TYPE_UPLOAD :
            (desc._memory == EMemoryUsage::kCpuReadback ? D3D12_HEAP_TYPE_READBACK : D3D12_HEAP_TYPE_DEFAULT);
        results.Expect(heap.Type == expected_heap, name + " memory selects heap");
        const auto expected_state = desc._memory == EMemoryUsage::kCpuUpload ? D3D12_RESOURCE_STATE_GENERIC_READ :
            (desc._memory == EMemoryUsage::kCpuReadback ? D3D12_RESOURCE_STATE_COPY_DEST :
             (HasAnyFlags(desc._usage, EBufferUsage::kAccelerationStructure) ? D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE :
                                                                           D3D12_RESOURCE_STATE_COMMON));
        results.Expect(result._initial_state == expected_state, name + " native initial state");
        return resource;
    }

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
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
            _list->ResourceBarrier(1, &barrier);
        }
    };

    void Write(ID3D12Resource *resource, const void *data, std::size_t size)
    {
        void *mapped = nullptr;
        D3D12_RANGE no_read{0, 0};
        CheckHr(resource->Map(0, &no_read, &mapped));
        std::memcpy(mapped, data, size);
        const D3D12_RANGE written{0, size};
        resource->Unmap(0, &written);
    }

    std::vector<unsigned> Read(ID3D12Resource *resource, std::size_t count)
    {
        std::vector<unsigned> values(count);
        void *mapped = nullptr;
        const D3D12_RANGE range{0, count * sizeof(unsigned)};
        CheckHr(resource->Map(0, &range, &mapped));
        std::memcpy(values.data(), mapped, range.End);
        D3D12_RANGE no_write{0, 0};
        resource->Unmap(0, &no_write);
        return values;
    }

    void TestCreation(ID3D12Device *device, Results &results)
    {
        auto reject = [&](BufferDesc desc, const std::string &name)
        {
            ComPtr<ID3D12Resource> resource;
            const auto result = CreateCommittedBuffer(device, desc, resource.GetAddressOf());
            results.Expect(!result && result._native_result == E_INVALIDARG && resource == nullptr, name + " rejected before allocation");
            D3D12_RESOURCE_DESC native{};
            D3D12_HEAP_PROPERTIES heap{};
            D3D12_RESOURCE_STATES state{};
            results.Expect(BuildBufferResourceDesc(device, desc, native, heap, state) != nullptr && native.Width == 0 && heap.Type == 0,
                           name + " failed validation clears outputs");
        };
        reject({}, "BUF-08 zero size/usage");
        reject({16, static_cast<EBufferUsage>(0x8000), EMemoryUsage::kGpuOnly}, "BUF-08 unknown usage");
        reject({16, EBufferUsage::kStorage, EMemoryUsage::kCpuUpload}, "BUF-07 upload cannot be UAV");
        reject({16, EBufferUsage::kCopyDestination, EMemoryUsage::kCpuUpload}, "BUF-07 upload cannot be copy destination");
        reject({16, EBufferUsage::kShaderResource, EMemoryUsage::kCpuReadback}, "BUF-07 readback cannot be SRV");
        reject({~std::uint64_t{0}, EBufferUsage::kUniform, EMemoryUsage::kGpuOnly}, "BUF-08 uniform allocation overflow");
        reject({~std::uint64_t{0}, EBufferUsage::kCopyDestination, EMemoryUsage::kGpuOnly}, "BUF-08 exceeds native GPU virtual address");
        reject({16, EBufferUsage::kVertex, static_cast<EMemoryUsage>(255)}, "BUF-07 unknown memory");
        for (auto usage : {EBufferUsage::kCopySource, EBufferUsage::kCopyDestination, EBufferUsage::kStorage, EBufferUsage::kShaderResource,
                           EBufferUsage::kVertex, EBufferUsage::kIndex, EBufferUsage::kUniform, EBufferUsage::kIndirect})
            reject({256, EBufferUsage::kAccelerationStructure | usage, EMemoryUsage::kGpuOnly},
                   "BUF-08 AS permanent state rejects incompatible usage " + std::to_string(unsigned(usage)));

        D3D12_RESOURCE_DESC native{};
        D3D12_HEAP_PROPERTIES heap{};
        D3D12_RESOURCE_STATES state{};
        results.Expect(BuildBufferResourceDesc(device, {(std::uint64_t{1} << 32) + 16, EBufferUsage::kCopySource, EMemoryUsage::kGpuOnly},
                                               native, heap, state) == nullptr && native.Width == (std::uint64_t{1} << 32) + 16,
                       "BUF-08 greater-than-u32 width preserved without allocation");
        results.Expect(BuildBufferResourceDesc(nullptr, {16, EBufferUsage::kVertex, EMemoryUsage::kGpuOnly}, native, heap, state) != nullptr,
                       "BUF-08 null device rejected");
        results.Expect(!CreateCommittedBuffer(device, {16, EBufferUsage::kVertex, EMemoryUsage::kGpuOnly}, nullptr), "BUF-08 null output rejected");

        for (auto size : {1u, 255u, 256u, 257u})
        {
            for (auto memory : {EMemoryUsage::kGpuOnly, EMemoryUsage::kCpuUpload})
            {
                BufferDesc desc{size, EBufferUsage::kUniform | EBufferUsage::kCopySource, memory};
                auto buffer = CreateBuffer(device, desc, results, "BUF-02 constant " + std::to_string(size) + "/" + std::to_string(unsigned(memory)));
                results.Expect(desc._size == size && buffer->GetDesc().Width >= size && (buffer->GetDesc().Width % 256) == 0,
                               "BUF-02 requested bytes separate from padded allocation");
                results.Expect(buffer->GetDesc().Flags == D3D12_RESOURCE_FLAG_NONE, "BUF-02 uniform does not request UAV permission");
            }
        }
        for (auto usage : {EBufferUsage::kVertex, EBufferUsage::kIndex, EBufferUsage::kShaderResource, EBufferUsage::kIndirect, EBufferUsage::kStorage})
        {
            auto buffer = CreateBuffer(device, {16, usage, EMemoryUsage::kGpuOnly}, results, "BUF-01/04/06 usage " + std::to_string(unsigned(usage)));
            results.Expect(((buffer->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0) == (usage == EBufferUsage::kStorage),
                           "BUF-04 only storage requests UAV permission");
        }
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        CheckHr(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options)));
        if (options.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED)
        {
            auto buffer = CreateBuffer(device, {256, EBufferUsage::kAccelerationStructure, EMemoryUsage::kGpuOnly}, results, "BUF-08 AS native state");
            results.Expect((buffer->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0, "BUF-08 AS allocation permits build writes");
        }
        else reject({256, EBufferUsage::kAccelerationStructure, EMemoryUsage::kGpuOnly}, "BUF-08 unsupported AS capability");
    }

    void TestCopy(GpuFixture &gpu, Results &results)
    {
        for (unsigned size : {1u, 255u, 256u, 257u, 4096u})
        {
            std::vector<unsigned char> pattern(size);
            for (unsigned index = 0; index < size; ++index) pattern[index] = static_cast<unsigned char>((index * 31 + size) & 255);
            auto upload = CreateBuffer(gpu._device, {size, EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload}, results, "BUF-07 upload");
            auto buffer = CreateBuffer(gpu._device, {size, EBufferUsage::kCopySource | EBufferUsage::kCopyDestination, EMemoryUsage::kGpuOnly},
                                       results, "BUF-07 default");
            auto readback = CreateBuffer(gpu._device, {size, EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback}, results, "BUF-07 readback");
            Write(upload.Get(), pattern.data(), pattern.size());
            gpu.Transition(buffer.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            gpu._list->CopyBufferRegion(buffer.Get(), 0, upload.Get(), 0, size);
            gpu.Transition(buffer.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            gpu._list->CopyBufferRegion(readback.Get(), 0, buffer.Get(), 0, size);
            gpu.Complete();
            void *mapped = nullptr;
            const D3D12_RANGE range{0, size};
            CheckHr(readback->Map(0, &range, &mapped));
            results.Expect(std::memcmp(mapped, pattern.data(), size) == 0, "BUF-07 fence-completed copy/map " + std::to_string(size));
            D3D12_RANGE no_write{};
            readback->Unmap(0, &no_write);
            ++results._gpu_cases;
        }
    }

    void TestViewsAndIndirect(GpuFixture &gpu, Results &results, unsigned stride)
    {
        const std::string shader = "struct Item { uint values[" + std::to_string(stride / 4) + "]; };\n"
            "RWByteAddressBuffer raw_data : register(u0);\n"
            "RWStructuredBuffer<Item> structured_data : register(u1);\n"
            "RWBuffer<uint> typed_data : register(u2);\n"
            "AppendStructuredBuffer<uint> append_data : register(u3);\n"
            "[numthreads(1,1,1)] void Main(uint3 id:SV_DispatchThreadID) {\n"
            "raw_data.Store(id.x*4,100+id.x); structured_data[id.x].values[0]=200+id.x;\n"
            "typed_data[id.x]=300+id.x; append_data.Append(400+id.x); }\n";
        ComPtr<ID3DBlob> bytecode, errors;
        const auto compiled = D3DCompile(shader.data(), shader.size(), "buffer-smoke", nullptr, nullptr, "Main", "cs_5_1", 0, 0, &bytecode, &errors);
        if (FAILED(compiled) && errors) throw std::runtime_error(static_cast<const char *>(errors->GetBufferPointer()));
        CheckHr(compiled);
        D3D12_DESCRIPTOR_RANGE range{};
        range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
        range.NumDescriptors = 4;
        D3D12_ROOT_PARAMETER parameter{};
        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        parameter.DescriptorTable = {1, &range};
        D3D12_ROOT_SIGNATURE_DESC signature_desc{1, &parameter, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> serialized;
        CheckHr(D3D12SerializeRootSignature(&signature_desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors));
        ComPtr<ID3D12RootSignature> signature;
        CheckHr(gpu._device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&signature)));
        D3D12_COMPUTE_PIPELINE_STATE_DESC pipeline_desc{};
        pipeline_desc.pRootSignature = signature.Get();
        pipeline_desc.CS = {bytecode->GetBufferPointer(), bytecode->GetBufferSize()};
        ComPtr<ID3D12PipelineState> pipeline;
        CheckHr(gpu._device->CreateComputePipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline)));
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 4, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        ComPtr<ID3D12DescriptorHeap> descriptors;
        CheckHr(gpu._device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&descriptors)));
        const auto storage_usage = EBufferUsage::kStorage | EBufferUsage::kCopySource | EBufferUsage::kCopyDestination;
        std::array<ComPtr<ID3D12Resource>, 4> resources;
        const std::array<unsigned, 4> sizes{32, stride * 8, 32, 32};
        for (unsigned index = 0; index < resources.size(); ++index)
            resources[index] = CreateBuffer(gpu._device, {sizes[index], storage_usage, EMemoryUsage::kGpuOnly}, results, "BUF-03/04/05 data");
        auto counter = CreateBuffer(gpu._device, {4, storage_usage, EMemoryUsage::kGpuOnly}, results, "BUF-05 independent counter");
        auto zero = CreateBuffer(gpu._device, {4, EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload}, results, "BUF-05 reset upload");
        unsigned initial_counter = 0;
        Write(zero.Get(), &initial_counter, 4);
        auto cpu = descriptors->GetCPUDescriptorHandleForHeapStart();
        const auto descriptor_size = gpu._device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        for (unsigned index = 0; index < resources.size(); ++index)
        {
            D3D12_UNORDERED_ACCESS_VIEW_DESC view{};
            view.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            view.Buffer.NumElements = 8;
            if (index == 0)
            {
                view.Format = DXGI_FORMAT_R32_TYPELESS;
                view.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
            }
            else if (index == 2) view.Format = DXGI_FORMAT_R32_UINT;
            else view.Buffer.StructureByteStride = index == 1 ? stride : 4;
            gpu._device->CreateUnorderedAccessView(resources[index].Get(), index == 3 ? counter.Get() : nullptr, &view, cpu);
            cpu.ptr += descriptor_size;
            gpu.Transition(resources[index].Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        }
        gpu.Transition(counter.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        gpu._list->CopyBufferRegion(counter.Get(), 0, zero.Get(), 0, 4);
        gpu.Transition(counter.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

        D3D12_INDIRECT_ARGUMENT_DESC argument{};
        argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        D3D12_COMMAND_SIGNATURE_DESC command_desc{sizeof(D3D12_DISPATCH_ARGUMENTS), 1, &argument, 0};
        ComPtr<ID3D12CommandSignature> command;
        CheckHr(gpu._device->CreateCommandSignature(&command_desc, nullptr, IID_PPV_ARGS(&command)));
        const D3D12_DISPATCH_ARGUMENTS dispatch{8, 1, 1};
        auto arguments = CreateBuffer(gpu._device, {sizeof(dispatch), EBufferUsage::kIndirect | EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload},
                                      results, "BUF-06 indirect dispatch args");
        Write(arguments.Get(), &dispatch, sizeof(dispatch));
        gpu._list->SetPipelineState(pipeline.Get());
        gpu._list->SetComputeRootSignature(signature.Get());
        ID3D12DescriptorHeap *heaps[] = {descriptors.Get()};
        gpu._list->SetDescriptorHeaps(1, heaps);
        gpu._list->SetComputeRootDescriptorTable(0, descriptors->GetGPUDescriptorHandleForHeapStart());
        gpu._list->ExecuteIndirect(command.Get(), 1, arguments.Get(), 0, nullptr, 0);
        std::array<ComPtr<ID3D12Resource>, 4> readbacks;
        for (unsigned index = 0; index < resources.size(); ++index)
        {
            readbacks[index] = CreateBuffer(gpu._device, {sizes[index], EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback},
                                            results, "BUF-03 readback");
            gpu.Transition(resources[index].Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
            gpu._list->CopyBufferRegion(readbacks[index].Get(), 0, resources[index].Get(), 0, sizes[index]);
        }
        auto counter_readback = CreateBuffer(gpu._device, {4, EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback},
                                             results, "BUF-05 counter readback");
        gpu.Transition(counter.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu._list->CopyBufferRegion(counter_readback.Get(), 0, counter.Get(), 0, 4);
        gpu.Complete();
        for (unsigned index = 0; index < readbacks.size(); ++index)
        {
            const auto values = Read(readbacks[index].Get(), sizes[index] / 4);
            bool equal = true;
            std::array<bool, 8> found{};
            for (unsigned element = 0; element < 8; ++element)
            {
                const auto value = values[element * (index == 1 ? stride / 4 : 1)];
                if (index == 3)
                {
                    equal &= value >= 400 && value < 408;
                    if (value >= 400 && value < 408) found[value - 400] = true;
                }
                else equal &= value == (index + 1) * 100 + element;
            }
            if (index == 3) for (bool present : found) equal &= present;
            results.Expect(equal, "BUF-03/04/05/06 independent shader readback stride=" + std::to_string(stride) + " view=" + std::to_string(index));
            ++results._gpu_cases;
        }
        results.Expect(Read(counter_readback.Get(), 1)[0] == 8, "BUF-05 append counter value after indirect dispatch");
        results.Expect(counter.Get() != resources[3].Get() && counter->GetDesc().Width == 4 && resources[3]->GetDesc().Width == 32,
                       "BUF-05 counter has independent resource and allocation");
        ++results._gpu_cases;

        constexpr char kConsumeShader[] =
            "RWByteAddressBuffer result : register(u0);\n"
            "ConsumeStructuredBuffer<uint> input : register(u3);\n"
            "[numthreads(1,1,1)] void Main(uint3 id:SV_DispatchThreadID) { result.Store(id.x*4,input.Consume()); }\n";
        ComPtr<ID3DBlob> consume_bytecode;
        CheckHr(D3DCompile(kConsumeShader, sizeof(kConsumeShader), "buffer-consume", nullptr, nullptr, "Main", "cs_5_1", 0, 0,
                          &consume_bytecode, &errors));
        pipeline_desc.CS = {consume_bytecode->GetBufferPointer(), consume_bytecode->GetBufferSize()};
        ComPtr<ID3D12PipelineState> consume_pipeline;
        CheckHr(gpu._device->CreateComputePipelineState(&pipeline_desc, IID_PPV_ARGS(&consume_pipeline)));
        // Native buffers decay to COMMON across ExecuteCommandLists; the next list starts from that actual boundary.
        for (unsigned resource_index : {0u, 3u})
            gpu.Transition(resources[resource_index].Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        gpu.Transition(counter.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        gpu._list->SetPipelineState(consume_pipeline.Get());
        gpu._list->SetComputeRootSignature(signature.Get());
        gpu._list->SetDescriptorHeaps(1, heaps);
        gpu._list->SetComputeRootDescriptorTable(0, descriptors->GetGPUDescriptorHandleForHeapStart());
        gpu._list->Dispatch(8, 1, 1);
        gpu.Transition(resources[0].Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu.Transition(counter.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COPY_SOURCE);
        gpu._list->CopyBufferRegion(readbacks[0].Get(), 0, resources[0].Get(), 0, 32);
        gpu._list->CopyBufferRegion(counter_readback.Get(), 0, counter.Get(), 0, 4);
        gpu.Complete();
        const auto consumed = Read(readbacks[0].Get(), 8);
        std::array<bool, 8> consumed_set{};
        bool valid_consume = true;
        for (unsigned value : consumed)
        {
            valid_consume &= value >= 400 && value < 408;
            if (value >= 400 && value < 408) consumed_set[value - 400] = true;
        }
        for (bool present : consumed_set) valid_consume &= present;
        results.Expect(valid_consume, "BUF-05 Consume independently reads each appended value exactly once");
        results.Expect(Read(counter_readback.Get(), 1)[0] == 0, "BUF-05 Consume decrements independent counter to zero");
        ++results._gpu_cases;
    }

    void TestUniformCopies(GpuFixture &gpu, Results &results)
    {
        for (unsigned size : {1u, 255u, 256u, 257u})
        {
            std::vector<unsigned char> expected(size);
            for (unsigned offset = 0; offset < size; ++offset) expected[offset] = static_cast<unsigned char>((offset * 19 + size * 3) & 255);
            for (auto memory : {EMemoryUsage::kGpuOnly, EMemoryUsage::kCpuUpload})
            {
                auto usage = EBufferUsage::kUniform | EBufferUsage::kCopySource;
                if (memory == EMemoryUsage::kGpuOnly) usage |= EBufferUsage::kCopyDestination;
                auto uniform = CreateBuffer(gpu._device, {size, usage, memory}, results, "BUF-02 uniform content");
                auto readback = CreateBuffer(gpu._device, {size, EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback},
                                              results, "BUF-02 exact requested readback");
                ComPtr<ID3D12Resource> staging;
                if (memory == EMemoryUsage::kGpuOnly)
                {
                    staging = CreateBuffer(gpu._device, {size, EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload}, results, "BUF-02 staging");
                    Write(staging.Get(), expected.data(), expected.size());
                    gpu.Transition(uniform.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
                    gpu._list->CopyBufferRegion(uniform.Get(), 0, staging.Get(), 0, size);
                    gpu.Transition(uniform.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
                }
                else Write(uniform.Get(), expected.data(), expected.size());
                gpu._list->CopyBufferRegion(readback.Get(), 0, uniform.Get(), 0, size);
                gpu.Complete();
                void *mapped = nullptr;
                const D3D12_RANGE read_range{0, size};
                CheckHr(readback->Map(0, &read_range, &mapped));
                results.Expect(std::memcmp(mapped, expected.data(), size) == 0, "BUF-02 requested bytes preserved " + std::to_string(size));
                const D3D12_RANGE no_write{};
                readback->Unmap(0, &no_write);
                results.Expect(readback->GetDesc().Width == size, "BUF-02 copy accesses requested bytes rather than uniform padding");
                ++results._gpu_cases;
            }
        }
    }

    void TestInFlight(GpuFixture &gpu, Results &results)
    {
        std::vector<ComPtr<ID3D12Resource>> uploads, buffers, readbacks;
        constexpr unsigned kCount = 128;
        for (unsigned index = 0; index < kCount; ++index)
        {
            uploads.push_back(CreateBuffer(gpu._device, {4, EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload}, results, "BUF-09 upload"));
            buffers.push_back(CreateBuffer(gpu._device, {4, EBufferUsage::kCopySource | EBufferUsage::kCopyDestination, EMemoryUsage::kGpuOnly},
                                          results, "BUF-09 default"));
            readbacks.push_back(CreateBuffer(gpu._device, {4, EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback}, results, "BUF-09 readback"));
            const unsigned value = index * 17 + 23;
            Write(uploads.back().Get(), &value, sizeof(value));
            gpu.Transition(buffers.back().Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            gpu._list->CopyBufferRegion(buffers.back().Get(), 0, uploads.back().Get(), 0, 4);
            gpu.Transition(buffers.back().Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            gpu._list->CopyBufferRegion(readbacks.back().Get(), 0, buffers.back().Get(), 0, 4);
        }
        // All native owners are retained through the exact queue Fence; no CPU release substitutes for GPU completion.
        gpu.Complete();
        for (unsigned index = 0; index < kCount; ++index)
        {
            results.Expect(Read(readbacks[index].Get(), 1)[0] == index * 17 + 23, "BUF-09 retained in-flight resource " + std::to_string(index));
            ++results._gpu_cases;
        }
        uploads.clear();
        buffers.clear();
        readbacks.clear();
        results.Expect(uploads.empty() && buffers.empty() && readbacks.empty(), "BUF-09 completed owner vectors drained");
    }

    void TestIndirectDraw(GpuFixture &gpu, Results &results)
    {
        constexpr char kShader[] =
            "float4 Vs(float2 position:POSITION):SV_POSITION {return float4(position,0,1);}\n"
            "float4 Ps():SV_TARGET {return float4(1,0,0,1);}\n";
        ComPtr<ID3DBlob> vs, ps, errors, serialized;
        CheckHr(D3DCompile(kShader, sizeof(kShader), "buffer-draw", nullptr, nullptr, "Vs", "vs_5_1", 0, 0, &vs, &errors));
        CheckHr(D3DCompile(kShader, sizeof(kShader), "buffer-draw", nullptr, nullptr, "Ps", "ps_5_1", 0, 0, &ps, &errors));
        D3D12_ROOT_SIGNATURE_DESC root_desc{};
        root_desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;
        CheckHr(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, &errors));
        ComPtr<ID3D12RootSignature> root;
        CheckHr(gpu._device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(), IID_PPV_ARGS(&root)));
        const D3D12_INPUT_ELEMENT_DESC element{"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0};
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pipeline_desc{};
        pipeline_desc.pRootSignature = root.Get();
        pipeline_desc.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        pipeline_desc.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        pipeline_desc.InputLayout = {&element, 1};
        pipeline_desc.SampleMask = UINT_MAX;
        pipeline_desc.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pipeline_desc.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pipeline_desc.RasterizerState.DepthClipEnable = TRUE;
        auto &blend = pipeline_desc.BlendState.RenderTarget[0];
        blend.SrcBlend = blend.SrcBlendAlpha = D3D12_BLEND_ONE;
        blend.DestBlend = blend.DestBlendAlpha = D3D12_BLEND_ZERO;
        blend.BlendOp = blend.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        blend.LogicOp = D3D12_LOGIC_OP_NOOP;
        blend.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pipeline_desc.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        pipeline_desc.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        pipeline_desc.DepthStencilState.FrontFace.StencilFailOp = pipeline_desc.DepthStencilState.FrontFace.StencilDepthFailOp = D3D12_STENCIL_OP_KEEP;
        pipeline_desc.DepthStencilState.FrontFace.StencilPassOp = D3D12_STENCIL_OP_KEEP;
        pipeline_desc.DepthStencilState.FrontFace.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        pipeline_desc.DepthStencilState.BackFace = pipeline_desc.DepthStencilState.FrontFace;
        pipeline_desc.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pipeline_desc.NumRenderTargets = 1;
        pipeline_desc.RTVFormats[0] = DXGI_FORMAT_R8G8B8A8_UNORM;
        pipeline_desc.SampleDesc.Count = 1;
        ComPtr<ID3D12PipelineState> pipeline;
        CheckHr(gpu._device->CreateGraphicsPipelineState(&pipeline_desc, IID_PPV_ARGS(&pipeline)));

        // The first vertex/index are sentinels. Nonzero start/base independently exercise the native argument field order.
        const std::array<float, 8> vertices{0, 0, -1, -1, -1, 3, 3, -1};
        const std::array<unsigned, 5> indices{0, 0, 0, 1, 2};
        const D3D12_DRAW_INDEXED_ARGUMENTS arguments{3, 1, 2, 1, 0};
        auto stage = [&](const void *data, unsigned size, EBufferUsage usage, const std::string &name,
                         D3D12_RESOURCE_STATES final_state, ComPtr<ID3D12Resource> &upload)
        {
            upload = CreateBuffer(gpu._device, {size, EBufferUsage::kCopySource, EMemoryUsage::kCpuUpload}, results, name + " upload");
            auto resource = CreateBuffer(gpu._device, {size, usage | EBufferUsage::kCopyDestination, EMemoryUsage::kGpuOnly}, results, name);
            Write(upload.Get(), data, size);
            gpu.Transition(resource.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            gpu._list->CopyBufferRegion(resource.Get(), 0, upload.Get(), 0, size);
            gpu.Transition(resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, final_state);
            return resource;
        };
        ComPtr<ID3D12Resource> vertex_upload, index_upload, argument_upload;
        auto vertex = stage(vertices.data(), sizeof(vertices), EBufferUsage::kVertex, "BUF-01 GPUOnly vertex",
                            D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER, vertex_upload);
        auto index = stage(indices.data(), sizeof(indices), EBufferUsage::kIndex, "BUF-01 GPUOnly index", D3D12_RESOURCE_STATE_INDEX_BUFFER, index_upload);
        auto argument = stage(&arguments, sizeof(arguments), EBufferUsage::kIndirect, "BUF-06 GPUOnly indexed args",
                              D3D12_RESOURCE_STATE_INDIRECT_ARGUMENT, argument_upload);
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC target_desc{};
        target_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        target_desc.Width = target_desc.Height = 8;
        target_desc.DepthOrArraySize = target_desc.MipLevels = target_desc.SampleDesc.Count = 1;
        target_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        target_desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        ComPtr<ID3D12Resource> target;
        CheckHr(gpu._device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &target_desc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                    nullptr, IID_PPV_ARGS(&target)));
        D3D12_DESCRIPTOR_HEAP_DESC descriptor_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        ComPtr<ID3D12DescriptorHeap> descriptor;
        CheckHr(gpu._device->CreateDescriptorHeap(&descriptor_desc, IID_PPV_ARGS(&descriptor)));
        const auto rtv = descriptor->GetCPUDescriptorHandleForHeapStart();
        gpu._device->CreateRenderTargetView(target.Get(), nullptr, rtv);
        gpu._list->SetPipelineState(pipeline.Get());
        gpu._list->SetGraphicsRootSignature(root.Get());
        gpu._list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        const float clear[4]{};
        gpu._list->ClearRenderTargetView(rtv, clear, 0, nullptr);
        const D3D12_VIEWPORT viewport{0, 0, 8, 8, 0, 1};
        const D3D12_RECT scissor{0, 0, 8, 8};
        gpu._list->RSSetViewports(1, &viewport);
        gpu._list->RSSetScissorRects(1, &scissor);
        const D3D12_VERTEX_BUFFER_VIEW vertex_view{vertex->GetGPUVirtualAddress(), sizeof(vertices), sizeof(float) * 2};
        const D3D12_INDEX_BUFFER_VIEW index_view{index->GetGPUVirtualAddress(), sizeof(indices), DXGI_FORMAT_R32_UINT};
        gpu._list->IASetVertexBuffers(0, 1, &vertex_view);
        gpu._list->IASetIndexBuffer(&index_view);
        gpu._list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        D3D12_INDIRECT_ARGUMENT_DESC indirect{};
        indirect.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DRAW_INDEXED;
        D3D12_COMMAND_SIGNATURE_DESC command_desc{sizeof(arguments), 1, &indirect, 0};
        ComPtr<ID3D12CommandSignature> command;
        CheckHr(gpu._device->CreateCommandSignature(&command_desc, nullptr, IID_PPV_ARGS(&command)));
        gpu._list->ExecuteIndirect(command.Get(), 1, argument.Get(), 0, nullptr, 0);
        gpu.Transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 readback_size = 0;
        gpu._device->GetCopyableFootprints(&target_desc, 0, 1, 0, &footprint, nullptr, nullptr, &readback_size);
        auto readback = CreateBuffer(gpu._device, {readback_size, EBufferUsage::kCopyDestination, EMemoryUsage::kCpuReadback}, results, "BUF-01 draw pixels");
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = target.Get();
        source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprint;
        gpu._list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        gpu.Complete();
        const auto values = Read(readback.Get(), static_cast<std::size_t>(readback_size / 4));
        bool all_red = true;
        for (unsigned y = 0; y < 8; ++y)
            for (unsigned x = 0; x < 8; ++x) all_red &= values[(footprint.Offset + y * footprint.Footprint.RowPitch) / 4 + x] == 0xff0000ffu;
        results.Expect(all_red, "BUF-01/06 GPUOnly Vertex/Index uploads and indexed indirect draw produce 64 exact red pixels");
        ++results._gpu_cases;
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
        TestCreation(device.Get(), results);
        GpuFixture gpu(device.Get());
        TestCopy(gpu, results);
        TestUniformCopies(gpu, results);
        for (unsigned stride : {4u, 16u, 64u}) TestViewsAndIndirect(gpu, results, stride);
        TestIndirectDraw(gpu, results);
        TestInFlight(gpu, results);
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
        << ",\"runtime_failed\":" << (runtime_failed ? "true" : "false") << ",\"gbv\":" << (gbv ? "true" : "false") << "}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " checks=" << results._checks << " failures=" << results._failures
              << " debug_errors=" << (complete_message_evidence ? std::to_string(log._errors.load()) : "unavailable")
              << " GPU-cases=" << results._gpu_cases << '\n';
    return failed ? 1 : 0;
}
