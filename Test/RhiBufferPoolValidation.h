#include "Render/GpuResourceRegistry.h"
#pragma once

#include "FrameResourceValidation.h"
#include "RhiFramePoolValidation.h"
#include "Render/ShaderInterop.h"
#include <array>
#include <cstring>
#include <vector>

namespace Ailu::Tests
{
    struct BufferPoolForcedHash
    {
        u64 operator()(const Render::BufferCreateDesc &) const { return 17u; }
    };

    inline void RunBufferPoolValidation(const std::filesystem::path &output)
    {
#if defined(_DEBUG)
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(context);
        auto &frame_pool = FrameResourceManager::Get();
        auto &registry = GpuResourceRegistry::Get();
        u32 checks = 0;
        std::ofstream observations(output / "buffer-pool-observations.csv");
        observations << "check,result\n";
        const auto check = [&](bool condition, const char *message)
        {
            ++checks;
            observations << message << ',' << (condition ? "PASS" : "FAIL") << '\n' << std::flush;
            RequirePool(condition, message);
        };
        const auto structured = [](u32 stride, u32 count)
        {
            BufferDesc desc;
            desc._target = EGPUBufferTarget::kStructured;
            desc._element_size = stride;
            desc._element_num = count;
            return desc;
        };

        const auto first_key = MakeBufferCreateDesc(structured(16u, 37u));
        const auto different_stride = MakeBufferCreateDesc(structured(4u, 148u));
        auto first = GPUBuffer::CreateSync(first_key, "BUF-10 collision structured stride16");
        auto second = GPUBuffer::CreateSync(different_stride, "BUF-10 collision structured stride4");
        BufferDesc typed_key;
        typed_key._target = EGPUBufferTarget::kNone;
        typed_key._size = 592u;
        typed_key._element_num = 148u;
        typed_key._element_size = 4u;
        typed_key._format = EALGFormat::kALGFormatR32_UINT;
        auto typed_create = MakeBufferCreateDesc(typed_key);
        auto typed_float = typed_create;
        typed_float._default_views._srv->_format = RHI::EPixelFormat::kR32Float;
        auto typed = GPUBuffer::CreateSync(typed_create, "BUF-10 collision typed uint");
        auto float_typed = GPUBuffer::CreateSync(typed_float, "BUF-10 collision typed float");
        context.EndFrame();
        context.WaitForGpu();
        {
            THashableResourcePool<BufferCreateDesc, GPUBuffer, BufferPoolForcedHash, BufferCreateDescEqual> collision_pool;
            const auto first_handle = collision_pool.Add(first_key, first);
            const auto second_handle = collision_pool.Add(different_stride, second);
            const auto typed_handle = collision_pool.Add(typed_create, typed);
            const auto float_handle = collision_pool.Add(typed_float, float_typed);
            check(first_handle._key_hash == 17u && second_handle._key_hash == 17u && typed_handle._key_hash == 17u,
                  "BUF-10 actual production pool has forced hash collisions");
            check(RHI::CanonicalBufferEqual(first->GetResourceDesc(), second->GetResourceDesc()),
                  "BUF-10 different structured views share physical allocation facts");
            check(!collision_pool.Get(first_key), "BUF-10 active matching lease remains unavailable");
            collision_pool.Release(first_handle);
            check(!collision_pool.Get(different_stride), "BUF-10 forced collision cannot substitute a different structured stride");
            auto different_policy = first_key;
            different_policy._default_views._uav.reset();
            check(!collision_pool.Get(different_policy), "BUF-10 forced collision cannot substitute a different default view set");
            const auto normalized_implicit = MakeBufferCreateDesc(structured(16u, 37u));
            const auto first_reused = collision_pool.Get(normalized_implicit);
            check(first_reused && first_reused->_res == first.get(), "BUF-10 implicit and explicit sizes reuse the matching canonical wrapper");
            check(!collision_pool.Get(first_key), "BUF-10 reacquired lease immediately becomes unavailable");
            collision_pool.Release(typed_handle);
            check(!collision_pool.Get(typed_float), "BUF-10 typed uint cannot substitute a float default view under a hash collision");
            collision_pool.Release(float_handle);
            const auto float_reused = collision_pool.Get(typed_float);
            check(float_reused && float_reused->_res == float_typed.get(), "BUF-10 typed float lookup selects the full matching key");
            collision_pool.Release(second_handle);
            const auto stride_reused = collision_pool.Get(different_stride);
            check(stride_reused && stride_reused->_res == second.get(), "BUF-10 structured lookup selects its exact default view");
        }

        // The real frame manager owns leases; only its NewFrame may retire a slot after its final submission Fence.
        Ailu::Tests::AdvanceStandaloneFrameForValidation(frame_pool);
        const u32 original_slot = frame_pool.GetActiveFrameSlot();
        auto frame_desc = MakeBufferCreateDesc(structured(16u, 47u));
        const auto original_buffer = frame_pool.AllocBuffer(frame_desc);
        const auto stale_buffer_lease = original_buffer;
        frame_desc._resource._size = 752u;
        const auto active_duplicate = frame_pool.AllocBuffer(frame_desc);
        check(original_buffer._res != active_duplicate._res, "BUF-10 active production frame lease cannot be reused");
        const auto original_handle = original_buffer._res->Handle();
        ConstantBuffer *constant_guard = ConstBufferPool::Acquire(1u);
        ConstantBuffer *constant_first = ConstBufferPool::Acquire(32769u);
        ConstantBuffer *constant_second = ConstBufferPool::Acquire(32769u);
        check(constant_first != constant_second, "BUF-10 constant pool does not reuse two active leases in the same slot");
        check(constant_guard->GetRequestedSize() == 1u && constant_guard->GetSize() >= 256u,
              "BUF-02 constant pool separates one requested byte from native allocation capacity");
        std::array<u8, 256> guarded_source;
        guarded_source.fill(0x19u);
        guarded_source[0] = 0xA5u;
        std::memset(constant_guard->GetData(), 0xCEu, static_cast<size_t>(constant_guard->GetSize()));
        constant_guard->SetData(guarded_source.data());
        bool constant_padding_untouched = constant_guard->GetData()[0] == 0xA5u;
        for (u64 byte = 1; byte < constant_guard->GetSize(); ++byte) constant_padding_untouched &= constant_guard->GetData()[byte] == 0xCEu;
        check(constant_padding_untouched, "BUF-02 one-byte default SetData leaves every allocation padding byte untouched");
        bool overflow_rejected = false;
        try { (void)ConstBufferPool::Acquire(UINT32_MAX); }
        catch (const std::invalid_argument &) { overflow_rejected = true; }
        check(overflow_rejected, "BUF-08 constant pool rejects padding overflow before allocation");
        // Keep the allocation lease producing until its gated consumers and final release have been recorded.
        context.FlushPendingCommands();
        context.WaitForGpu();
        check(registry.Resolve(original_handle) == original_buffer._res, "BUF-09 active frame buffer is published in the existing GPU registry");

        auto upload = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_UPLOAD);
        auto readback = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        auto constant_readback = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_READBACK);
        const D3D12_RANGE no_read{0u, 0u};
        u32 *mapped_upload = nullptr;
        check(SUCCEEDED(upload->Map(0, &no_read, reinterpret_cast<void **>(&mapped_upload))), "BUF-09 fixture upload map succeeds");
        for (u32 index = 0; index < 64u; ++index) mapped_upload[index] = 0x81000000u + index * 37u;
        upload->Unmap(0, nullptr);
        Microsoft::WRL::ComPtr<ID3D12Resource> constant_native = constant_guard->NativeResource().As<ID3D12Resource>();
        void *constant_page_base = nullptr;
        check(constant_native && SUCCEEDED(constant_native->Map(0u, &no_read, &constant_page_base)), "BUF-02 constant suballocation page is CPU visible");
        const auto constant_address = reinterpret_cast<std::uintptr_t>(constant_guard->GetData());
        const auto page_address = reinterpret_cast<std::uintptr_t>(constant_page_base);
        check(constant_address >= page_address && constant_address - page_address < constant_native->GetDesc().Width,
              "BUF-02 constant logical pointer lies within its native upload page");
        const u64 constant_offset = constant_address - page_address;
        constant_native->Unmap(0u, &no_read);

        u64 submitted = 0, blocked_completed = 0, completed_on_slot_return = 0;
        bool slot_wait_observed = false;
        std::vector<FrameResourceManager::BufferHandle> other_buffer_leases;
        {
            QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
            auto command = CommandBufferPool::Get("BUF-09/10 gated buffer and constant pool use");
            command->RequireState(original_buffer._res, EResourceState::kCopyDest);
            auto *original_native = original_buffer._res->NativeResource().As<ID3D12Resource>();
            command->RecordNativeCallback([upload, original_native](RHICommandBuffer *rhi)
            {
                static_cast<RHI::DX12::D3DCommandBuffer *>(rhi)->NativeCmdList()->CopyBufferRegion(original_native, 0u, upload.Get(), 0u, 256u);
            });
            command->RequireState(original_buffer._res, EResourceState::kCopySource);
            command->RecordNativeCallback([readback, original_native, constant_readback, constant_native, constant_offset](RHICommandBuffer *rhi)
            {
                auto *native_command = static_cast<RHI::DX12::D3DCommandBuffer *>(rhi);
                native_command->NativeCmdList()->CopyBufferRegion(readback.Get(), 0u, original_native, 0u, 256u);
                native_command->RetainResource(constant_native.Get());
                native_command->NativeCmdList()->CopyBufferRegion(constant_readback.Get(), 0u, constant_native.Get(), constant_offset, 1u);
            });
            context.ExecuteCommandBufferSync(command);
            CommandBufferPool::Release(command);
            frame_pool.FreeBuffer(original_buffer);
            context.EndFrame();
            submitted = frame_pool.CaptureSlotState(frame_pool.GetActiveFrameTicket())._submitted_fence;
            blocked_completed = context.GetFenceValueGPU();
            check(submitted != 0u && !gate.Expired() && blocked_completed < submitted,
                  "BUF-09 queue gate leaves the actual final terminal fence incomplete");
            for (u32 slot = 1u; slot < FrameResourceManager::kFrameResourceSlotCount; ++slot)
            {
                Ailu::Tests::AdvanceStandaloneFrameForValidation(frame_pool);
                check(frame_pool.GetActiveFrameSlot() != original_slot, "BUF-10 fixture advances through other real frame slots");
                const auto other = frame_pool.AllocBuffer(frame_desc);
                other_buffer_leases.push_back(other);
                check(other._res != original_buffer._res, "BUF-09 frame pool cannot recycle a gated buffer in another slot");
                auto *other_constant = ConstBufferPool::Acquire(32769u);
                check(other_constant != constant_first && other_constant != constant_second,
                      "BUF-09 constant pool cannot recycle an in-flight slot lease after frame-count advancement");
                check(registry.Resolve(original_handle) == original_buffer._res, "BUF-09 in-flight pooled wrapper remains owned by the existing registry");
            }
            std::atomic<bool> enter_final_slot{false}, final_slot_returned{false}, observed_wait{false};
            std::jthread release_gate([&]
            {
                while (!enter_final_slot.load(std::memory_order_acquire)) std::this_thread::yield();
                // The delay creates the observation window; actual Fence values determine correctness.
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
                observed_wait.store(!final_slot_returned.load(std::memory_order_acquire) && context.GetFenceValueGPU() < submitted,
                                    std::memory_order_release);
                gate.Release();
            });
            enter_final_slot.store(true, std::memory_order_release);
            Ailu::Tests::AdvanceStandaloneFrameForValidation(frame_pool);
            completed_on_slot_return = context.GetFenceValueGPU();
            final_slot_returned.store(true, std::memory_order_release);
            release_gate.join();
            slot_wait_observed = observed_wait.load(std::memory_order_acquire);
            check(!gate.Expired() && slot_wait_observed, "BUF-09 final NewFrame remains pending while the actual queue Fence is incomplete");
            check(completed_on_slot_return >= submitted, "BUF-09 final NewFrame returns only after the slot final submission Fence completes");
            check(frame_pool.GetActiveFrameSlot() == original_slot, "BUF-10 real NewFrame returns to the original frame slot");
            const auto reused_buffer = frame_pool.AllocBuffer(frame_desc);
            check(reused_buffer._res == original_buffer._res && reused_buffer._res->Handle() == original_handle,
                  "BUF-10 canonical frame buffer is recycled with unchanged registry identity only after slot retirement");
            check(reused_buffer._key_hash == stale_buffer_lease._key_hash && stale_buffer_lease._lease_id != 0u &&
                      reused_buffer._lease_id != 0u && reused_buffer._lease_id != stale_buffer_lease._lease_id,
                  "BUF-10 true pointer and key reuse has a fresh manager lease identity");
            bool stale_return_rejected = false;
            try
            {
                frame_pool.FreeBuffer(stale_buffer_lease);
            }
            catch (const std::logic_error &)
            {
                stale_return_rejected = true;
            }
            check(stale_return_rejected, "BUF-10 stale returned handle cannot return a newer lease of the same resource");
            auto *reused_constant = ConstBufferPool::Acquire(32769u);
            check(reused_constant == constant_first || reused_constant == constant_second,
                  "BUF-10 constant pool reuses an original lease only after real Fence-protected slot reset");
            check(reused_constant->GetRequestedSize() == 32769u, "BUF-02 reused constant preserves the current lease requested bytes");
            auto *next_constant = ConstBufferPool::Acquire(32769u);
            check(next_constant != reused_constant, "BUF-10 recycled constant becomes exclusive immediately on reacquisition");
            frame_pool.FreeBuffer(reused_buffer);
        }

        const D3D12_RANGE whole_read{0u, 256u};
        u32 *mapped_readback = nullptr;
        check(SUCCEEDED(readback->Map(0u, &whole_read, reinterpret_cast<void **>(&mapped_readback))), "BUF-09 completed buffer readback map succeeds");
        bool buffer_correct = true;
        for (u32 index = 0; index < 64u; ++index) buffer_correct &= mapped_readback[index] == 0x81000000u + index * 37u;
        readback->Unmap(0u, &no_read);
        check(buffer_correct, "BUF-09 gated buffer contents survive logical release and frame-slot retirement");
        const D3D12_RANGE one_read{0u, 1u};
        u8 *constant_byte = nullptr;
        check(SUCCEEDED(constant_readback->Map(0u, &one_read, reinterpret_cast<void **>(&constant_byte))), "BUF-02 completed constant byte map succeeds");
        const bool constant_correct = constant_byte[0] == 0xA5u;
        constant_readback->Unmap(0u, &no_read);
        check(constant_correct, "BUF-02 one-byte constant upload reaches the GPU with its exact logical data");
        frame_pool.FreeBuffer(active_duplicate);
        for (const auto &lease : other_buffer_leases) frame_pool.FreeBuffer(lease);
        context.EndFrame();
        context.WaitForGpu();
        for (u32 slot = 0; slot < FrameResourceManager::kFrameResourceSlotCount; ++slot)
        {
            Ailu::Tests::AdvanceStandaloneFrameForValidation(frame_pool);
        }
        {
            // Exercise the actual material-table owner across both growth boundaries, retaining the old concrete versions.
            FrameResource materials;
            struct MaterialVersion
            {
                Ref<GPUBuffer> _buffer;
                std::vector<u32> _expected;
            };
            std::vector<MaterialVersion> versions;
            constexpr u64 kSceneIdentity = 0x4d4154434150u;
            for (const u32 count : {512u, 513u, 1025u})
            {
                auto *buffer = materials.GetMaterialBuffer(kSceneIdentity, count);
                check(buffer->GetRequestedSize() >= static_cast<u64>(count) * sizeof(MaterialData),
                      "Material table owner covers its complete required count");
                check(versions.empty() || versions.back()._buffer.get() != buffer,
                      "Material table growth publishes a replacement wrapper instead of resizing an old version");
                MaterialVersion version;
                version._buffer = std::dynamic_pointer_cast<GPUBuffer>(buffer->SharedFromThis());
                version._expected.resize(count * sizeof(MaterialData) / sizeof(u32));
                for (u32 word = 0u; word < version._expected.size(); ++word)
                    version._expected[word] = 0x4d000000u ^ (count * 65537u + word);
                buffer->SetData(reinterpret_cast<const u8 *>(version._expected.data()),
                                static_cast<u32>(version._expected.size() * sizeof(u32)));
                versions.emplace_back(std::move(version));
            }
            check(materials.GetMaterialBuffer(kSceneIdentity) == versions.back()._buffer.get()
                  && materials.GetMaterialBuffer(kSceneIdentity, 512u) == versions.back()._buffer.get(),
                  "Material table reads and smaller requirements keep the grown current owner");
            bool excessive_count_rejected = false;
            try { (void)materials.GetMaterialBuffer(kSceneIdentity, UINT32_MAX); }
            catch (const std::length_error &) { excessive_count_rejected = true; }
            check(excessive_count_rejected && materials.GetMaterialBuffer(kSceneIdentity) == versions.back()._buffer.get(),
                  "Unrepresentable material upload rejects before replacing the current owner");
            bool old_bounds_rejected = false;
            try
            {
                versions.front()._buffer->SetData(reinterpret_cast<const u8 *>(versions[1]._expected.data()),
                                                static_cast<u32>(versions[1]._expected.size() * sizeof(u32)));
            }
            catch (const std::invalid_argument &) { old_bounds_rejected = true; }
            check(old_bounds_rejected, "Retained 512-entry material version still rejects a 513-entry upload");
            for (const auto &version : versions)
            {
                std::vector<u32> actual(version._expected.size());
                version._buffer->ReadBack(reinterpret_cast<u8 *>(actual.data()), static_cast<u32>(actual.size() * sizeof(u32)));
                check(actual == version._expected, "Real GPU material uploads preserve all words including first and last across owner replacement");
            }
            context.EndFrame();
            context.WaitForGpu();
        }
        std::ofstream(output / "buffer-pool-summary.json")
            << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"forced_hash\":17,\"original_slot\":" << original_slot
            << ",\"submitted\":" << submitted << ",\"blocked_completed\":" << blocked_completed
            << ",\"completed_on_slot_return\":" << completed_on_slot_return << ",\"slot_wait_observed\":" << (slot_wait_observed ? "true" : "false")
            << ",\"buffer_requested_bytes\":752,\"constant_requested_bytes\":1,\"gpu_words\":64,\"gpu_constant_byte\":165}\n";
#else
        throw std::runtime_error("BUFFER-POOL requires a Debug build");
#endif
    }
}// namespace Ailu::Tests
