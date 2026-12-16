#pragma once

#include "RHI/DX12/D3DContext.h"
#include "Render/GraphicsContext.h"
#include <Windows.h>
#include <psapi.h>
#include <Ext/rapidjson/inc/stringbuffer.h>
#include <Ext/rapidjson/inc/writer.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace Ailu::Tests::MemoryRepresentationDiagnostic
{
    constexpr u32 kResourceCount = 64u;
    constexpr u32 kTextureExtent = 2048u;
    constexpr u64 kResourceBytes = 2048ull * 2048ull * 4ull;
    constexpr u64 kRequestedBytes = kResourceBytes * kResourceCount;
    constexpr std::array<u64, 9u> kRegionUpperBounds = {
        64ull << 10u, 1ull << 20u, 16ull << 20u, 64ull << 20u, 128ull << 20u, 256ull << 20u, 512ull << 20u, 1ull << 30u, UINT64_MAX};
    using Clock = std::chrono::steady_clock;
    using Microsoft::WRL::ComPtr;

    inline void RequireDiagnostic(bool condition, const char *message)
    {
        if (!condition)
            throw std::runtime_error(message);
    }

    inline u64 ElapsedUs(const Clock::time_point &start)
    {
        return static_cast<u64>(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
    }

    struct RegionTotals
    {
        u64 _regions = 0u;
        u64 _bytes = 0u;
        void Add(u64 bytes)
        {
            ++_regions;
            _bytes += bytes;
        }
    };

    struct Sample
    {
        const char *_name = "";
        size_t _baseline_index = 0u;
        u64 _time_us = 0u;
        u64 _sampling_wall_us = 0u;
        u64 _preceding_operation_wall_us = 0u;
        u64 _private_usage = 0u;
        u64 _working_set = 0u;
        u64 _private_rw = 0u;
        u64 _private_rw_writecombine = 0u;
        u64 _resource_count = 0u;
        u64 _requested_live_bytes = 0u;
        u64 _allocation_requirements_live_bytes = 0u;
        u64 _scratch_live_bytes = 0u;
        std::map<DWORD, RegionTotals> _committed_by_type;
        std::map<DWORD, RegionTotals> _private_by_protect;
        std::array<RegionTotals, kRegionUpperBounds.size()> _private_region_size_histogram{};
        DxgiVideoMemoryStats _dxgi;
    };

    struct MappedResource
    {
        ComPtr<ID3D12Resource> _native;
        bool _mapped = false;
        void Unmap() noexcept
        {
            if (_mapped)
            {
                const D3D12_RANGE written{0u, static_cast<SIZE_T>(kResourceBytes)};
                _native->Unmap(0u, &written);
                _mapped = false;
            }
        }
        void Release() noexcept
        {
            Unmap();
            _native.Reset();
        }
        ~MappedResource() { Unmap(); }
    };

    // The caller retains this owner on exceptional GPU waits until its existing application shutdown has run.
    struct NativeOwners
    {
        std::array<MappedResource, kResourceCount> _resources;
        MappedResource _scratch;
        ComPtr<ID3D12CommandAllocator> _allocator;
        ComPtr<ID3D12GraphicsCommandList> _commands;
        ComPtr<ID3D12Fence> _fence;
        HANDLE _event = nullptr;
        bool _execution_started = false;
        bool _execution_completed = false;
        ~NativeOwners()
        {
            if (_event != nullptr)
                CloseHandle(_event);
        }
        void ReleaseResources() noexcept
        {
            for (auto &resource : _resources)
                resource.Release();
            _scratch.Release();
        }
    };

    struct Report
    {
        std::vector<Sample> _samples;
        D3D12_RESOURCE_ALLOCATION_INFO _texture_requirements{};
        D3D12_RESOURCE_ALLOCATION_INFO _upload_requirements{};
        D3D12_HEAP_PROPERTIES _default_heap{};
        D3D12_HEAP_PROPERTIES _upload_heap{};
        D3D12_HEAP_FLAGS _default_heap_flags = D3D12_HEAP_FLAG_NONE;
        D3D12_HEAP_FLAGS _upload_heap_flags = D3D12_HEAP_FLAG_NONE;
        u64 _scratch_bytes = 0u;
        u64 _scratch_allocation_bytes = 0u;
        u64 _fence_completed = 0u;
        u64 _page_bytes = 0u;
        u64 _upload_touch_writes = 0u;
        bool _complete = false;
        bool _exception_cleanup_completed = false;
        bool _emergency_owners_retained = false;
        std::string _failure;
    };

    inline Sample Capture(const char *name, size_t baseline_index, const Clock::time_point &start, u64 operation_wall_us,
                          u64 count, u64 requested_bytes, u64 allocation_bytes, u64 scratch_bytes)
    {
        const auto sampling_start = Clock::now();
        Sample sample;
        sample._name = name;
        sample._baseline_index = baseline_index;
        sample._time_us = ElapsedUs(start);
        sample._preceding_operation_wall_us = operation_wall_us;
        sample._resource_count = count;
        sample._requested_live_bytes = requested_bytes;
        sample._allocation_requirements_live_bytes = allocation_bytes;
        sample._scratch_live_bytes = scratch_bytes;
        PROCESS_MEMORY_COUNTERS_EX memory{};
        memory.cb = sizeof(memory);
        RequireDiagnostic(GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&memory), sizeof(memory)) != FALSE,
                          "MEMORY-REPRESENTATION PSAPI query failed");
        sample._private_usage = static_cast<u64>(memory.PrivateUsage);
        sample._working_set = static_cast<u64>(memory.WorkingSetSize);
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        auto address = reinterpret_cast<uintptr_t>(system.lpMinimumApplicationAddress);
        const auto maximum = reinterpret_cast<uintptr_t>(system.lpMaximumApplicationAddress);
        while (address <= maximum)
        {
            MEMORY_BASIC_INFORMATION region{};
            RequireDiagnostic(VirtualQueryEx(GetCurrentProcess(), reinterpret_cast<LPCVOID>(address), &region, sizeof(region)) == sizeof(region),
                              "MEMORY-REPRESENTATION VirtualQueryEx query failed");
            const auto bytes = static_cast<u64>(region.RegionSize);
            if (region.State == MEM_COMMIT)
            {
                sample._committed_by_type[region.Type].Add(bytes);
                if (region.Type == MEM_PRIVATE)
                {
                    sample._private_by_protect[region.Protect].Add(bytes);
                    if (region.Protect == PAGE_READWRITE)
                        sample._private_rw += bytes;
                    if (region.Protect == (PAGE_READWRITE | PAGE_WRITECOMBINE))
                        sample._private_rw_writecombine += bytes;
                    size_t bucket = 0u;
                    while (bytes > kRegionUpperBounds[bucket])
                        ++bucket;
                    sample._private_region_size_histogram[bucket].Add(bytes);
                }
            }
            const auto base = reinterpret_cast<uintptr_t>(region.BaseAddress);
            RequireDiagnostic(region.RegionSize != 0u && base <= UINTPTR_MAX - region.RegionSize && base + region.RegionSize > address,
                              "MEMORY-REPRESENTATION VirtualQueryEx made no forward progress");
            address = base + region.RegionSize;
        }
        sample._dxgi = Render::GraphicsContext::Get().QueryDxgiVideoMemoryStats();
        sample._sampling_wall_us = ElapsedUs(sampling_start);
        return sample;
    }

    inline void WriteReport(const std::filesystem::path &directory, const Report &report)
    {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        const auto number = [&](const char *key, u64 value) { writer.Key(key); writer.Uint64(value); };
        const auto flag = [&](const char *key, bool value) { writer.Key(key); writer.Bool(value); };
        const auto text = [&](const char *key, const char *value) { writer.Key(key); writer.String(value); };
        const auto delta = [&](const char *key, u64 value, u64 baseline)
        {
            writer.Key(key);
            writer.Int64(static_cast<i64>(value) - static_cast<i64>(baseline));
        };
        const auto heap = [&](const char *key, const D3D12_HEAP_PROPERTIES &properties, D3D12_HEAP_FLAGS flags)
        {
            writer.Key(key); writer.StartObject();
            number("type", properties.Type); number("cpu_page_property", properties.CPUPageProperty);
            number("memory_pool_preference", properties.MemoryPoolPreference);
            number("creation_node_mask", properties.CreationNodeMask); number("visible_node_mask", properties.VisibleNodeMask); number("flags", flags);
            writer.EndObject();
        };
        writer.StartObject();
        text("status", "DIAGNOSTIC_ONLY");
        flag("native_sequence_complete", report._complete);
        flag("exception_cleanup_completed", report._exception_cleanup_completed);
        flag("emergency_owners_retained_for_application_shutdown", report._emergency_owners_retained);
        text("failure", report._failure.c_str());
        text("scope", "Single-process native committed DEFAULT flags-NONE sampled-texture shape versus separate UPLOAD buffers. "
                      "No owner attribution or full-prefix reclamation proof.");
        text("accounting", "PSAPI, VirtualQuery region metadata, requested bytes, native requirements and DXGI are separate domains; "
                           "never add them. Protect is not ownership.");
        text("baseline", "Initialized RhiValidation application resources, command allocator/list/fence/event and ordinary driver state are already present. "
                         "Metadata sampling is not atomic.");
        text("initialization", "One 16MiB mapped UPLOAD scratch is filled directly and copied to every DEFAULT texture, then fence-completed, "
                               "reset out of the command list and released before DEFAULT steady-state sampling.");
        text("limitations", "No long-lived CPU pixels; no forced OS trim. Release samples show observations, without requiring exact return to baseline. "
                             "This is not a rendering/performance or byte-to-private proportionality assertion.");
        number("process_id", GetCurrentProcessId()); number("resource_count_per_arm", kResourceCount); number("requested_bytes_per_arm", kRequestedBytes);
        number("texture_width", kTextureExtent); number("texture_height", kTextureExtent); number("texture_mip_count", 1u);
        number("texture_format_dxgi", DXGI_FORMAT_R8G8B8A8_UNORM); number("texture_resource_flags", D3D12_RESOURCE_FLAG_NONE);
        text("allocation_path", "Direct CreateCommittedResource outside the managed placed allocator; both arms are released before the next arm begins.");
        number("texture_allocation_bytes_each", report._texture_requirements.SizeInBytes); number("texture_alignment", report._texture_requirements.Alignment);
        number("upload_allocation_bytes_each", report._upload_requirements.SizeInBytes); number("upload_alignment", report._upload_requirements.Alignment);
        number("default_scratch_requested_bytes", report._scratch_bytes); number("default_scratch_allocation_bytes", report._scratch_allocation_bytes);
        number("actual_gpu_completed_fence", report._fence_completed); number("system_page_bytes", report._page_bytes);
        number("upload_byte_store_count", report._upload_touch_writes);
        heap("default_heap_properties", report._default_heap, report._default_heap_flags);
        heap("upload_heap_properties", report._upload_heap, report._upload_heap_flags);
        writer.Key("stages"); writer.StartArray();
        for (const auto &sample : report._samples)
        {
            const auto &baseline = report._samples.at(sample._baseline_index);
            writer.StartObject();
            text("name", sample._name); text("delta_baseline", baseline._name); number("sample_start_us", sample._time_us);
            number("sampling_wall_us", sample._sampling_wall_us); number("preceding_operation_wall_us", sample._preceding_operation_wall_us);
            number("psapi_private_usage_bytes", sample._private_usage); number("psapi_working_set_bytes", sample._working_set);
            delta("psapi_private_usage_delta_bytes", sample._private_usage, baseline._private_usage);
            delta("psapi_working_set_delta_bytes", sample._working_set, baseline._working_set);
            number("vq_private_rw_0x4_bytes", sample._private_rw); number("vq_private_rw_wc_0x404_bytes", sample._private_rw_writecombine);
            delta("vq_private_rw_0x4_delta_bytes", sample._private_rw, baseline._private_rw);
            delta("vq_private_rw_wc_0x404_delta_bytes", sample._private_rw_writecombine, baseline._private_rw_writecombine);
            number("owned_native_resource_count", sample._resource_count); number("requested_live_bytes", sample._requested_live_bytes);
            number("allocation_requirements_live_bytes", sample._allocation_requirements_live_bytes); number("scratch_live_bytes", sample._scratch_live_bytes);
            const auto regions = [&](const char *key, const auto &totals)
            {
                writer.Key(key); writer.StartArray();
                for (const auto &[identity, total] : totals)
                {
                    writer.StartObject(); number("value", identity); number("region_count", total._regions); number("bytes", total._bytes); writer.EndObject();
                }
                writer.EndArray();
            };
            regions("vq_committed_by_type", sample._committed_by_type);
            regions("vq_private_by_exact_protect", sample._private_by_protect);
            writer.Key("vq_private_region_size_histogram"); writer.StartArray();
            for (size_t index = 0u; index < kRegionUpperBounds.size(); ++index)
            {
                writer.StartObject(); number("exclusive_lower_bytes", index == 0u ? 0u : kRegionUpperBounds[index - 1u]);
                number("inclusive_upper_bytes", kRegionUpperBounds[index]); number("region_count", sample._private_region_size_histogram[index]._regions);
                number("bytes", sample._private_region_size_histogram[index]._bytes); writer.EndObject();
            }
            writer.EndArray();
            writer.Key("dxgi"); writer.StartObject(); flag("available", sample._dxgi._available);
            text("unavailable_reason", sample._dxgi._unavailable_reason.c_str()); text("adapter", sample._dxgi._adapter_name.c_str());
            number("local_usage_bytes", sample._dxgi._local_current_usage_bytes); number("local_budget_bytes", sample._dxgi._local_budget_bytes);
            number("non_local_usage_bytes", sample._dxgi._non_local_current_usage_bytes);
            number("non_local_budget_bytes", sample._dxgi._non_local_budget_bytes);
            if (sample._dxgi._available && baseline._dxgi._available)
            {
                delta("local_usage_delta_bytes", sample._dxgi._local_current_usage_bytes, baseline._dxgi._local_current_usage_bytes);
                delta("non_local_usage_delta_bytes", sample._dxgi._non_local_current_usage_bytes, baseline._dxgi._non_local_current_usage_bytes);
            }
            writer.EndObject(); writer.EndObject();
        }
        writer.EndArray(); writer.EndObject();
        std::ofstream output(directory / "memory-representation.json", std::ios::binary | std::ios::trunc);
        output.write(buffer.GetString(), static_cast<std::streamsize>(buffer.GetSize()));
        output.flush();
        RequireDiagnostic(output.good(), "MEMORY-REPRESENTATION report write failed");
    }

    inline void Run(const std::filesystem::path &directory, std::shared_ptr<void> &failure_lease)
    {
#if defined(_DEBUG)
        auto &base_context = Render::GraphicsContext::Get();
        auto &context = static_cast<RHI::DX12::D3DContext &>(base_context);
        auto *device = context.GetDevice();
        auto owners = std::make_shared<NativeOwners>();
        failure_lease = owners;
        Report report;
        report._samples.reserve(9u);
        const auto started = Clock::now();
        const auto collect = [&]
        {
            base_context.WaitForGpu();
            context.CollectDeferredGpuResources();
            context.CollectRetiredResourceStates();
        };
        const auto sample = [&](const char *name, size_t baseline, const Clock::time_point &operation, u64 count, u64 allocation_bytes)
        {
            report._samples.push_back(Capture(name, baseline, started, ElapsedUs(operation), count, count * kResourceBytes, allocation_bytes, 0u));
            WriteReport(directory, report);
        };
        try
        {
            collect();
            RequireDiagnostic(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&owners->_allocator))),
                              "MEMORY-REPRESENTATION command allocator creation failed");
            RequireDiagnostic(SUCCEEDED(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, owners->_allocator.Get(), nullptr,
                                                                  IID_PPV_ARGS(&owners->_commands))), "MEMORY-REPRESENTATION command list creation failed");
            RequireDiagnostic(SUCCEEDED(owners->_commands->Close()), "MEMORY-REPRESENTATION initial command list close failed");
            RequireDiagnostic(SUCCEEDED(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&owners->_fence))),
                              "MEMORY-REPRESENTATION fence creation failed");
            owners->_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            RequireDiagnostic(owners->_event != nullptr, "MEMORY-REPRESENTATION fence event creation failed");
            SYSTEM_INFO system{};
            GetSystemInfo(&system);
            report._page_bytes = system.dwPageSize;
            RequireDiagnostic(report._page_bytes != 0u, "MEMORY-REPRESENTATION invalid system page size");
            D3D12_RESOURCE_DESC texture{};
            texture.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            texture.Width = texture.Height = kTextureExtent;
            texture.DepthOrArraySize = texture.MipLevels = 1u;
            texture.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            texture.SampleDesc.Count = 1u;
            texture.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            texture.Flags = D3D12_RESOURCE_FLAG_NONE;
            report._texture_requirements = device->GetResourceAllocationInfo(0u, 1u, &texture);
            RequireDiagnostic(report._texture_requirements.SizeInBytes != UINT64_MAX, "MEMORY-REPRESENTATION texture requirements unavailable");
            D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
            device->GetCopyableFootprints(&texture, 0u, 1u, 0u, &footprint, nullptr, nullptr, &report._scratch_bytes);
            RequireDiagnostic(report._scratch_bytes == kResourceBytes, "MEMORY-REPRESENTATION unexpected 2K RGBA8 upload footprint");
            D3D12_RESOURCE_DESC upload{};
            upload.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            upload.Width = kResourceBytes;
            upload.Height = upload.DepthOrArraySize = upload.MipLevels = upload.SampleDesc.Count = 1u;
            upload.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            report._upload_requirements = device->GetResourceAllocationInfo(0u, 1u, &upload);
            RequireDiagnostic(report._upload_requirements.SizeInBytes != UINT64_MAX, "MEMORY-REPRESENTATION upload requirements unavailable");
            report._scratch_allocation_bytes = report._upload_requirements.SizeInBytes;
            D3D12_HEAP_PROPERTIES default_heap{};
            default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            default_heap.CreationNodeMask = default_heap.VisibleNodeMask = 1u;
            D3D12_HEAP_PROPERTIES upload_heap = default_heap;
            upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
            auto operation = Clock::now();
            sample("default_baseline", 0u, operation, 0u, 0u);
            operation = Clock::now();
            for (auto &resource : owners->_resources)
            {
                RequireDiagnostic(SUCCEEDED(device->CreateCommittedResource(&default_heap, D3D12_HEAP_FLAG_NONE, &texture,
                    D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&resource._native))), "MEMORY-REPRESENTATION DEFAULT texture allocation failed");
            }
            RequireDiagnostic(SUCCEEDED(owners->_resources[0u]._native->GetHeapProperties(&report._default_heap, &report._default_heap_flags)),
                              "MEMORY-REPRESENTATION DEFAULT heap properties unavailable");
            sample("default_allocated_before_gpu_use", 0u, operation, kResourceCount, kResourceCount * report._texture_requirements.SizeInBytes);
            operation = Clock::now();
            RequireDiagnostic(SUCCEEDED(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &upload, D3D12_RESOURCE_STATE_GENERIC_READ,
                nullptr, IID_PPV_ARGS(&owners->_scratch._native))), "MEMORY-REPRESENTATION bounded initialization scratch allocation failed");
            const D3D12_RANGE no_read{0u, 0u};
            void *pixels = nullptr;
            RequireDiagnostic(SUCCEEDED(owners->_scratch._native->Map(0u, &no_read, &pixels)), "MEMORY-REPRESENTATION scratch Map failed");
            owners->_scratch._mapped = true;
            RequireDiagnostic(pixels != nullptr, "MEMORY-REPRESENTATION scratch Map returned no writable address");
            std::memset(pixels, 0x5a, static_cast<size_t>(report._scratch_bytes));
            owners->_scratch.Unmap();
            RequireDiagnostic(SUCCEEDED(owners->_allocator->Reset()) && SUCCEEDED(owners->_commands->Reset(owners->_allocator.Get(), nullptr)),
                              "MEMORY-REPRESENTATION command recording reset failed");
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = owners->_scratch._native.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = footprint;
            for (auto &resource : owners->_resources)
            {
                D3D12_TEXTURE_COPY_LOCATION destination{};
                destination.pResource = resource._native.Get();
                destination.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                owners->_commands->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
                D3D12_RESOURCE_BARRIER barrier{};
                barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
                barrier.Transition.pResource = resource._native.Get();
                barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
                barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
                barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_COMMON;
                owners->_commands->ResourceBarrier(1u, &barrier);
            }
            RequireDiagnostic(SUCCEEDED(owners->_commands->Close()), "MEMORY-REPRESENTATION initialized texture list close failed");
            ID3D12CommandList *lists[]{owners->_commands.Get()};
            owners->_execution_started = true;
            context.GetValidationQueue()->ExecuteCommandLists(1u, lists);
            RequireDiagnostic(SUCCEEDED(context.GetValidationQueue()->Signal(owners->_fence.Get(), 1u)), "MEMORY-REPRESENTATION queue Signal failed");
            RequireDiagnostic(SUCCEEDED(owners->_fence->SetEventOnCompletion(1u, owners->_event)), "MEMORY-REPRESENTATION fence event setup failed");
            RequireDiagnostic(WaitForSingleObject(owners->_event, 30000u) == WAIT_OBJECT_0, "MEMORY-REPRESENTATION GPU copy fence timed out");
            report._fence_completed = owners->_fence->GetCompletedValue();
            RequireDiagnostic(report._fence_completed == 1u && SUCCEEDED(device->GetDeviceRemovedReason()),
                              "MEMORY-REPRESENTATION GPU copy did not complete on a healthy device");
            owners->_execution_completed = true;
            RequireDiagnostic(SUCCEEDED(owners->_allocator->Reset()) && SUCCEEDED(owners->_commands->Reset(owners->_allocator.Get(), nullptr))
                && SUCCEEDED(owners->_commands->Close()), "MEMORY-REPRESENTATION completed command retention reset failed");
            owners->_scratch.Release();
            collect();
            sample("default_gpu_complete_scratch_released", 0u, operation, kResourceCount, kResourceCount * report._texture_requirements.SizeInBytes);
            operation = Clock::now();
            owners->ReleaseResources();
            collect();
            sample("default_released_collected", 0u, operation, 0u, 0u);
            operation = Clock::now();
            const size_t upload_baseline = report._samples.size();
            sample("upload_baseline_default_absent", upload_baseline, operation, 0u, 0u);
            operation = Clock::now();
            for (auto &resource : owners->_resources)
            {
                RequireDiagnostic(SUCCEEDED(device->CreateCommittedResource(&upload_heap, D3D12_HEAP_FLAG_NONE, &upload,
                    D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&resource._native))), "MEMORY-REPRESENTATION UPLOAD buffer allocation failed");
            }
            RequireDiagnostic(SUCCEEDED(owners->_resources[0u]._native->GetHeapProperties(&report._upload_heap, &report._upload_heap_flags)),
                              "MEMORY-REPRESENTATION UPLOAD heap properties unavailable");
            sample("upload_allocated_unmapped", upload_baseline, operation, kResourceCount, kResourceCount * report._upload_requirements.SizeInBytes);
            operation = Clock::now();
            for (auto &resource : owners->_resources)
            {
                void *mapping = nullptr;
                RequireDiagnostic(SUCCEEDED(resource._native->Map(0u, &no_read, &mapping)), "MEMORY-REPRESENTATION UPLOAD Map failed");
                resource._mapped = true;
                RequireDiagnostic(mapping != nullptr, "MEMORY-REPRESENTATION UPLOAD Map returned no writable address");
                auto *bytes = static_cast<volatile u8 *>(mapping);
                for (u64 offset = 0u; offset < kResourceBytes; offset += report._page_bytes)
                {
                    bytes[offset] = 0x5au;
                    ++report._upload_touch_writes;
                }
                bytes[kResourceBytes - 1u] = 0xa5u;
                ++report._upload_touch_writes;
            }
            sample("upload_mapped_each_system_page_written", upload_baseline, operation, kResourceCount,
                   kResourceCount * report._upload_requirements.SizeInBytes);
            operation = Clock::now();
            for (auto &resource : owners->_resources)
                resource.Unmap();
            sample("upload_unmapped_owner_retained", upload_baseline, operation, kResourceCount, kResourceCount * report._upload_requirements.SizeInBytes);
            operation = Clock::now();
            owners->ReleaseResources();
            collect();
            sample("upload_released_collected", upload_baseline, operation, 0u, 0u);
            report._complete = true;
            failure_lease.reset();
            WriteReport(directory, report);
        }
        catch (const std::exception &error)
        {
            report._failure = error.what();
            try
            {
                if (owners->_execution_started && !owners->_execution_completed)
                    base_context.WaitForGpu();
                owners->ReleaseResources();
                failure_lease.reset();
                report._exception_cleanup_completed = true;
            }
            catch (...)
            {
                report._emergency_owners_retained = true;
            }
            try { WriteReport(directory, report); }
            catch (...) {}
            throw;
        }
#else
        throw std::runtime_error("MEMORY-REPRESENTATION requires a Debug build");
#endif
    }
}
