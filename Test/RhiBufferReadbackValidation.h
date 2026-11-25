#pragma once

#include "RhiFramePoolValidation.h"
#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/D3DBufferFactory.h"
#include "RHI/DX12/UploadBuffer.h"
#include <array>
#include <cstring>

namespace Ailu::Tests
{
    inline void RunBufferReadbackValidation(const std::filesystem::path &output, u32 iterations)
    {
        using namespace Render;
        using namespace RHI::DX12;
        auto &base_context = GraphicsContext::Get();
        auto &context = static_cast<D3DContext &>(base_context);
        std::ofstream observations(output / "buffer-readback.csv");
        observations << "case,checks,result\n";
        u32 checks = 0u;
        const auto check = [&](bool valid, const char *name)
        {
            ++checks;
            observations << name << ',' << checks << ',' << (valid ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(valid, name);
        };
        {
            std::array<u8, 4> destination{}, source{1u, 3u, 5u, 7u};
            UploadBuffer::Allocation allocation{};
            allocation.CPU = destination.data();
            allocation._size = destination.size();
            allocation.SetData(source.data(), source.size());
            check(destination == source, "upload-allocation-exact-range-copy");
            u32 rejected = 0u;
            try { allocation.SetData(source.data(), source.size() + 1u); } catch (const std::invalid_argument &) { ++rejected; }
            try { allocation.SetData(nullptr, 1u); } catch (const std::invalid_argument &) { ++rejected; }
            check(rejected == 2u, "upload-allocation-rejects-overrun-and-null-source");
        }
        {
            ReadbackBufferPool pool(context.GetDevice());
            auto first = pool.Acquire(64u, 1u);
            auto *first_native = first.Get();
            auto retained = first;
            first = {};
            auto second = pool.Acquire(64u, 100u);
            check(second.Get() != first_native, "readback-lease-copy-remains-exclusive-after-many-frames");
            retained = {};
            auto recycled = pool.Acquire(64u, 101u);
            check(recycled.Get() == first_native, "readback-lease-reuses-only-after-last-owner");
            auto large = pool.Acquire(17u * 1024u * 1024u, 102u);
            auto *large_native = large.Get();
            pool.Tick(1000u);
            check(large.Get() == large_native && large->GetDesc().Width == 17u * 1024u * 1024u,
                  "readback-tick-preserves-active-cpu-lease");
            ComPtr<ID3D12Resource> retained_native = large._resource;
            large = {};
            auto large_again = pool.Acquire(17u * 1024u * 1024u, 1001u);
            check(large_again.Get() == retained_native.Get(), "readback-tick-keeps-active-lease-entry-for-later-reuse");
            recycled = {};
            bool bounded_reuse = true;
            for (u32 cycle = 0u; cycle < iterations * 64u; ++cycle)
            {
                auto cycle_lease = pool.Acquire(64u, 1002u + cycle);
                bounded_reuse &= cycle_lease.Get() == first_native;
            }
            check(bounded_reuse, "readback-pool-churn-reuses-one-completed-allocation");
            bool rejected = false;
            try { (void)pool.Acquire(0u, 1001u); }
            catch (const std::invalid_argument &) { rejected = true; }
            check(rejected, "readback-pool-zero-size-rejected");
        }

        {
            // Hold the real queue behind a CPU-signalled fence: readiness checks cannot pass merely because the GPU was fast.
            struct QueueCreationGate
            {
                ComPtr<ID3D12Fence> _fence;
                ~QueueCreationGate() { if (_fence) _fence->Signal(1u); }
            };
            Ref<GPUBuffer> append, indirect;
            {
                QueueCreationGate gate;
                check(SUCCEEDED(context.GetDevice()->CreateFence(0u, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&gate._fence))),
                      "sync-create-readiness-gate-created");
                check(SUCCEEDED(context.GetValidationQueue()->Wait(gate._fence.Get(), 1u)), "sync-create-readiness-queue-gated");
                BufferDesc allocation_desc{};
                allocation_desc._target = EGPUBufferTarget::kStructured;
                allocation_desc._element_size = sizeof(u32);
                allocation_desc._element_num = 16u;
                allocation_desc._size = 64u;
                auto allocation = GPUBuffer::CreateSync(allocation_desc, "M4 allocation-only structured immediate readiness");
                check(allocation->IsReady() && allocation->NativeResource()._res != nullptr,
                      "sync-legacy-allocation-ready-before-queue-fence-completes");
                for (const auto memory : {RHI::EMemoryUsage::kGpuOnly, RHI::EMemoryUsage::kCpuUpload, RHI::EMemoryUsage::kCpuReadback})
                {
                    const auto usage = memory == RHI::EMemoryUsage::kCpuReadback ? RHI::EBufferUsage::kCopyDestination
                        : RHI::EBufferUsage::kCopySource;
                    const RHI::BufferDesc physical{64u, usage, memory};
                    auto buffer = GPUBuffer::CreateSync(physical, "M4 physical allocation-only immediate readiness");
                    check(buffer->IsReady() && buffer->NativeResource()._res != nullptr,
                          "sync-physical-allocation-ready-before-queue-fence-completes");
                }
                allocation_desc._target = EGPUBufferTarget::kAppend;
                append = GPUBuffer::CreateSync(allocation_desc, "M4 implicit append counter creation fence");
                allocation_desc._target = EGPUBufferTarget::kIndirectArguments;
                indirect = GPUBuffer::CreateSync(allocation_desc, "M4 implicit indirect counter creation fence");
                check(!append->IsReady() && !indirect->IsReady(), "sync-normalized-implicit-counters-retain-gpu-creation-fence");
                check(SUCCEEDED(gate._fence->Signal(1u)), "sync-create-readiness-queue-released");
            }
            base_context.WaitForGpu();
            for (const auto &buffer : {append, indirect})
            {
                check(buffer->IsReady(), "sync-implicit-counter-ready-after-actual-creation-fence");
                auto *native = static_cast<D3DGPUBuffer *>(buffer.get());
                u32 counter_value = ~0u;
                context.ReadBack(native->CounterResource(), reinterpret_cast<u8 *>(&counter_value), sizeof(counter_value));
                check(counter_value == 0u, "sync-implicit-counter-initialization-copy-completes-before-readback");
            }
        }

        BufferDesc desc;
        desc._target = EGPUBufferTarget::kRaw;
        desc._size = 272u;
        desc._element_num = 68u;
        desc._element_size = sizeof(u32);
        desc._is_random_write = desc._is_create_srv = desc._is_create_uav = false;
        auto buffer = GPUBuffer::CreateSync(desc, "M8 readback requested bytes");
        std::array<u8, 272> expected{};
        for (u32 byte = 0u; byte < expected.size(); ++byte) expected[byte] = static_cast<u8>((byte * 29u + 17u) & 255u);
        buffer->SetPersistentData(expected.data(), static_cast<u32>(expected.size()));
        base_context.WaitForGpu();
        {
            std::array<u8, 21> actual;
            actual.fill(0xD5u);
            buffer->ReadBack(actual.data() + 4u, 13u);
            check(std::memcmp(actual.data() + 4u, expected.data(), 13u) == 0, "buffer-sync-partial-copy-content");
            bool guard_valid = true;
            for (u32 byte = 0u; byte < 4u; ++byte) guard_valid &= actual[byte] == 0xD5u && actual[17u + byte] == 0xD5u;
            check(guard_valid, "buffer-sync-partial-copy-destination-guards");
            auto *native = static_cast<D3DGPUBuffer *>(buffer.get());
            actual.fill(0xD5u);
            context.ReadBack(native->Resource(), actual.data() + 4u, 7u);
            check(std::memcmp(actual.data() + 4u, expected.data(), 7u) == 0 && actual[3] == 0xD5u && actual[11] == 0xD5u,
                  "native-sync-partial-copy-content-and-guards");
            u32 rejected = 0u;
            try { buffer->ReadBack(actual.data(), 0u); } catch (const std::invalid_argument &) { ++rejected; }
            try { buffer->ReadBack(actual.data(), 273u); } catch (const std::invalid_argument &) { ++rejected; }
            try { base_context.ReadBack(buffer.get(), nullptr, 1u); } catch (const std::invalid_argument &) { ++rejected; }
            try { base_context.ReadBackAsync(buffer.get(), {}); } catch (const std::invalid_argument &) { ++rejected; }
            check(rejected == 4u, "buffer-readback-invalid-inputs-rejected");
        }

        struct Completion
        {
            std::mutex _mutex;
            std::condition_variable _condition;
            bool _done = false;
            bool _matches = false;
            bool _worker_thread = false;
        };
        const auto caller_thread = std::this_thread::get_id();
        const auto wait_for_completion = [&](const std::shared_ptr<Completion> &completion, const char *name)
        {
            std::unique_lock lock(completion->_mutex);
            const bool completed = completion->_condition.wait_for(lock, std::chrono::seconds(10), [&] { return completion->_done; });
            check(completed && completion->_matches && completion->_worker_thread, name);
        };
        for (const auto memory : {RHI::EMemoryUsage::kGpuOnly, RHI::EMemoryUsage::kCpuUpload})
        {
            auto usage = RHI::EBufferUsage::kCopySource;
            if (memory == RHI::EMemoryUsage::kGpuOnly) usage |= RHI::EBufferUsage::kCopyDestination;
            const RHI::BufferDesc physical{16u, usage, memory};
            auto versioned = GPUBuffer::CreateSync(physical, "M8 version sequence and parallel recording");
            auto *native = static_cast<D3DGPUBuffer *>(versioned.get());
            const auto *base_resource = native->Resource().Get();
            const std::array<u32, 4> first{11u, 13u, 17u, 19u}, second{101u, 103u, 107u, 109u};
            versioned->SetPersistentData(reinterpret_cast<const u8 *>(first.data()), sizeof(first));
            const auto first_version = versioned->CurrentDataVersion();
            versioned->SetPersistentData(reinterpret_cast<const u8 *>(second.data()), sizeof(second));
            const auto second_version = versioned->CurrentDataVersion();
            ComPtr<ID3D12Resource> readback;
            const RHI::BufferDesc readback_desc{48u, RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kCpuReadback};
            check(static_cast<bool>(CreateCommittedBuffer(context.GetDevice(), readback_desc, readback.GetAddressOf())),
                  "version-sequence-independent-readback-allocation");
            const auto record_copy = [&](D3DCommandBuffer *command, const BufferDataVersion &version, u64 offset)
            {
                command->EnsureBufferVersion(native, version);
                versioned->RequireState(command, EResourceState::kCopySource);
                const D3DResource selected = command->ResolveBufferResource(native);
                command->RetainResource(readback.Get());
                command->NativeCmdList()->CopyBufferRegion(readback.Get(), offset, selected.Get(), 0u, sizeof(first));
            };
            auto sequence = RHICommandBufferPool::Get("M8 v1 v2 v1 copy sequence");
            auto *sequence_native = static_cast<D3DCommandBuffer *>(sequence.get());
            record_copy(sequence_native, first_version, 0u);
            record_copy(sequence_native, second_version, 16u);
            record_copy(sequence_native, first_version, 32u);
            check(memory != RHI::EMemoryUsage::kCpuUpload || native->Resource().Get() == base_resource,
                  "cpu-upload-version-selection-does-not-mutate-shared-base");
            base_context.WaitForFence(base_context.ExecuteRHICommandBuffers({sequence.get()}));
            const D3D12_RANGE range{0u, 48u}, no_write{0u, 0u};
            const u8 *mapped = nullptr;
            check(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(const_cast<u8 **>(&mapped)))), "version-sequence-map");
            const bool sequence_matches = std::memcmp(mapped, first.data(), sizeof(first)) == 0 &&
                std::memcmp(mapped + 16u, second.data(), sizeof(second)) == 0 && std::memcmp(mapped + 32u, first.data(), sizeof(first)) == 0;
            readback->Unmap(0u, &no_write);
            check(sequence_matches, "version-sequence-v1-v2-v1-gpu-copy-payloads");
            RHICommandBufferPool::Release(sequence);

