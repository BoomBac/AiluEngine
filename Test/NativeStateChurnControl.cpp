#include <Windows.h>
#include <d3d12.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>

using Microsoft::WRL::ComPtr;
namespace
{
    void Check(HRESULT result)
    {
        if (FAILED(result)) throw std::runtime_error("Native D3D12 operation failed: " + std::to_string(static_cast<unsigned long>(result)));
    }

    struct ValidationLog
    {
        std::atomic<unsigned> _errors{0u};
        std::mutex _mutex;
        std::ofstream _stream;
        static void CALLBACK Message(D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID id, LPCSTR message, void *data)
        {
            auto &log = *static_cast<ValidationLog *>(data);
            if (severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++log._errors;
            std::lock_guard lock(log._mutex);
            log._stream << static_cast<unsigned>(severity) << ',' << id << ',' << message << std::endl;
        }
    };
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2) return 2;
    const auto directory = std::filesystem::absolute(argv[1]);
    if (!directory.wstring().starts_with(L"F:\\AiluEngine\\TestArtifacts\\") || std::filesystem::exists(directory)) return 2;
    std::filesystem::create_directories(directory);
    ValidationLog log;
    log._stream.open(directory / "debug-messages.log");
    std::ofstream csv(directory / "churn.csv");
    csv << "created,close_hr,submitted,completed,device_removed_hr\n";
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12InfoQueue1> info;
    DWORD cookie = 0u;
    bool registered = false, failed = false;
    unsigned created = 0u;
    HANDLE event = nullptr;
    try
    {
        ComPtr<ID3D12Debug1> debug;
        Check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)));
        debug->EnableDebugLayer();
        debug->SetEnableGPUBasedValidation(TRUE);
        ComPtr<IDXGIFactory6> factory;
        Check(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory)));
        for (unsigned index = 0u;; ++index)
        {
            ComPtr<IDXGIAdapter1> adapter;
            const auto result = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            if (result == DXGI_ERROR_NOT_FOUND) throw std::runtime_error("No hardware D3D12 adapter");
            Check(result);
            DXGI_ADAPTER_DESC1 desc{};
            Check(adapter->GetDesc1(&desc));
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device))))
            {
                std::wcout << L"Adapter: " << desc.Description << std::endl;
                break;
            }
        }
        Check(device.As(&info));
        info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
        info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
        Check(info->RegisterMessageCallback(ValidationLog::Message, D3D12_MESSAGE_CALLBACK_FLAG_NONE, &log, &cookie));
        registered = true;
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<ID3D12GraphicsCommandList> command;
        ComPtr<ID3D12Fence> fence;
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        Check(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)));
        Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
        Check(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr, IID_PPV_ARGS(&command)));
        Check(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
        event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
        if (event == nullptr) throw std::runtime_error("Fence event creation failed");
        UINT64 submitted = 0u;
        while (created < 100000u)
        {
            std::vector<ComPtr<ID3D12Resource>> resources;
            for (unsigned index = 0u; index < 16u && created < 100000u; ++index, ++created)
            {
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC desc{};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                desc.Width = desc.Height = desc.DepthOrArraySize = desc.MipLevels = 2u;
                desc.Format = DXGI_FORMAT_R32G32B32A32_FLOAT;
                desc.SampleDesc.Count = 1u;
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
                ComPtr<ID3D12Resource> resource;
                Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, IID_PPV_ARGS(&resource)));
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Transition = {resource.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST};
                command->ResourceBarrier(1u, &barrier);
                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE;
                command->ResourceBarrier(1u, &barrier);
                resources.push_back(std::move(resource));
            }
            const auto closed = command->Close();
            csv << created << ',' << static_cast<unsigned long>(closed) << ',' << submitted << ',' << fence->GetCompletedValue() << ','
                << static_cast<unsigned long>(device->GetDeviceRemovedReason()) << std::endl;
            Check(closed);
            ID3D12CommandList *lists[] = {command.Get()};
            queue->ExecuteCommandLists(1u, lists);
            Check(queue->Signal(fence.Get(), ++submitted));
            Check(fence->SetEventOnCompletion(submitted, event));
            if (WaitForSingleObject(event, 10000u) != WAIT_OBJECT_0) throw std::runtime_error("Native fence timed out");
            Check(device->GetDeviceRemovedReason());
            resources.clear();
            Check(allocator->Reset());
            Check(command->Reset(allocator.Get(), nullptr));
        }
        Check(command->Close());
    }
    catch (const std::exception &error)
    {
        failed = true;
        std::cerr << error.what() << '\n';
    }
    if (event != nullptr) CloseHandle(event);
    if (registered) info->UnregisterMessageCallback(cookie);
    const bool engine_loaded = GetModuleHandleW(L"Engine_d.dll") != nullptr;
    failed |= log._errors.load() != 0u || engine_loaded;
    std::ofstream(directory / "result.json") << "{\"status\":\"" << (failed ? "FAIL" : "PASS") << "\",\"created\":" << created
        << ",\"errors\":" << log._errors.load() << ",\"engine_loaded\":" << (engine_loaded ? "true" : "false")
        << ",\"gbv\":true,\"device_removed_hr\":" << static_cast<unsigned long>(device ? device->GetDeviceRemovedReason() : E_FAIL) << "}\n";
    return failed ? 1 : 0;
}
