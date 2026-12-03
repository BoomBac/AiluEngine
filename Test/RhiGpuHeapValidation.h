#pragma once
#include "Render/GraphicsContext.h"

#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/DX12/D3DTextureFactory.h"
#include "RHI/DX12/D3DContext.h"
#include "RhiBaselineValidation.h"
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <thread>
#include <vector>

namespace Ailu::Tests
{
#if defined(_DEBUG)
    namespace GpuHeapValidation
    {
        using namespace RHI;
        using namespace RHI::DX12;

        inline void RequireHeap(bool condition, const char *message)
        {
            if (!condition) std::cerr << "GPU-HEAP assertion: " << message << std::endl;
            ::Ailu::Tests::RequirePool(condition, message);
        }

        inline D3D12_RESOURCE_DESC BuildBufferDesc(ID3D12Device *device, u64 size)
        {
            D3D12_RESOURCE_DESC native_desc{};
            D3D12_HEAP_PROPERTIES heap{};
            D3D12_RESOURCE_STATES initial_state{};
            const BufferDesc desc{size, EBufferUsage::kStorage | EBufferUsage::kCopySource | EBufferUsage::kCopyDestination, EMemoryUsage::kGpuOnly};
            RequireHeap(BuildBufferResourceDesc(device, desc, native_desc, heap, initial_state) == nullptr &&
                            heap.Type == D3D12_HEAP_TYPE_DEFAULT && initial_state == D3D12_RESOURCE_STATE_COMMON,
                        "GPU-HEAP Buffer factory validation failed");
            return native_desc;
        }

        inline D3D12_RESOURCE_DESC BuildTextureDesc(ID3D12Device *device, u32 width, u32 height, ETextureUsage usage,
                                                    EPixelFormat format = EPixelFormat::kRGBA8Unorm, u32 layers = 1u, u32 mips = 1u)
        {
            TextureDesc desc;
            desc._dimension = ETextureDimension::k2D;
            desc._format = format;
            desc._extent = {width, height, 1u};
            desc._array_layers = layers;
            desc._mip_levels = mips;
            desc._sample_count = 1u;
            desc._usage = usage;
            D3D12_RESOURCE_DESC native_desc{};
            RequireHeap(BuildTextureResourceDesc(device, desc, native_desc) == nullptr, "GPU-HEAP Texture factory validation failed");
            return native_desc;
        }

        inline D3DGpuResourceResult Create(D3DGpuMemoryAllocator &allocator, const D3D12_RESOURCE_DESC &desc, EGpuHeapClass heap_class,
                                           D3D12_RESOURCE_STATES initial_state, const D3D12_CLEAR_VALUE *clear = nullptr,
                                           const DxgiVideoMemoryStats *budget = nullptr)
        {
            const D3DGpuResourceRequest request{desc, heap_class, initial_state, clear};
            auto result = allocator.CreateResource(request, budget);
            RequireHeap(static_cast<bool>(result), result._error ? result._error : "GPU-HEAP resource creation failed");
            return result;
        }