            auto first_list = RHICommandBufferPool::Get("M8 parallel first upload version");
            auto second_list = RHICommandBufferPool::Get("M8 parallel second upload version");
            std::array<std::exception_ptr, 2> failures;
            std::thread first_thread([&]
            {
                try { record_copy(static_cast<D3DCommandBuffer *>(first_list.get()), first_version, 0u); }
                catch (...) { failures[0] = std::current_exception(); }
            });
            std::thread second_thread([&]
            {
                try { record_copy(static_cast<D3DCommandBuffer *>(second_list.get()), second_version, 16u); }
                catch (...) { failures[1] = std::current_exception(); }
            });
            first_thread.join();
            second_thread.join();
            for (const auto &failure : failures) if (failure) std::rethrow_exception(failure);
            QueueGate gate(context.GetDevice(), context.GetValidationQueue());
            const auto submitted = base_context.ExecuteRHICommandBuffers({second_list.get(), first_list.get()});
            check(base_context.GetFenceValueGPU() < submitted, "parallel-version-lists-held-in-flight-before-source-release");
            versioned.reset();
            gate.Release();
            base_context.WaitForFence(submitted);
            check(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(const_cast<u8 **>(&mapped)))), "parallel-version-lists-map");
            const bool parallel_matches = std::memcmp(mapped, first.data(), sizeof(first)) == 0 &&
                                          std::memcmp(mapped + 16u, second.data(), sizeof(second)) == 0;
            readback->Unmap(0u, &no_write);
            check(parallel_matches && !gate.Expired(), "parallel-version-lists-preserve-snapshots-after-wrapper-release");
            RHICommandBufferPool::Release(first_list);
            RHICommandBufferPool::Release(second_list);
        }
        for (const u32 size : {1u, 255u, 256u, 257u})
        {
            const RHI::BufferDesc physical{size, RHI::EBufferUsage::kUniform | RHI::EBufferUsage::kCopySource, RHI::EMemoryUsage::kCpuUpload};
            auto constant = GPUBuffer::CreateSync(physical, "M8 physical small constant");
            const u64 allocated = ((static_cast<u64>(size) + 255u) / 256u) * 256u;
            check(constant->GetRequestedSize() == size && constant->GetSize() == allocated &&
                  constant->NativeResource().As<ID3D12Resource>()->GetDesc().Width == allocated, "constant-requested-versus-native-padding");
            Vector<u8> bytes(size), actual(size);
            for (u32 byte = 0u; byte < size; ++byte) bytes[byte] = static_cast<u8>((size + byte * 7u) & 255u);
            constant->SetPersistentData(bytes.data(), size);
            constant->ReadBack(actual.data(), size);
            check(actual == bytes, "constant-upload-data-version-sync-readback");
            bytes[0] ^= 0x37u;
            constant->SetPersistentData(bytes.data(), 1u);
            constant->ReadBack(actual.data(), size);
            check(actual == bytes, "constant-partial-update-preserves-requested-suffix");
            for (auto &byte : bytes) byte ^= 0xAFu;
            constant->SetPersistentData(bytes.data(), size);
            auto completion = std::make_shared<Completion>();
            base_context.ReadBackAsync(constant.get(), [completion, bytes, caller_thread](u8 *mapped)
            {
                std::lock_guard lock(completion->_mutex);
                completion->_matches = std::memcmp(mapped, bytes.data(), bytes.size()) == 0;
                completion->_worker_thread = std::this_thread::get_id() != caller_thread;
                completion->_done = true;
                completion->_condition.notify_one();
            });
            wait_for_completion(completion, "constant-updated-upload-rename-async-readback");
            bool rejected = false;
            try { constant->ReadBack(actual.data(), size + 1u); } catch (const std::invalid_argument &) { rejected = true; }
            check(rejected, "constant-native-padding-does-not-extend-logical-range");
        }
        {
            const RHI::BufferDesc physical{257u, RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                           RHI::EMemoryUsage::kGpuOnly};
            auto gpu_only = GPUBuffer::CreateSync(physical, "M8 physical GPUOnly odd size");
            Vector<u8> bytes(257u), actual(257u);
            for (u32 byte = 0u; byte < bytes.size(); ++byte) bytes[byte] = static_cast<u8>((byte * 3u + 41u) & 255u);
            gpu_only->SetPersistentData(bytes.data(), 257u);
            gpu_only->ReadBack(actual.data(), 257u);
            check(actual == bytes && gpu_only->GetRequestedSize() == 257u && gpu_only->GetSize() == 257u,
                  "physical-gpu-only-odd-requested-bytes");
            const RHI::BufferDesc readback_desc{257u, RHI::EBufferUsage::kCopyDestination, RHI::EMemoryUsage::kCpuReadback};
            auto readback = GPUBuffer::CreateSync(readback_desc, "M8 physical readback fixed memory");
            D3D12_HEAP_PROPERTIES heap{};
            check(SUCCEEDED(readback->NativeResource().As<ID3D12Resource>()->GetHeapProperties(&heap, nullptr)) &&
                  heap.Type == D3D12_HEAP_TYPE_READBACK, "physical-readback-memory-selects-readback-heap");
            u32 rejected = 0u;
            try { readback->SetData(bytes.data(), 257u); } catch (const std::invalid_argument &) { ++rejected; }
            try { readback->ReadBack(actual.data(), 257u); } catch (const std::invalid_argument &) { ++rejected; }
            check(rejected == 2u, "physical-readback-rejects-upload-and-copy-source");
        }
        {
            BufferDesc counter_desc;
            counter_desc._target = EGPUBufferTarget::kAppend;
            counter_desc._size = 64u;
            counter_desc._element_num = 16u;
            counter_desc._element_size = sizeof(u32);
            auto counter = GPUBuffer::CreateSync(counter_desc, "M8 separate append counter");
            base_context.WaitForGpu();
            check(counter->IsReady(), "append-wrapper-ready-after-creation-fence");
            auto *native = static_cast<D3DGPUBuffer *>(counter.get());
            check(native->CounterResource().Get() != nullptr && native->CounterResource().Get() != native->Resource().Get() &&
                  native->CounterResource()._state_id != native->Resource()._state_id && counter->GetRequestedSize() == 64u,
                  "append-counter-has-independent-resource-state-and-requested-bytes");
            counter->SetCounter(9u);
            u32 value = 0u;
            context.ReadBack(native->CounterResource(), reinterpret_cast<u8 *>(&value), sizeof(value));
            check(value == 9u, "append-counter-reset-and-fence-readback");
            const RHI::BufferDesc destination_desc{64u, RHI::EBufferUsage::kCopySource | RHI::EBufferUsage::kCopyDestination,
                                                  RHI::EMemoryUsage::kGpuOnly};
            auto destination = GPUBuffer::CreateSync(destination_desc, "M8 counter copy destination");
            const RHI::BufferDesc read_only_desc{64u, RHI::EBufferUsage::kCopySource, RHI::EMemoryUsage::kCpuUpload};
            auto read_only = GPUBuffer::CreateSync(read_only_desc, "M8 counter copy read-only destination");
            GpuResourceRegistry::Get().Sync(base_context.GetFenceValueGPU());
            const auto copy_counter = [&](GPUBuffer *source, GPUBuffer *target, u32 offset, bool should_reject)
            {
                auto recording = RHICommandBufferPool::Get("M8 checked counter copy");
                CommandCopyCounter packet{};
                packet._src = source->TypedHandle<BufferTag>();
                packet._dst = target->TypedHandle<BufferTag>();
                packet._dst_offset = offset;
                bool rejected = false;
                try { base_context.ProcessGpuCommand(&packet, recording.get()); }
                catch (const std::invalid_argument &) { rejected = true; }
                if (!rejected) base_context.WaitForFence(base_context.ExecuteRHICommandBuffers({recording.get()}));
                RHICommandBufferPool::Release(recording);
                check(rejected == should_reject, should_reject ? "counter-copy-invalid-usage-offset-or-source-rejected" : "counter-copy-valid-offset-submitted");
            };
            for (const u32 offset : {0u, 4u, 60u}) copy_counter(counter.get(), destination.get(), offset, false);
            for (const u32 offset : {1u, 61u, UINT32_MAX}) copy_counter(counter.get(), destination.get(), offset, true);
            copy_counter(destination.get(), destination.get(), 0u, true);
            copy_counter(counter.get(), read_only.get(), 0u, true);
            std::array<u32, 16> result{};
            destination->ReadBack(reinterpret_cast<u8 *>(result.data()), sizeof(result));
            check(result[0] == 9u && result[1] == 9u && result[15] == 9u, "counter-copy-native-payload-at-first-middle-last-offsets");
        }
        for (u32 iteration = 0u; iteration < iterations; ++iteration)
        {
            auto completion = std::make_shared<Completion>();
            auto actual = std::make_shared<std::array<u8, 272>>();
            QueueGate gate(context.GetDevice(), context.GetValidationQueue());
            buffer->ReadBackAsync(actual->data(), static_cast<u32>(actual->size()), [completion, actual, expected, caller_thread]
            {
                std::lock_guard lock(completion->_mutex);
                completion->_matches = *actual == expected;
                completion->_worker_thread = std::this_thread::get_id() != caller_thread;
                completion->_done = true;
                completion->_condition.notify_one();
            });
            {
                std::lock_guard lock(completion->_mutex);
                check(!completion->_done, "buffer-async-callback-waits-for-own-copy-fence");
            }
            gate.Release();
            {
                std::unique_lock lock(completion->_mutex);
                const bool completed = completion->_condition.wait_for(lock, std::chrono::seconds(10), [&] { return completion->_done; });
                check(completed && completion->_matches && completion->_worker_thread && !gate.Expired(),
                      "buffer-async-wrapper-content-and-worker-callback");
            }
        }
        {
            auto completion = std::make_shared<Completion>();
            base_context.ReadBackAsync(buffer.get(), [completion, expected, caller_thread](u8 *mapped)
            {
                std::lock_guard lock(completion->_mutex);
                completion->_matches = std::memcmp(mapped, expected.data(), expected.size()) == 0;
                completion->_worker_thread = std::this_thread::get_id() != caller_thread;
                completion->_done = true;
                completion->_condition.notify_one();
            });
            buffer.reset();
            std::unique_lock lock(completion->_mutex);
            const bool completed = completion->_condition.wait_for(lock, std::chrono::seconds(10), [&] { return completion->_done; });
            check(completed && completion->_matches && completion->_worker_thread, "context-async-retains-source-and-callback-values");
        }
        std::ofstream(output / "buffer-readback-summary.json") << "{\"checks\":" << checks << ",\"iterations\":" << iterations
            << ",\"result\":\"PASS\"}\n";
    }
}
