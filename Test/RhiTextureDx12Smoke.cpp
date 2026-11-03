#include "RHI/DX12/D3DTextureFactory.h"
#include "RHI/DX12/D3DFormat.h"
#include "RHI/DX12/D3DDebugMessageCapture.h"
#include <Windows.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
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
        unsigned _checks = 0;
        unsigned _failures = 0;
        unsigned _gpu_subresources = 0;
        std::ofstream _tests;
        std::ofstream _descriptions;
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

    ComPtr<ID3D12Resource> CreateTexture(ID3D12Device *device, const TextureDesc &desc, Results &results, const std::string &name,
                                       D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_COMMON)
    {
        ComPtr<ID3D12Resource> resource;
        const auto result = CreateCommittedTexture(device, desc, initial_state, nullptr, resource.GetAddressOf());
        results.Expect(static_cast<bool>(result) && resource != nullptr, name + " native allocation");
        if (!result) throw std::runtime_error(name + ": " + (result._error ? result._error : "native failure"));
        const auto native = resource->GetDesc();
        results.Expect(native.Width == desc._extent._width && native.Height == desc._extent._height &&
            native.MipLevels == desc._mip_levels && native.SampleDesc.Count == desc._sample_count &&
            native.DepthOrArraySize == (desc._dimension == ETextureDimension::k3D ? desc._extent._depth : desc._array_layers), name + " native dimensions");
        results._descriptions << name << ',' << native.Dimension << ',' << native.Width << ',' << native.Height << ',' << native.DepthOrArraySize
            << ',' << native.MipLevels << ',' << native.Format << ',' << native.SampleDesc.Count << ',' << native.Flags << '\n';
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
        ComPtr<ID3D12Resource> Buffer(UINT64 size, D3D12_HEAP_TYPE heap_type)
        {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = heap_type;
            heap.CreationNodeMask = heap.VisibleNodeMask = 1;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width = size;
            desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
            desc.SampleDesc.Count = 1;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            ComPtr<ID3D12Resource> buffer;
            const auto state = heap_type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST;
            CheckHr(_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&buffer)));
            return buffer;
        }
    };

    unsigned char Pattern(unsigned subresource, unsigned z, unsigned y, UINT64 x)
    {
        return static_cast<unsigned char>((subresource * 37u + z * 23u + y * 11u + x * 3u + 19u) & 255u);
    }

    void TestCopy(GpuFixture &gpu, TextureDesc desc, Results &results, const std::string &name)
    {
        desc._usage = ETextureUsage::kCopySource | ETextureUsage::kCopyDestination;
        auto texture = CreateTexture(gpu._device, desc, results, name, D3D12_RESOURCE_STATE_COPY_DEST);
        const auto native = texture->GetDesc();
        results.Expect(native.Flags == D3D12_RESOURCE_FLAG_NONE, name + " copy usage does not acquire attachment/storage flags");
        const UINT count = desc._mip_levels * (desc._dimension == ETextureDimension::k3D ? 1u : desc._array_layers);
        std::vector<D3D12_PLACED_SUBRESOURCE_FOOTPRINT> footprints(count);
        std::vector<UINT> rows(count);
        std::vector<UINT64> row_sizes(count);
        UINT64 size;
        gpu._device->GetCopyableFootprints(&native, 0, count, 0, footprints.data(), rows.data(), row_sizes.data(), &size);
        auto upload = gpu.Buffer(size, D3D12_HEAP_TYPE_UPLOAD);
        auto readback = gpu.Buffer(size, D3D12_HEAP_TYPE_READBACK);
        unsigned char *mapped;
        D3D12_RANGE no_read{0, 0};
        CheckHr(upload->Map(0, &no_read, reinterpret_cast<void **>(&mapped)));
        std::memset(mapped, 0xc7, static_cast<std::size_t>(size));
        for (UINT index = 0; index < count; ++index)
        {
            const auto mip = index % desc._mip_levels;
            const auto width = std::max(1u, desc._extent._width >> mip);
            const auto height = std::max(1u, desc._extent._height >> mip);
            const bool bc = desc._format == EPixelFormat::kBC1Unorm;
            const UINT expected_rows = bc ? std::max(1u, (height + 3u) / 4u) : height;
            const UINT64 expected_row = bc ? std::max(1u, (width + 3u) / 4u) * 8u : width * 4u;
            results.Expect(rows[index] == expected_rows && row_sizes[index] == expected_row, name + " independent tight footprint " + std::to_string(index));
            const auto &footprint = footprints[index];
            for (UINT z = 0; z < footprint.Footprint.Depth; ++z)
                for (UINT y = 0; y < rows[index]; ++y)
                    for (UINT64 x = 0; x < row_sizes[index]; ++x)
                        mapped[footprint.Offset + (z * rows[index] + y) * footprint.Footprint.RowPitch + x] = Pattern(index, z, y, x);
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = upload.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION target{};
            target.pResource = texture.Get();
            target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            target.SubresourceIndex = index;
            gpu._list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
        }
        upload->Unmap(0, nullptr);
        gpu.Transition(texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
        for (UINT index = 0; index < count; ++index)
        {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = texture.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            source.SubresourceIndex = index;
            D3D12_TEXTURE_COPY_LOCATION target{};
            target.pResource = readback.Get();
            target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            target.PlacedFootprint = footprints[index];
            gpu._list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
        }
        gpu.Complete();
        D3D12_RANGE read_range{0, static_cast<SIZE_T>(size)};
        CheckHr(readback->Map(0, &read_range, reinterpret_cast<void **>(&mapped)));
        for (UINT index = 0; index < count; ++index)
        {
            bool equal = true;
            const auto &footprint = footprints[index];
            for (UINT z = 0; z < footprint.Footprint.Depth; ++z)
                for (UINT y = 0; y < rows[index]; ++y)
                    for (UINT64 x = 0; x < row_sizes[index]; ++x)
                        equal &= mapped[footprint.Offset + (z * rows[index] + y) * footprint.Footprint.RowPitch + x] == Pattern(index, z, y, x);
            results.Expect(equal, name + " copy/readback content " + std::to_string(index));
            ++results._gpu_subresources;
        }
        readback->Unmap(0, &no_read);
    }

    void TestMsaa(GpuFixture &gpu, Results &results)
    {
        for (UINT samples : {1u, 2u, 4u, 8u})
        {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS support{DXGI_FORMAT_R8G8B8A8_UNORM, samples, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0};
            CheckHr(gpu._device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &support, sizeof(support)));
            TextureDesc desc;
            desc._extent = {7, 5, 1};
            desc._usage = ETextureUsage::kColorAttachment | ETextureUsage::kSampled | ETextureUsage::kCopySource;
            desc._sample_count = samples;
            D3D12_RESOURCE_DESC native;
            const auto error = BuildTextureResourceDesc(gpu._device, desc, native);
            const auto name = "TEX-06 sample_count=" + std::to_string(samples);
            results.Expect((error == nullptr) == (support.NumQualityLevels != 0), name + " matches independent device caps");
            if (support.NumQualityLevels == 0) continue;
            auto texture = CreateTexture(gpu._device, desc, results, name, D3D12_RESOURCE_STATE_RENDER_TARGET);
            D3D12_DESCRIPTOR_HEAP_DESC heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
            ComPtr<ID3D12DescriptorHeap> heap;
            CheckHr(gpu._device->CreateDescriptorHeap(&heap_desc, IID_PPV_ARGS(&heap)));
            const auto rtv = heap->GetCPUDescriptorHandleForHeapStart();
            gpu._device->CreateRenderTargetView(texture.Get(), nullptr, rtv);
            // Avoid the .5 -> 127.5 UNORM rounding tie (both 127 and 128 meet the native 0.6 ULP rule).
            // These components have unique byte results, keeping the copy/resolve oracle exact without a tolerance.
            constexpr float color[] = {0.25f, 0.0f, 0.75f, 1.0f};
            gpu._list->ClearRenderTargetView(rtv, color, 0, nullptr);
            auto resolved_desc = desc;
            resolved_desc._sample_count = 1;
            auto resolved = CreateTexture(gpu._device, resolved_desc, results, name + " resolve destination",
                samples > 1 ? D3D12_RESOURCE_STATE_RESOLVE_DEST : D3D12_RESOURCE_STATE_COPY_DEST);
            if (samples > 1)
            {
                gpu.Transition(texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
                gpu._list->ResolveSubresource(resolved.Get(), 0, texture.Get(), 0, DXGI_FORMAT_R8G8B8A8_UNORM);
                gpu.Transition(resolved.Get(), D3D12_RESOURCE_STATE_RESOLVE_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            }
            else
            {
                gpu.Transition(texture.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
                gpu._list->CopyResource(resolved.Get(), texture.Get());
                gpu.Transition(resolved.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            }
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint;
            UINT64 size;
            const auto resolved_native = resolved->GetDesc();
            gpu._device->GetCopyableFootprints(&resolved_native, 0, 1, 0, &footprint, nullptr, nullptr, &size);
            auto readback = gpu.Buffer(size, D3D12_HEAP_TYPE_READBACK);
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = resolved.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION target{};
            target.pResource = readback.Get();
            target.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            target.PlacedFootprint = footprint;
            gpu._list->CopyTextureRegion(&target, 0, 0, 0, &source, nullptr);
            gpu.Complete();
            unsigned char *mapped;
            D3D12_RANGE range{0, static_cast<SIZE_T>(size)};
            CheckHr(readback->Map(0, &range, reinterpret_cast<void **>(&mapped)));
            bool equal = true;
            constexpr unsigned char expected[] = {64, 0, 191, 255};
            results._tests << name << " first_pixel=" << static_cast<unsigned>(mapped[footprint.Offset]) << ','
                << static_cast<unsigned>(mapped[footprint.Offset + 1]) << ',' << static_cast<unsigned>(mapped[footprint.Offset + 2]) << ','
                << static_cast<unsigned>(mapped[footprint.Offset + 3]) << '\n';
            for (unsigned y = 0; y < 5; ++y)
                for (unsigned x = 0; x < 7; ++x)
                    equal &= std::memcmp(mapped + footprint.Offset + y * footprint.Footprint.RowPitch + x * 4, expected, 4) == 0;
            results.Expect(equal, name + " GPU clear/resolve/readback all pixels");
            ++results._gpu_subresources;
            D3D12_RANGE no_write{0, 0};
            readback->Unmap(0, &no_write);
            if (samples > 1)
            {
                auto invalid = desc;
                invalid._mip_levels = 2;
                results.Expect(BuildTextureResourceDesc(gpu._device, invalid, native) != nullptr, name + " rejects mip chain");
                invalid = desc;
                invalid._usage |= ETextureUsage::kStorage;
                results.Expect(BuildTextureResourceDesc(gpu._device, invalid, native) != nullptr, name + " rejects storage");
            }
        }
    }

    void TestCreation(ID3D12Device *device, Results &results)
    {
        TextureDesc desc;
        CreateTexture(device, desc, results, "TEX-01 1x1");
        desc._extent = {4096, 4096, 1};
        CreateTexture(device, desc, results, "TEX-01 4K");
        desc._dimension = ETextureDimension::k1D;
        desc._extent = {16384, 1, 1};
        CreateTexture(device, desc, results, "TEX-01 inclusive dimension limit");
        D3D12_RESOURCE_DESC native;
        results.Expect(BuildTextureResourceDesc(nullptr, desc, native) != nullptr && native.Width == 0, "TEX-01 null device rejected");
        results.Expect(!CreateCommittedTexture(device, desc, D3D12_RESOURCE_STATE_COMMON, nullptr, nullptr), "TEX-01 null output rejected");
        auto reject = [&](const TextureDesc &invalid, const char *name)
        {
            native.Width = 42;
            const auto error = BuildTextureResourceDesc(device, invalid, native);
            results.Expect(error != nullptr && native.Width == 0, name);
            ComPtr<ID3D12Resource> rejected;
            const auto created = CreateCommittedTexture(device, invalid, D3D12_RESOURCE_STATE_COMMON, nullptr, rejected.GetAddressOf());
            results.Expect(!created && rejected == nullptr, std::string(name) + " no allocation");
        };
        desc._extent._width = 16385;
        reject(desc, "TEX-01 over limit");
        desc = {};
        desc._extent = {7, 5, 1};
        desc._mip_levels = 4;
        reject(desc, "TEX-02 over full chain");
        desc._mip_levels = 0;
        reject(desc, "TEX-02 physical auto sentinel rejected");
        desc = {};
        desc._sample_count = 2;
        reject(desc, "TEX-06 DX12 MSAA without attachment usage rejected");
        for (auto format : {EPixelFormat::kRGBA8UnormSrgb, EPixelFormat::kBC1Unorm, EPixelFormat::kD32Float})
        {
            desc = {};
            desc._format = format;
            desc._extent = {4, 4, 1};
            desc._usage = ETextureUsage::kStorage;
            reject(desc, "TEX-05 invalid storage format");
        }
        desc = {};
        desc._usage |= ETextureUsage::kStorage;
        auto storage = CreateTexture(device, desc, results, "TEX-05 valid typed storage");
        results.Expect((storage->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS) != 0, "TEX-05 storage native permission");
        desc._allow_view_reinterpretation = true;
        auto mutable_texture = CreateTexture(device, desc, results, "TEX-04 explicit mutable color resource");
        results.Expect(mutable_texture->GetDesc().Format == DXGI_FORMAT_R8G8B8A8_TYPELESS, "TEX-04 mutable maps to typeless resource only");
        desc = {};
        desc._format = EPixelFormat::kBC1Unorm;
        desc._extent = {7, 5, 1};
        reject(desc, "TEX-07 DX12 top-level BC block alignment");
        for (auto format : {EPixelFormat::kD16Unorm, EPixelFormat::kD24UnormS8Uint, EPixelFormat::kD32Float, EPixelFormat::kD32FloatS8Uint})
        {
            desc = {};
            desc._extent = {8, 8, 1};
            desc._format = format;
            desc._usage = ETextureUsage::kSampled | ETextureUsage::kDepthStencilAttachment;
            auto depth = CreateTexture(device, desc, results, "TEX-04 sampled depth " + std::to_string(static_cast<unsigned>(format)));
            DXGI_FORMAT expected;
            CheckHr(ToDxgiResourceFormat(format, false, expected) == EFormatStatus::kSuccess ? S_OK : E_FAIL);
            results.Expect(depth->GetDesc().Format == expected && (depth->GetDesc().Flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) != 0,
                "TEX-04 typeless depth and DSV creation permission");
            D3D12_DESCRIPTOR_HEAP_DESC dsv_heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
            D3D12_DESCRIPTOR_HEAP_DESC srv_heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
            ComPtr<ID3D12DescriptorHeap> dsv_heap, srv_heap;
            CheckHr(device->CreateDescriptorHeap(&dsv_heap_desc, IID_PPV_ARGS(&dsv_heap)));
            CheckHr(device->CreateDescriptorHeap(&srv_heap_desc, IID_PPV_ARGS(&srv_heap)));
            D3D12_DEPTH_STENCIL_VIEW_DESC dsv{};
            CheckHr(ToDxgiFormat(format, dsv.Format) == EFormatStatus::kSuccess ? S_OK : E_FAIL);
            dsv.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
            device->CreateDepthStencilView(depth.Get(), &dsv, dsv_heap->GetCPUDescriptorHandleForHeapStart());
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            CheckHr(ToDxgiViewFormat(format, format, EFormatViewKind::kShaderResource, EFormatAspect::kDepth, false, srv.Format) ==
                    EFormatStatus::kSuccess ? S_OK : E_FAIL);
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = 1;
            device->CreateShaderResourceView(depth.Get(), &srv, srv_heap->GetCPUDescriptorHandleForHeapStart());
        }
        desc = {};
        D3D12_CLEAR_VALUE clear{};
        clear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        ComPtr<ID3D12Resource> texture;
        results.Expect(!CreateCommittedTexture(device, desc, D3D12_RESOURCE_STATE_COMMON, &clear, texture.GetAddressOf()) && texture == nullptr,
            "TEX-04 optimized clear requires attachment usage");
        desc._usage |= ETextureUsage::kColorAttachment;
        clear.Format = DXGI_FORMAT_R16_FLOAT;
        results.Expect(!CreateCommittedTexture(device, desc, D3D12_RESOURCE_STATE_COMMON, &clear, texture.GetAddressOf()) && texture == nullptr,
            "TEX-04 mismatched optimized clear rejected before allocation");
        clear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        results.Expect(static_cast<bool>(CreateCommittedTexture(device, desc, D3D12_RESOURCE_STATE_COMMON, &clear, texture.GetAddressOf())),
            "TEX-04 valid optimized attachment hint");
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
    results._descriptions.open(output / "native-descriptions.csv");
    results._descriptions << "case,dimension,width,height,depth_or_layers,mips,format,samples,flags\n";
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
        message_capture = std::make_unique<D3DDebugMessageCapture>(
            device.Get(), std::make_shared<std::atomic_bool>(false), DebugLog::Message, &log);
        message_transport = message_capture->Transport();
        TestCreation(device.Get(), results);
        GpuFixture gpu(device.Get());
        TextureDesc desc;
        desc._extent = {7, 5, 1};
        desc._mip_levels = 3;
        TestCopy(gpu, desc, results, "TEX-02/07 non-power-of-two full mip chain");
        desc._dimension = ETextureDimension::k1D;
        desc._extent = {7, 1, 1};
        desc._array_layers = 3;
        TestCopy(gpu, desc, results, "TEX-03/07 1D array");
        desc._dimension = ETextureDimension::k2D;
        desc._extent = {8, 8, 1};
        desc._array_layers = 12;
        desc._mip_levels = 4;
        desc._cube_compatible = true;
        TestCopy(gpu, desc, results, "TEX-03/07 cube array all faces and mips");
        desc._cube_compatible = false;
        desc._array_layers = 4;
        TestCopy(gpu, desc, results, "TEX-03/07 2D array");
        desc._array_layers = 1;
        desc._dimension = ETextureDimension::k3D;
        desc._extent = {8, 8, 8};
        TestCopy(gpu, desc, results, "TEX-03/07 3D depth mip shrink");
        desc = {};
        desc._format = EPixelFormat::kBC1Unorm;
        desc._extent = {8, 8, 1};
        desc._mip_levels = 4;
        desc._array_layers = 2;
        TestCopy(gpu, desc, results, "TEX-07 BC rows and tail blocks");
        TestMsaa(gpu, results);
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
        << (complete_message_evidence ? "true" : "false") << ",\"gpu_subresources\":" << results._gpu_subresources
        << ",\"runtime_failed\":" << (runtime_failed ? "true" : "false") << ",\"gbv\":" << (gbv ? "true" : "false") << "}\n";
    std::cout << (failed ? "FAIL" : "PASS") << " checks=" << results._checks << " failures=" << results._failures
              << " debug_errors=" << (complete_message_evidence ? std::to_string(log._errors.load()) : "unavailable")
              << " GPU-subresources=" << results._gpu_subresources << '\n';
    return failed ? 1 : 0;
}