        inline Microsoft::WRL::ComPtr<ID3D12Resource> CreateCpuBuffer(ID3D12Device *device, D3D12_HEAP_TYPE type, u64 size)
        {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = type;
            heap.CreationNodeMask = heap.VisibleNodeMask = 1u;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            desc.Width = size;
            desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1u;
            desc.SampleDesc.Count = 1u;
            desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            Microsoft::WRL::ComPtr<ID3D12Resource> resource;
            RequireHeap(SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                                  type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ :
                                                                                                  D3D12_RESOURCE_STATE_COPY_DEST,
                                                                  nullptr, IID_PPV_ARGS(&resource))),
                        "GPU-HEAP CPU resource creation failed");
            return resource;
        }

        inline void UploadBytes(ID3D12Resource *upload, const u8 *bytes, u64 size)
        {
            const D3D12_RANGE no_read{0u, 0u};
            u8 *mapped = nullptr;
            RequireHeap(SUCCEEDED(upload->Map(0u, &no_read, reinterpret_cast<void **>(&mapped))), "GPU-HEAP upload Map failed");
            std::memcpy(mapped, bytes, static_cast<size_t>(size));
            upload->Unmap(0u, nullptr);
        }

        inline void ReadBytes(ID3D12Resource *readback, u8 *bytes, u64 size)
        {
            const D3D12_RANGE read_range{0u, static_cast<SIZE_T>(size)}, no_write{0u, 0u};
            u8 *mapped = nullptr;
            RequireHeap(SUCCEEDED(readback->Map(0u, &read_range, reinterpret_cast<void **>(&mapped))), "GPU-HEAP readback Map failed");
            std::memcpy(bytes, mapped, static_cast<size_t>(size));
            readback->Unmap(0u, &no_write);
        }

        struct NativeSubmission
        {
            Microsoft::WRL::ComPtr<ID3D12CommandAllocator> _allocator;
            Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> _commands;
            Microsoft::WRL::ComPtr<ID3D12Fence> _fence;
            u64 _value = 0u;
        };

        inline NativeSubmission CreateSubmission(ID3D12Device *device)
        {
            NativeSubmission submission;
            RequireHeap(SUCCEEDED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&submission._allocator))),
                        "GPU-HEAP command allocator create failed");
            RequireHeap(SUCCEEDED(device->CreateCommandList(0u, D3D12_COMMAND_LIST_TYPE_DIRECT, submission._allocator.Get(), nullptr,
                                                            IID_PPV_ARGS(&submission._commands))),
                        "GPU-HEAP command list create failed");
            RequireHeap(SUCCEEDED(submission._commands->Close()), "GPU-HEAP initial command list close failed");
            RequireHeap(SUCCEEDED(device->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&submission._fence))),
                        "GPU-HEAP fence create failed");
            return submission;
        }

        inline void BeginSubmission(NativeSubmission &submission)
        {
            RequireHeap(SUCCEEDED(submission._allocator->Reset()), "GPU-HEAP command allocator reset failed");
            RequireHeap(SUCCEEDED(submission._commands->Reset(submission._allocator.Get(), nullptr)), "GPU-HEAP command list reset failed");
        }

        inline u64 SubmitAndWait(NativeSubmission &submission, ID3D12CommandQueue *queue)
        {
            RequireHeap(SUCCEEDED(submission._commands->Close()), "GPU-HEAP command list close failed");
            ID3D12CommandList *lists[] = {submission._commands.Get()};
            queue->ExecuteCommandLists(1u, lists);
            const u64 value = ++submission._value;
            RequireHeap(SUCCEEDED(queue->Signal(submission._fence.Get(), value)), "GPU-HEAP queue Signal failed");
            if (submission._fence->GetCompletedValue() < value)
            {
                HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
                RequireHeap(event != nullptr && SUCCEEDED(submission._fence->SetEventOnCompletion(value, event)), "GPU-HEAP fence event setup failed");
                const DWORD wait_result = WaitForSingleObject(event, 10000u);
                CloseHandle(event);
                RequireHeap(wait_result == WAIT_OBJECT_0, "GPU-HEAP GPU submission did not complete");
            }
            RequireHeap(submission._fence->GetCompletedValue() == value, "GPU-HEAP completed fence value mismatch");
            return value;
        }

        inline u64 ClassIndex(EGpuHeapClass heap_class) { return static_cast<u64>(heap_class); }

        class AllocatorShutdownGuard final
        {
        public:
            AllocatorShutdownGuard(D3DGpuMemoryAllocator &allocator, Render::GraphicsContext &context) : _allocator(allocator), _context(context) {}
            AllocatorShutdownGuard(const AllocatorShutdownGuard &) = delete;
            AllocatorShutdownGuard &operator=(const AllocatorShutdownGuard &) = delete;
            ~AllocatorShutdownGuard()
            {
                if (!_active) return;
                try
                {
                    _context.WaitForGpu();
                    _allocator.ShutdownAfterQueueStopped();
                }
                catch (...) {}
            }
            void Release() noexcept { _active = false; }

        private:
            D3DGpuMemoryAllocator &_allocator;
            Render::GraphicsContext &_context;
            bool _active = true;
        };

        inline D3D12_RESOURCE_BARRIER AliasingBarrier(ID3D12Resource *before, ID3D12Resource *after)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_ALIASING;
            barrier.Aliasing.pResourceBefore = before;
            barrier.Aliasing.pResourceAfter = after;
            return barrier;
        }

        inline D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource *resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after)
        {
            D3D12_RESOURCE_BARRIER barrier{};
            barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barrier.Transition.pResource = resource;
            barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barrier.Transition.StateBefore = before;
            barrier.Transition.StateAfter = after;
            return barrier;
        }

        inline u64 ValidateRetirementGate(ID3D12Device *device, ID3D12CommandQueue *queue, u32 seed,
                                          const std::filesystem::path &directory)
        {
            u64 checks = 0u;
            const auto check = [&](bool valid, const char *message)
            {
                ++checks;
                RequireHeap(valid, message);
            };
            D3DGpuMemoryAllocatorConfig config;
            config._heap_size = 512ull * 1024ull;
            config._large_resource_threshold = config._heap_size;
            D3DGpuMemoryAllocator allocator(device, config);
            AllocatorShutdownGuard allocator_guard(allocator, Render::GraphicsContext::Get());
            const auto desc = BuildBufferDesc(device, 64ull * 1024ull);
            auto old = Create(allocator, desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COPY_DEST);
            const auto old_allocation = old._allocation;
            auto retiring = Create(allocator, desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON);
            const auto retiring_allocation = retiring._allocation;
            auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, 64ull * 1024ull);
            auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, 64ull * 1024ull);
            std::vector<u32> expected(64ull * 1024ull / sizeof(u32), seed ^ 0xA37C91u);
            UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected.data()), expected.size() * sizeof(u32));
            auto submission = CreateSubmission(device);
            BeginSubmission(submission);
            const auto aliasing = AliasingBarrier(nullptr, old._resource.Get());
            submission._commands->ResourceBarrier(1u, &aliasing);
            submission._commands->CopyBufferRegion(old._resource.Get(), 0u, upload.Get(), 0u, 64ull * 1024ull);
            const auto to_source = TransitionBarrier(old._resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            submission._commands->ResourceBarrier(1u, &to_source);
            submission._commands->CopyBufferRegion(readback.Get(), 0u, old._resource.Get(), 0u, 64ull * 1024ull);
            RequireHeap(SUCCEEDED(submission._commands->Close()), "GPU-HEAP retirement command list close failed");
            Microsoft::WRL::ComPtr<ID3D12Resource> retained = old._resource;
            QueueGate gate(device, queue);
            ID3D12CommandList *lists[] = {submission._commands.Get()};
            queue->ExecuteCommandLists(1u, lists);
            submission._value = 1u;
            RequireHeap(SUCCEEDED(queue->Signal(submission._fence.Get(), submission._value)), "GPU-HEAP retirement queue Signal failed");
            const auto free_before = allocator.GetStats()._classes[0]._free_bytes;
            old._resource.Reset();
            retiring._resource.Reset();
            allocator.Collect(submission._fence->GetCompletedValue(), submission._value);
            auto stats = allocator.GetStats();
            check(stats._classes[0]._live_allocation_count == 1u && stats._classes[0]._retiring_allocation_count == 1u,
                  "GPU-HEAP submitted COM reference or unused retirement candidate accounting mismatch");
            check(submission._fence->GetCompletedValue() < submission._value && !gate.Expired() &&
                      stats._classes[0]._free_bytes == free_before,
                  "GPU-HEAP range returned before the submitted fence completed");
            auto concurrent = Create(allocator, desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON);
            const auto &other = concurrent._allocation;
            check(other._heap_id != retiring_allocation._heap_id || other._offset + other._size <= retiring_allocation._offset ||
                      retiring_allocation._offset + retiring_allocation._size <= other._offset,
                  "GPU-HEAP QueueGate allowed overlapping reuse of a retiring range");
            gate.Release();
            HANDLE event = CreateEvent(nullptr, FALSE, FALSE, nullptr);
            RequireHeap(event != nullptr && SUCCEEDED(submission._fence->SetEventOnCompletion(submission._value, event)),
                        "GPU-HEAP retirement fence event setup failed");
            const DWORD wait_result = WaitForSingleObject(event, 10000u);
            CloseHandle(event);
            check(wait_result == WAIT_OBJECT_0 && !gate.Expired(), "GPU-HEAP QueueGate GPU work did not finish normally");
            allocator.Collect(submission._fence->GetCompletedValue(), submission._value);
            stats = allocator.GetStats();
            check(stats._classes[0]._retiring_allocation_count == 0u && stats._classes[0]._live_allocation_count == 2u &&
                      stats._classes[0]._free_bytes == free_before + retiring_allocation._size - other._size,
                  "GPU-HEAP completed retirement did not return its range");
            auto reused = Create(allocator, desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON);
            check(reused._allocation._heap_id == retiring_allocation._heap_id &&
                      reused._allocation._offset == retiring_allocation._offset,
                  "GPU-HEAP completed freed range was not reused");
            auto reuse_upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, 64ull * 1024ull);
            auto reuse_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, 64ull * 1024ull);
            std::vector<u32> reuse_expected(expected.size(), seed ^ 0x51D002u);
            UploadBytes(reuse_upload.Get(), reinterpret_cast<const u8 *>(reuse_expected.data()), reuse_expected.size() * sizeof(u32));
            BeginSubmission(submission);
            const auto reuse_alias = AliasingBarrier(nullptr, reused._resource.Get());
            submission._commands->ResourceBarrier(1u, &reuse_alias);
            const auto reuse_to_dest = TransitionBarrier(reused._resource.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST);
            submission._commands->ResourceBarrier(1u, &reuse_to_dest);
            submission._commands->CopyBufferRegion(reused._resource.Get(), 0u, reuse_upload.Get(), 0u, 64ull * 1024ull);
            const auto reuse_to_source =
                TransitionBarrier(reused._resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            submission._commands->ResourceBarrier(1u, &reuse_to_source);
            submission._commands->CopyBufferRegion(reuse_readback.Get(), 0u, reused._resource.Get(), 0u, 64ull * 1024ull);
            const auto guard_to_source = TransitionBarrier(retained.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_SOURCE);
            submission._commands->ResourceBarrier(1u, &guard_to_source);
            submission._commands->CopyBufferRegion(readback.Get(), 0u, retained.Get(), 0u, 64ull * 1024ull);
            const u64 reuse_fence = SubmitAndWait(submission, queue);
            std::vector<u32> reuse_actual(reuse_expected.size());
            ReadBytes(reuse_readback.Get(), reinterpret_cast<u8 *>(reuse_actual.data()), reuse_actual.size() * sizeof(u32));
            {
                std::ofstream csv(directory / "gpu-heap-reused-readback.csv");
                csv << "resource,index,expected,actual\n";
                for (u32 index = 0u; index < reuse_actual.size(); ++index)
                    csv << "reused," << index << ',' << reuse_expected[index] << ',' << reuse_actual[index] << '\n';
            }
            check(reuse_actual == reuse_expected && reuse_fence > submission._value - 1u,
                  "GPU-HEAP-04 reused range was not activated and numerically verified");
            std::vector<u32> actual(expected.size());
            ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            {
                std::ofstream csv(directory / "gpu-heap-gated-readback.csv");
                csv << "resource,index,expected,actual\n";
                for (u32 index = 0u; index < actual.size(); ++index)
                    csv << "gated_old," << index << ',' << expected[index] << ',' << actual[index] << '\n';
            }
            check(actual == expected, "GPU-HEAP gated readback payload mismatch");
            check(old._allocation._heap_id == old_allocation._heap_id && retained.Get() != nullptr,
                  "GPU-HEAP external native COM hold did not preserve the submitted resource");
            retained.Reset();
            allocator.Collect(submission._fence->GetCompletedValue(), submission._value);
            check(allocator.GetStats()._classes[0]._live_allocation_count == 2u,
                  "GPU-HEAP external COM release did not publish retirement for its allocation");
            concurrent._resource.Reset();
            reused._resource.Reset();
            allocator.Collect(submission._fence->GetCompletedValue(), submission._value);
            allocator.Trim(true);
            return checks;
        }

        inline u64 ValidateConcurrentAndFailure(ID3D12Device *device, u32 seed)
        {
            u64 checks = 0u;
            const auto check = [&](bool valid, const char *message)
            {
                ++checks;
                RequireHeap(valid, message);
            };
            D3DGpuMemoryAllocatorConfig config;
            config._heap_size = 8ull * 1024ull * 1024ull;
            config._large_resource_threshold = config._heap_size / 2u;
            D3DGpuMemoryAllocator allocator(device, config);
            AllocatorShutdownGuard allocator_guard(allocator, Render::GraphicsContext::Get());
            const auto desc = BuildBufferDesc(device, 4096u);
            std::array<std::vector<D3DGpuResourceResult>, 4> thread_results;
            std::array<std::thread, 4> workers;
            std::array<std::exception_ptr, 4> worker_errors{};
            for (u32 thread_index = 0u; thread_index < workers.size(); ++thread_index)
                workers[thread_index] = std::thread(
                    [&, thread_index]
                    {
                        try
                        {
                            for (u32 index = 0u; index < 16u; ++index)
                                thread_results[thread_index].push_back(Create(allocator, desc, EGpuHeapClass::kBuffer,
                                                                              D3D12_RESOURCE_STATE_COMMON));
                        }
                        catch (...) { worker_errors[thread_index] = std::current_exception(); }
                    });
            for (auto &worker : workers) if (worker.joinable()) worker.join();
            for (const auto &error : worker_errors)
                if (error)
                {
                    for (auto &group : thread_results) group.clear();
                    allocator.Collect(0u, 0u);
                    allocator.ShutdownAfterQueueStopped();
                    std::rethrow_exception(error);
                }
            std::vector<GpuAllocationInfo> allocations;
            for (const auto &group : thread_results)
                for (const auto &result : group) allocations.push_back(result._allocation);
            for (u32 left = 0u; left < allocations.size(); ++left)
                for (u32 right = left + 1u; right < allocations.size(); ++right)
                {
                    const auto &a = allocations[left];
                    const auto &b = allocations[right];
                    check(a._allocation_id != b._allocation_id &&
                                    (a._heap_id != b._heap_id || a._offset + a._size <= b._offset || b._offset + b._size <= a._offset),
                                "GPU-HEAP-08 concurrent allocation oracle found duplicate identity or overlap");
                }
            auto stats = allocator.GetStats();
            check(stats._classes[0]._live_allocation_count == 64u, "GPU-HEAP-08 concurrent live allocation count mismatch");
            for (auto &group : thread_results) group.clear();
            allocator.Collect(0u, 0u);
            allocator.Trim();
            stats = allocator.GetStats();
            check(stats._classes[0]._empty_heap_count <= 1u, "GPU-HEAP-08 default Trim exceeded the empty block cache limit");
            allocator.Trim(true);
            stats = allocator.GetStats();
            check(stats._classes[0]._heap_count == 0u, "GPU-HEAP-08 full Trim left cached heaps");

            D3DGpuMemoryAllocator churn_allocator(device, config);
            AllocatorShutdownGuard churn_allocator_guard(churn_allocator, Render::GraphicsContext::Get());
            u32 random = seed == 0u ? 17u : seed;
            for (u32 round = 0u; round < 8u; ++round)
            {
                std::vector<D3DGpuResourceResult> churn;
                for (u32 index = 0u; index < 12u; ++index)
                {
                    random ^= random << 13u;
                    random ^= random >> 17u;
                    random ^= random << 5u;
                    const auto size = 4096u + (random & 0x7fffu);
                    churn.push_back(Create(churn_allocator, BuildBufferDesc(device, size), EGpuHeapClass::kBuffer,
                                           D3D12_RESOURCE_STATE_COMMON));
                }
                for (size_t index = churn.size(); index > 1u; --index)
                {
                    random = random * 1664525u + 1013904223u;
                    const size_t other = random % index;
                    std::swap(churn[index - 1u], churn[other]);
                }
                churn.clear();
                churn_allocator.Collect(0u, 0u);
                churn_allocator.Trim();
                stats = churn_allocator.GetStats();
                check(stats._classes[0]._empty_heap_count <= 1u, "GPU-HEAP-08 churn exceeded the empty block cache bound");
            }
            churn_allocator.Trim(true);
            check(churn_allocator.GetStats()._classes[0]._heap_count == 0u, "GPU-HEAP-08 churn full Trim left cached heaps");

            D3DGpuMemoryAllocator failed_allocator(device, config);
            AllocatorShutdownGuard failed_allocator_guard(failed_allocator, Render::GraphicsContext::Get());
            auto retained = Create(failed_allocator, desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON);
            const auto before = failed_allocator.GetStats();
            failed_allocator.MarkSubmissionFailed();
            retained._resource.Reset();
            bool valid_collect_rejected = false, invalid_fence_rejected = false;
            try { failed_allocator.Collect(0u, 0u); }
            catch (const std::exception &) { valid_collect_rejected = true; }
            try { failed_allocator.Collect(UINT64_MAX, seed); }
            catch (const std::exception &) { invalid_fence_rejected = true; }
            const auto failed_stats = failed_allocator.GetStats();
            check(failed_stats._submission_failed && failed_stats._classes[0]._reserved_bytes == before._classes[0]._reserved_bytes &&
                            failed_stats._classes[0]._live_allocation_count + failed_stats._classes[0]._retiring_allocation_count > 0u &&
                            failed_allocator.Trim(true) == 0u && valid_collect_rejected && invalid_fence_rejected,
                        "GPU-HEAP-09 submission failure released backing or permitted trim");
            failed_allocator.ShutdownAfterQueueStopped();

            D3DGpuMemoryAllocator collect_allocator(device, config);
            AllocatorShutdownGuard collect_allocator_guard(collect_allocator, Render::GraphicsContext::Get());
            auto collect_resource = Create(collect_allocator, desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON);
            collect_resource._resource.Reset();
            collect_allocator.SetFailureInjection(EGpuAllocatorFailurePoint::kCollectFree);
            bool free_failed = false;
            try { collect_allocator.Collect(0u, 0u); }
            catch (const std::bad_alloc &) { free_failed = true; }
            collect_allocator.SetFailureInjection(EGpuAllocatorFailurePoint::kNone);
            const auto pending_stats = collect_allocator.GetStats();
            check(free_failed && pending_stats._classes[0]._retiring_allocation_count == 1u &&
                      pending_stats._pending_event_count == 1u,
                  "GPU-HEAP-06 failed range return did not preserve its retirement event");
            collect_allocator.Collect(0u, 0u);
            check(collect_allocator.GetStats()._classes[0]._retiring_allocation_count == 0u,
                  "GPU-HEAP-06 retained retirement did not succeed on retry");
            collect_allocator.Trim(true);
            return checks;
        }
    }

