#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "RHI/DX12/OidnGpuInteropD3D12.h"
#include <DirectXTex.h>
#include <Windows.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
using Ailu::RHI::DX12::OidnGpuInteropD3D12;

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    void Check(HRESULT result)
    {
        if (FAILED(result)) throw std::runtime_error("D3D12/DDS HRESULT=" + std::to_string(static_cast<uint32_t>(result)));
    }

    struct InputImage
    {
        uint32_t _width = 0u;
        uint32_t _height = 0u;
        uint32_t _samples = 1u;
        std::vector<std::array<float, 4u>> _pixels;
    };

    InputImage LoadImage(const fs::path &path)
    {
        DirectX::ScratchImage source;
        DirectX::TexMetadata metadata;
        Check(DirectX::LoadFromDDSFile(path.c_str(), DirectX::DDS_FLAGS_NONE, &metadata, source));
        Require(metadata.dimension == DirectX::TEX_DIMENSION_TEXTURE2D && metadata.arraySize == 1u && metadata.depth == 1u &&
                metadata.width > 0u && metadata.height > 0u &&
                metadata.width <= 4096u && metadata.height <= 4096u, "expected one bounded native capture image");
        const DirectX::Image *image = source.GetImage(0u, 0u, 0u);
        Require(image != nullptr, "DDS base image is unavailable");
        DirectX::ScratchImage converted;
        if (image->format != DXGI_FORMAT_R32G32B32A32_FLOAT)
        {
            Check(DirectX::Convert(*image, DXGI_FORMAT_R32G32B32A32_FLOAT, DirectX::TEX_FILTER_DEFAULT,
                                   DirectX::TEX_THRESHOLD_DEFAULT, converted));
            image = converted.GetImage(0u, 0u, 0u);
        }
        InputImage result;
        result._width = static_cast<uint32_t>(metadata.width);
        result._height = static_cast<uint32_t>(metadata.height);
        result._pixels.resize(size_t(result._width) * result._height);
        for (uint32_t row = 0u; row < result._height; ++row)
            std::memcpy(result._pixels.data() + size_t(row) * result._width,
                        image->pixels + size_t(row) * image->rowPitch, size_t(result._width) * 16u);
        for (const auto &pixel : result._pixels)
            for (uint32_t channel = 0u; channel < 3u; ++channel)
                Require(std::isfinite(pixel[channel]), "capture input RGB must be finite");
        return result;
    }

    InputImage LoadColor(const fs::path &path)
    {
        if (fs::is_regular_file(path)) return LoadImage(path);
        std::vector<fs::path> files;
        for (const auto &entry : fs::recursive_directory_iterator(path))
            if (entry.is_regular_file() && entry.path().extension() == L".dds") files.push_back(entry.path());
        std::sort(files.begin(), files.end());
        Require(!files.empty() && files.size() <= 128u, "expected a bounded native raw capture sequence");
        auto result = LoadImage(files[0]);
        for (size_t sample = 1u; sample < files.size(); ++sample)
        {
            const auto image = LoadImage(files[sample]);
            Require(image._width == result._width && image._height == result._height, "raw sequence dimensions differ");
            const float weight = 1.0f / float(sample + 1u);
            for (size_t pixel = 0u; pixel < result._pixels.size(); ++pixel)
                for (size_t channel = 0u; channel < 4u; ++channel)
                    result._pixels[pixel][channel] += (image._pixels[pixel][channel] - result._pixels[pixel][channel]) * weight;
        }
        result._samples = static_cast<uint32_t>(files.size());
        return result;
    }

    ComPtr<ID3D12Resource> CreateBuffer(ID3D12Device *device, uint64_t size, D3D12_HEAP_TYPE heap_type, D3D12_RESOURCE_STATES state)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = heap_type;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = 1u;
        desc.DepthOrArraySize = desc.MipLevels = 1u;
        desc.SampleDesc.Count = 1u;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> buffer;
        Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&buffer)));
        return buffer;
    }

    void Transition(ID3D12GraphicsCommandList *list, ID3D12Resource *resource,
                    D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
    {
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
        list->ResourceBarrier(1u, &barrier);
    }
}

