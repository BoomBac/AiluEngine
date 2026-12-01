#pragma once

#include "RhiGpuHeapValidation.h"
#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/D3DTextureFactory.h"
#include "Framework/Common/MemoryDebugService.h"
#include <chrono>
#include <thread>
#include <set>

namespace Ailu::Tests::GpuHeapTelemetryValidation
{
#if defined(_DEBUG)
    using namespace GpuHeapValidation;
    using Clock = std::chrono::steady_clock;
    inline double Milliseconds(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

    inline u64 CheckSnapshot(const GpuMemorySnapshot &snapshot)
    {
        RequireHeap(snapshot._available, "STAT allocator ledger unavailable");
        u64 checks = 1u;
        for (const auto &c : snapshot._classes)
        {
            RequireHeap(c._reserved_bytes == c._live_bytes + c._retiring_bytes + c._free_bytes &&
                c._empty_heap_count <= c._heap_count && c._creating_bytes <= c._live_bytes &&
                c._creating_allocation_count <= c._live_allocation_count && c._largest_free_range <= c._free_bytes,
                "STAT consistent class conservation failed");
            ++checks;
        }
        if (!snapshot._details_included) return checks;
        std::set<u64> ids;
        for (const auto &heap : snapshot._heaps)
        {
            std::vector<GpuMemoryRangeInfo> ranges = heap._free_ranges;
            u64 live = 0u, retired = 0u, free = 0u, largest = 0u;
            for (const auto &range : heap._free_ranges) { free += range._size; largest = std::max(largest, range._size); }
            for (const auto &a : snapshot._allocations)
            {
                if (!a._placed || a._heap_id != heap._heap_id) continue;
                RequireHeap(a._heap_capacity == heap._capacity && a._allocation_size > 0u && a._alignment > 0u &&
                    a._heap_offset % a._alignment == 0u, "STAT native allocation requirements mismatch");
                ranges.push_back({a._heap_offset, a._allocation_size});
                (a._retiring ? retired : live) += a._allocation_size;
            }
            std::sort(ranges.begin(), ranges.end(), [](const auto &a, const auto &b) { return a._offset < b._offset; });
            u64 cursor = 0u;
            // Quiescent detailed fixtures must cover every byte with a disjoint native/free range.
            for (const auto &range : ranges)
            {
                RequireHeap(range._size > 0u && range._offset == cursor && range._size <= heap._capacity - cursor,
                    "STAT heap layout overlap, hole or overflow");
                cursor += range._size;
                ++checks;
            }
            RequireHeap(cursor == heap._capacity && live == heap._live_bytes && retired == heap._retiring_bytes &&
                free == heap._free_bytes && largest == heap._largest_free_range && heap._free_range_count == heap._free_ranges.size(),
                "STAT independently summed heap layout mismatch");
            RequireHeap(heap._fragmentation.has_value() == (free != 0u), "STAT fragmentation availability mismatch");
            ++checks;
        }
        for (const auto &a : snapshot._allocations)
        {
            RequireHeap(a._managed && a._allocation_id != 0u && ids.insert(a._allocation_id).second,
                "STAT duplicated allocation identity");
            ++checks;
        }
        return checks;
    }

    inline void DumpSnapshot(const GpuMemorySnapshot &snapshot, const std::filesystem::path &directory, const char *name)
    {
        std::ofstream heaps(directory / (std::string(name) + "-heaps.csv"));
        heaps << "heap_id,class,capacity,live,retiring,free,creating,largest,free_range_count,fragmentation\n";
        for (const auto &h : snapshot._heaps)
        {
            heaps << h._heap_id << ',' << h._heap_class << ',' << h._capacity << ',' << h._live_bytes << ',' << h._retiring_bytes << ','
                << h._free_bytes << ',' << h._creating_bytes << ',' << h._largest_free_range << ',' << h._free_range_count << ',';
            if (h._fragmentation) heaps << *h._fragmentation;
            heaps << '\n';
        }
        std::ofstream ranges(directory / (std::string(name) + "-ranges.csv"));
        ranges << "heap_id,allocation_id,kind,offset,size,retiring,retire_fence\n";
        for (const auto &h : snapshot._heaps)
            for (const auto &r : h._free_ranges) ranges << h._heap_id << ",0,free," << r._offset << ',' << r._size << ",0,\n";
        for (const auto &a : snapshot._allocations)
        {
            ranges << a._heap_id << ',' << a._allocation_id << ',' << (a._placed ? "placed" : "committed") << ',' << a._heap_offset << ','
                << a._allocation_size << ',' << a._retiring << ',';
            if (a._retire_fence) ranges << *a._retire_fence;
            ranges << '\n';
        }
    }

    inline void RunTelemetry(u32 seed, const std::filesystem::path &directory)
    {
        auto &graphics = Render::GraphicsContext::Get();
        auto &context = static_cast<D3DContext &>(graphics);
        auto *device = context.GetDevice();
        auto *queue = context.GetValidationQueue();
        graphics.EndFrame();
        graphics.WaitForGpu();
        D3DGpuMemoryAllocatorConfig config;
        config._heap_size = 4u * 1024u * 1024u;
        config._large_resource_threshold = config._heap_size;
        D3DGpuMemoryAllocator allocator(device, config);
        AllocatorShutdownGuard guard(allocator, graphics);
        const auto desc = BuildBufferDesc(device, 65536u);
        std::vector<D3DGpuResourceResult> resources;
        for (u32 i = 0u; i < 20u; ++i) resources.push_back(Create(allocator, desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON));
        auto snapshot = allocator.CaptureSnapshot(true);
        u64 checks = CheckSnapshot(snapshot);
        RequireHeap(snapshot._classes[0]._heap_count == 1u && snapshot._classes[0]._live_bytes == 20u * 65536u &&
            snapshot._allocations.size() == 20u, "STAT-01 known allocation sequence mismatch");
        DumpSnapshot(snapshot, directory, "known");
        ComPtr<ID3D12Resource> held = resources[0]._resource;
        resources[0]._resource.Reset();
        RequireHeap(allocator.CaptureSnapshot()._classes[0]._live_allocation_count == 20u, "STAT-02 raw COM owner not held/live");
        held.Reset();
        resources[2]._resource.Reset();
        resources[4]._resource.Reset();
        snapshot = allocator.CaptureSnapshot(true);
        checks += CheckSnapshot(snapshot);
        RequireHeap(snapshot._classes[0]._retiring_allocation_count == 3u && snapshot._classes[0]._free_bytes == config._heap_size - 20u * 65536u,
            "STAT native destruction events became free before collection");
        for (const auto &a : snapshot._allocations) if (a._retiring) RequireHeap(!a._retire_fence, "STAT fabricated unobserved fence");
        DumpSnapshot(snapshot, directory, "notified");
        allocator.Collect(0u, 0u);
        snapshot = allocator.CaptureSnapshot(true);
        checks += CheckSnapshot(snapshot);
        RequireHeap(snapshot._classes[0]._free_range_count == 4u, "STAT fragmented free range count mismatch");
        DumpSnapshot(snapshot, directory, "fragmented");
        auto committed = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, 65536u);
        RequireHeap(FAILED(allocator.TagCommittedResource(committed.Get(), EGpuFallbackReason::kUpload, 1u, 1u)),
            "STAT committed ledger accepted false allocation requirements");
        for (const auto point : {EGpuAllocatorFailurePoint::kMetadata, EGpuAllocatorFailurePoint::kRegisterNotifier})
        {
            allocator.SetFailureInjection(point);
            RequireHeap(FAILED(allocator.TagCommittedResource(committed.Get(), EGpuFallbackReason::kUpload)), "STAT committed registration fault ignored");
            GpuAllocationInfo invalid;
            RequireHeap(!allocator.TryGetAllocationInfo(committed.Get(), invalid) &&
                allocator.CaptureSnapshot()._classes[0]._dedicated_allocation_count == 0u, "STAT failed committed registration leaked metadata");
        }
        RequireHeap(SUCCEEDED(allocator.TagCommittedResource(committed.Get(), EGpuFallbackReason::kUpload)), "STAT committed registration failed");
        RequireHeap(allocator.CaptureSnapshot()._classes[0]._dedicated_bytes == 65536u, "STAT committed ledger missing native");
        committed.Reset();
        RequireHeap(allocator.CaptureSnapshot()._pending_event_count == 1u, "STAT committed notification missing");
        allocator.Collect(0u, 0u);
        RequireHeap(allocator.CaptureSnapshot()._classes[0]._dedicated_bytes == 0u, "STAT committed record leaked");
        resources.clear();
        allocator.Collect(0u, 0u);
        allocator.Trim(true);
        RequireHeap(allocator.CaptureSnapshot()._classes[0]._heap_count == 0u, "STAT full Trim did not release all empty heaps");
        std::atomic<bool> done{false};
        std::exception_ptr failure;
        std::thread creator([&]
        {
            try
            {
                for (u32 i = 0u; i < 1024u; ++i)
                {
                    auto resource = Create(allocator, desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON);
                    resource._resource.Reset();
                    allocator.Collect(0u, 0u);
                }
            }
            catch (...) { failure = std::current_exception(); }
            done.store(true, std::memory_order_release);
        });
        u64 concurrent_samples = 0u;
        bool concurrent_valid = true;
        while (!done.load(std::memory_order_acquire))
        {
            try { checks += CheckSnapshot(allocator.CaptureSnapshot(false)); }
            catch (...) { concurrent_valid = false; }
            ++concurrent_samples;
            std::this_thread::yield();
        }
        creator.join();
        if (failure) std::rethrow_exception(failure);
        RequireHeap(concurrent_valid && concurrent_samples > 0u, "STAT-04 concurrent snapshot violated conservation");
        allocator.Collect(0u, 0u);
        allocator.Trim(true);
        checks += ValidateRetirementGate(device, queue, seed, directory);
        const auto final = allocator.CaptureSnapshot(true);
        checks += CheckSnapshot(final);
        RequireHeap(final._classes[0]._heap_count == 0u && final._pending_event_count == 0u, "STAT final ledger not empty");
        RequireHeap(final._create_failure_count == 3u && final._create_success_count == 1045u &&
            final._create_attempt_count == final._create_success_count + final._create_failure_count &&
            final._retirement_count == final._create_success_count, "STAT managed request/failure/retirement counters mismatch");
        std::ofstream(directory / "gpu-heap-telemetry.json") << "{\"status\":\"PASS\",\"checks\":" << checks
            << ",\"concurrent_samples\":" << concurrent_samples << ",\"shared_live_resources\":20,\"final_heap_count\":0}\n";
        guard.Release();
        allocator.ShutdownAfterQueueStopped();
    }

