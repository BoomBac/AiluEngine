#include "BenchmarkGpuQueries.h"
#include <Windows.h>
#include <d3d12sdklayers.h>
#include <dxgi1_6.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <string>
#include <thread>

using Microsoft::WRL::ComPtr;
using Ailu::Tests::BenchmarkGpuQueries;
namespace
{
    void Require(bool condition, const char *message) { if (!condition) throw std::runtime_error(message); }
    void Check(HRESULT value, const char *message) { Require(SUCCEEDED(value), message); }
    constexpr uint32_t kCapacity = 8;
    constexpr uint64_t kMarkerSalt = 0x853a61d2947bc0efull;
    struct Slot
    {
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _command;
        ComPtr<ID3D12Resource> _readback;
        uint64_t _fence = 0, _frame = 0;
        bool _pending = false;
    };
    struct Row
    {
        BenchmarkGpuQueries::Result _query;
        uint64_t _marker = 0, _delay_us = 0;
        uint32_t _depth = 0;
    };
    struct Drain
    {
        ID3D12CommandQueue *_queue;
        ID3D12Fence *_fence, *_gate;
        uint64_t *_submitted;
        ~Drain()
        {
            // Release the test-only queue gate even on assertion/timeout; retain resources until bounded drain.
            _gate->Signal(UINT64_MAX - 1);
            if (FAILED(_queue->Signal(_fence, ++*_submitted))) return;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (_fence->GetCompletedValue() < *_submitted && std::chrono::steady_clock::now() < deadline)
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    };
    ComPtr<ID3D12Resource> Buffer(ID3D12Device *device, D3D12_HEAP_TYPE type, uint64_t size)
    {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = type;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ComPtr<ID3D12Resource> resource;
        Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                              type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : D3D12_RESOURCE_STATE_COPY_DEST,
                                              nullptr, IID_PPV_ARGS(&resource)), "Marker buffer allocation failed");
        return resource;
    }
}

