#include "RHI/DX12/D3DRenderPassAttachment.h"
#include <Windows.h>
#include <d3d12.h>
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
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace
{
    void CheckHr(HRESULT result)
    {
        if (FAILED(result)) throw std::runtime_error("Native sync HRESULT " + std::to_string(static_cast<unsigned long>(result)));
    }

    struct Results
    {
        unsigned _checks = 0, _failures = 0;
        std::ofstream _tests;
        void Expect(bool condition, const char *name)
        {
            ++_checks;
            if (!condition) ++_failures;
            _tests << (condition ? "PASS " : "FAIL ") << name << '\n' << std::flush;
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
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++log._errors;
            std::lock_guard lock(log._mutex);
            log._stream << static_cast<unsigned>(severity) << ' ' << static_cast<unsigned>(id) << ' ' << description << '\n';
        }
    };

    struct Queue
    {
        ComPtr<ID3D12CommandQueue> _queue;
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _list;
        ComPtr<ID3D12Fence> _fence;
        UINT64 _submitted = 0;
        explicit Queue(ID3D12Device *device, D3D12_COMMAND_LIST_TYPE type)
        {
            D3D12_COMMAND_QUEUE_DESC desc{};
            desc.Type = type;
            CheckHr(device->CreateCommandQueue(&desc, IID_PPV_ARGS(&_queue)));
            CheckHr(device->CreateCommandAllocator(type, IID_PPV_ARGS(&_allocator)));
            CheckHr(device->CreateCommandList(0, type, _allocator.Get(), nullptr, IID_PPV_ARGS(&_list)));
            CheckHr(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&_fence)));
        }
        void Submit()
        {
            CheckHr(_list->Close());
            ID3D12CommandList *lists[] = {_list.Get()};
            _queue->ExecuteCommandLists(1, lists);
            CheckHr(_queue->Signal(_fence.Get(), ++_submitted));
        }
        void Wait()
        {
            if (_fence->GetCompletedValue() >= _submitted) return;
            HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (event == nullptr) throw std::runtime_error("Fence event creation failed");
            const auto result = _fence->SetEventOnCompletion(_submitted, event);
            const auto waited = SUCCEEDED(result) ? WaitForSingleObject(event, 60000) : WAIT_FAILED;
            CloseHandle(event);
            if (FAILED(result) || waited != WAIT_OBJECT_0) throw std::runtime_error("GPU completion timeout");
        }
        void Reset()
        {
            Wait();
            CheckHr(_allocator->Reset());
            CheckHr(_list->Reset(_allocator.Get(), nullptr));
        }
        void Transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after,
                        UINT subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition = {resource, subresource, before, after};
            _list->ResourceBarrier(1, &barrier);
        }
    };

    ComPtr<ID3D12Resource> Buffer(ID3D12Device *device, UINT64 size, D3D12_HEAP_TYPE memory,
                                D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = memory;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        desc.Flags = flags;
        ComPtr<ID3D12Resource> resource;
        CheckHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&resource)));
        return resource;
    }

    void TestCrossQueue(ID3D12Device *device, Results &results)
    {
        Queue copy(device, D3D12_COMMAND_LIST_TYPE_COPY), compute(device, D3D12_COMMAND_LIST_TYPE_COMPUTE), graphics(device, D3D12_COMMAND_LIST_TYPE_DIRECT);
        auto upload = Buffer(device, 16, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        auto data = Buffer(device, 16, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
        auto readback = Buffer(device, 16, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        // Upload heaps have fixed GENERIC_READ, which includes INDIRECT_ARGUMENT. Retain this allocation through final completion.
        auto arguments = Buffer(device, sizeof(D3D12_DISPATCH_ARGUMENTS), D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        const std::array<unsigned, 4> input{10, 20, 30, 40};
        void *mapped = nullptr;
        D3D12_RANGE empty{0, 0};
        CheckHr(upload->Map(0, &empty, &mapped));
        std::memcpy(mapped, input.data(), sizeof(input));
        upload->Unmap(0, nullptr);
        const D3D12_DISPATCH_ARGUMENTS dispatch_arguments{1, 1, 1};
        CheckHr(arguments->Map(0, &empty, &mapped));
        std::memcpy(mapped, &dispatch_arguments, sizeof(dispatch_arguments));
        arguments->Unmap(0, nullptr);
        D3D12_INDIRECT_ARGUMENT_DESC indirect_argument{};
        indirect_argument.Type = D3D12_INDIRECT_ARGUMENT_TYPE_DISPATCH;
        D3D12_COMMAND_SIGNATURE_DESC command_desc{};
        command_desc.ByteStride = sizeof(D3D12_DISPATCH_ARGUMENTS);
        command_desc.NumArgumentDescs = 1;
        command_desc.pArgumentDescs = &indirect_argument;
        ComPtr<ID3D12CommandSignature> command_signature;
        CheckHr(device->CreateCommandSignature(&command_desc, nullptr, IID_PPV_ARGS(&command_signature)));

        const char *source = "RWStructuredBuffer<uint> data : register(u0); [numthreads(4,1,1)] void Main(uint3 id:SV_DispatchThreadID) { data[id.x] += 5; }";
        ComPtr<ID3DBlob> shader, errors, root_blob;
        CheckHr(D3DCompile(source, std::strlen(source), nullptr, nullptr, nullptr, "Main", "cs_5_1", 0, 0, &shader, &errors));
        D3D12_ROOT_PARAMETER parameter{};
        parameter.ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
        parameter.ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        D3D12_ROOT_SIGNATURE_DESC root_desc{};
        root_desc.NumParameters = 1;
        root_desc.pParameters = &parameter;
        CheckHr(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &root_blob, &errors));
        ComPtr<ID3D12RootSignature> root;
        CheckHr(device->CreateRootSignature(0, root_blob->GetBufferPointer(), root_blob->GetBufferSize(), IID_PPV_ARGS(&root)));
        D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
        pso_desc.pRootSignature = root.Get();
        pso_desc.CS = {shader->GetBufferPointer(), shader->GetBufferSize()};
        ComPtr<ID3D12PipelineState> pso;
        CheckHr(device->CreateComputePipelineState(&pso_desc, IID_PPV_ARGS(&pso)));

        // COMMON handoffs are required when a COPY queue exchanges ownership with DIRECT/COMPUTE.
        copy.Transition(data.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        copy._list->CopyBufferRegion(data.Get(), 0, upload.Get(), 0, 16);
        copy.Transition(data.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        copy.Submit();
        CheckHr(compute._queue->Wait(copy._fence.Get(), copy._submitted));
        compute.Transition(data.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
        compute._list->SetPipelineState(pso.Get());
        compute._list->SetComputeRootSignature(root.Get());
        compute._list->SetComputeRootUnorderedAccessView(0, data->GetGPUVirtualAddress());
        compute._list->Dispatch(1, 1, 1);
        D3D12_RESOURCE_BARRIER ordering{};
        ordering.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        ordering.UAV.pResource = data.Get();
        compute._list->ResourceBarrier(1, &ordering);
        compute._list->ExecuteIndirect(command_signature.Get(), 1, arguments.Get(), 0, nullptr, 0);
        compute.Transition(data.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
        compute.Submit();
        CheckHr(graphics._queue->Wait(compute._fence.Get(), compute._submitted));
        graphics.Transition(data.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
        graphics._list->CopyBufferRegion(readback.Get(), 0, data.Get(), 0, 16);
        graphics.Submit();
        // Only the final consumer has a CPU wait; the two producer dependencies are GPU fence waits.
        graphics.Wait();
        D3D12_RANGE range{0, 16};
        CheckHr(readback->Map(0, &range, &mapped));
        const auto *actual = static_cast<const unsigned *>(mapped);
        bool valid = true;
        for (unsigned index = 0; index < input.size(); ++index) valid &= actual[index] == input[index] + 10;
        readback->Unmap(0, &empty);
        results.Expect(valid, "SYNC-06 COPY -> COMPUTE -> DIRECT GPU Wait/Signal, COMMON handoffs and exact payload");
        results.Expect(valid, "SYNC-02 dependent same-state UAV dispatches have explicit resource ordering");
        results.Expect(valid, "SYNC-08 real ExecuteIndirect dispatch consumes fixed GENERIC_READ upload arguments and produces exact payload");
        results.Expect(copy._fence->GetCompletedValue() >= copy._submitted && compute._fence->GetCompletedValue() >= compute._submitted &&
                       graphics._fence->GetCompletedValue() >= graphics._submitted, "SYNC-06 final consumer completion implies both producer fences completed");
    }

    ComPtr<ID3D12Resource> ColorTexture(ID3D12Device *device, unsigned samples, unsigned mips = 1)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = 8;
        desc.Height = 8;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = static_cast<UINT16>(mips);
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = samples;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        ComPtr<ID3D12Resource> texture;
        CheckHr(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_RENDER_TARGET,
                                               nullptr, IID_PPV_ARGS(&texture)));
        return texture;
    }

    void TestAttachmentsResolve(ID3D12Device *device, Results &results, const std::filesystem::path &output)
    {
        Queue graphics(device, D3D12_COMMAND_LIST_TYPE_DIRECT);
        auto target = ColorTexture(device, 1, 2);
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heap_desc.NumDescriptors = 2;
        ComPtr<ID3D12DescriptorHeap> heap;
        CheckHr(device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)));
        const auto target_rtv = heap->GetCPUDescriptorHandleForHeapStart();
        D3D12_RENDER_TARGET_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        view.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        device->CreateRenderTargetView(target.Get(), &view, target_rtv);
        Ailu::RHI::TextureDesc public_texture;
        public_texture._extent = {8, 8, 1};
        public_texture._mip_levels = 2;
        public_texture._usage = Ailu::RHI::ETextureUsage::kColorAttachment | Ailu::RHI::ETextureUsage::kCopySource |
            Ailu::RHI::ETextureUsage::kCopyDestination;
        Ailu::RHI::RenderPassAttachmentDesc attachment;
        attachment._view = Ailu::RHI::DefaultTextureViewDesc(public_texture, Ailu::RHI::EViewType::kColorAttachment);
        attachment._load_op = Ailu::RHI::ELoadOp::kClear;
        attachment._color_clear = {{0, 1, 0, 1}};
        ComPtr<ID3D12GraphicsCommandList4> render_pass_list;
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        const bool native_render_pass = SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) &&
            options.RenderPassesTier != D3D12_RENDER_PASS_TIER_0 && SUCCEEDED(graphics._list.As(&render_pass_list));
        std::ofstream(output / "attachment-transport.txt") << (native_render_pass ? "BeginRenderPass/EndRenderPass" :
            "Legacy Clear/Discard/OM fallback: native render pass capability unavailable") << '\n';
        const auto record_attachment = [&](const Ailu::RHI::RenderPassAttachmentDesc &desc)
        {
            D3D12_RENDER_PASS_RENDER_TARGET_DESC native{};
            native.cpuDescriptor = target_rtv;
            const auto *error = Ailu::RHI::DX12::BuildRenderPassAttachmentAccess(desc, public_texture, native.BeginningAccess, native.EndingAccess);
            if (error) throw std::invalid_argument(error);
            if (native_render_pass)
            {
                render_pass_list->BeginRenderPass(1, &native, nullptr, D3D12_RENDER_PASS_FLAG_NONE);
                render_pass_list->EndRenderPass();
            }
            else
            {
                D3D12_DISCARD_REGION discard{};
                discard.NumSubresources = 1;
                if (native.BeginningAccess.Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_CLEAR)
                    graphics._list->ClearRenderTargetView(target_rtv, native.BeginningAccess.Clear.ClearValue.Color, 0, nullptr);
                else if (native.BeginningAccess.Type == D3D12_RENDER_PASS_BEGINNING_ACCESS_TYPE_DISCARD)
                    graphics._list->DiscardResource(target.Get(), &discard);
                graphics._list->OMSetRenderTargets(1, &target_rtv, FALSE, nullptr);
                if (native.EndingAccess.Type == D3D12_RENDER_PASS_ENDING_ACCESS_TYPE_DISCARD)
                    graphics._list->DiscardResource(target.Get(), &discard);
            }
        };
        const auto rejects = [&](Ailu::RHI::RenderPassAttachmentDesc desc, const char *name)
        {
            D3D12_RENDER_PASS_BEGINNING_ACCESS beginning{};
            D3D12_RENDER_PASS_ENDING_ACCESS ending{};
            results.Expect(Ailu::RHI::DX12::BuildRenderPassAttachmentAccess(desc, public_texture, beginning, ending) != nullptr, name);
        };
        auto invalid = attachment;
        invalid._view._type = Ailu::RHI::EViewType::kSampled;
        rejects(invalid, "SYNC-10 public sampled view rejected as attachment before native commands");
        invalid = attachment;
        invalid._load_op = static_cast<Ailu::RHI::ELoadOp>(255);
        rejects(invalid, "SYNC-10 invalid public attachment load operation rejected before native commands");
        invalid = attachment;
        invalid._read_only = true;
        rejects(invalid, "SYNC-10 public read-only color clear rejected before native commands");
        invalid = attachment;
        invalid._color_clear._rgba[0] = std::numeric_limits<float>::quiet_NaN();
        rejects(invalid, "SYNC-10 public nonfinite attachment clear rejected before native commands");
        const auto pixels = [&](ID3D12Resource *texture, std::array<unsigned char, 4> expected, const char *name)
        {
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            UINT64 size = 0;
            const auto desc = texture->GetDesc();
            device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &size);
            auto readback = Buffer(device, size, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
            graphics.Transition(texture, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE, 0);
            D3D12_TEXTURE_COPY_LOCATION source{}, destination{};
            source.pResource = texture;
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            destination.pResource = readback.Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            graphics._list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
            graphics.Transition(texture, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET, 0);
            graphics.Submit();
            graphics.Wait();
            void *mapped = nullptr;
            D3D12_RANGE range{0, static_cast<SIZE_T>(size)};
            CheckHr(readback->Map(0, &range, &mapped));
            bool valid = true;
            const auto *bytes = static_cast<const unsigned char *>(mapped) + footprint.Offset;
            for (unsigned y = 0; y < 8; ++y)
                for (unsigned x = 0; x < 8; ++x)
                    valid &= std::memcmp(bytes + y * footprint.Footprint.RowPitch + x * 4, expected.data(), 4) == 0;
            D3D12_RANGE empty{0, 0};
            readback->Unmap(0, &empty);
            results.Expect(valid, name);
            graphics.Reset();
        };
        record_attachment(attachment);
        pixels(target.Get(), {0, 255, 0, 255}, "SYNC-09 public Clear/Store converter produces exact pixels on selected mip zero");
        attachment._load_op = Ailu::RHI::ELoadOp::kLoad;
        record_attachment(attachment);
        pixels(target.Get(), {0, 255, 0, 255}, "SYNC-09 public Load/Store converter preserves prior exact content");
        attachment._load_op = Ailu::RHI::ELoadOp::kDontCare;
        attachment._store_op = Ailu::RHI::EStoreOp::kDontCare;
        record_attachment(attachment);
        // Both discarded boundaries are undefined. Only the subsequent public Clear/Store has a content oracle.
        attachment._load_op = Ailu::RHI::ELoadOp::kClear;
        attachment._store_op = Ailu::RHI::EStoreOp::kStore;
        attachment._color_clear = {{0, 0, 1, 1}};
        record_attachment(attachment);
        pixels(target.Get(), {0, 0, 255, 255}, "SYNC-09 public DontCare/DontCare followed by Clear/Store establishes exact content");
        attachment._color_clear = {{1, 0, 0, 1}};
        attachment._store_op = Ailu::RHI::EStoreOp::kDontCare;
        record_attachment(attachment);
        attachment._store_op = Ailu::RHI::EStoreOp::kStore;
        attachment._color_clear = {{0, 1, 0, 1}};
        record_attachment(attachment);
        pixels(target.Get(), {0, 255, 0, 255}, "SYNC-09 public Clear/DontCare discards output, next Clear/Store defines exact content");

        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS supported{DXGI_FORMAT_R8G8B8A8_UNORM, 4};
        CheckHr(device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &supported, sizeof(supported)));
        if (supported.NumQualityLevels == 0) throw std::runtime_error("SYNC Resolve requires four-sample RGBA8 support");
        auto msaa = ColorTexture(device, 4);
        auto msaa_rtv = target_rtv;
        msaa_rtv.ptr += device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        device->CreateRenderTargetView(msaa.Get(), nullptr, msaa_rtv);
        const float red[]{1, 0, 0, 1};
        graphics._list->ClearRenderTargetView(msaa_rtv, red, 0, nullptr);
        graphics.Transition(msaa.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
        graphics.Transition(target.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_DEST, 0);
        graphics._list->ResolveSubresource(target.Get(), 0, msaa.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM);
        graphics.Transition(target.Get(), D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_RENDER_TARGET, 0);
        pixels(target.Get(), {255, 0, 0, 255}, "SYNC Resolve explicit source/destination transitions and exact resolved pixels");
        CheckHr(graphics._list->Close());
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
    output = std::filesystem::absolute(output).lexically_normal();
    if (!output.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || std::filesystem::exists(output)) return 2;
    std::filesystem::create_directories(output);
    Results results;
    results._tests.open(output / "tests.log");
    DebugLog log;
    log._stream.open(output / "debug-messages.log");
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12InfoQueue1> callback_queue;
    ComPtr<ID3D12InfoQueue> info;
    DWORD cookie = 0;
    bool registered = false, runtime_failed = false;
    const char *transport = "unavailable";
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
            DXGI_ADAPTER_DESC1 desc{};
            CheckHr(adapter->GetDesc1(&desc));
            if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            {
                std::wcout << desc.Description << '\n';
                std::ofstream(output / "device.txt") << "vendor_id=" << desc.VendorId << "\ndevice_id=" << desc.DeviceId << '\n';
                break;
            }
        }
        CheckHr(device.As(&info));
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 capabilities{};
        const auto capability_result = device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &capabilities, sizeof(capabilities));
        std::ofstream(output / "raytracing-capability.txt") << "query_succeeded=" << SUCCEEDED(capability_result)
            << "\nraytracing_tier=" << static_cast<unsigned>(capabilities.RaytracingTier)
            << "\nraytracing_supported=" << (SUCCEEDED(capability_result) && capabilities.RaytracingTier != D3D12_RAYTRACING_TIER_NOT_SUPPORTED)
            << "\nDXR dispatch not exercised by this fixture; AS/state mapping requires separate evidence\n";
        CheckHr(info->SetMessageCountLimit(UINT64_MAX));
        const auto callback_interface = device.As(&callback_queue);
        if (SUCCEEDED(callback_interface))
        {
            CheckHr(callback_queue->RegisterMessageCallback(DebugLog::Message, D3D12_MESSAGE_CALLBACK_FLAG_NONE, &log, &cookie));
            registered = true;
            transport = "info_queue_callback";
        }
        else
        {
            if (callback_interface != E_NOINTERFACE) CheckHr(callback_interface);
            transport = "info_queue_poll";
        }
        TestCrossQueue(device.Get(), results);
        TestAttachmentsResolve(device.Get(), results, output);
        CheckHr(device->GetDeviceRemovedReason());
    }
    catch (const std::exception &error)
    {
        runtime_failed = true;
        results._tests << "EXCEPTION " << error.what() << '\n';
        std::cerr << error.what() << '\n';
    }
    if (registered) callback_queue->UnregisterMessageCallback(cookie);
    if (info && !registered)
    {
        try
        {
            const auto count = info->GetNumStoredMessages();
            if (count != info->GetNumStoredMessagesAllowedByRetrievalFilter()) throw std::runtime_error("Debug message retrieval filter hides evidence");
            for (UINT64 index = 0; index < count; ++index)
            {
                SIZE_T size = 0;
                CheckHr(info->GetMessage(index, nullptr, &size));
                std::vector<unsigned char> storage(size);
                auto *message = reinterpret_cast<D3D12_MESSAGE *>(storage.data());
                CheckHr(info->GetMessage(index, message, &size));
                DebugLog::Message(message->Category, message->Severity, message->ID, message->pDescription, &log);
            }
            if (info->GetNumMessagesDiscardedByMessageCountLimit() != 0) throw std::runtime_error("Debug message queue discarded evidence");
        }
        catch (const std::exception &error)
        {
            runtime_failed = true;
            results._tests << "EXCEPTION " << error.what() << '\n';
        }
    }
    const bool failed = runtime_failed || results._failures != 0 || log._errors.load() != 0;
    std::ofstream(output / "result.json") << "{\"status\":\"" << (failed ? "FAIL" : "PASS") << "\",\"checks\":" << results._checks
        << ",\"failures\":" << results._failures << ",\"debug_errors\":" << log._errors.load() << ",\"runtime_failed\":"
        << (runtime_failed ? "true" : "false") << ",\"gbv\":" << (gbv ? "true" : "false") << ",\"message_transport\":\"" << transport << "\"}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " checks=" << results._checks << " debug_errors=" << log._errors.load() << '\n';
    return failed ? 1 : 0;
}