#endif

    inline void RunGpuHeapValidation(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace GpuHeapValidation;
        auto &context = static_cast<D3DContext &>(Render::GraphicsContext::Get());
        auto *device = context.GetDevice();
        auto *queue = context.GetValidationQueue();
        Render::GraphicsContext::Get().EndFrame();
        Render::GraphicsContext::Get().WaitForGpu();

        D3DGpuMemoryAllocatorConfig config;
        config._heap_size = 8ull * 1024ull * 1024ull;
        config._large_resource_threshold = 4ull * 1024ull * 1024ull;
        D3DGpuMemoryAllocator allocator(device, config);
        AllocatorShutdownGuard shutdown_guard(allocator, context);
        auto submission = CreateSubmission(device);
        std::ofstream observations(directory / "gpu-heap-observations.csv");
        observations << "case,allocation_id,heap_id,offset,allocation_size,alignment,kind\n";
        u64 checks = 0u;
        const auto check = [&](bool valid, const char *label)
        {
            ++checks;
            RequireHeap(valid, label);
        };
        const auto record = [&](const char *label, const GpuAllocationInfo &allocation, u64 expected, u64 actual)
        {
            observations << label << ',' << allocation._allocation_id << ',' << allocation._heap_id << ',' << allocation._offset << ','
                        << allocation._size << ',' << allocation._alignment << ',' << static_cast<u32>(allocation._kind) << '\n';
            (void)expected;
            (void)actual;
        };

        std::vector<D3DGpuResourceResult> buffers;
        const auto buffer_desc = BuildBufferDesc(device, 4096u);
        for (u32 index = 0u; index < 3u; ++index)
            buffers.push_back(Create(allocator, buffer_desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COPY_DEST));
        check(buffers[0]._allocation._kind == EGpuAllocationKind::kPlaced && buffers[0]._allocation._heap_id == buffers[1]._allocation._heap_id &&
                  buffers[1]._allocation._heap_id == buffers[2]._allocation._heap_id,
              "GPU-HEAP-01 buffers must share a physical heap");
        for (u32 left = 0u; left < buffers.size(); ++left)
        {
            const auto &allocation = buffers[left]._allocation;
            const auto requirements = device->GetResourceAllocationInfo(0u, 1u, &buffer_desc);
            check(allocation._offset % requirements.Alignment == 0u && allocation._size == requirements.SizeInBytes &&
                      allocation._offset <= config._heap_size && allocation._size <= config._heap_size - allocation._offset,
                  "GPU-HEAP-02 buffer allocation requirements mismatch");
            for (u32 right = left + 1u; right < buffers.size(); ++right)
            {
                const auto &other = buffers[right]._allocation;
                check(allocation._heap_id != other._heap_id || allocation._offset + allocation._size <= other._offset ||
                          other._offset + other._size <= allocation._offset,
                      "GPU-HEAP-02 live buffer ranges overlap");
            }
        }

        const auto texture_desc = BuildTextureDesc(device, 4u, 4u, ETextureUsage::kSampled | ETextureUsage::kCopyDestination);
        auto texture_a = Create(allocator, texture_desc, EGpuHeapClass::kTexture, D3D12_RESOURCE_STATE_COPY_DEST);
        auto texture_b = Create(allocator, texture_desc, EGpuHeapClass::kTexture, D3D12_RESOURCE_STATE_COPY_DEST);
        check(texture_a._allocation._kind == EGpuAllocationKind::kPlaced && texture_a._allocation._heap_id == texture_b._allocation._heap_id &&
                  texture_a._allocation._heap_id != buffers.front()._allocation._heap_id,
              "GPU-HEAP-01 texture heap compatibility mismatch");
        std::vector<D3DGpuResourceResult> texture_matrix;
        const std::array<D3D12_RESOURCE_DESC, 3> matrix_descs{
            BuildTextureDesc(device, 8u, 8u, ETextureUsage::kSampled | ETextureUsage::kCopyDestination, EPixelFormat::kRGBA8Unorm, 2u, 3u),
            BuildTextureDesc(device, 8u, 4u, ETextureUsage::kSampled | ETextureUsage::kCopyDestination, EPixelFormat::kRGBA16Float),
            BuildTextureDesc(device, 4u, 4u, ETextureUsage::kSampled | ETextureUsage::kCopyDestination, EPixelFormat::kRGBA8Unorm, 2u, 1u)};
        for (const auto &matrix_desc : matrix_descs)
            texture_matrix.push_back(Create(allocator, matrix_desc, EGpuHeapClass::kTexture, D3D12_RESOURCE_STATE_COPY_DEST));
        for (u32 matrix_index = 0u; matrix_index < texture_matrix.size(); ++matrix_index)
        {
            const auto requirements = device->GetResourceAllocationInfo(0u, 1u, &matrix_descs[matrix_index]);
            const auto &allocation = texture_matrix[matrix_index]._allocation;
            check(allocation._size == requirements.SizeInBytes && allocation._alignment == requirements.Alignment &&
                      allocation._offset % requirements.Alignment == 0u && allocation._heap_id == texture_a._allocation._heap_id,
                  "GPU-HEAP-02 texture format/mip/array requirements mismatch");
        }
        std::vector<D3DGpuResourceResult> descriptor_matrix;
        descriptor_matrix.reserve(32u);
        for (u32 index = 0u; index < 32u; ++index)
            descriptor_matrix.push_back(Create(allocator, buffer_desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON));
        for (u32 left = 0u; left < descriptor_matrix.size(); ++left)
            for (u32 right = left + 1u; right < descriptor_matrix.size(); ++right)
            {
                const auto &a = descriptor_matrix[left]._allocation;
                const auto &b = descriptor_matrix[right]._allocation;
                check(a._allocation_id != b._allocation_id && a._heap_id == b._heap_id &&
                          (a._offset + a._size <= b._offset || b._offset + b._size <= a._offset),
                      "GPU-HEAP-02 descriptor matrix found a duplicate or overlapping range");
            }
        std::vector<D3DGpuResourceResult> texture_descriptor_matrix;
        texture_descriptor_matrix.reserve(32u);
        for (u32 index = 0u; index < 32u; ++index)
            texture_descriptor_matrix.push_back(Create(allocator, texture_desc, EGpuHeapClass::kTexture, D3D12_RESOURCE_STATE_COMMON));
        for (u32 left = 0u; left < texture_descriptor_matrix.size(); ++left)
            for (u32 right = left + 1u; right < texture_descriptor_matrix.size(); ++right)
            {
                const auto &a = texture_descriptor_matrix[left]._allocation;
                const auto &b = texture_descriptor_matrix[right]._allocation;
                check(a._allocation_id != b._allocation_id && a._heap_id == b._heap_id &&
                          (a._offset + a._size <= b._offset || b._offset + b._size <= a._offset),
                      "GPU-HEAP-02 texture matrix found a duplicate or overlapping range");
            }

        std::vector<u32> expected_words(3u * 1024u);
        for (u32 index = 0u; index < expected_words.size(); ++index) expected_words[index] = seed * 17u + index * 13u;
        auto upload = CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, expected_words.size() * sizeof(u32));
        auto readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, expected_words.size() * sizeof(u32));
        UploadBytes(upload.Get(), reinterpret_cast<const u8 *>(expected_words.data()), expected_words.size() * sizeof(u32));
        const u64 texture_row_size = 4u * 4u;
        const u64 texture_size = 4u * 4u * 4u;
        std::array<std::vector<u8>, 2> texture_pixels{
            std::vector<u8>(texture_size, static_cast<u8>(seed + 31u)), std::vector<u8>(texture_size, static_cast<u8>(seed + 97u))};
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> texture_uploads{CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, 256u * 4u),
                                                                            CreateCpuBuffer(device, D3D12_HEAP_TYPE_UPLOAD, 256u * 4u)};
        std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> texture_readbacks{CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, 256u * 4u),
                                                                               CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, 256u * 4u)};
        for (u32 texture_index = 0u; texture_index < 2u; ++texture_index)
        {
            const D3D12_RANGE no_read{0u, 0u};
            u8 *mapped = nullptr;
            auto &staging = texture_uploads[texture_index];
            RequireHeap(SUCCEEDED(staging->Map(0u, &no_read, reinterpret_cast<void **>(&mapped))), "GPU-HEAP texture upload Map failed");
            for (u32 row = 0u; row < 4u; ++row)
                std::memcpy(mapped + row * 256u, texture_pixels[texture_index].data() + row * texture_row_size, texture_row_size);
            staging->Unmap(0u, nullptr);
        }

        BeginSubmission(submission);
        for (auto &buffer : buffers)
        {
            const auto aliasing = AliasingBarrier(nullptr, buffer._resource.Get());
            submission._commands->ResourceBarrier(1u, &aliasing);
        }
        for (u32 index = 0u; index < buffers.size(); ++index)
            submission._commands->CopyBufferRegion(buffers[index]._resource.Get(), 0u, upload.Get(), index * 4096u, 4096u);
        UINT64 total_bytes = 0u;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0u;
        UINT64 row_size = 0u;
        device->GetCopyableFootprints(&texture_desc, 0u, 1u, 0u, &footprint, &rows, &row_size, &total_bytes);
        check(rows == 4u && row_size == texture_row_size && total_bytes <= 1024u, "GPU-HEAP-03 texture copy footprint mismatch");
        for (u32 texture_index = 0u; texture_index < 2u; ++texture_index)
        {
            auto *resource = texture_index == 0u ? texture_a._resource.Get() : texture_b._resource.Get();
            const auto aliasing = AliasingBarrier(nullptr, resource);
            submission._commands->ResourceBarrier(1u, &aliasing);
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = texture_uploads[texture_index].Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            source.PlacedFootprint = footprint;
            source.PlacedFootprint.Offset = 0u;
            D3D12_TEXTURE_COPY_LOCATION target{};
            target.pResource = resource;
            target.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            target.SubresourceIndex = 0u;
            submission._commands->CopyTextureRegion(&target, 0u, 0u, 0u, &source, nullptr);
            const auto to_source = TransitionBarrier(resource, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            submission._commands->ResourceBarrier(1u, &to_source);

        }
        for (auto &buffer : buffers)
        {
            const auto to_source = TransitionBarrier(buffer._resource.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COPY_SOURCE);
            submission._commands->ResourceBarrier(1u, &to_source);
        }
        for (u32 index = 0u; index < buffers.size(); ++index)
            submission._commands->CopyBufferRegion(readback.Get(), index * 4096u, buffers[index]._resource.Get(), 0u, 4096u);
        for (u32 texture_index = 0u; texture_index < 2u; ++texture_index)
        {
            D3D12_TEXTURE_COPY_LOCATION source{};
            source.pResource = texture_index == 0u ? texture_a._resource.Get() : texture_b._resource.Get();
            source.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            D3D12_TEXTURE_COPY_LOCATION destination{};
            destination.pResource = texture_readbacks[texture_index].Get();
            destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            destination.PlacedFootprint = footprint;
            submission._commands->CopyTextureRegion(&destination, 0u, 0u, 0u, &source, nullptr);
        }
        const u64 content_fence = SubmitAndWait(submission, queue);
        std::vector<u32> actual_words(expected_words.size());
        ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual_words.data()), actual_words.size() * sizeof(u32));
        {
            std::ofstream csv(directory / "gpu-heap-buffer-readback.csv");
            csv << "resource,index,expected,actual\n";
            for (u32 index = 0u; index < actual_words.size(); ++index)
                csv << "buffer_group," << index << ',' << expected_words[index] << ',' << actual_words[index] << '\n';
        }
        check(actual_words == expected_words, "GPU-HEAP-03 placed buffer sentinel readback mismatch");
        for (u32 texture_index = 0u; texture_index < 2u; ++texture_index)
        {
            const D3D12_RANGE range{0u, 256u * 4u}, no_write{0u, 0u};
            u8 *mapped = nullptr;
            RequireHeap(SUCCEEDED(texture_readbacks[texture_index]->Map(0u, &range, reinterpret_cast<void **>(&mapped))),
                        "GPU-HEAP texture readback Map failed");
            bool matches = true;
            std::vector<u8> actual_pixels(texture_size);
            for (u32 row = 0u; row < 4u; ++row)
            {
                std::memcpy(actual_pixels.data() + row * texture_row_size, mapped + row * 256u, texture_row_size);
                matches &= std::memcmp(mapped + row * 256u, texture_pixels[texture_index].data() + row * texture_row_size, texture_row_size) == 0;
            }
            texture_readbacks[texture_index]->Unmap(0u, &no_write);
            std::ofstream csv(directory / (texture_index == 0u ? "gpu-heap-texture-a-readback.csv" : "gpu-heap-texture-b-readback.csv"));
            csv << "resource,index,expected,actual\n";
            for (u32 index = 0u; index < actual_pixels.size(); ++index)
                csv << "texture_" << texture_index << ',' << index << ',' << static_cast<u32>(texture_pixels[texture_index][index]) << ','
                    << static_cast<u32>(actual_pixels[index]) << '\n';
            check(matches, "GPU-HEAP-03 placed texture sentinel readback mismatch");
        }

        D3D12_CLEAR_VALUE color_clear{};
        color_clear.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        color_clear.Color[0] = 64.f / 255.f;
        color_clear.Color[1] = 128.f / 255.f;
        color_clear.Color[2] = 191.f / 255.f;
        color_clear.Color[3] = 1.f;
        D3D12_CLEAR_VALUE depth_clear{};
        depth_clear.Format = DXGI_FORMAT_D32_FLOAT;
        depth_clear.DepthStencil.Depth = 1.f;
        const auto color_desc = BuildTextureDesc(device, 4u, 4u, ETextureUsage::kColorAttachment | ETextureUsage::kCopySource);
        TextureDesc depth_physical;
        depth_physical._dimension = ETextureDimension::k2D;
        depth_physical._format = EPixelFormat::kD32Float;
        depth_physical._extent = {4u, 4u, 1u};
        depth_physical._usage = ETextureUsage::kDepthStencilAttachment | ETextureUsage::kCopySource;
        D3D12_RESOURCE_DESC depth_desc{};
        RequireHeap(BuildTextureResourceDesc(device, depth_physical, depth_desc) == nullptr, "GPU-HEAP depth factory validation failed");
        auto render_target = Create(allocator, color_desc, EGpuHeapClass::kRTDS, D3D12_RESOURCE_STATE_RENDER_TARGET, &color_clear);
        auto depth_target = Create(allocator, depth_desc, EGpuHeapClass::kRTDS, D3D12_RESOURCE_STATE_DEPTH_WRITE, &depth_clear);
        check(render_target._allocation._kind == EGpuAllocationKind::kPlaced &&
                  render_target._allocation._heap_id == depth_target._allocation._heap_id,
              "GPU-HEAP-05 RT and DS did not share the compatible Heap Class");
        D3D12_DESCRIPTOR_HEAP_DESC rtv_heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1u, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0u};
        D3D12_DESCRIPTOR_HEAP_DESC dsv_heap_desc{D3D12_DESCRIPTOR_HEAP_TYPE_DSV, 1u, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0u};
        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap, dsv_heap;
        RequireHeap(SUCCEEDED(device->CreateDescriptorHeap(&rtv_heap_desc, IID_PPV_ARGS(&rtv_heap))) &&
                        SUCCEEDED(device->CreateDescriptorHeap(&dsv_heap_desc, IID_PPV_ARGS(&dsv_heap))),
                    "GPU-HEAP RT/DS descriptor heaps create failed");
        device->CreateRenderTargetView(render_target._resource.Get(), nullptr, rtv_heap->GetCPUDescriptorHandleForHeapStart());
        D3D12_DEPTH_STENCIL_VIEW_DESC dsv_desc{};
        dsv_desc.Format = DXGI_FORMAT_D32_FLOAT;
        dsv_desc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        device->CreateDepthStencilView(depth_target._resource.Get(), &dsv_desc, dsv_heap->GetCPUDescriptorHandleForHeapStart());
        BeginSubmission(submission);
        const auto color_alias = AliasingBarrier(nullptr, render_target._resource.Get());
        const auto depth_alias = AliasingBarrier(nullptr, depth_target._resource.Get());
        submission._commands->ResourceBarrier(1u, &color_alias);
        submission._commands->ResourceBarrier(1u, &depth_alias);
        submission._commands->ClearRenderTargetView(rtv_heap->GetCPUDescriptorHandleForHeapStart(), color_clear.Color, 0u, nullptr);
        submission._commands->ClearDepthStencilView(dsv_heap->GetCPUDescriptorHandleForHeapStart(), D3D12_CLEAR_FLAG_DEPTH,
                                                    depth_clear.DepthStencil.Depth, 0u, 0u, nullptr);
        auto color_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, 1024u);
        auto depth_readback = CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK, 1024u);
        D3D12_RESOURCE_DESC color_native_desc = render_target._resource->GetDesc();
        UINT64 color_bytes = 0u, depth_bytes = 0u;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT color_footprint{}, depth_footprint{};
        device->GetCopyableFootprints(&color_native_desc, 0u, 1u, 0u, &color_footprint, &rows, &row_size, &color_bytes);
        device->GetCopyableFootprints(&depth_desc, 0u, 1u, 0u, &depth_footprint, &rows, &row_size, &depth_bytes);
        const auto rt_to_copy = TransitionBarrier(render_target._resource.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET,
                                                  D3D12_RESOURCE_STATE_COPY_SOURCE);
        const auto ds_to_copy = TransitionBarrier(depth_target._resource.Get(), D3D12_RESOURCE_STATE_DEPTH_WRITE,
                                                  D3D12_RESOURCE_STATE_COPY_SOURCE);
        submission._commands->ResourceBarrier(1u, &rt_to_copy);
        submission._commands->ResourceBarrier(1u, &ds_to_copy);
        D3D12_TEXTURE_COPY_LOCATION color_source{render_target._resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        color_source.SubresourceIndex = 0u;
        D3D12_TEXTURE_COPY_LOCATION color_destination{color_readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        color_destination.PlacedFootprint = color_footprint;
        D3D12_TEXTURE_COPY_LOCATION depth_source{depth_target._resource.Get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
        depth_source.SubresourceIndex = 0u;
        D3D12_TEXTURE_COPY_LOCATION depth_destination{depth_readback.Get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
        depth_destination.PlacedFootprint = depth_footprint;
        submission._commands->CopyTextureRegion(&color_destination, 0u, 0u, 0u, &color_source, nullptr);
        submission._commands->CopyTextureRegion(&depth_destination, 0u, 0u, 0u, &depth_source, nullptr);
        const u64 rtds_fence = SubmitAndWait(submission, queue);
        check(rtds_fence > content_fence && color_bytes <= 1024u && depth_bytes <= 1024u, "GPU-HEAP-05 RT/DS copy footprint invalid");
        std::array<u8, 4u * 4u * 4u> color_pixels{};
        const D3D12_RANGE color_range{0u, 1024u}, no_write{0u, 0u};
        u8 *color_mapped = nullptr;
        RequireHeap(SUCCEEDED(color_readback->Map(0u, &color_range, reinterpret_cast<void **>(&color_mapped))), "GPU-HEAP RT readback Map failed");
        for (u32 row = 0u; row < 4u; ++row)
            std::memcpy(color_pixels.data() + row * 16u, color_mapped + row * color_footprint.Footprint.RowPitch, 16u);
        color_readback->Unmap(0u, &no_write);
        bool all_color_pixels_match = true;
        for (u32 pixel_index = 0u; pixel_index < 16u; ++pixel_index)
            all_color_pixels_match &= color_pixels[pixel_index * 4u] == 64u && color_pixels[pixel_index * 4u + 1u] == 128u &&
                                      color_pixels[pixel_index * 4u + 2u] == 191u && color_pixels[pixel_index * 4u + 3u] == 255u;
        {
            std::ofstream csv(directory / "gpu-heap-rtds-color-readback.csv");
            csv << "pixel,channel,expected,actual\n";
            constexpr std::array<u8, 4> expected_color{64u, 128u, 191u, 255u};
            for (u32 pixel_index = 0u; pixel_index < 16u; ++pixel_index)
                for (u32 channel = 0u; channel < 4u; ++channel)
                    csv << pixel_index << ',' << channel << ',' << static_cast<u32>(expected_color[channel]) << ','
                        << static_cast<u32>(color_pixels[pixel_index * 4u + channel]) << '\n';
        }
        check(all_color_pixels_match, "GPU-HEAP-05 RT clear pixel oracle mismatch");
        const D3D12_RANGE depth_range{0u, 1024u};
        u8 *depth_mapped = nullptr;
        RequireHeap(SUCCEEDED(depth_readback->Map(0u, &depth_range, reinterpret_cast<void **>(&depth_mapped))), "GPU-HEAP DS readback Map failed");
        bool all_depth_pixels_match = true;
        for (u32 row = 0u; row < 4u; ++row)
            for (u32 column = 0u; column < 4u; ++column)
            {
                float depth_pixel = 0.f;
                std::memcpy(&depth_pixel, depth_mapped + row * depth_footprint.Footprint.RowPitch + column * sizeof(float), sizeof(float));
                all_depth_pixels_match &= std::abs(depth_pixel - 1.f) < 1e-6f;
            }
        {
            std::ofstream csv(directory / "gpu-heap-rtds-depth-readback.csv");
            csv << "pixel,expected,actual\n";
            for (u32 pixel_index = 0u; pixel_index < 16u; ++pixel_index)
            {
                float depth_pixel = 0.f;
                std::memcpy(&depth_pixel, depth_mapped + (pixel_index / 4u) * depth_footprint.Footprint.RowPitch +
                                               (pixel_index % 4u) * sizeof(float),
                            sizeof(float));
                csv << pixel_index << ",1," << depth_pixel << '\n';
            }
        }
        depth_readback->Unmap(0u, &no_write);
        check(all_depth_pixels_match, "GPU-HEAP-05 DS clear depth oracle mismatch");

        const auto stats = allocator.GetStats();
        check(stats._classes[ClassIndex(EGpuHeapClass::kBuffer)]._heap_count >= 1u &&
                  stats._classes[ClassIndex(EGpuHeapClass::kTexture)]._heap_count >= 1u &&
                  stats._classes[ClassIndex(EGpuHeapClass::kRTDS)]._heap_count >= 1u,
              "GPU-HEAP statistics omitted a populated Heap Class");
        for (const auto &buffer : buffers) record("buffer", buffer._allocation, buffer._allocation._size, buffer._allocation._alignment);
        for (const auto &texture : texture_matrix) record("texture_varied", texture._allocation, texture._allocation._size,
                                                          texture._allocation._alignment);
        for (const auto &texture : texture_descriptor_matrix)
            record("texture_matrix", texture._allocation, texture._allocation._size, texture._allocation._alignment);
        for (const auto &buffer : descriptor_matrix) record("buffer_matrix", buffer._allocation, buffer._allocation._size,
                                                            buffer._allocation._alignment);
        record("texture_oracle_a", texture_a._allocation, texture_a._allocation._size, texture_a._allocation._alignment);
        record("texture_oracle_b", texture_b._allocation, texture_b._allocation._size, texture_b._allocation._alignment);
        record("rtds_color", render_target._allocation, render_target._allocation._size, render_target._allocation._alignment);
        record("rtds_depth", depth_target._allocation, depth_target._allocation._size, depth_target._allocation._alignment);

        {
            D3DGpuMemoryAllocatorConfig dedicated_config = config;
            dedicated_config._large_resource_threshold = 64u * 1024u;
            D3DGpuMemoryAllocator dedicated_allocator(device, dedicated_config);
            AllocatorShutdownGuard dedicated_allocator_guard(dedicated_allocator, Render::GraphicsContext::Get());
            auto large = Create(dedicated_allocator, BuildBufferDesc(device, 256u * 1024u), EGpuHeapClass::kBuffer,
                                D3D12_RESOURCE_STATE_COMMON);
            check(large._allocation._kind == EGpuAllocationKind::kCommitted &&
                      large._allocation._fallback_reason == EGpuFallbackReason::kLarge,
                  "GPU-HEAP-06 large-resource policy mismatch");
            large._resource.Reset();
            dedicated_allocator.Collect(submission._fence->GetCompletedValue(), submission._value);
            dedicated_allocator.Trim(true);
        }
        {
            D3DGpuMemoryAllocator failure_allocator(device, config);
            AllocatorShutdownGuard failure_allocator_guard(failure_allocator, Render::GraphicsContext::Get());
            const auto before = failure_allocator.GetStats();
            failure_allocator.SetFailureInjection(EGpuAllocatorFailurePoint::kCreateHeap);
            const auto failed_heap = failure_allocator.CreateResource({buffer_desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON, nullptr});
            failure_allocator.SetFailureInjection(EGpuAllocatorFailurePoint::kNone);
            const auto after = failure_allocator.GetStats();
            check(!failed_heap && before._classes[0]._reserved_bytes == after._classes[0]._reserved_bytes &&
                      after._classes[0]._live_allocation_count == 0u,
                  "GPU-HEAP-06 CreateHeap failure leaked a reservation");
            D3D12_RESOURCE_DESC rejected_desc{};
            D3D12_HEAP_PROPERTIES rejected_heap{};
            D3D12_RESOURCE_STATES rejected_state{};
            check(BuildBufferResourceDesc(device, BufferDesc{0u, EBufferUsage::kStorage, EMemoryUsage::kGpuOnly}, rejected_desc, rejected_heap,
                                          rejected_state) != nullptr &&
                      failure_allocator.GetStats()._classes[0]._live_allocation_count == 0u,
                  "GPU-HEAP-06 buffer validation did not reject the invalid request before native allocation");
            for (const auto point : {EGpuAllocatorFailurePoint::kCreatePlacedResource, EGpuAllocatorFailurePoint::kRegisterNotifier,
                                     EGpuAllocatorFailurePoint::kMetadata})
            {
                failure_allocator.SetFailureInjection(point);
                const auto injected = failure_allocator.CreateResource({buffer_desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON, nullptr});
                failure_allocator.SetFailureInjection(EGpuAllocatorFailurePoint::kNone);
                const auto current = failure_allocator.GetStats();
                check(!injected && current._classes[0]._live_allocation_count == 0u && current._classes[0]._retiring_allocation_count == 0u,
                      "GPU-HEAP-06 injected creation failure left a live or retiring allocation");
            }
            failure_allocator.Collect(submission._fence->GetCompletedValue(), submission._value);
            failure_allocator.Trim(true);
        }

        {
            D3DGpuMemoryAllocatorConfig budget_config = config;
            budget_config._heap_size = 4ull * 1024ull * 1024ull;
            D3DGpuMemoryAllocator budget_allocator(device, budget_config);
            AllocatorShutdownGuard budget_allocator_guard(budget_allocator, Render::GraphicsContext::Get());
            DxgiVideoMemoryStats pressure{};
            pressure._available = true;
            pressure._local_budget_bytes = 4ull * 1024ull * 1024ull;
            pressure._local_current_usage_bytes = pressure._local_budget_bytes - 128ull * 1024ull;
            pressure._local_available_for_reservation_bytes = 128ull * 1024ull;
            auto under_pressure = Create(budget_allocator, buffer_desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON, nullptr, &pressure);
            check(under_pressure._allocation._kind == EGpuAllocationKind::kCommitted &&
                      under_pressure._allocation._fallback_reason == EGpuFallbackReason::kBudget,
                  "GPU-HEAP-09 budget policy did not choose the bounded committed path");
            check(budget_allocator.GetStats(&pressure)._budget_available, "GPU-HEAP-09 budget sample was not reflected in stats");
            auto existing = Create(budget_allocator, buffer_desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON);
            DxgiVideoMemoryStats saturated_pressure = pressure;
            saturated_pressure._local_current_usage_bytes = saturated_pressure._local_budget_bytes;
            auto reused_budget = Create(budget_allocator, buffer_desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON, nullptr,
                                        &saturated_pressure);
            check(existing._allocation._kind == EGpuAllocationKind::kPlaced &&
                      reused_budget._allocation._kind == EGpuAllocationKind::kPlaced &&
                      existing._allocation._heap_id == reused_budget._allocation._heap_id,
                  "GPU-HEAP-09 budget pressure bypassed an existing compatible free range");
            existing._resource.Reset();
            reused_budget._resource.Reset();
            under_pressure._resource.Reset();
            budget_allocator.Collect(submission._fence->GetCompletedValue(), submission._value);
            budget_allocator.Trim(true);
        }

        BeginSubmission(submission);
        for (u32 index = 0u; index < buffers.size(); ++index)
        {
            const auto to_source = TransitionBarrier(buffers[index]._resource.Get(), D3D12_RESOURCE_STATE_COMMON,
                                                     D3D12_RESOURCE_STATE_COPY_SOURCE);
            submission._commands->ResourceBarrier(1u, &to_source);
            submission._commands->CopyBufferRegion(readback.Get(), index * 4096u, buffers[index]._resource.Get(), 0u, 4096u);
        }
        SubmitAndWait(submission, queue);
        ReadBytes(readback.Get(), reinterpret_cast<u8 *>(actual_words.data()), actual_words.size() * sizeof(u32));
        {
            std::ofstream csv(directory / "gpu-heap-survivor-readback.csv");
            csv << "resource,index,expected,actual\n";
            for (u32 index = 0u; index < actual_words.size(); ++index)
                csv << "survivors," << index << ',' << expected_words[index] << ',' << actual_words[index] << '\n';
        }
        check(actual_words == expected_words, "GPU-HEAP-06 creation failure damaged existing resource payloads");

        descriptor_matrix.clear();
        texture_matrix.clear();
        texture_descriptor_matrix.clear();
        buffers.clear();
        texture_a._resource.Reset();
        texture_b._resource.Reset();
        render_target._resource.Reset();
        depth_target._resource.Reset();
        allocator.Collect(submission._fence->GetCompletedValue(), submission._value);
        allocator.Trim();
        auto post_release_stats = allocator.GetStats();
        check(post_release_stats._classes[0]._empty_heap_count <= 1u && post_release_stats._classes[1]._empty_heap_count <= 1u &&
                  post_release_stats._classes[2]._empty_heap_count <= 1u,
              "GPU-HEAP-08 cached empty Heap count exceeded the per-class bound");
        allocator.Trim(true);
        const auto final_stats = allocator.GetStats();
        check(final_stats._classes[0]._heap_count == 0u && final_stats._classes[1]._heap_count == 0u &&
                  final_stats._classes[2]._heap_count == 0u && final_stats._pending_event_count == 0u,
              "GPU-HEAP-08 full Trim left allocator-owned blocks or pending events");
        const u64 retirement_checks = ValidateRetirementGate(device, queue, seed, directory);
        const u64 concurrency_checks = ValidateConcurrentAndFailure(device, seed);
        checks += retirement_checks + concurrency_checks;
        D3D12_FEATURE_DATA_D3D12_OPTIONS device_options{};
        D3D12_FEATURE_DATA_ARCHITECTURE architecture{};
        RequireHeap(SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &device_options, sizeof(device_options))) &&
                        SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &architecture, sizeof(architecture))),
                    "GPU-HEAP adapter feature query failed");
        const auto budget_stats = Render::GraphicsContext::Get().QueryDxgiVideoMemoryStats();
        const LUID luid = device->GetAdapterLuid();
        shutdown_guard.Release();
        allocator.ShutdownAfterQueueStopped();
        std::ofstream(directory / "gpu-heap-results.json")
            << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"content_fence\":" << content_fence
            << ",\"rtds_fence\":" << rtds_fence << ",\"retirement_checks\":" << retirement_checks
            << ",\"concurrency_checks\":" << concurrency_checks
            << ",\"buffer_word_count\":" << actual_words.size() << ",\"texture_pixel_count\":32"
            << ",\"heap_class_count\":3,\"adapter_luid_low\":" << luid.LowPart << ",\"adapter_luid_high\":" << luid.HighPart
            << ",\"resource_heap_tier\":" << static_cast<u32>(device_options.ResourceHeapTier)
            << ",\"uma\":" << (architecture.UMA ? "true" : "false")
            << ",\"budget_available\":" << (budget_stats._available ? "true" : "false")
            << ",\"local_budget_bytes\":" << budget_stats._local_budget_bytes
            << ",\"local_current_usage_bytes\":" << budget_stats._local_current_usage_bytes
            << ",\"local_available_bytes\":" << budget_stats._local_available_for_reservation_bytes
            << ",\"non_local_budget_bytes\":" << budget_stats._non_local_budget_bytes
            << ",\"non_local_current_usage_bytes\":" << budget_stats._non_local_current_usage_bytes
            << ",\"non_local_available_bytes\":" << budget_stats._non_local_available_for_reservation_bytes
            << ",\"covered_cases\":[\"HEAP-01\",\"HEAP-02\",\"HEAP-03\",\"HEAP-04\",\"HEAP-05\",\"HEAP-06-failure-and-free-retry\","
               "\"HEAP-07-QueueGate\",\"HEAP-08-concurrent-churn-Trim\",\"HEAP-09-budget-submission-failure\"]"
            << ",\"full_trim_heap_count\":"
            << final_stats._classes[0]._heap_count + final_stats._classes[1]._heap_count + final_stats._classes[2]._heap_count << "}\n";
        std::cout << "GPU-HEAP-NATIVE checks=" << checks << " content_fence=" << content_fence << " rtds_fence=" << rtds_fence << '\n';
#else
        throw std::runtime_error("GPU-HEAP-NATIVE requires a Debug build");
#endif
    }
}
