#pragma once

#include "RHI/DX12/D3DBuffer.h"
#include "RHI/DX12/GPUResourceManager.h"
#include "RhiBaselineValidation.h"
#include <cstring>
#include <d3dcompiler.h>
#include <memory>
#include <random>
#include <type_traits>

namespace Ailu::Tests
{
    struct PageComputeProgram
    {
        Microsoft::WRL::ComPtr<ID3D12RootSignature> _root;
        Microsoft::WRL::ComPtr<ID3D12PipelineState> _pso;
        explicit PageComputeProgram(ID3D12Device *device)
        {
            D3D12_ROOT_PARAMETER parameters[2]{};
            parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
            parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_UAV;
            D3D12_ROOT_SIGNATURE_DESC root_desc{2u, parameters, 0u, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
            Microsoft::WRL::ComPtr<ID3DBlob> signature, errors, code;
            RequirePool(SUCCEEDED(D3D12SerializeRootSignature(&root_desc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, &errors)), "PAGE root signature serialize");
            RequirePool(SUCCEEDED(device->CreateRootSignature(0u, signature->GetBufferPointer(), signature->GetBufferSize(), IID_PPV_ARGS(&_root))),
                        "PAGE root signature create");
            const char *source = R"(cbuffer Input : register(b0) { uint4 words[16]; };
RWByteAddressBuffer output_buffer : register(u0);
[numthreads(64,1,1)] void Main(uint3 id : SV_DispatchThreadID) { output_buffer.Store(id.x * 4, words[id.x / 4][id.x % 4]); })";
            RequirePool(SUCCEEDED(D3DCompile(source, std::strlen(source), "PageLeaseOracle", nullptr, nullptr, "Main", "cs_5_0", D3DCOMPILE_ENABLE_STRICTNESS,
                                             0u, &code, &errors)),
                        "PAGE numerical compute shader compile");
            D3D12_COMPUTE_PIPELINE_STATE_DESC pso_desc{};
            pso_desc.pRootSignature = _root.Get();
            pso_desc.CS = {code->GetBufferPointer(), code->GetBufferSize()};
            RequirePool(SUCCEEDED(device->CreateComputePipelineState(&pso_desc, IID_PPV_ARGS(&_pso))), "PAGE compute PSO create");
        }
    };
    struct PageDispatch
    {
        Ref<Render::RHICommandBuffer> _command;
        Microsoft::WRL::ComPtr<ID3D12Resource> _readback;
    };
    template<typename Bind>
    PageDispatch RecordPageDispatch(PageComputeProgram &program, ID3D12Device *device, u32 identity, Bind &&bind)
    {
        using namespace Render;
        using namespace RHI::DX12;
        PageDispatch result{RHICommandBufferPool::Get("PAGE exact slice GPU oracle"), CreateCpuBuffer(device, D3D12_HEAP_TYPE_READBACK)};
        auto output = CreateBaselineResource(device, identity);
        auto *command = static_cast<D3DCommandBuffer *>(result._command.get());
        command->RetainPipelineObject(program._root.Get());
        command->NativeCmdList()->SetComputeRootSignature(program._root.Get());
        command->SetComputePipelineState(program._pso.Get());
        command->RequireState(output, EResourceState::kUnorderedAccess);
        command->NativeCmdList()->SetComputeRootUnorderedAccessView(1u, output.Get()->GetGPUVirtualAddress());
        bind(command);
        command->NativeCmdList()->Dispatch(1u, 1u, 1u);
        command->RequireState(output, EResourceState::kCopySource);
        command->RetainResource(result._readback.Get());
        command->NativeCmdList()->CopyBufferRegion(result._readback.Get(), 0u, output.Get(), 0u, 256u);
        return result;
    }
    inline void FillPageWords(void *destination, u32 seed)
    {
        auto *words = static_cast<u32 *>(destination);
        for (u32 index = 0u; index < 64u; ++index) words[index] = seed + index;
    }
    inline void CheckPageWords(ID3D12Resource *readback, u32 seed, const char *label, std::ofstream &csv)
    {
        const D3D12_RANGE range{0u, 256u}, no_write{0u, 0u};
        u32 *words = nullptr;
        RequirePool(SUCCEEDED(readback->Map(0u, &range, reinterpret_cast<void **>(&words))), "PAGE readback Map");
        bool valid = true;
        for (u32 index = 0u; index < 64u; ++index)
        {
            csv << label << ',' << index << ',' << words[index] << ',' << seed + index << '\n';
            valid &= words[index] == seed + index;
        }
        readback->Unmap(0u, &no_write);
        RequirePool(valid, "PAGE root CBV GPU payload differs from independent CPU sentinel");
    }
    inline u64 PageConstantAddress(Render::ConstantBuffer *constant)
    {
        auto *native = constant->NativeResource().As<ID3D12Resource>();
        const D3D12_RANGE no_read{0u, 0u};
        void *base = nullptr;
        RequirePool(native && SUCCEEDED(native->Map(0u, &no_read, &base)), "PAGE CB native page Map");
        const auto pointer = reinterpret_cast<std::uintptr_t>(constant->GetData()), start = reinterpret_cast<std::uintptr_t>(base);
        const bool valid = pointer >= start && pointer - start < native->GetDesc().Width;
        native->Unmap(0u, &no_read);
        RequirePool(valid, "PAGE CB address not inside native page");
        return native->GetGPUVirtualAddress() + pointer - start;
    }
    inline std::weak_ptr<void> RunUploadPageValidation(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        using namespace RHI::DX12;
        static_assert(!std::is_copy_constructible_v<GpuResourceManager::Allocation> && std::is_nothrow_move_constructible_v<GpuResourceManager::Allocation>);
        auto &context = GraphicsContext::Get();
        auto &native = static_cast<D3DContext &>(context);
        auto *device = native.GetDevice();
        context.EndFrame();
        context.WaitForGpu();
        RHICommandBufferPool::ReleaseCompletedTrackedResources();
        u64 checks = 0u, guard_allocations = 0u, concurrent_allocations = 0u, peak_pages = 0u, released_large_bytes = 0u;
        const auto check = [&](bool valid, const char *message)
        {
            ++checks;
            RequirePool(valid, message);
        };
        {
            GpuResourceManager manager(device);
            auto first = manager.Allocate(257u), second = manager.Allocate(511u);
            check(first._size == 512u && second._size == 512u && first.NativeResource() == second.NativeResource() && first._gpu_ptr % 256u == 0u &&
                          second._gpu_ptr - first._gpu_ptr == second._offset - first._offset &&
                          static_cast<u8 *>(second._cpu_ptr) - static_cast<u8 *>(first._cpu_ptr) == second._offset - first._offset,
                  "PAGE-01 shared native/CPU/GPU address alignment");
            std::memset(first._cpu_ptr, 0xA5, first._size);
            std::memset(second._cpu_ptr, 0x5A, second._size);
            for (u64 byte = 0u; byte < first._size; ++byte)
                check(static_cast<u8 *>(first._cpu_ptr)[byte] == 0xA5u && static_cast<u8 *>(second._cpu_ptr)[byte] == 0x5Au,
                      "PAGE-01 neighboring slice guard changed");
            const auto identity = first._allocation_id;
            auto moved = std::move(first);
            check(first._allocation_id == 0u && !first.Lease() && first._cpu_ptr == nullptr && first._gpu_ptr == 0u && moved._allocation_id == identity,
                  "PAGE-01 move invalidates token");
            manager.Free(std::move(moved));
            manager.Free(std::move(second));
            check(manager.ReleaseSpace() == 1024u && manager.CaptureStats()._allocation_count == 0u, "PAGE-01 exact return accounting");
            auto earlier = manager.Allocate(GpuResourceManager::kPerPageSize), later = manager.Allocate(GpuResourceManager::kPerPageSize);
            auto pending_earlier = earlier.Lease();
            earlier.Reset();
            later.Reset();
            check(manager.ReleaseSpace() == GpuResourceManager::kPerPageSize && manager.CaptureStats()._allocation_count == 1u,
                  "PAGE-01 expired later identity blocked behind older pending lease");
            pending_earlier.reset();
            check(manager.ReleaseSpace() == GpuResourceManager::kPerPageSize, "PAGE-01 non-FIFO final lease return");
        }
        {
            GpuResourceManager manager(device);
            std::array<GpuResourceManager::Allocation, 4> chunks;
            for (auto &chunk: chunks) chunk = manager.Allocate(524288u);
            auto second_page = manager.Allocate(786432u);
            const auto second_id = second_page._page_id;
            chunks[0].Reset();
            chunks[2].Reset();
            manager.ReleaseSpace();
            auto selected = manager.Allocate(786432u);
            check(selected._page_id == second_id && manager.CaptureStats()._page_count == 2u, "PAGE-02 fragmented first page skipped for second page");
            for (auto &chunk: chunks) chunk.Reset();
            second_page.Reset();
            selected.Reset();
            manager.ReleaseSpace();
            check(manager.CaptureStats()._allocation_count == 0u, "PAGE-02 fragmented ranges fully restored");
        }
        {
            GpuResourceManager manager(device);
            auto full = manager.Allocate(GpuResourceManager::kPerPageSize);
            check(manager.CaptureStats()._available_bytes == 0u, "PAGE-03 exact native page fit");
            full.Reset();
            released_large_bytes = manager.ReleaseSpace();
            check(released_large_bytes == GpuResourceManager::kPerPageSize, "PAGE-03 u64 released bytes exceed old u16");
            auto oversized = manager.Allocate(GpuResourceManager::kPerPageSize + 1u);
            check(oversized._size == GpuResourceManager::kPerPageSize + 256u && oversized.NativeResource()->GetDesc().Width == oversized._size,
                  "PAGE-03 legal request larger than default page");
            oversized.Reset();
            manager.ReleaseSpace();
            check(manager.CaptureStats()._page_count == 1u, "PAGE-03 empty oversized page trimmed");
            for (u32 invalid = 0u; invalid < 4u; ++invalid)
            {
                bool rejected = false;
                try
                {
                    auto bad = invalid == 0u   ? manager.Allocate(0u)
                               : invalid == 1u ? manager.Allocate(UINT64_MAX)
                               : invalid == 2u ? manager.Allocate(256u, D3D12_HEAP_TYPE_DEFAULT)
                                               : manager.Allocate(256u, D3D12_HEAP_TYPE_UPLOAD, 0u);
                }
                catch (const std::invalid_argument &)
                {
                    rejected = true;
                }
                check(rejected && manager.CaptureStats()._allocation_count == 0u && manager.CaptureStats()._page_count == 1u,
                      "PAGE-03 invalid input changed pool");
            }
            for (const auto fault: {GpuResourceManager::EValidationAllocationFault::kBeforeNativeCreate,
                                    GpuResourceManager::EValidationAllocationFault::kBeforeMap, GpuResourceManager::EValidationAllocationFault::kBeforeRecord})
            {
                GpuResourceManager failure(device);
                failure.SetValidationAllocationFault(fault);
                bool rejected = false;
                try
                {
                    auto bad = failure.Allocate(256u);
                }
                catch (const std::bad_alloc &)
                {
                    rejected = true;
                }
                auto stats = failure.CaptureStats();
                check(rejected && stats._page_count == 0u && stats._allocation_count == 0u && stats._capacity_bytes == 0u,
                      "PAGE-03 injected rollback leaked publication");
                auto retry = failure.Allocate(256u);
                retry.Reset();
                check(failure.ReleaseSpace() == 256u, "PAGE-03 retry after injected allocation failure");
            }
        }
        {
            GpuResourceManager manager(device);
            std::mt19937 random(seed);
            for (u32 round = 0u; round < 64u; ++round)
            {
                std::vector<GpuResourceManager::Allocation> live;
                live.reserve(32u);
                for (u32 index = 0u; index < 32u; ++index)
                {
                    live.push_back(manager.Allocate(1u + random() % 65536u));
                    std::memset(live.back()._cpu_ptr, static_cast<int>((round + index) % 251u), live.back()._size);
                    ++guard_allocations;
                }
                peak_pages = std::max(peak_pages, manager.CaptureStats()._page_count);
                for (u32 index = 0u; index < live.size(); ++index)
                {
                    const auto *bytes = static_cast<const u8 *>(live[index]._cpu_ptr);
                    bool valid = true;
                    for (u64 byte = 0u; byte < live[index]._size; ++byte) valid &= bytes[byte] == (round + index) % 251u;
                    check(valid, "PAGE-04 random mapped guard corrupted");
                }
                std::shuffle(live.begin(), live.end(), random);
                live.clear();
                manager.ReleaseSpace();
                auto stats = manager.CaptureStats();
                check(stats._allocation_count == 0u && stats._page_count <= 2u && stats._available_bytes == stats._capacity_bytes,
                      "PAGE-04 empty pool unbounded or capacity lost");
            }
        }
        {
            GpuResourceManager manager(device);
            std::atomic<u64> completed{0u};
            std::exception_ptr failure;
            std::mutex failure_mutex;
            std::vector<std::thread> workers;
            for (u32 worker = 0u; worker < 4u; ++worker)
                workers.emplace_back(
                        [&, worker]
                        {
                            try
                            {
                                for (u32 round = 0u; round < 128u; ++round)
                                {
                                    std::array<GpuResourceManager::Allocation, 8> live;
                                    for (u32 index = 0u; index < live.size(); ++index)
                                    {
                                        live[index] = manager.Allocate(256u + ((round + index + worker) % 32u) * 256u);
                                        std::memset(live[index]._cpu_ptr, worker + 1u, live[index]._size);
                                    }
                                    for (auto &allocation: live)
                                    {
                                        const auto *bytes = static_cast<const u8 *>(allocation._cpu_ptr);
                                        for (u64 byte = 0u; byte < allocation._size; ++byte)
                                            RequirePool(bytes[byte] == worker + 1u, "PAGE-07 concurrent slice guard corruption");
                                        ++completed;
                                    }
                                }
                            }
                            catch (...)
                            {
                                std::lock_guard lock(failure_mutex);
                                if (!failure) failure = std::current_exception();
                            }
                        });
            for (auto &worker: workers) worker.join();
            if (failure) std::rethrow_exception(failure);
            manager.ReleaseSpace();
            concurrent_allocations = completed.load();
            const auto stats = manager.CaptureStats();
            check(concurrent_allocations == 4096u && stats._allocation_count == 0u && stats._page_count <= 2u &&
                          stats._available_bytes == stats._capacity_bytes,
                  "PAGE-07 concurrent create/reclaim count or capacity mismatch");
        }
        for (u32 cycle = 0u; cycle < 2u; ++cycle)
        {
            std::weak_ptr<void> observed;
            {
                GpuResourceManager manager(device);
                auto allocation = manager.Allocate(256u);
                observed = allocation.Lease();
                allocation.Reset();
                manager.ReleaseSpace();
            }
            check(observed.expired(), "PAGE-07 local manager shutdown/init retained lease");
        }
        PageComputeProgram program(device);
        u32 dispatch_id = 0x00B20000u;
        std::ofstream samples(directory / "page-gpu-words.csv");
        samples << "case,word,actual,expected\n";
        const auto bind_slice = [](D3DCommandBuffer *command, const GpuResourceManager::Allocation &allocation)
        {
            command->RetainConstantBufferSlice(allocation.Lease());
            command->NativeCmdList()->SetComputeRootConstantBufferView(0u, allocation._gpu_ptr);
        };
        u64 gated_first = 0u, gated_last = 0u, blocked_completed = 0u;
        bool reused_after_completion = false;
        {
            GpuResourceManager manager(device);
            auto first = manager.Allocate(GpuResourceManager::kPerPageSize);
            const auto old_page = first._page_id, old_address = first._gpu_ptr, old_identity = first._allocation_id;
            FillPageWords(first._cpu_ptr, 0xB2001000u);
            auto a = RecordPageDispatch(program, device, dispatch_id++, [&](auto *command) { bind_slice(command, first); });
            std::weak_ptr<void> old_lease = first.Lease();
            first.Reset();
            check(manager.ReleaseSpace() == 0u && !old_lease.expired(), "PAGE-06 early recording lost slice before submission");
            auto replacement = manager.Allocate(GpuResourceManager::kPerPageSize);
            FillPageWords(replacement._cpu_ptr, 0xB2002000u);
            check(replacement._gpu_ptr != old_address, "PAGE-06 CPU owner release reused pending slice");
            auto b = RecordPageDispatch(program, device, dispatch_id++, [&](auto *command) { bind_slice(command, replacement); });
            replacement.Reset();
            {
                QueueGate gate(device, native.GetValidationQueue());
                gated_first = context.ExecuteRHICommandBuffers({b._command.get()});
                gated_last = context.ExecuteRHICommandBuffers({a._command.get()});// Record A first, execute B first.
                blocked_completed = context.GetFenceValueGPU();
                RHICommandBufferPool::Release(a._command);
                RHICommandBufferPool::Release(b._command);
                check(!gate.Expired() && blocked_completed < gated_first && gated_first < gated_last && !old_lease.expired() && manager.ReleaseSpace() == 0u,
                      "PAGE-05 actual QueueGate/Fence failed to retain old slice");
                auto while_blocked = manager.Allocate(GpuResourceManager::kPerPageSize);
                check(while_blocked._gpu_ptr != old_address, "PAGE-05 submitted incomplete slice reused");
                while_blocked.Reset();
                manager.ReleaseSpace();
                gate.Release();
                context.WaitForFence(gated_last);
                check(!gate.Expired() && context.GetFenceValueGPU() >= gated_last, "PAGE-05 gate release did not complete actual Fence");
            }
            CheckPageWords(a._readback.Get(), 0xB2001000u, "early_record_A", samples);
            CheckPageWords(b._readback.Get(), 0xB2002000u, "reverse_submit_B", samples);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            manager.ReleaseSpace();
            check(old_lease.expired(), "PAGE-05 completed command did not release slice");
            auto reused = manager.Allocate(GpuResourceManager::kPerPageSize);
            reused_after_completion = reused._page_id == old_page && reused._gpu_ptr == old_address && reused._allocation_id != old_identity;
            check(reused_after_completion, "PAGE-05 safe completion did not permit actual range reuse");
            reused.Reset();
            manager.ReleaseSpace();
            auto canceled = manager.Allocate(GpuResourceManager::kPerPageSize);
            const auto canceled_address = canceled._gpu_ptr;
            auto c = RecordPageDispatch(program, device, dispatch_id++, [&](auto *command) { bind_slice(command, canceled); });
            std::weak_ptr<void> canceled_lease = canceled.Lease();
            canceled.Reset();
            check(manager.ReleaseSpace() == 0u, "PAGE-06 canceled fixture lost pending lease");
            RHICommandBufferPool::Release(c._command);
            manager.ReleaseSpace();
            auto after_cancel = manager.Allocate(GpuResourceManager::kPerPageSize);
            check(canceled_lease.expired() && after_cancel._gpu_ptr == canceled_address, "PAGE-06 cancel without submit did not return exact slice");
        }
        {// Exercise the actual D3DConstantBuffer BindImpl, independently of a manual token bind.
            auto *manager = GpuResourceManager::Get();
            manager->ReleaseSpace();
            auto first = std::make_unique<D3DConstantBuffer>(256u);
            first->Upload(&context, nullptr, nullptr);
            FillPageWords(first->GetData(), 0xB2003000u);
            const auto first_address = PageConstantAddress(first.get());
            BindParams params{};
            params._slot = 0u;
            params._is_compute_pipeline = true;
            auto a = RecordPageDispatch(program, device, dispatch_id++, [&](auto *command) { first->Bind(command, params); });
            first.reset();
            manager->ReleaseSpace();
            auto second = std::make_unique<D3DConstantBuffer>(256u);
            second->Upload(&context, nullptr, nullptr);
            FillPageWords(second->GetData(), 0xB2004000u);
            check(PageConstantAddress(second.get()) != first_address, "PAGE-06 D3DConstantBuffer BindImpl failed exact pending lease");
            auto b = RecordPageDispatch(program, device, dispatch_id++, [&](auto *command) { second->Bind(command, params); });
            second.reset();
            context.WaitForFence(context.ExecuteRHICommandBuffers({a._command.get(), b._command.get()}));
            CheckPageWords(a._readback.Get(), 0xB2003000u, "wrapper_old", samples);
            CheckPageWords(b._readback.Get(), 0xB2004000u, "wrapper_new", samples);
            RHICommandBufferPool::Release(a._command);
            RHICommandBufferPool::Release(b._command);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            manager->ReleaseSpace();
            auto &frame_pool = FrameResourceManager::Get();
            frame_pool.NewFrame(frame_pool.GetActiveFrameId() == ~u64(0) ? 0u : frame_pool.GetActiveFrameId() + 1u);
            const auto slot = frame_pool.GetActiveFrameSlot();
            const auto cycle_slot = [&]
            {
                for (u32 step = 0u; step < FrameResourceManager::kFrameResourceSlotCount; ++step)
                {
                    frame_pool.NewFrame(frame_pool.GetActiveFrameId() == ~u64(0) ? 0u : frame_pool.GetActiveFrameId() + 1u);
                }
                check(frame_pool.GetActiveFrameSlot() == slot, "PAGE-06 actual frame slot cycle mismatch");
            };
            auto *pooled = ConstBufferPool::Acquire(256u);
            FillPageWords(pooled->GetData(), 0xB2005000u);
            auto pending = RecordPageDispatch(program, device, dispatch_id++, [&](auto *command) { pooled->Bind(command, params); });
            cycle_slot();
            auto *other = ConstBufferPool::Acquire(256u);
            FillPageWords(other->GetData(), 0xB2006000u);
            check(other != pooled && reinterpret_cast<u32 *>(pooled->GetData())[0] == 0xB2005000u, "PAGE-06 pool reused storage retained by pending recording");
            RHICommandBufferPool::Release(pending._command);
            cycle_slot();
            auto *after_cancel = ConstBufferPool::Acquire(256u);
            check(after_cancel == pooled || after_cancel == other, "PAGE-06 pool storage did not become reusable after cancellation");
            cycle_slot();
        }
        {
            GpuResourceManager manager(device);
            auto allocation = manager.Allocate(GpuResourceManager::kPerPageSize);
            FillPageWords(allocation._cpu_ptr, 0xB2007000u);
            auto retry = RecordPageDispatch(program, device, dispatch_id++, [&](auto *command) { bind_slice(command, allocation); });
            std::weak_ptr<void> lease = allocation.Lease();
            allocation.Reset();
            native.SetValidationSubmissionFault(D3DContext::EValidationSubmissionFault::kBeforeExecute);
            bool rejected = false;
            try
            {
                context.ExecuteRHICommandBuffers({retry._command.get()});
            }
            catch (const std::runtime_error &)
            {
                rejected = true;
            }
            check(rejected && !native.ValidationSubmissionStopped() && !lease.expired() && manager.ReleaseSpace() == 0u,
                  "PAGE-06 pre-execute failure released retryable slice");
            context.WaitForFence(context.ExecuteRHICommandBuffers({retry._command.get()}));
            CheckPageWords(retry._readback.Get(), 0xB2007000u, "pre_execute_retry", samples);
            RHICommandBufferPool::Release(retry._command);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            manager.ReleaseSpace();
            check(lease.expired(), "PAGE-06 successful retry completion retained slice");
        }
        std::weak_ptr<void> unfenced_lease;
        {// Last case deliberately fail-stops the queue; normal Application Finalize owns the final command lease.
            GpuResourceManager manager(device);
            auto allocation = manager.Allocate(GpuResourceManager::kPerPageSize);
            FillPageWords(allocation._cpu_ptr, 0xB2008000u);
            const auto address = allocation._gpu_ptr;
            auto failed = RecordPageDispatch(program, device, dispatch_id++, [&](auto *command) { bind_slice(command, allocation); });
            unfenced_lease = allocation.Lease();
            allocation.Reset();
            native.SetValidationSubmissionFault(D3DContext::EValidationSubmissionFault::kAfterExecute);
            bool rejected = false;
            try
            {
                context.ExecuteRHICommandBuffers({failed._command.get()});
            }
            catch (const std::runtime_error &)
            {
                rejected = true;
            }
            RHICommandBufferPool::Release(failed._command);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            check(rejected && native.ValidationSubmissionStopped() && !failed._command->IsReady() && !unfenced_lease.expired() && manager.ReleaseSpace() == 0u,
                  "PAGE-06 executed unsignaled slice was released");
            auto replacement = manager.Allocate(GpuResourceManager::kPerPageSize);
            FillPageWords(replacement._cpu_ptr, 0xB2009000u);
            check(replacement._gpu_ptr != address, "PAGE-06 fail-stop reused old slice");
            context.WaitForGpu();
            CheckPageWords(failed._readback.Get(), 0xB2008000u, "after_execute_failure", samples);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            check(!unfenced_lease.expired() && !failed._command->IsReady(), "PAGE-06 explicit drain incorrectly unpinned unsignaled recording");
        }
        samples.flush();
        check(samples.good(), "PAGE GPU CSV write failed");
        std::ofstream(directory / "page-summary.json")
                << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"cases\":7,\"guard_allocations\":" << guard_allocations
                << ",\"concurrent_allocations\":" << concurrent_allocations << ",\"peak_guard_pages\":" << peak_pages
                << ",\"released_large_bytes\":" << released_large_bytes << ",\"gpu_words\":384,\"gated_first\":" << gated_first
                << ",\"gated_last\":" << gated_last << ",\"blocked_completed\":" << blocked_completed
                << ",\"reused_after_completion\":" << (reused_after_completion ? "true" : "false")
                << ",\"unfenced_pinned_before_shutdown\":" << (!unfenced_lease.expired() ? "true" : "false") << ",\"injected_allocation_failures\":3}\n";
        return unfenced_lease;
#else
        throw std::runtime_error("UPLOAD-PAGE requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
