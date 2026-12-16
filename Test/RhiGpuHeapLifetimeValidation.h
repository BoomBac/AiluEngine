#pragma once

#include "RHI/DX12/D3DContext.h"
#include "RHI/DX12/D3DGpuMemoryAllocator.h"
#include "RHI/DX12/D3DTextureView.h"
#include "RhiGpuHeapValidation.h"
#include <fstream>
#include <thread>

namespace Ailu::Tests
{
#if defined(_DEBUG)
    namespace GpuHeapLifetimeValidation
    {
        using namespace Render;
        using namespace RHI;
        using namespace RHI::DX12;
        using namespace GpuHeapValidation;

        struct Buffer
        {
            D3DResource _resource;
            GpuAllocationInfo _allocation;
        };

        inline Buffer CreateBuffer(D3DContext &context, u64 size, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE,
                                   D3D12_RESOURCE_STATES initial_state = D3D12_RESOURCE_STATE_COMMON)
        {
            const auto desc = BuildBufferDesc(context.GetDevice(), size);
            auto native_desc = desc;
            native_desc.Flags |= flags;
            auto result = context.GpuMemoryAllocator().CreateResource({native_desc, EGpuHeapClass::kBuffer, initial_state, nullptr});
            RequirePool(static_cast<bool>(result) && result._allocation._kind == EGpuAllocationKind::kPlaced,
                        result._error == nullptr ? "GPU-HEAP-LIFE buffer was not placed" : result._error);
            const auto allocation = result._allocation;
            return {D3DResource(std::move(result._resource)), allocation};
        }

        inline D3DResource CreateTexture(D3DContext &context, const RHI::TextureDesc &desc, GpuAllocationInfo &allocation)
        {
            D3D12_RESOURCE_DESC native_desc{};
            RequirePool(BuildTextureResourceDesc(context.GetDevice(), desc, native_desc) == nullptr,
                        "GPU-HEAP-LIFE texture descriptor failed factory validation");
            auto result = context.GpuMemoryAllocator().CreateResource({native_desc, EGpuHeapClass::kTexture, D3D12_RESOURCE_STATE_COMMON, nullptr});
            RequirePool(static_cast<bool>(result) && result._allocation._kind == EGpuAllocationKind::kPlaced,
                        result._error == nullptr ? "GPU-HEAP-LIFE texture was not placed" : result._error);
            allocation = result._allocation;
            return D3DResource(std::move(result._resource));
        }

        inline GpuAllocationInfo QueryAllocation(D3DContext &context, ID3D12Resource *resource)
        {
            GpuAllocationInfo allocation;
            RequirePool(context.GpuMemoryAllocator().TryGetAllocationInfo(resource, allocation), "GPU-HEAP-LIFE native resource has no live allocation record");
            return allocation;
        }

        inline void Collect(D3DContext &context)
        {
            Render::GraphicsContext::Get().WaitForGpu();
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            context.CollectRetiredResourceStates();
        }

        inline void RecordCopyOracle(D3DCommandBuffer *command, const D3DResource &resource, ID3D12Resource *upload, ID3D12Resource *readback, u64 size)
        {
            command->RetainResource(resource.Get());
            command->RetainResource(upload);
            command->RetainResource(readback);
            command->RequireState(resource, EResourceState::kCopyDest);
            command->NativeCmdList()->CopyBufferRegion(resource.Get(), 0u, upload, 0u, size);
            command->RequireState(resource, EResourceState::kCopySource);
            command->NativeCmdList()->CopyBufferRegion(readback, 0u, resource.Get(), 0u, size);
        }

        inline void WriteWords(ID3D12Resource *upload, std::vector<u32> &expected, u32 seed)
        {
            for (u32 index = 0u; index < expected.size(); ++index) expected[index] = seed + index * 19u;
            UploadBytes(upload, reinterpret_cast<const u8 *>(expected.data()), expected.size() * sizeof(u32));
        }

        inline void ExportWords(const std::filesystem::path &path, const char *name, ID3D12Resource *readback, const std::vector<u32> &expected)
        {
            std::vector<u32> actual(expected.size());
            ReadBytes(readback, reinterpret_cast<u8 *>(actual.data()), actual.size() * sizeof(u32));
            std::ofstream csv(path);
            csv << "resource,index,expected,actual\n";
            for (u32 index = 0u; index < actual.size(); ++index) csv << name << ',' << index << ',' << expected[index] << ',' << actual[index] << '\n';
            RequirePool(actual == expected, "GPU-HEAP-LIFE GPU payload differs from its independent CPU oracle");
        }

