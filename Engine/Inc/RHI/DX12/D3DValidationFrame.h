#pragma once
#if defined(_DEBUG)
#include "Framework/Common/Application.h"
#include "RHI/DX12/D3DCommandBuffer.h"
#include "RHI/DX12/D3DContext.h"
#include "Render/GfxCommand.h"
#include <chrono>
#include <cstring>
#include <d3d12sdklayers.h>
#include <dxgi1_4.h>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <psapi.h>
#include <stdexcept>

namespace Ailu::RHI::DX12
{
    // Opt-in tooling owner. CPU frame scope excludes this probe's timestamp submission, snapshots and readback wait.
    // GPU scope is queue elapsed time across the frame, including idle gaps; it is not a sum of GPU busy samples.
    class D3DValidationFrame final
    {
    public:
        explicit D3DValidationFrame(const std::filesystem::path &path, bool statistics_enabled = true)
            : _context(Render::GraphicsContext::Get()), _native(static_cast<D3DContext &>(_context)), _statistics_enabled(statistics_enabled)
        {
            Check(!Application::Get()._is_multi_thread_rendering.load(), "Validation frame probe requires serialized frame recording");
            auto *device = _native.GetDevice();
            _descriptors = _native.ValidationDescriptorAllocator();
            D3D12_QUERY_HEAP_DESC query_desc{};
            query_desc.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
            query_desc.Count = 2u;
            Check(SUCCEEDED(device->CreateQueryHeap(&query_desc, IID_PPV_ARGS(&_queries))), "Timestamp query heap creation failed");
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_READBACK;
            D3D12_RESOURCE_DESC buffer{};
            buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            buffer.Width = 16u;
            buffer.Height = buffer.DepthOrArraySize = buffer.MipLevels = 1u;
            buffer.SampleDesc.Count = 1u;
            buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            Check(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                            IID_PPV_ARGS(&_readback))),
                  "Timestamp readback creation failed");
            Check(SUCCEEDED(_native.GetValidationQueue()->GetTimestampFrequency(&_frequency)) && _frequency > 0u, "GPU timestamp frequency unavailable");
            Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
            Check(SUCCEEDED(CreateDXGIFactory2(0u, IID_PPV_ARGS(&factory))), "DXGI factory creation failed");
            Check(SUCCEEDED(factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&_adapter))), "Budget adapter lookup failed");
            _csv.open(path);
            Check(_csv.good(), "Metrics CSV open failed");
            _csv << std::setprecision(9)
                 << "frame,warmup,statistics_enabled,cpu_frame_ms,gpu_queue_frame_ms,cpu_rg_record_ms,draws,dispatches,"
                    "pso_lookups,pso_hits,pso_misses,scene_draws,submits,lists,touches,submit_cpu_ms,queue_resolve_cpu_ms,transition_barriers,uav_barriers,"
                    "aliasing_"
                    "barriers,"
                    "queue_entries,queue_peak,ring_allocations,descriptor_copies,descriptor_hits,ring_wraps,descriptor_cpu_ms,srv_active,uav_active,"
                    "working_set_bytes,process_peak_working_set_bytes,private_commit_bytes,gpu_usage_bytes,gpu_budget_bytes,submitted,completed,validation_"
                    "errors,native_record_cpu_ms,pso_compiles_total,pso_compile_failures_total,native_library_hits_total,native_library_misses_total,"
                    "ring_used,ring_peak,reservations_active,reservations_submitted_total,reservations_retired_total,recordings_canceled_total,"
                    "ring_overflow,srv_pending,uav_pending,bindless_pending_peak,recording_owners,"
                    "unique_state_touches,new_state_entries,retired_states_total,pending_state_retires,"
                    "packet_acquires,packet_constructs,packet_destructs,packet_live,packet_peak_live,packet_capacity\n";
            Check(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&_info))), "D3D12 validation callback unavailable");
            Check(SUCCEEDED(_info->RegisterMessageCallback(
                          [](D3D12_MESSAGE_CATEGORY, D3D12_MESSAGE_SEVERITY severity, D3D12_MESSAGE_ID, LPCSTR, void *owner)
                          {
                              if (severity <= D3D12_MESSAGE_SEVERITY_ERROR) ++static_cast<D3DValidationFrame *>(owner)->_errors;
                          },
                          D3D12_MESSAGE_CALLBACK_FLAG_NONE, this, &_callback_cookie)),
                  "D3D12 validation callback registration failed");
            _native.EnableValidationStatistics(statistics_enabled);
            _descriptors->EnableValidationStatistics(statistics_enabled);
        }
        ~D3DValidationFrame()
        {
            _info->UnregisterMessageCallback(_callback_cookie);
            _native.EnableValidationStatistics(false);
            _descriptors->EnableValidationStatistics(false);
        }
        void Begin(u32 frame, bool warmup)
        {
            Check(!_open, "Nested validation frame");
            _frame = frame;
            _warmup = warmup;
            auto commands = Render::RHICommandBufferPool::Get("Validation timestamp begin");
            static_cast<D3DCommandBuffer *>(commands.get())->NativeCmdList()->EndQuery(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0u);
            _context.ExecuteRHICommandBuffers({commands.get()});
            Render::RHICommandBufferPool::Release(commands);
            _before = _native.ReadValidationStatistics();
            _descriptor_before = _descriptors->ReadValidationStatistics();
            _packet_before = Render::CaptureCommandPoolStatistics();
            _cpu_begin = std::chrono::steady_clock::now();
            _open = true;
        }
        void End()
        {
            Check(_open, "Missing validation frame begin");
            const double cpu_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - _cpu_begin).count();
            const auto after = _native.ReadValidationStatistics();
            const auto descriptors = _descriptors->ReadValidationStatistics();
            const auto rendering = Render::RenderingStates::DisplayData();
            auto commands = Render::RHICommandBufferPool::Get("Validation timestamp end");
            auto *native = static_cast<D3DCommandBuffer *>(commands.get())->NativeCmdList();
            native->EndQuery(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1u);
            native->ResolveQueryData(_queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0u, 2u, _readback.Get(), 0u);
            const u64 submitted = _context.ExecuteRHICommandBuffers({commands.get()});
            _context.WaitForFence(submitted);
            Render::RHICommandBufferPool::Release(commands);
            const D3D12_RANGE range{0u, 16u}, no_write{0u, 0u};
            void *mapped = nullptr;
            Check(SUCCEEDED(_readback->Map(0u, &range, &mapped)), "Timestamp readback map failed");
            u64 timestamps[2]{};
            std::memcpy(timestamps, mapped, sizeof(timestamps));
            _readback->Unmap(0u, &no_write);
            Check(timestamps[1] >= timestamps[0], "GPU timestamp order mismatch");
            const double gpu_ms = double(timestamps[1] - timestamps[0]) * 1000.0 / double(_frequency);
            PROCESS_MEMORY_COUNTERS_EX memory{};
            memory.cb = sizeof(memory);
            Check(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory)) != FALSE,
                  "Process memory query failed");
            DXGI_QUERY_VIDEO_MEMORY_INFO gpu_memory{};
            Check(SUCCEEDED(_adapter->QueryVideoMemoryInfo(0u, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &gpu_memory)), "GPU budget query failed");
            _csv << _frame << ',' << _warmup << ',' << _statistics_enabled << ',' << cpu_ms << ',' << gpu_ms << ',' << rendering.CpuRenderRecordingTimeMs << ','
                 << rendering.DrawCall << ',' << rendering.DispatchCall << ',' << rendering.PsoLookupCount << ',' << rendering.PsoCacheHitCount << ','
                 << rendering.PsoCacheMissCount << ',';
            _csv << rendering.SceneDrawCount << ',';
            if (_statistics_enabled)
                _csv << after._submits - _before._submits << ',' << after._submitted_lists - _before._submitted_lists << ','
                     << after._resource_list_touches - _before._resource_list_touches << ',' << after._submit_cpu_ms - _before._submit_cpu_ms << ','
                     << after._resolve_cpu_ms - _before._resolve_cpu_ms << ',' << after._transition_count - _before._transition_count << ','
                     << after._uav_count - _before._uav_count << ',' << after._aliasing_count - _before._aliasing_count << ',' << after._state_entries << ','
                     << after._peak_state_entries << ',' << descriptors._ring_allocations - _descriptor_before._ring_allocations << ','
                     << descriptors._descriptor_copies - _descriptor_before._descriptor_copies << ','
                     << descriptors._cache_hits - _descriptor_before._cache_hits << ',' << descriptors._ring_wraps - _descriptor_before._ring_wraps << ','
                     << descriptors._copy_cpu_ms - _descriptor_before._copy_cpu_ms << ',' << descriptors._srv_active << ',' << descriptors._uav_active << ',';
            else
                _csv << ",,,,,,,,,,,,,,,,,";// Unavailable statistics remain empty, never fabricated as zero.
            const auto compiler = _native.GetPsoCompiler().GetStats();
            const auto *library = _native.GetPipelineCache();
            const auto library_stats = library != nullptr ? library->GetStats() : D3DPipelineCache::Stats{};
            _csv << memory.WorkingSetSize << ',' << memory.PeakWorkingSetSize << ',' << memory.PrivateUsage << ',' << gpu_memory.CurrentUsage << ','
                 << gpu_memory.Budget << ',' << submitted << ',' << _context.GetFenceValueGPU() << ',' << _errors.load() << ','
                 << rendering.CommandRecordingTimeMs << ',' << compiler._completed << ',' << compiler._failed << ',' << library_stats._load_hit << ','
                 << library_stats._load_miss;
            if (_statistics_enabled)
                _csv << ',' << descriptors._ring_used << ',' << descriptors._ring_peak << ',' << descriptors._reservations_active << ','
                     << descriptors._reservations_submitted << ',' << descriptors._reservations_retired << ',' << descriptors._recordings_canceled << ','
                     << descriptors._ring_overflow << ',' << descriptors._srv_pending << ',' << descriptors._uav_pending << ','
                     << descriptors._bindless_pending_peak << ',' << descriptors._recording_owners;
            else
                _csv << ",,,,,,,,,,,";
            if (_statistics_enabled)
                _csv << ',' << after._touched_states - _before._touched_states << ',' << after._new_state_entries - _before._new_state_entries
                     << ',' << after._retired_state_count << ',' << after._pending_retire_count;
            else
                _csv << ",,,,";
            const auto packets = Render::CaptureCommandPoolStatistics();
            _csv << ',' << packets._acquire_count - _packet_before._acquire_count << ',' << packets._construct_count - _packet_before._construct_count
                 << ',' << packets._destruct_count - _packet_before._destruct_count << ',' << packets._live_count << ',' << packets._peak_live_count
                 << ',' << packets._payload_capacity;
            _csv << '\n' << std::flush;
            _open = false;
        }

        u32 ErrorCount() const { return _errors.load(); }

    private:
        static void Check(bool condition, const char *message)
        {
            if (!condition) throw std::runtime_error(message);
        }
        Render::GraphicsContext &_context;
        D3DContext &_native;
        GPUVisibleDescriptorAllocator *_descriptors = nullptr;
        Microsoft::WRL::ComPtr<ID3D12QueryHeap> _queries;
        Microsoft::WRL::ComPtr<ID3D12Resource> _readback;
        Microsoft::WRL::ComPtr<IDXGIAdapter3> _adapter;
        Microsoft::WRL::ComPtr<ID3D12InfoQueue1> _info;
        DWORD _callback_cookie = 0u;
        std::atomic<u32> _errors{0u};
        D3DContext::ValidationStatistics _before;
        GPUVisibleDescriptorAllocator::ValidationStatistics _descriptor_before;
        Render::CommandPoolStatistics _packet_before;
        std::chrono::steady_clock::time_point _cpu_begin;
        std::ofstream _csv;
        u64 _frequency = 0u;
        u32 _frame = 0u;
        bool _statistics_enabled = true, _open = false, _warmup = false;
    };
}// namespace Ailu::RHI::DX12
#endif