int wmain(int argc, wchar_t **argv)
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    try
    {
        Require(argc == 6 || argc == 7, "usage: LightTransportOidnGpuAcceptance <runtime-bin> "
                                        "<color.dds-or-raw-dir> <albedo.dds> <normal.dds> <new-output-dir> [--color-only]");
        const bool use_guides = argc == 6;
        Require(use_guides || std::wstring(argv[6]) == L"--color-only", "unknown optional OIDN argument");
        const fs::path output_root(argv[5]);
        Require(!fs::exists(output_root), "use a fresh OIDN output directory");
        fs::create_directories(output_root);
        const auto color = LoadColor(argv[2]);
        const auto albedo = use_guides ? LoadImage(argv[3]) : InputImage{};
        const auto normal = use_guides ? LoadImage(argv[4]) : InputImage{};
        Require(!use_guides || (color._width == albedo._width && color._width == normal._width &&
                color._height == albedo._height && color._height == normal._height), "capture plane dimensions differ");
        const uint64_t plane_bytes = uint64_t(color._pixels.size()) * 16u;
        const uint64_t input_bytes = plane_bytes * (use_guides ? 3u : 1u);
        ComPtr<ID3D12Debug> debug;
        const bool debug_enabled = SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        if (debug_enabled) debug->EnableDebugLayer();
        ComPtr<IDXGIFactory6> factory;
        Check(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)));
        ComPtr<ID3D12Device> device;
        DXGI_ADAPTER_DESC1 adapter_desc{};
        for (UINT index = 0u;; ++index)
        {
            ComPtr<IDXGIAdapter1> adapter;
            const HRESULT result = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            if (result == DXGI_ERROR_NOT_FOUND) break;
            Check(result);
            Check(adapter->GetDesc1(&adapter_desc));
            if (adapter_desc.VendorId == 0x10deu && !(adapter_desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device)))) break;
        }
        Require(device != nullptr, "a hardware NVIDIA DX12 adapter is required for the existing CUDA backend");
        ComPtr<ID3D12InfoQueue> info_queue;
        device.As(&info_queue);
        ComPtr<ID3D12CommandQueue> queue;
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        Check(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> list;
        Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
        Check(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&list)));
        auto upload = CreateBuffer(device.Get(), input_bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        auto readback = CreateBuffer(device.Get(), plane_bytes, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        // Declared after its device/queue; shutdown completes before the borrowed owners are destroyed.
        OidnGpuInteropD3D12 interop;
        if (!interop.Initialize(device.Get(), queue.Get(), color._width, color._height, argv[1], false, 5, use_guides))
        {
            std::ofstream(output_root / "result.json") << "{\"status\":\"unsupported\",\"gpu_filter_executed\":false}\n";
            std::cerr << "OIDN unsupported: " << interop.Reason() << '\n';
            return 2;
        }
        Require(interop.Input()->GetDesc().Width >= input_bytes && interop.Output()->GetDesc().Width >= plane_bytes,
                "interop buffer does not contain the expected float4 planes");
        const auto begin = std::chrono::steady_clock::now();
        void *mapped = nullptr;
        D3D12_RANGE no_read{0u, 0u};
        Check(upload->Map(0u, &no_read, &mapped));
        std::memcpy(mapped, color._pixels.data(), static_cast<size_t>(plane_bytes));
        if (use_guides)
        {
            std::memcpy(static_cast<uint8_t *>(mapped) + plane_bytes, albedo._pixels.data(), static_cast<size_t>(plane_bytes));
            std::memcpy(static_cast<uint8_t *>(mapped) + plane_bytes * 2u, normal._pixels.data(), static_cast<size_t>(plane_bytes));
        }
        upload->Unmap(0u, nullptr);
        Transition(list.Get(), interop.Input(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
        list->CopyBufferRegion(interop.Input(), 0u, upload.Get(), 0u, input_bytes);
        Transition(list.Get(), interop.Input(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON);
        Check(list->Close());
        Require(interop.SubmitPack(list.Get()), interop.Reason().c_str());
        while (!interop.FilterComplete())
        {
            Require(std::chrono::steady_clock::now() - begin < std::chrono::seconds(60), "OIDN GPU filtering timed out");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Require(interop.ReadyFence()->GetCompletedValue() >= interop.RequestId(), "pack is not complete before allocator reuse");
        Check(allocator->Reset());
        Check(list->Reset(allocator.Get(), nullptr));
        Transition(list.Get(), interop.Output(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->CopyBufferRegion(readback.Get(), 0u, interop.Output(), 0u, plane_bytes);
        Transition(list.Get(), interop.Output(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_COMMON);
        Check(list->Close());
        Require(interop.SubmitConsume(list.Get()), interop.Reason().c_str());
        ComPtr<ID3D12Fence> fence;
        Check(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
        Check(queue->Signal(fence.Get(), 1u));
        HANDLE event_handle = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        Require(event_handle != nullptr, "could not create completion event");
        const HRESULT event_result = fence->SetEventOnCompletion(1u, event_handle);
        const DWORD wait_result = SUCCEEDED(event_result) ? WaitForSingleObject(event_handle, 30000u) : WAIT_FAILED;
        CloseHandle(event_handle);
        Check(event_result);
        Require(wait_result == WAIT_OBJECT_0, "OIDN consume/readback timed out");
        Check(device->GetDeviceRemovedReason());
        const uint64_t request = interop.RequestId();
        interop.Shutdown();
        D3D12_RANGE read_range{0u, static_cast<SIZE_T>(plane_bytes)};
        Check(readback->Map(0u, &read_range, &mapped));
        const auto *pixels = static_cast<const float *>(mapped);
        std::vector<float> rgb(color._pixels.size() * 3u);
        double output_energy = 0.0;
        double changed_energy = 0.0;
        for (size_t pixel = 0u; pixel < color._pixels.size(); ++pixel)
            for (size_t channel = 0u; channel < 3u; ++channel)
            {
                const float value = pixels[pixel * 4u + channel];
                Require(std::isfinite(value), "OIDN output RGB contains a nonfinite value");
                rgb[pixel * 3u + channel] = value;
                output_energy += std::abs(value);
                changed_energy += std::abs(value - color._pixels[pixel][channel]);
            }
        D3D12_RANGE no_write{0u, 0u};
        readback->Unmap(0u, &no_write);
        Require(output_energy > 0.0 && changed_energy > 0.0, "OIDN output must be nonblack and differ from its noisy input");
        uint64_t debug_errors = 0u;
        if (info_queue)
            for (uint64_t index = 0u; index < info_queue->GetNumStoredMessagesAllowedByRetrievalFilter(); ++index)
            {
                SIZE_T size = 0u;
                Check(info_queue->GetMessage(index, nullptr, &size));
                Require(size >= sizeof(D3D12_MESSAGE), "Debug message retrieval did not return a native message size");
                std::vector<uint8_t> bytes(size);
                auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
                Check(info_queue->GetMessage(index, message, &size));
                if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) { ++debug_errors; std::cerr << message->pDescription << '\n'; }
            }
        Require(debug_errors == 0u, "OIDN interop emitted D3D12 Debug errors");
        std::ofstream binary(output_root / "output-rgb32f.bin", std::ios::binary);
        binary.write(reinterpret_cast<const char *>(rgb.data()), static_cast<std::streamsize>(rgb.size() * sizeof(float)));
        Require(binary.good(), "could not write filtered RGB output");
        const double elapsed_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
        std::ofstream report(output_root / "result.json");
        report << "{\"status\":\"pass\",\"gpu_filter_executed\":true,\"guides\":" << (use_guides ? "true" : "false")
               << ",\"width\":" << color._width
               << ",\"height\":" << color._height << ",\"color_samples\":" << color._samples
               << ",\"request\":" << request << ",\"elapsed_ms\":" << elapsed_ms
               << ",\"output_abs_energy\":" << output_energy << ",\"input_output_abs_delta\":" << changed_energy
               << ",\"debug_layer\":" << (debug_enabled ? "true" : "false")
               << ",\"debug_queue_available\":" << (info_queue ? "true" : "false") << ",\"debug_errors\":";
        if (info_queue) report << debug_errors;
        else report << "null";
        report << "}\n";
        Require(report.good(), "could not write OIDN result");
        std::cout << "LightTransportOidnGpuAcceptance PASS actual_gpu_filter=1 guides=" << use_guides << " request=" << request << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "LightTransportOidnGpuAcceptance FAIL: " << error.what() << '\n';
        return 1;
    }
}