        inline bool NonOverlapping(const GpuAllocationInfo &a, const GpuAllocationInfo &b)
        {
            return a._heap_id != b._heap_id || a._offset + a._size <= b._offset || b._offset + b._size <= a._offset;
        }

        inline void WriteAllocation(std::ofstream &stream, const char *test_case, const GpuAllocationInfo &allocation, u64 fence = 0u, u64 completed = 0u,
                                    u64 retiring = 0u)
        {
            stream << test_case << ',' << allocation._allocation_id << ',' << allocation._heap_id << ',' << allocation._offset << ',' << allocation._size << ','
                   << fence << ',' << completed << ',' << retiring << '\n';
        }

        inline void RunLifeA(D3DContext &context, std::ofstream &checks, std::ofstream &allocations_csv, u64 &check_count)
        {
            auto check = [&](bool condition, const char *name)
            {
                ++check_count;
                checks << "LIFE-A," << name << ',' << (condition ? "PASS" : "FAIL") << '\n';
                RequirePool(condition, name);
            };
            const auto before = context.GpuMemoryAllocator().GetStats();
            auto raw_owner = CreateBuffer(context, 64ull * 1024ull);
            const auto original = raw_owner._allocation;
            WriteAllocation(allocations_csv, "LIFE-A-raw", original);
            Microsoft::WRL::ComPtr<ID3D12Resource> raw_com = raw_owner._resource._resource;
            raw_owner._resource.Reset();
            const auto raw_info = QueryAllocation(context, raw_com.Get());
            check(raw_info._allocation_id == original._allocation_id, "raw COM retain changed allocation identity");

            auto blocker = CreateBuffer(context, 64ull * 1024ull);
            WriteAllocation(allocations_csv, "LIFE-A-blocker", blocker._allocation);
            check(NonOverlapping(original, blocker._allocation), "raw COM holder range was reused");
            raw_com.Reset();
            context.CollectRetiredResourceStates();
            check(context.GpuMemoryAllocator().GetStats()._classes[ClassIndex(EGpuHeapClass::kBuffer)]._live_allocation_count ==
                          before._classes[ClassIndex(EGpuHeapClass::kBuffer)]._live_allocation_count + 1u,
                  "raw COM release did not retire exactly its native allocation");
            auto reused = CreateBuffer(context, 64ull * 1024ull);
            WriteAllocation(allocations_csv, "LIFE-A-reused", reused._allocation);
            check(reused._allocation._heap_id == original._heap_id && reused._allocation._offset == original._offset &&
                          reused._allocation._allocation_id != original._allocation_id,
                  "destroyed raw COM range was not safely and exactly reused");
            blocker._resource.Reset();
            reused._resource.Reset();
            context.CollectRetiredResourceStates();
            check(context.GpuMemoryAllocator().GetStats()._classes[ClassIndex(EGpuHeapClass::kBuffer)]._live_allocation_count ==
                          before._classes[ClassIndex(EGpuHeapClass::kBuffer)]._live_allocation_count,
                  "raw COM lifetime fixture left an allocation live after cleanup");
        }

