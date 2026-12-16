#pragma once

#include "RhiFramePoolValidation.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include "Render/RenderTexturePool.h"
#include <atomic>
#include <thread>

namespace Ailu::Tests
{
    // Explicit local-pool last-use boundary. This is an actual ordered native submission, not the global frame terminal.
    inline u64 SubmitLegacyRTPoolFenceForValidation()
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto callback_fence = MakeRef<std::atomic<u64>>(0u);
        auto command = RHICommandBufferPool::Get("RT lease explicit local boundary");
        static_cast<RHI::DX12::D3DCommandBuffer *>(command.get())->AddPostSubmitCallback([callback_fence](u64 fence)
        {
            callback_fence->store(fence, std::memory_order_release);
        });
        u64 submitted_fence = 0u;
        try
        {
            submitted_fence = context.ExecuteRHICommandBuffers({command.get()});
        }
        catch (...)
        {
            RHICommandBufferPool::Release(command);
            throw;
        }
        RHICommandBufferPool::Release(command);
        const u64 observed_fence = callback_fence->load(std::memory_order_acquire);
        RequirePool(observed_fence != 0u && observed_fence != ~u64(0) && observed_fence == submitted_fence,
                    "RT lease local boundary did not publish its actual native callback fence");
        return observed_fence;
    }

    inline void RunLegacyRTLeaseValidation(const std::filesystem::path &directory)
    {
#if defined(_DEBUG)
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(context);
        context.EndFrame();
        context.WaitForGpu();
        u32 checks = 0u;
        const auto check = [&checks](bool condition, const char *message)
        {
            RequirePool(condition, message);
            ++checks;
        };
        TextureDesc desc(31u, 17u, ERenderTargetFormat::kRGBAFloat);
        const auto key = MakeTextureCreateDesc(desc)._key;
        std::atomic<bool> foreign_standalone_rejected{false};
        std::thread foreign_standalone([&]
        {
            try
            {
                (void) RenderTexture::GetTempRT(FrameTicket{}, MakeTextureCreateDesc(desc), "M3 forbidden foreign standalone lease");
            }
            catch (const std::logic_error &)
            {
                foreign_standalone_rejected.store(true);
            }
        });
        foreign_standalone.join();
        check(foreign_standalone_rejected.load(), "A foreign producer cannot bypass standalone sealing with an explicit invalid ticket");
        const RTHash hash(79u);
        auto first = RenderTexture::Create(desc, "M3 RT frame N");
        auto second = RenderTexture::Create(desc, "M3 RT frame N+1");
        auto standalone = RenderTexture::Create(desc, "M3 RT standalone N");
        auto later_standalone = RenderTexture::Create(desc, "M3 RT standalone N+1");
        auto persistent = RenderTexture::Create(desc, "M3 RT persistent registration");
        context.FlushPendingCommands();
        context.WaitForGpu();
        RenderTexturePool pool;
        // These are isolated pool-metadata tickets, not two admitted Worker frames. The production frame credit stays one.
        const FrameTicket frame_n{900000u, 0u, 1u}, frame_next{900001u, 1u, 1u}, frame_reuse{900002u, 2u, 1u};
        const RTHandle first_lease(pool.Add(hash, key, first, frame_n));
        const auto physical_handle = first->Handle();
        const auto submit_color = [&context, &check](RenderTexture *texture, Color color)
        {
            auto callback_fence = MakeRef<std::atomic<u64>>(0u);
            auto command = CommandBufferPool::Get("M3 RT actual consumer");
            command->SetRenderTarget(texture);
            command->ClearRenderTarget(color);
            command->RecordNativeCallback([callback_fence](RHICommandBuffer *recording)
            {
                static_cast<RHI::DX12::D3DCommandBuffer *>(recording)->AddPostSubmitCallback([callback_fence](u64 fence)
                {
                    callback_fence->store(fence, std::memory_order_release);
                });
            });
            context.ExecuteCommandBufferSync(command);
            CommandBufferPool::Release(command);
            const u64 fence = callback_fence->load(std::memory_order_acquire);
            check(fence != 0u && fence != ~u64(0), "RT consumer has a real post-submit callback fence");
            return fence;
        };
        const u64 prefix_fence = submit_color(first.get(), Color(.25f, .5f, .75f, 1.f));
        pool.ReleaseSubmittedRT(first_lease, prefix_fence);
        context.WaitForFence(prefix_fence);
        check(!pool.GetByIDHash(hash, key, frame_next), "A completed prefix fence cannot retire a frame-owned RT lease");
        const RTHandle next_lease(pool.Add(hash, key, second, frame_next));
        const RTHandle standalone_lease(pool.Add(hash, key, standalone));
        pool.Register(persistent.get());
        const u64 standalone_prefix_fence = submit_color(standalone.get(), Color(.5f, .75f, .25f, 1.f));
        pool.ReleaseSubmittedRT(standalone_lease, standalone_prefix_fence);
        pool.CancelUnsubmittedRT(standalone_lease);
        const auto standalone_snapshot = pool.SealStandaloneRTs();
        check(standalone_snapshot.size() == 1u && standalone_snapshot.front()._id == standalone_lease._id,
              "Standalone seal captures only its temporary leases, excluding persistent registrations and frame tickets");
        check(pool.Get(standalone_lease) == nullptr, "A sealed standalone lease rejects a new frontend borrow");
        const RTHandle later_lease(pool.Add(hash, key, later_standalone));
        const auto expect_rejected = [&check](const auto &operation, const char *message)
        {
            bool rejected = false;
            try
            {
                operation();
            }
            catch (const std::logic_error &)
            {
                rejected = true;
            }
            check(rejected, message);
        };
        u64 final_fence = 0u, blocked_completed = 0u;
        {
            QueueGate gate(native_context.GetDevice(), native_context.GetValidationQueue());
            // A later group still consumes frame N's already-returned lease.
            final_fence = submit_color(first.get(), Color(.75f, .25f, .5f, 1.f));
            check(final_fence > prefix_fence, "Frame terminal proof covers a later native consumer than the returned prefix");
            auto duplicate_snapshot = standalone_snapshot;
            duplicate_snapshot.push_back(standalone_snapshot.front());
            expect_rejected([&] { pool.RetireStandaloneRTs(duplicate_snapshot, final_fence); },
                            "Duplicate handles cannot partially retire a standalone snapshot");
            pool.RetireFrameRTs(frame_n, final_fence);
            pool.RetireStandaloneRTs(standalone_snapshot, final_fence);
            blocked_completed = context.GetFenceValueGPU();
            check(!gate.Expired() && blocked_completed < final_fence, "The real RT consumer remains GPU-pending behind the queue gate");
            check(!pool.GetByIDHash(hash, key, frame_reuse), "RT reuse requires the exact final consumer fence, beyond CPU retirement");
            check(pool.Get(next_lease) == second.get(), "Frame N cleanup does not return a producing frame N+1 lease");
            check(pool.Get(later_lease) == later_standalone.get(), "Standalone N cleanup does not touch a lease acquired after its seal");
            pool.TryCleanUp();
            check(pool.Size() == 4u, "Maintenance retains all CPU-pending or GPU-pending physical RTs");
            expect_rejected([&] { pool.RetireFrameRTs(frame_n, final_fence); }, "Duplicate frame RT completion is rejected");
            expect_rejected([&] { pool.RetireStandaloneRTs(standalone_snapshot, final_fence); },
                            "Duplicate standalone RT completion is rejected");
            gate.Release();
            context.WaitForFence(final_fence);
            check(!gate.Expired(), "RT lease GPU gate watchdog did not decide completion");
        }
        const auto reused_a = pool.GetByIDHash(hash, key, frame_reuse);
        const auto reused_b = pool.GetByIDHash(hash, key, frame_reuse);
        check(reused_a && reused_b && *reused_a != *reused_b, "Both completed physical allocations become distinct exclusive leases");
        const RTHandle new_first(pool.Get(RTHandle(*reused_a)) == first.get() ? *reused_a : *reused_b);
        check(pool.Get(new_first) == first.get() && first->Handle() == physical_handle && new_first._id != first_lease._id,
              "True pointer and registry-generation reuse creates a different opaque lease ID");
        check(pool.Get(first_lease) == nullptr, "The old lease handle cannot resolve the physically reused RT");
        expect_rejected([&] { pool.ReleaseRT(first_lease); }, "A stale return cannot return the new lease of the same physical RT");
        check(pool.Get(new_first) == first.get(), "Rejected stale return leaves the replacement lease active");
        pool.ReleaseRT(RTHandle(*reused_a));
        pool.ReleaseRT(RTHandle(*reused_b));
        expect_rejected([&] { pool.ReleaseRT(new_first); }, "Duplicate return of the current lease is rejected");
        pool.MarkRTSubmissionStarted(next_lease);
        pool.CancelUnsubmittedRT(next_lease);
        expect_rejected([&] { pool.RetireFrameRTs(frame_next, final_fence); },
                        "Cancellation cannot retire a started RT submission without its actual callback fence");
        pool.FailFrameRTs(frame_next);
        check(pool.Get(next_lease) == nullptr, "Failed-frame lease rejects new frontend access");
        expect_rejected([&] { pool.RetireFrameRTs(frame_next, final_fence); }, "Failure cannot be converted into successful retirement");
        pool.CancelUnsubmittedRT(later_lease);
        const auto later_snapshot = pool.SealStandaloneRTs();
        check(later_snapshot.size() == 1u && later_snapshot.front()._id == later_lease._id,
              "The next standalone terminal owns its separate sealed lease list");
        pool.FailStandaloneRTs(later_snapshot);
        const u64 cleanup_fence = SubmitLegacyRTPoolFenceForValidation();
        context.WaitForFence(cleanup_fence);
        pool.RetireFrameRTs(frame_reuse, cleanup_fence);
        expect_rejected([&] { pool.RetireStandaloneRTs(later_snapshot, cleanup_fence); },
                        "A failed standalone snapshot remains pinned after later healthy GPU work");
        MemoryPoolStats stats;
        pool.CapturePoolStats(stats);
        check(stats._cached_count == 2u && stats._pending_fence_count == 2u && stats._total_count == 4u,
              "Memory stats distinguish completed cache entries from two explicitly failed pinned leases");
        pool.UnRegister(persistent->ID());
        context.WaitForGpu();
        std::ofstream(directory / "legacy-rt-lease-summary.json")
            << "{\"status\":\"PASS\",\"checks\":" << checks << ",\"prefix_fence\":" << prefix_fence
            << ",\"standalone_prefix_fence\":" << standalone_prefix_fence << ",\"final_fence\":" << final_fence
            << ",\"blocked_completed\":" << blocked_completed
            << ",\"completed\":" << context.GetFenceValueGPU() << ",\"first_lease\":" << first_lease._id
            << ",\"replacement_lease\":" << new_first._id << ",\"pending_failed\":" << stats._pending_fence_count
            << ",\"cached\":" << stats._cached_count << ",\"metadata_tickets_only\":true}\n";
#else
        throw std::runtime_error("LEGACY-RT-LEASE requires a Debug build");
#endif
    }
}
