#pragma once

#include "RhiSceneSubmissionBoundaryValidation.h"

namespace Ailu::Tests
{
    template<typename app_t>
    void RunRenderConfigBoundaryValidation(app_t &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &native = static_cast<RHI::DX12::D3DContext &>(context);
        StopRenderWorkerForValidation(app, context);
        context.WaitForGpu();
        app.SetMultiThreadRendering(true);
        struct ConfigObservation
        {
            std::atomic<u32> _applied{0u}, _wrong_thread{0u}, _before_reader{0u};
            std::atomic<bool> _cpu_complete{false}, _producer_closed{false};
            std::atomic<u64> _fence{0u};
        };
        auto observation = MakeRef<ConfigObservation>();
        const auto owner_thread = std::this_thread::get_id();
        u64 updated_frame_id = 0u, empty_frame_id = 0u, empty_fence = 0u, diagnostic_evictable_groups = 0u;
        try
        {
            {
                QueueGate gpu_gate(native.GetDevice(), native.GetValidationQueue());
                auto reader = MakeRef<SceneBoundaryReaderGate>();
                SceneBoundaryReaderRelease release_reader{reader};
                const auto ticket = BeginTicketFrameForValidation();
                updated_frame_id = ticket._frame_id;
                auto commands = CommandBufferPool::Get("M3 render-config update delayed reader");
                commands->RecordNativeCallback([reader](RHICommandBuffer *) { reader->Read(nullptr, 0u); });
                context.ExecuteCommandBuffer(commands);
                CommandBufferPool::Release(commands);
                RequirePool(reader->WaitUntilEntered(), "Render-config reader did not start before queueing its update");
                app.QueueRenderConfigUpdate([observation, reader, ticket, owner_thread]
                {
                    if (std::this_thread::get_id() != owner_thread)
                    {
                        ++observation->_wrong_thread;
                        return;
                    }
                    if (!reader->_reader_done.load(std::memory_order_acquire))
                        ++observation->_before_reader;
                    auto &owner_context = GraphicsContext::Get();
                    const auto state = FrameResourceManager::Get().CaptureSlotState(ticket);
                    observation->_cpu_complete.store(state._cpu_complete);
                    observation->_producer_closed.store(!owner_context.HasProducingFrame());
                    observation->_fence.store(state._submitted_fence);
                    ++observation->_applied;
                });
                RequirePool(observation->_applied.load() == 0u && !reader->_reader_done.load() && !context.IsSubmissionFrameSealed(),
                            "Unsealed render-config queue executed its Main closure immediately");
                context.EndFrame();
                std::atomic<bool> entering_end_frame{false}, returned_end_frame{false}, held_until_reader{false};
                std::jthread release_backend([&]
                {
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                    while (!entering_end_frame.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
                        std::this_thread::yield();
                    const auto hold_until = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
                    while (std::chrono::steady_clock::now() < hold_until)
                        std::this_thread::yield();
                    held_until_reader.store(entering_end_frame.load() && !returned_end_frame.load() && observation->_applied.load() == 0u);
                    reader->Open();
                });
                entering_end_frame.store(true, std::memory_order_release);
                app.EndFrame();
                returned_end_frame.store(true, std::memory_order_release);
                release_backend.join();
                const u64 fence = observation->_fence.load();
                RequirePool(held_until_reader.load() && observation->_applied.load() == 1u && observation->_wrong_thread.load() == 0u &&
                                observation->_before_reader.load() == 0u && observation->_cpu_complete.load() &&
                                observation->_producer_closed.load() && !reader->_expired.load(),
                            "Render-config EndFrame did not Seal/join its reader before applying its Main closure exactly once");
                RequirePool(fence != 0u && fence != ~u64(0) && !gpu_gate.Expired() && context.GetFenceValueGPU() < fence,
                            "Render-config CPU boundary incorrectly waited for GPU idle");
                gpu_gate.Release();
                context.WaitForFence(fence);
            }
            {
                auto reader = MakeRef<SceneBoundaryReaderGate>();
                SceneBoundaryReaderRelease release_reader{reader};
                const auto ticket = BeginTicketFrameForValidation();
                empty_frame_id = ticket._frame_id;
                auto commands = CommandBufferPool::Get("M3 empty render-config queue does not drain");
                commands->RecordNativeCallback([reader](RHICommandBuffer *) { reader->Read(nullptr, 0u); });
                context.ExecuteCommandBuffer(commands);
                CommandBufferPool::Release(commands);
                RequirePool(reader->WaitUntilEntered(), "Empty render-config reader did not start before its terminal");
                context.EndFrame();
                app.EndFrame();
                RequirePool(context.IsSubmissionFrameSealed() && !reader->_reader_done.load() && !reader->_expired.load() &&
                                observation->_applied.load() == 1u, "Empty render-config queue added a normal EndFrame CPU drain or replayed its old update");
                const u64 diagnostic_fence = context.GetFenceValueCPU();
                const auto residency = AssetSystem::Get().ResidencyDiagnostics();
                (void) AssetSystem::Get().GetAssetDiagnostics(true);
                diagnostic_evictable_groups = residency._evictable_groups;
                RequirePool(!reader->_reader_done.load() && !reader->_expired.load() && context.IsSubmissionFrameSealed() &&
                                context.GetFenceValueCPU() == diagnostic_fence && context.LastSubmissionFrameId() == ticket._frame_id,
                            "Read-only residency/payload diagnostics drained the sealed frame before its reader was released");
                // There is no public budget getter or non-force Trim API; do not overwrite a caller budget or force eviction here.
                reader->Open();
                context.WaitForSubmissionFrame();
                const auto completed = FrameResourceManager::Get().CaptureSlotState(ticket);
                empty_fence = completed._submitted_fence;
                RequirePool(completed._cpu_complete && empty_fence != 0u && empty_fence != ~u64(0),
                            "Empty render-config frame did not complete after its reader was released");
                context.WaitForFence(empty_fence);
            }
            StopRenderWorkerForValidation(app, context);
            std::ofstream(directory / "render-config-boundary.json")
                << "{\"passed\":true,\"queued_update_count\":1,\"applied_on_main_once\":true,\"applied_after_cpu_complete\":true,"
                   "\"gpu_pending_at_apply\":true,\"empty_queue_no_drain\":true,\"updated_frame_id\":" << updated_frame_id
                << ",\"updated_terminal_fence\":" << observation->_fence.load() << ",\"empty_frame_id\":" << empty_frame_id
                << ",\"empty_terminal_fence\":" << empty_fence << ",\"residency_diagnostics_no_drain\":true,"
                   "\"payload_diagnostics_no_drain\":true,\"diagnostic_evictable_groups\":"
                << diagnostic_evictable_groups << ",\"trim_under_budget_candidate_tested\":false,"
                   "\"trim_test_limitation\":\"no public budget getter or non-force Trim API\"}\n";
        }
        catch (...)
        {
            StopRenderWorkerForValidation(app, context);
            context.WaitForGpu();
            throw;
        }
    }
}