        inline void RunLifeB(D3DContext &context, const std::filesystem::path &directory, std::ofstream &checks, std::ofstream &allocations_csv,
                             u64 &check_count, u32 seed)
        {
            auto check = [&](bool condition, const char *name)
            {
                ++check_count;
                checks << "LIFE-B," << name << ',' << (condition ? "PASS" : "FAIL") << '\n';
                RequirePool(condition, name);
            };
            constexpr u64 kPayloadBytes = 256u;
            auto old = CreateBuffer(context, kPayloadBytes);
            const auto old_allocation = old._allocation;
            ID3D12Resource *old_native = old._resource.Get();
            WriteAllocation(allocations_csv, "LIFE-B-old-recorded", old_allocation);
            auto upload_a = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD, kPayloadBytes);
            auto upload_b = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD, kPayloadBytes);
            auto readback_a = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, kPayloadBytes);
            auto readback_b = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, kPayloadBytes);
            std::vector<u32> expected_a(64u), expected_b(64u);
            WriteWords(upload_a.Get(), expected_a, seed + 0x1000u);
            WriteWords(upload_b.Get(), expected_b, seed + 0x3000u);

            auto command_a = RHICommandBufferPool::Get("GPU heap lifetime early A");
            auto *native_a = static_cast<D3DCommandBuffer *>(command_a.get());
            RecordCopyOracle(native_a, old._resource, upload_a.Get(), readback_a.Get(), kPayloadBytes);
            old._resource.Reset();
            auto replacement = CreateBuffer(context, kPayloadBytes);
            WriteAllocation(allocations_csv, "LIFE-B-replacement", replacement._allocation);
            check(NonOverlapping(old_allocation, replacement._allocation), "early-recorded A allocation overlapped replacement B");

            auto command_b = RHICommandBufferPool::Get("GPU heap lifetime B first");
            auto *native_b = static_cast<D3DCommandBuffer *>(command_b.get());
            RecordCopyOracle(native_b, replacement._resource, upload_b.Get(), readback_b.Get(), kPayloadBytes);
            const u64 fence_b = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({command_b.get()});
            WriteAllocation(allocations_csv, "LIFE-B-B-first", replacement._allocation, fence_b, Render::GraphicsContext::Get().GetFenceValueGPU());
            Render::GraphicsContext::Get().WaitForFence(fence_b);
            const auto b_info = QueryAllocation(context, replacement._resource.Get());
            check(b_info._activated, "first-submitted B did not commit its placed-resource activation");
            RHICommandBufferPool::Release(command_b);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            context.CollectRetiredResourceStates();
            ExportWords(directory / "gpu-heap-life-b-first.csv", "B_first", readback_b.Get(), expected_b);
            check(fence_b > 0u, "B submission did not publish a real fence");

            const u64 fence_a = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({command_a.get()});
            WriteAllocation(allocations_csv, "LIFE-B-A-delayed", old_allocation, fence_a, Render::GraphicsContext::Get().GetFenceValueGPU());
            Render::GraphicsContext::Get().WaitForFence(fence_a);
            GpuAllocationInfo a_info;
            check(context.GpuMemoryAllocator().TryGetAllocationInfo(old_native, a_info) && a_info._allocation_id == old_allocation._allocation_id &&
                          a_info._activated,
                  "late-submitted A lost its allocation identity or activation");
            RHICommandBufferPool::Release(command_a);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            context.CollectRetiredResourceStates();
            ExportWords(directory / "gpu-heap-life-a-late.csv", "A_late", readback_a.Get(), expected_a);
            check(fence_a > fence_b, "A delayed recording did not submit after B");
            replacement._resource.Reset();
            context.CollectRetiredResourceStates();
        }

        inline void RunLifeC(D3DContext &context, const std::filesystem::path &directory, std::ofstream &checks, std::ofstream &allocations_csv,
                             u64 &check_count, u32 seed)
        {
            auto check = [&](bool condition, const char *name)
            {
                ++check_count;
                checks << "LIFE-C," << name << ',' << (condition ? "PASS" : "FAIL") << '\n';
                RequirePool(condition, name);
            };
            constexpr u64 kPayloadBytes = 256u;
            auto used = CreateBuffer(context, 64ull * 1024ull);
            auto retiring = CreateBuffer(context, 64ull * 1024ull);
            ID3D12Resource *used_native = used._resource.Get();
            WriteAllocation(allocations_csv, "LIFE-C-used", used._allocation);
            WriteAllocation(allocations_csv, "LIFE-C-unused-sibling", retiring._allocation);
            const auto retiring_allocation = retiring._allocation;
            auto upload = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD, kPayloadBytes);
            auto readback = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, kPayloadBytes);
            std::vector<u32> expected(64u);
            WriteWords(upload.Get(), expected, seed + 0x5000u);
            auto command = RHICommandBufferPool::Get("GPU heap lifetime QueueGate");
            auto *native = static_cast<D3DCommandBuffer *>(command.get());
            RecordCopyOracle(native, used._resource, upload.Get(), readback.Get(), kPayloadBytes);
            QueueGate gate(context.GetDevice(), context.GetValidationQueue());
            const u64 submitted = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({command.get()});
            WriteAllocation(allocations_csv, "LIFE-C-gated-submit", used._allocation, submitted, Render::GraphicsContext::Get().GetFenceValueGPU());
            used._resource.Reset();
            retiring._resource.Reset();
            context.CollectRetiredResourceStates();
            const auto blocked_stats = context.GpuMemoryAllocator().GetStats();
            const auto &buffer_stats = blocked_stats._classes[ClassIndex(EGpuHeapClass::kBuffer)];
            WriteAllocation(allocations_csv, "LIFE-C-retiring", retiring_allocation, submitted, Render::GraphicsContext::Get().GetFenceValueGPU(),
                            buffer_stats._retiring_allocation_count);
            check(Render::GraphicsContext::Get().GetFenceValueGPU() < submitted && Render::GraphicsContext::Get().GetFenceValueCPU() >= submitted &&
                          !gate.Expired(),
                  "QueueGate did not produce actual submitted-greater-than-completed work");
            check(buffer_stats._retiring_allocation_count >= 1u, "unused sibling native destruction was not observed while GPU work was gated");
            auto pressure = CreateBuffer(context, 64ull * 1024ull);
            WriteAllocation(allocations_csv, "LIFE-C-pressure", pressure._allocation, submitted, Render::GraphicsContext::Get().GetFenceValueGPU(),
                            buffer_stats._retiring_allocation_count);
            check(NonOverlapping(retiring_allocation, pressure._allocation), "QueueGate pressure allocation reused a conservatively retiring range");

            gate.Release();
            Render::GraphicsContext::Get().WaitForFence(submitted);
            check(!gate.Expired(), "QueueGate watchdog expired before the real fence completed");
            ExportWords(directory / "gpu-heap-life-c-gated.csv", "C_gate", readback.Get(), expected);
            // Keep the completed command buffer's native retain until the sibling's exact retired range is reused.
            context.CollectRetiredResourceStates();
            GpuAllocationInfo used_info;
            check(context.GpuMemoryAllocator().TryGetAllocationInfo(used_native, used_info) && used_info._activated,
                  "QueueGate submitted resource did not preserve its activated allocation after completion");
            auto reused = CreateBuffer(context, 64ull * 1024ull);
            WriteAllocation(allocations_csv, "LIFE-C-reused", reused._allocation, submitted, Render::GraphicsContext::Get().GetFenceValueGPU());
            check(reused._allocation._heap_id == retiring_allocation._heap_id && reused._allocation._offset == retiring_allocation._offset,
                  "QueueGate sibling range did not become reusable after real fence completion");
            auto reuse_upload = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD, kPayloadBytes);
            auto reuse_readback = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, kPayloadBytes);
            std::vector<u32> reuse_expected(64u);
            WriteWords(reuse_upload.Get(), reuse_expected, seed + 0x6000u);
            auto reuse_command = RHICommandBufferPool::Get("GPU heap lifetime reused gated range");
            RecordCopyOracle(static_cast<D3DCommandBuffer *>(reuse_command.get()), reused._resource, reuse_upload.Get(), reuse_readback.Get(), kPayloadBytes);
            const u64 reuse_fence = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({reuse_command.get()});
            Render::GraphicsContext::Get().WaitForFence(reuse_fence);
            check(QueryAllocation(context, reused._resource.Get())._activated, "reused gated range was not activated for its new native resource");
            RHICommandBufferPool::Release(reuse_command);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            context.CollectRetiredResourceStates();
            ExportWords(directory / "gpu-heap-life-c-reused.csv", "C_reused", reuse_readback.Get(), reuse_expected);
            RHICommandBufferPool::Release(command);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            context.CollectRetiredResourceStates();
            pressure._resource.Reset();
            reused._resource.Reset();
            context.CollectRetiredResourceStates();
        }

        inline void RunLifeD(D3DContext &context, std::ofstream &checks, std::ofstream &allocations_csv, u64 &check_count)
        {
            auto check = [&](bool condition, const char *name)
            {
                ++check_count;
                checks << "LIFE-D," << name << ',' << (condition ? "PASS" : "FAIL") << '\n';
                RequirePool(condition, name);
            };

            const auto before_cancel = context.GpuMemoryAllocator().GetStats();
            auto uav = CreateBuffer(context, 64ull * 1024ull, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            const auto uav_allocation = uav._allocation;
            auto alias = CreateBuffer(context, 64ull * 1024ull, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
            const auto alias_allocation = alias._allocation;
            auto native_retain = CreateBuffer(context, 64ull * 1024ull);
            const auto native_allocation = native_retain._allocation;
            WriteAllocation(allocations_csv, "LIFE-D-uav", uav_allocation);
            WriteAllocation(allocations_csv, "LIFE-D-alias", alias_allocation);
            WriteAllocation(allocations_csv, "LIFE-D-native-retain", native_allocation);
            auto uav_command = RHICommandBufferPool::Get("GPU heap lifetime UAV only");
            static_cast<D3DCommandBuffer *>(uav_command.get())->UavBarrier(uav._resource);
            auto alias_command = RHICommandBufferPool::Get("GPU heap lifetime alias only");
            static_cast<D3DCommandBuffer *>(alias_command.get())->AliasingBarrier({}, alias._resource);
            auto retain_command = RHICommandBufferPool::Get("GPU heap lifetime raw native retain only");
            static_cast<D3DCommandBuffer *>(retain_command.get())->RetainResource(native_retain._resource.Get());
            uav._resource.Reset();
            alias._resource.Reset();
            native_retain._resource.Reset();
            check(context.GpuMemoryAllocator().GetStats()._classes[ClassIndex(EGpuHeapClass::kBuffer)]._live_allocation_count >=
                          before_cancel._classes[ClassIndex(EGpuHeapClass::kBuffer)]._live_allocation_count + 3u,
                  "UAV/Aliasing/native retain command buffers did not hold their allocations");
            RHICommandBufferPool::Release(uav_command);
            RHICommandBufferPool::Release(alias_command);
            RHICommandBufferPool::Release(retain_command);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            context.CollectRetiredResourceStates();
            check(context.GpuMemoryAllocator().GetStats()._classes[ClassIndex(EGpuHeapClass::kBuffer)]._live_allocation_count ==
                          before_cancel._classes[ClassIndex(EGpuHeapClass::kBuffer)]._live_allocation_count,
                  "cancelled UAV/Aliasing/native retain did not publish all destruction events");

            const auto texture_baseline = context.GpuMemoryAllocator().GetStats()._classes[ClassIndex(EGpuHeapClass::kTexture)]._live_allocation_count;
            RHI::TextureDesc texture_desc;
            texture_desc._dimension = RHI::ETextureDimension::k2D;
            texture_desc._format = EPixelFormat::kRGBA8Unorm;
            texture_desc._extent = {4u, 4u, 1u};
            texture_desc._usage = RHI::ETextureUsage::kSampled;
            GpuAllocationInfo texture_allocation;
            auto texture = CreateTexture(context, texture_desc, texture_allocation);
            WriteAllocation(allocations_csv, "LIFE-D-view", texture_allocation);
            D3DTextureViewCache view_cache;
            const Render::GpuResourceHandle owner{0xF0012345u, 7u};
            const auto view_desc = DefaultTextureViewDesc(texture_desc);
            auto *view = view_cache.GetOrCreate(context.GetDevice(), texture, texture_desc, owner, view_desc);
            texture.Reset();
            context.CollectRetiredResourceStates();
            const auto view_allocation = QueryAllocation(context, view->_resource.Get());
            check(view_allocation._allocation_id == texture_allocation._allocation_id && view_cache.Size() == 1u,
                  "D3D texture view did not retain its exact native allocation");
            view_cache.Clear();
            context.CollectRetiredResourceStates();
            check(context.GpuMemoryAllocator().GetStats()._classes[ClassIndex(EGpuHeapClass::kTexture)]._live_allocation_count == texture_baseline,
                  "cleared texture view did not publish native retirement");

            auto callback_resource = CreateBuffer(context, 64ull * 1024ull);
            const auto callback_allocation = callback_resource._allocation;
            WriteAllocation(allocations_csv, "LIFE-D-post-submit-callback", callback_allocation);
            auto callback_owner = std::make_shared<Microsoft::WRL::ComPtr<ID3D12Resource>>(callback_resource._resource.Get());
            auto callback_command = RHICommandBufferPool::Get("GPU heap lifetime post-submit callback retain");
            static_cast<D3DCommandBuffer *>(callback_command.get())->AddPostSubmitCallback([callback_owner](u64) { callback_owner->Reset(); });
            callback_resource._resource.Reset();
            QueueGate callback_gate(context.GetDevice(), context.GetValidationQueue());
            const u64 callback_fence = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({callback_command.get()});
            context.CollectRetiredResourceStates();
            const auto callback_stats = context.GpuMemoryAllocator().GetStats();
            WriteAllocation(allocations_csv, "LIFE-D-callback-retiring", callback_allocation, callback_fence, Render::GraphicsContext::Get().GetFenceValueGPU(),
                            callback_stats._classes[ClassIndex(EGpuHeapClass::kBuffer)]._retiring_allocation_count);
            check(Render::GraphicsContext::Get().GetFenceValueGPU() < callback_fence &&
                          callback_stats._classes[ClassIndex(EGpuHeapClass::kBuffer)]._retiring_allocation_count >= 1u,
                  "post-submit callback destruction ignored the actual pending fence");
            callback_gate.Release();
            Render::GraphicsContext::Get().WaitForFence(callback_fence);
            RHICommandBufferPool::Release(callback_command);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            context.CollectRetiredResourceStates();
            check(context.GpuMemoryAllocator().GetStats()._classes[ClassIndex(EGpuHeapClass::kBuffer)]._retiring_allocation_count == 0u,
                  "callback-held native range remained retiring after its real fence completed");

            auto rewrapped = CreateBuffer(context, 64ull * 1024ull);
            const auto rewrapped_id = rewrapped._allocation._allocation_id;
            WriteAllocation(allocations_csv, "LIFE-D-rewrapped", rewrapped._allocation);
            D3DResource second_wrapper(rewrapped._resource.Get());
            const auto first_info = QueryAllocation(context, rewrapped._resource.Get());
            const auto second_info = QueryAllocation(context, second_wrapper.Get());
            check(first_info._allocation_id == second_info._allocation_id && second_wrapper._state_id != rewrapped._resource._state_id,
                  "same native pointer acquired a duplicate allocation identity or reused StateId");
            rewrapped._resource.Reset();
            context.CollectRetiredResourceStates();
            check(QueryAllocation(context, second_wrapper.Get())._allocation_id == rewrapped_id, "second wrapper did not keep the native allocation alive");
            second_wrapper.Reset();
            context.CollectRetiredResourceStates();
            auto next = CreateBuffer(context, 64ull * 1024ull);
            WriteAllocation(allocations_csv, "LIFE-D-next-identity", next._allocation);
            check(next._allocation._allocation_id != rewrapped_id, "allocation identity was reused after native destruction");
            next._resource.Reset();
            context.CollectRetiredResourceStates();
        }

        inline void RunLifeE(D3DContext &context, const std::filesystem::path &directory, std::ofstream &checks, std::ofstream &allocations_csv,
                             u64 &check_count, u32 seed)
        {
            auto check = [&](bool condition, const char *name)
            {
                ++check_count;
                checks << "LIFE-E," << name << ',' << (condition ? "PASS" : "FAIL") << '\n';
                RequirePool(condition, name);
            };

            constexpr u64 kPayloadBytes = 256u;
            auto pre_execute = CreateBuffer(context, 64ull * 1024ull);
            WriteAllocation(allocations_csv, "LIFE-E-pre-execute", pre_execute._allocation);
            auto upload = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD, kPayloadBytes);
            auto readback = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, kPayloadBytes);
            std::vector<u32> expected(64u);
            WriteWords(upload.Get(), expected, seed + 0x7000u);
            auto command = RHICommandBufferPool::Get("GPU heap lifetime pre-execute retry");
            auto *native = static_cast<D3DCommandBuffer *>(command.get());
            RecordCopyOracle(native, pre_execute._resource, upload.Get(), readback.Get(), kPayloadBytes);
            context.SetValidationSubmissionFault(D3DContext::EValidationSubmissionFault::kBeforeExecute);
            bool rejected = false;
            try
            {
                Render::GraphicsContext::Get().ExecuteRHICommandBuffers({command.get()});
            }
            catch (const std::runtime_error &)
            {
                rejected = true;
            }
            check(rejected && !context.ValidationSubmissionStopped(), "pre-execute injection stopped the healthy queue");
            check(QueryAllocation(context, pre_execute._resource.Get())._allocation_id == pre_execute._allocation._allocation_id,
                  "pre-execute failure lost the placed allocation record");
            const u64 retry_fence = Render::GraphicsContext::Get().ExecuteRHICommandBuffers({command.get()});
            WriteAllocation(allocations_csv, "LIFE-E-pre-execute-retry", pre_execute._allocation, retry_fence);
            Render::GraphicsContext::Get().WaitForFence(retry_fence);
            check(QueryAllocation(context, pre_execute._resource.Get())._activated, "pre-execute retry did not commit resource activation");
            RHICommandBufferPool::Release(command);
            RHICommandBufferPool::ReleaseCompletedTrackedResources();
            context.CollectRetiredResourceStates();
            ExportWords(directory / "gpu-heap-life-e-preexecute-retry.csv", "pre_execute_retry", readback.Get(), expected);
            pre_execute._resource.Reset();
            Collect(context);

            D3DGpuMemoryAllocatorConfig isolated_config;
            D3DGpuMemoryAllocator isolated(context.GetDevice(), isolated_config);
            auto desc = BuildBufferDesc(context.GetDevice(), 64ull * 1024ull);
            auto isolated_result = isolated.CreateResource({desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON, nullptr});
            RequirePool(static_cast<bool>(isolated_result), "isolated UINT64_MAX fixture allocation failed");
            const auto isolated_allocation = isolated_result._allocation;
            WriteAllocation(allocations_csv, "LIFE-E-invalid-max", isolated_allocation);
            isolated_result._resource.Reset();
            bool max_rejected = false;
            try
            {
                isolated.Collect(UINT64_MAX, 0u);
            }
            catch (const std::exception &)
            {
                max_rejected = true;
            }
            const auto max_stats = isolated.GetStats();
            check(max_rejected && max_stats._submission_failed && max_stats._classes[0]._reserved_bytes != 0u &&
                          max_stats._classes[0]._live_allocation_count + max_stats._classes[0]._retiring_allocation_count > 0u && isolated.Trim(true) == 0u,
                  "UINT64_MAX completion incorrectly reclaimed isolated backing");
            WriteAllocation(allocations_csv, "LIFE-E-invalid-max-pinned", isolated_allocation, UINT64_MAX, 0u,
                            max_stats._classes[0]._retiring_allocation_count);
            isolated.ShutdownAfterQueueStopped();
            D3DGpuMemoryAllocator reinitialized(context.GetDevice(), isolated_config);
            auto after_reinit = reinitialized.CreateResource({desc, EGpuHeapClass::kBuffer, D3D12_RESOURCE_STATE_COMMON, nullptr});
            WriteAllocation(allocations_csv, "LIFE-E-reinitialized", after_reinit._allocation);
            check(static_cast<bool>(after_reinit) && after_reinit._allocation._allocation_id != isolated_allocation._allocation_id,
                  "reinitialized allocator reused an allocation identity");
            after_reinit._resource.Reset();
            reinitialized.Collect(0u, 0u);
            reinitialized.Trim(true);
            reinitialized.ShutdownAfterQueueStopped();
        }

        inline void RunLifeFConcurrent(D3DContext &context, std::ofstream &checks, u64 &check_count, std::ofstream &allocations_csv)
        {
            auto check = [&](bool condition, const char *name)
            {
                ++check_count;
                checks << "LIFE-F," << name << ',' << (condition ? "PASS" : "FAIL") << '\n';
                RequirePool(condition, name);
            };
            constexpr u32 kResourceCount = 32u;
            std::array<Buffer, kResourceCount> resources;
            std::array<u64, kResourceCount> ids{};
            for (u32 index = 0u; index < kResourceCount; ++index)
            {
                resources[index] = CreateBuffer(context, 64ull * 1024ull);
                ids[index] = resources[index]._allocation._allocation_id;
                allocations_csv << "concurrent_retire," << ids[index] << ',' << resources[index]._allocation._heap_id << ','
                                << resources[index]._allocation._offset << ',' << resources[index]._allocation._size << '\n';
            }
            const auto before = context.GpuMemoryAllocator().GetStats();
            std::array<u32, kResourceCount> release_order{};
            for (u32 slot = 0u; slot < kResourceCount; ++slot)
            {
                release_order[slot] = kResourceCount - 1u - slot;
                const auto index = release_order[slot];
                allocations_csv << "concurrent_release_order," << ids[index] << ',' << resources[index]._allocation._heap_id << ','
                                << resources[index]._allocation._offset << ',' << resources[index]._allocation._size << '\n';
            }
            std::array<std::thread, 4> releasers;
            for (u32 worker_index = 0u; worker_index < releasers.size(); ++worker_index)
                releasers[worker_index] = std::thread(
                        [&, worker_index]
                        {
                            for (u32 slot = worker_index; slot < kResourceCount; slot += static_cast<u32>(releasers.size()))
                            {
                                const u32 index = release_order[slot];
                                resources[index]._resource.Reset();
                            }
                        });
            for (auto &worker: releasers) worker.join();
            context.CollectRetiredResourceStates();
            const auto after = context.GpuMemoryAllocator().GetStats();
            const auto class_index = ClassIndex(EGpuHeapClass::kBuffer);
            check(after._classes[class_index]._live_allocation_count == before._classes[class_index]._live_allocation_count - kResourceCount &&
                          after._classes[class_index]._retiring_allocation_count == before._classes[class_index]._retiring_allocation_count,
                  "concurrent callback wave did not retire every native allocation exactly once");
        }

        inline void RunLifeFSignalFailure(D3DContext &context, std::ofstream &checks, std::ofstream &allocations_csv, u64 &check_count, u32 seed)
        {
            auto check = [&](bool condition, const char *name)
            {
                ++check_count;
                checks << "LIFE-F," << name << ',' << (condition ? "PASS" : "FAIL") << '\n';
                RequirePool(condition, name);
            };
            constexpr u64 kPayloadBytes = 256u;
            auto resource = CreateBuffer(context, 64ull * 1024ull);
            const auto allocation_id = resource._allocation._allocation_id;
            auto *native_resource = resource._resource.Get();
            WriteAllocation(allocations_csv, "LIFE-F-after-execute", resource._allocation);
            auto upload = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD, kPayloadBytes);
            auto readback = CreateCpuBuffer(context.GetDevice(), D3D12_HEAP_TYPE_READBACK, kPayloadBytes);
            std::vector<u32> expected(64u);
            WriteWords(upload.Get(), expected, seed + 0x9000u);
            auto command = RHICommandBufferPool::Get("GPU heap lifetime after-execute signal failure");
            RecordCopyOracle(static_cast<D3DCommandBuffer *>(command.get()), resource._resource, upload.Get(), readback.Get(), kPayloadBytes);
            context.SetValidationSubmissionFault(D3DContext::EValidationSubmissionFault::kAfterExecute);
            bool rejected = false;
            try
            {
                Render::GraphicsContext::Get().ExecuteRHICommandBuffers({command.get()});
            }
            catch (const std::runtime_error &)
            {
                rejected = true;
            }
            resource._resource.Reset();
            const auto stats = context.GpuMemoryAllocator().GetStats();
            GpuAllocationInfo retained;
            check(rejected && context.ValidationSubmissionStopped() && stats._submission_failed,
                  "post-execute Signal failure did not enter allocator/context fail-stop");
            check(context.GpuMemoryAllocator().TryGetAllocationInfo(native_resource, retained) && retained._allocation_id == allocation_id &&
                          !retained._activated && stats._classes[ClassIndex(EGpuHeapClass::kBuffer)]._reserved_bytes >= retained._size,
                  "unfenced placed allocation was released after post-execute Signal failure");
            WriteAllocation(allocations_csv, "LIFE-F-after-execute-pinned", retained, Render::GraphicsContext::Get().GetFenceValueCPU(),
                            Render::GraphicsContext::Get().GetFenceValueGPU(), stats._classes[ClassIndex(EGpuHeapClass::kBuffer)]._retiring_allocation_count);
            RHICommandBufferPool::Release(command);
            // The normal Application Finalize path owns the queue drain and allocator shutdown after this fail-stop.
            checks << "LIFE-F,after_execute_shutdown_owner,ApplicationFinalize\n";
        }
    }// namespace GpuHeapLifetimeValidation