    inline void RunStress(u32 seed, u32 rounds, const std::filesystem::path &directory)
    {
        auto &graphics = Render::GraphicsContext::Get();
        auto &context = static_cast<D3DContext &>(graphics);
        auto *device = context.GetDevice();
        auto *queue = context.GetValidationQueue();
        graphics.EndFrame();
        graphics.WaitForGpu();
        const bool placed = context.GpuMemoryAllocatorForCreation() != nullptr;
        D3DGpuMemoryAllocator allocator(device);
        AllocatorShutdownGuard guard(allocator, graphics);
        std::ofstream creates(directory / "stress-creates.csv"), values(directory / "stress-values.csv"), batches(directory / "stress-batches.csv");
        creates << "round,index,texture,size,width,height,id,heap_id,offset,allocation_size,kind,create_ms\n";
        values << "round,index,expected,actual\n";
        batches << "round,submit_ms,gpu_ms,reserved,live,retiring,free,heaps,committed_bytes,committed_count,dxgi_available,dxgi_usage,dxgi_budget\n";
        struct Generation
        {
            NativeSubmission _submission;
            ComPtr<ID3D12Resource> _upload, _readback;
            ComPtr<ID3D12QueryHeap> _queries;
            std::vector<D3DGpuResourceResult> _resources;
            std::vector<u32> _tokens;
            u32 _round = 0u;
            double _submit_ms = 0.0;
            bool _submitted = false;
        };
        std::array<std::unique_ptr<Generation>, 3> generations;
        u64 checks = 0u, resource_count = 0u, query_frequency = 0u, submitted_value = 0u;
        ComPtr<ID3D12Fence> queue_progress;
        RequireHeap(SUCCEEDED(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&queue_progress))), "STRESS queue fence creation failed");
        RequireHeap(SUCCEEDED(queue->GetTimestampFrequency(&query_frequency)) && query_frequency > 0u, "STRESS timestamp frequency unavailable");
        constexpr u64 kStride = 512u, kCount = 192u, kPayloadBytes = kCount * kStride;
        const auto retire = [&](std::unique_ptr<Generation> &generation)
        {
            if (!generation) return;
            auto &g = *generation;
            RequireHeap(g._submitted, "STRESS generation not submitted");
            if (g._submission._fence->GetCompletedValue() < g._submission._value)
            {
                HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                RequireHeap(event && SUCCEEDED(g._submission._fence->SetEventOnCompletion(g._submission._value, event)), "STRESS fence event failed");
                const auto result = WaitForSingleObject(event, 30000u);
                CloseHandle(event);
                RequireHeap(result == WAIT_OBJECT_0, "STRESS fence timeout");
            }
            RequireHeap(g._submission._fence->GetCompletedValue() >= g._submission._value &&
                g._submission._fence->GetCompletedValue() != UINT64_MAX, "STRESS invalid completed fence");
            std::vector<u8> bytes(kPayloadBytes + 16u);
            ReadBytes(g._readback.Get(), bytes.data(), bytes.size());
            for (u32 i = 0u; i < kCount; ++i)
            {
                u32 actual = 0u;
                std::memcpy(&actual, bytes.data() + i * kStride, sizeof(actual));
                values << g._round << ',' << i << ',' << g._tokens[i] << ',' << actual << '\n';
                RequireHeap(actual == g._tokens[i], "STRESS independent token readback mismatch");
                ++checks;
            }
            u64 ticks[2]{};
            std::memcpy(ticks, bytes.data() + kPayloadBytes, sizeof(ticks));
            RequireHeap(ticks[1] >= ticks[0], "STRESS GPU query order invalid");
            const auto ledger = allocator.CaptureSnapshot(false);
            checks += CheckSnapshot(ledger);
            u64 reserved = 0u, live = 0u, retiring = 0u, free = 0u, heaps = 0u, committed_bytes = 0u, committed_count = 0u;
            for (const auto &c : ledger._classes)
            {
                reserved += c._reserved_bytes; live += c._live_bytes; retiring += c._retiring_bytes; free += c._free_bytes;
                heaps += c._heap_count; committed_bytes += c._dedicated_bytes; committed_count += c._dedicated_allocation_count;
            }
            const auto dxgi = graphics.QueryDxgiVideoMemoryStats();
            batches << g._round << ',' << g._submit_ms << ',' << 1000.0 * (ticks[1] - ticks[0]) / query_frequency << ','
                << reserved << ',' << live << ',' << retiring << ',' << free << ',' << heaps << ',' << committed_bytes << ',' << committed_count << ','
                << dxgi._available << ',';
            if (dxgi._available) batches << dxgi._local_current_usage_bytes << ',' << dxgi._local_budget_bytes;
            else batches << ',';
            batches << '\n';
            generation.reset();
            allocator.Collect(queue_progress->GetCompletedValue(), submitted_value);
        };
        u32 random = seed;
        const auto next = [&]() { random ^= random << 13u; random ^= random >> 17u; random ^= random << 5u; return random; };
        for (u32 round = 0u; round < rounds; ++round)
        {
            if (round >= 2u) retire(generations[(round - 2u) % 3u]);
            auto generation = std::make_unique<Generation>();
            auto &g = *generation;
            g._round = round;
            g._submission = CreateSubmission(device);
            g._submission._fence = queue_progress;
            g._upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, kPayloadBytes);
            g._readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, kPayloadBytes + 16u);
            D3D12_QUERY_HEAP_DESC query_desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 2u, 0u};
            RequireHeap(SUCCEEDED(device->CreateQueryHeap(&query_desc, IID_PPV_ARGS(&g._queries))), "STRESS query heap creation failed");
            std::vector<u8> bytes(kPayloadBytes);
            for (u32 i = 0u; i < kCount; ++i)
            {
                const bool texture = i >= 128u;
                const u32 width = texture ? 32u << (next() % 5u) : 0u;
                const u64 size = texture ? u64(width) * width * 4u : 4096u + next() % (1024u * 1024u - 4096u + 1u);
                const u32 token = seed ^ (round * 0x9E3779B9u) ^ (i * 0x85EBCA6Bu);
                g._tokens.push_back(token);
                std::memcpy(bytes.data() + i * kStride, &token, sizeof(token));
                const auto started = Clock::now();
                D3DGpuResourceResult resource;
                if (texture)
                {
                    RHI::TextureDesc desc;
                    desc._dimension = RHI::ETextureDimension::k2D;
                    desc._format = RHI::EPixelFormat::kRGBA8Unorm;
                    desc._extent = {width, width, 1u};
                    desc._usage = RHI::ETextureUsage::kSampled | RHI::ETextureUsage::kCopySource | RHI::ETextureUsage::kCopyDestination;
                    const auto result = CreateTextureResource(device, desc, D3D12_RESOURCE_STATE_COMMON, nullptr, allocator, placed, nullptr,
                        resource._resource.GetAddressOf());
                    resource._error = result._error; resource._native_result = result._native_result; resource._allocation = result._allocation;
                }
                else
                {
                    const RHI::BufferDesc desc{size, RHI::EBufferUsage::kStorage | RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                        RHI::EMemoryUsage::kGpuOnly};
                    const auto result = CreateBufferResource(device, desc, allocator, placed, nullptr, resource._resource.GetAddressOf());
                    resource._error = result._error; resource._native_result = result._native_result; resource._allocation = result._allocation;
                }
                const auto elapsed = Milliseconds(started);
                RequireHeap(static_cast<bool>(resource), resource._error ? resource._error : "STRESS native creation failed");
                const auto &a = resource._allocation;
                creates << round << ',' << i << ',' << texture << ',' << size << ',' << width << ',' << width << ',' << a._allocation_id << ','
                    << a._heap_id << ',' << a._offset << ',' << a._size << ',' << (a._kind == EGpuAllocationKind::kPlaced ? "placed" : "committed")
                    << ',' << elapsed << '\n';
                g._resources.push_back(std::move(resource));
                ++resource_count;
            }
            UploadBytes(g._upload.Get(), bytes.data(), bytes.size());
            BeginSubmission(g._submission);
            auto *commands = g._submission._commands.Get();
            commands->EndQuery(g._queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0u);
            std::vector<GpuActivationUse> uses;
            for (u32 i = 0u; i < kCount; ++i)
            {
                auto *resource = g._resources[i]._resource.Get();
                uses.push_back({0u, resource});
                if (g._resources[i]._allocation._kind == EGpuAllocationKind::kPlaced)
                {
                    const auto alias = AliasingBarrier(nullptr, resource);
                    commands->ResourceBarrier(1u, &alias);
                }
                const auto to_dest = TransitionBarrier(resource, D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
                commands->ResourceBarrier(1u, &to_dest);
                if (i < 128u) commands->CopyBufferRegion(resource, 0u, g._upload.Get(), i * kStride, 4u);
                else
                {
                    D3D12_TEXTURE_COPY_LOCATION source{}, dest{};
                    source.pResource = g._upload.Get(); source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    source.PlacedFootprint.Offset = i * kStride;
                    source.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 1u, 1u, 1u, 256u};
                    dest.pResource = resource; dest.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    commands->CopyTextureRegion(&dest, 0u, 0u, 0u, &source, nullptr);
                }
                const auto to_source = TransitionBarrier(resource, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
                commands->ResourceBarrier(1u, &to_source);
                if (i < 128u) commands->CopyBufferRegion(g._readback.Get(), i * kStride, resource, 0u, 4u);
                else
                {
                    D3D12_TEXTURE_COPY_LOCATION source{}, dest{};
                    source.pResource = resource; source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
                    dest.pResource = g._readback.Get(); dest.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
                    dest.PlacedFootprint.Offset = i * kStride;
                    dest.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, 1u, 1u, 1u, 256u};
                    const D3D12_BOX box{0u, 0u, 0u, 1u, 1u, 1u};
                    commands->CopyTextureRegion(&dest, 0u, 0u, 0u, &source, &box);
                }
            }
            commands->EndQuery(g._queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 1u);
            commands->ResolveQueryData(g._queries.Get(), D3D12_QUERY_TYPE_TIMESTAMP, 0u, 2u, g._readback.Get(), kPayloadBytes);
            const auto start = Clock::now();
            GpuActivationPlan plan;
            allocator.PrepareActivationPlan(uses, plan);
            RequireHeap(SUCCEEDED(commands->Close()), "STRESS command close failed");
            ID3D12CommandList *lists[] = {commands};
            queue->ExecuteCommandLists(1u, lists);
            g._submission._value = ++submitted_value;
            RequireHeap(SUCCEEDED(queue->Signal(g._submission._fence.Get(), submitted_value)), "STRESS queue signal failed");
            allocator.CommitActivationPlan(plan);
            g._submit_ms = Milliseconds(start);
            g._submitted = true;
            generations[round % 3u] = std::move(generation);
        }
        for (auto &generation : generations) retire(generation);
        allocator.Trim(true);
        const auto final = allocator.CaptureSnapshot(true);
        checks += CheckSnapshot(final);
        for (const auto &c : final._classes)
            RequireHeap(c._heap_count == 0u && c._dedicated_allocation_count == 0u && c._retiring_allocation_count == 0u,
                "STRESS final owner drain/Trim did not return to zero");
        RequireHeap(final._pending_event_count == 0u, "STRESS pending native destruction events leaked");
        std::ofstream(directory / "gpu-heap-stress.json") << "{\"status\":\"PASS\",\"seed\":" << seed << ",\"rounds\":" << rounds
            << ",\"resources\":" << resource_count << ",\"checks\":" << checks << ",\"mode\":\"" << (placed ? "placed-enabled" : "committed-only")
            << "\",\"peak_reserved_bytes\":" << final._peak_reserved_bytes << ",\"peak_allocated_bytes\":" << final._peak_allocated_bytes
            << ",\"activation_barriers\":" << final._activation_barrier_count << ",\"retirement_count\":" << final._retirement_count
            << ",\"final_heap_count\":0,\"final_allocation_count\":0,\"timestamp_frequency\":" << query_frequency << "}\n";
        guard.Release();
        allocator.ShutdownAfterQueueStopped();
    }
#else
    inline void RunTelemetry(u32, const std::filesystem::path &) { throw std::runtime_error("GPU heap telemetry fixture requires Debug"); }
    inline void RunStress(u32, u32, const std::filesystem::path &) { throw std::runtime_error("GPU heap stress fixture requires Debug"); }
#endif
}