int wmain(int argc, wchar_t **argv)
{
    std::filesystem::path directory;
    uint32_t warmup = 120, samples = 120, seed = 17;
    bool debug_enabled = false, gbv = false;
    try
    {
        for (int index = 1; index < argc; ++index)
        {
            const std::wstring argument(argv[index]);
            if (argument == L"--debug") { debug_enabled = true; continue; }
            if (argument == L"--gbv") { debug_enabled = gbv = true; continue; }
            Require(index + 1 < argc, "Missing option value");
            const std::wstring value(argv[++index]);
            if (argument == L"--output") directory = std::filesystem::absolute(value);
            else
            {
                size_t parsed = 0;
                const auto number = std::stoul(value, &parsed);
                Require(parsed == value.size() && value.front() != L'-' && number <= UINT32_MAX, "Invalid numeric option");
                if (argument == L"--warmup") warmup = uint32_t(number);
                else if (argument == L"--samples") samples = uint32_t(number);
                else if (argument == L"--seed") seed = uint32_t(number);
                else throw std::runtime_error("Unknown option");
            }
        }
        Require(!directory.empty() && !std::filesystem::exists(directory), "Use a fresh --output directory");
        Require(warmup <= 10000 && samples > 0 && samples <= 10000, "Invalid sample bounds");
        std::filesystem::create_directories(directory);
        std::filesystem::current_path(directory);
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
        if (debug_enabled)
        {
            ComPtr<ID3D12Debug1> debug;
            Check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)), "D3D12 debug layer unavailable");
            debug->EnableDebugLayer();
            debug->SetEnableGPUBasedValidation(gbv);
        }
        ComPtr<IDXGIFactory6> factory;
        Check(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)), "DXGI factory failed");
        ComPtr<ID3D12Device> device;
        DXGI_ADAPTER_DESC1 adapter_desc{};
        for (uint32_t index = 0;; ++index)
        {
            ComPtr<IDXGIAdapter1> adapter;
            const auto result = factory->EnumAdapterByGpuPreference(index, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter));
            Require(result != DXGI_ERROR_NOT_FOUND, "No hardware DX12 device");
            Check(result, "Adapter enumeration failed");
            Check(adapter->GetDesc1(&adapter_desc), "Adapter description failed");
            if (adapter_desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) continue;
            if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) break;
        }
        ComPtr<ID3D12InfoQueue> info;
        if (debug_enabled)
        {
            Check(device.As(&info), "Debug message queue unavailable");
            info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, FALSE);
            info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, FALSE);
        }
        ComPtr<ID3D12CommandQueue> queue;
        ComPtr<ID3D12Fence> fence, gate;
        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        Check(device->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue)), "DIRECT queue creation failed");
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "Fence creation failed");
        Check(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate)), "Gate Fence creation failed");
        BenchmarkGpuQueries queries(device.Get(), queue.Get(), kCapacity);
        std::array<Slot, kCapacity> slots;
        for (auto &slot: slots)
        {
            Check(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&slot._allocator)), "Allocator creation failed");
            Check(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, slot._allocator.Get(), nullptr,
                                            IID_PPV_ARGS(&slot._command)), "Command list creation failed");
            Check(slot._command->Close(), "Initial list close failed");
            slot._readback = Buffer(device.Get(), D3D12_HEAP_TYPE_READBACK, sizeof(uint64_t));
        }
        auto upload = Buffer(device.Get(), D3D12_HEAP_TYPE_UPLOAD, uint64_t(warmup + samples) * sizeof(uint64_t));
        void *mapped = nullptr;
        const D3D12_RANGE no_read{0, 0};
        Check(upload->Map(0, &no_read, &mapped), "Marker upload map failed");
        for (uint64_t frame = 0; frame < warmup + samples; ++frame)
            static_cast<uint64_t *>(mapped)[frame] = kMarkerSalt ^ (uint64_t(seed) << 32) ^ frame;
        upload->Unmap(0, nullptr);
        std::vector<Row> rows(warmup + samples);
        const auto collect = [&](uint32_t slot_index)
        {
            auto &slot = slots[slot_index];
            if (!slot._pending) return;
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!queries.Ready(slot_index, fence.Get()))
            {
                Require(std::chrono::steady_clock::now() < deadline, "GPU query Fence timeout");
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            auto &row = rows[slot._frame];
            row._query = queries.Collect(slot_index, fence.Get());
            const D3D12_RANGE read{0, sizeof(uint64_t)}, no_write{0, 0};
            void *marker = nullptr;
            Check(slot._readback->Map(0, &read, &marker), "Marker readback map failed");
            std::memcpy(&row._marker, marker, sizeof(row._marker));
            slot._readback->Unmap(0, &no_write);
            Require(row._query._frame_id == slot._frame && row._marker == (kMarkerSalt ^ (uint64_t(seed) << 32) ^ slot._frame),
                    "GPU frame/query/marker mismatch");
            slot._pending = false;
        };
        std::mt19937 random(seed);
        uint64_t submitted = 0;
        Drain drain{queue.Get(), fence.Get(), gate.Get(), &submitted};
        uint64_t gate_value = 0, not_ready_rejections = 0;
        for (uint32_t frame = 0; frame < warmup + samples;)
        {
            const uint32_t depth = 1 + random() % kCapacity;
            for (uint32_t slot_index = 0; slot_index < kCapacity; ++slot_index) collect(slot_index);
            // The private gate guarantees actual queued/incomplete submissions at depths 1..8.
            // This deliberately perturbs scheduling: these durations validate identity, never performance.
            Check(queue->Wait(gate.Get(), ++gate_value), "Test queue gate failed");
            const uint32_t batch_end = (std::min)(frame + depth, warmup + samples);
            for (; frame < batch_end; ++frame)
            {
                const uint32_t slot_index = frame % kCapacity;
                collect(slot_index);
                auto &slot = slots[slot_index];
                const uint64_t delay_us = random() % 2001;
                std::this_thread::sleep_for(std::chrono::microseconds(delay_us));
                Check(slot._allocator->Reset(), "Allocator reset failed");
                Check(slot._command->Reset(slot._allocator.Get(), nullptr), "List reset failed");
                queries.Begin(slot._command.Get(), slot_index, frame);
                slot._command->CopyBufferRegion(slot._readback.Get(), 0, upload.Get(), uint64_t(frame) * sizeof(uint64_t), sizeof(uint64_t));
                queries.End(slot._command.Get(), slot_index);
                Check(slot._command->Close(), "List close failed");
                ID3D12CommandList *lists[] = {slot._command.Get()};
                queue->ExecuteCommandLists(1, lists);
                Check(queue->Signal(fence.Get(), ++submitted), "Submission Signal failed");
                queries.Submitted(slot_index, submitted, submitted);
                Require(!queries.Ready(slot_index, fence.Get()), "Gate failed to keep the Query incomplete");
                try { (void)queries.Collect(slot_index, fence.Get()); }
                catch (const std::runtime_error &) { ++not_ready_rejections; }
                slot._frame = frame;
                slot._fence = submitted;
                slot._pending = true;
                rows[frame]._depth = depth;
                rows[frame]._delay_us = delay_us;
            }
            Check(gate->Signal(gate_value), "Test queue gate release failed");
        }
        for (uint32_t slot_index = 0; slot_index < kCapacity; ++slot_index) collect(slot_index);
        Check(device->GetDeviceRemovedReason(), "GPU device removed");
        uint64_t errors = 0;
        std::ofstream messages(directory / "debug-messages.txt");
        if (info)
            for (uint64_t index = 0; index < info->GetNumStoredMessages(); ++index)
            {
                SIZE_T bytes = 0;
                Check(info->GetMessage(index, nullptr, &bytes), "Debug message size failed");
                std::vector<uint8_t> storage(bytes);
                auto *message = reinterpret_cast<D3D12_MESSAGE *>(storage.data());
                Check(info->GetMessage(index, message, &bytes), "Debug message retrieval failed");
                messages << message->ID << ',' << message->Severity << ',' << message->pDescription << '\n';
                if (message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++errors;
            }
        std::ofstream csv(directory / "gpu-queries.csv");
        csv << "frame_id,gpu_frame_id,stage,queue_type,pass_id,slot,query_pair,submit_id,fence_value,completed_value,readback_ready,"
               "frequency,start_tick,pass_start_tick,pass_end_tick,end_tick,marker,queue_depth_limit,cpu_delay_us,gpu_queue_elapsed_ms,gpu_pass_elapsed_ms\n";
        csv << std::setprecision(17);
        for (const auto &row: rows)
        {
            const auto &query = row._query;
            csv << query._frame_id << ',' << query._frame_id << ',' << (query._frame_id < warmup ? "warmup" : "sample") << ",direct,copy_marker,"
                << query._slot << ',' << query._query_pair << ',' << query._submit_id << ',' << query._fence_value << ',' << query._completed_value
                << ",1," << query._frequency;
            for (const auto tick: query._ticks) csv << ',' << tick;
            csv << ',' << row._marker << ',' << row._depth << ',' << row._delay_us << ','
                << double(query._ticks[3] - query._ticks[0]) * 1000 / double(query._frequency) << ','
                << double(query._ticks[2] - query._ticks[1]) * 1000 / double(query._frequency) << '\n';
        }
        std::ofstream(directory / "result.json") << "{\"status\":\"" << (errors ? "FAIL" : "PASS") << "\",\"warmup\":" << warmup
            << ",\"samples\":" << samples << ",\"seed\":" << seed << ",\"debug_layer\":" << (debug_enabled ? "true" : "false")
            << ",\"gbv\":" << (gbv ? "true" : "false") << ",\"errors\":" << errors << ",\"not_ready_rejections\":" << not_ready_rejections
            << ",\"device_removed_hr\":0,\"adapter_luid\":\"0x"
            << std::hex << std::setfill('0') << std::setw(8) << uint32_t(adapter_desc.AdapterLuid.HighPart) << std::setw(8)
            << adapter_desc.AdapterLuid.LowPart << "\",\"scope\":\"native DIRECT queue copy-marker identity validation; not Engine performance\"}\n";
        return errors ? 1 : 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        if (!directory.empty() && std::filesystem::exists(directory))
            std::ofstream(directory / "failure.txt") << error.what() << '\n';
        return 1;
    }
}