#endif

    inline void RunGpuHeapLifetimeValidation(u32 seed, const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace GpuHeapLifetimeValidation;
        auto &context = static_cast<D3DContext &>(GraphicsContext::Get());
        Render::GraphicsContext::Get().EndFrame();
        Render::GraphicsContext::Get().WaitForGpu();
        context.CollectRetiredResourceStates();
        std::ofstream checks(directory / "gpu-heap-lifetime-checks.csv");
        std::ofstream allocations_csv(directory / "gpu-heap-lifetime-allocations.csv");
        allocations_csv << "case,allocation_id,heap_id,offset,size,submitted,completed,retiring_count\n";
        u64 check_count = 0u;
        RunLifeA(context, checks, allocations_csv, check_count);
        RunLifeB(context, directory, checks, allocations_csv, check_count, seed);
        RunLifeC(context, directory, checks, allocations_csv, check_count, seed);
        RunLifeD(context, checks, allocations_csv, check_count);
        RunLifeE(context, directory, checks, allocations_csv, check_count, seed);
        RunLifeFConcurrent(context, checks, check_count, allocations_csv);
        RunLifeFSignalFailure(context, checks, allocations_csv, check_count, seed);
        std::ofstream(directory / "gpu-heap-lifetime-results.json")
                << "{\"case_id\":\"GPU-HEAP-LIFETIME\",\"status\":\"PASS\",\"checks\":" << check_count
                << ",\"after_execute_signal_failure\":true,\"application_finalize_owns_failed_allocator_shutdown\":true}\n";
#else
        throw std::runtime_error("GPU-HEAP-LIFETIME requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
