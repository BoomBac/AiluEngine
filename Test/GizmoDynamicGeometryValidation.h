#include "Render/GpuResourceRegistry.h"
#pragma once

#include "RhiFrameTicketValidation.h"
#include "Render/Buffer.h"
#include "Render/CommandBuffer.h"
#include "Render/GfxCommand.h"
#include "Render/Gizmo.h"
#include "Render/GraphicsContext.h"
#include "Render/RenderingData.h"
#include "Render/Texture.h"
#include <d3d12.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>

namespace Ailu::Tests
{
    inline void RunGizmoDynamicGeometryValidation(Application &app, const std::filesystem::path &directory)
    {
        using namespace Render;
        auto &context = GraphicsContext::Get();
        auto &manager = FrameResourceManager::Get();
        auto &native_context = static_cast<RHI::DX12::D3DContext &>(context);
        const bool previous_multi_thread = app._is_multi_thread_rendering.load();
        const bool previous_inter_frame = g_engine_config._enable_inter_frame_streaming;
        const auto check = [](bool condition, const char *message)
        {
            if (!condition)
                throw std::runtime_error(message);
        };
        struct FrameSnapshots
        {
            FrameTicket _ticket{};
            std::array<Ref<const VertexBufferBindingSnapshot>, 6u> _bindings;
            std::array<BufferHandle, 6u> _vertex_buffers;
            std::array<std::array<float, 3u>, 6u> _positions{};
            std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 6u> _readbacks;
        };
        struct CpuGate
        {
            std::mutex _mutex;
            std::condition_variable _condition;
            bool _entered = false, _released = false;
            void Open()
            {
                std::lock_guard lock(_mutex);
                _released = true;
                _condition.notify_all();
            }
        };
        auto gate = MakeRef<CpuGate>();
        struct ReleaseGate
        {
            Ref<CpuGate> _gate;
            ~ReleaseGate() { _gate->Open(); }
        } release_gate{gate};
        constexpr u32 kSlots = FrameResourceManager::kFrameResourceSlotCount, kVerifiedFrames = kSlots * 2u;
        std::array<std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 6u>, kSlots> readbacks;
        std::array<Ref<FrameSnapshots>, kSlots> retained;
        std::array<u64, kSlots> epochs{};
        u32 verified_frames = 0u;
        bool lead_observed = false;
        std::ofstream rows(directory / "gizmo-dynamic-geometry-tickets.csv");
        rows << "source_frame_id,slot,epoch,terminal_fence,completed_fence,views,geometry_snapshots\n";
        const auto byte_count = [](u32 draw) { return (draw % 3u == 2u ? 2u : 3u) * sizeof(float); };
        const auto verify_mapped = [&](const FrameSnapshots &frame)
        {
            for (u32 draw = 0u; draw < frame._bindings.size(); ++draw)
            {
                const auto &binding = frame._bindings[draw];
                check(binding && binding->_native_bindings, "Gizmo must retain native vertex bindings");
                auto *native = static_cast<ID3D12Resource *>(binding->_native_bindings->NativeResource()._res);
                check(native != nullptr, "Gizmo native vertex stream must exist");
                void *bytes = nullptr;
                const D3D12_RANGE read_range{0u, byte_count(draw)}, no_write{0u, 0u};
                check(SUCCEEDED(native->Map(0u, &read_range, &bytes)), "Gizmo dynamic vertex stream must be CPU visible");
                const bool matches = std::memcmp(bytes, frame._positions[draw].data(), byte_count(draw)) == 0;
                native->Unmap(0u, &no_write);
                check(matches, "Later Gizmo frames/views overwrote a retained native UPLOAD snapshot");
            }
        };
        const auto capture = [&](const FrameTicket &ticket, u32 variation)
        {
            auto frame = MakeRef<FrameSnapshots>();
            frame->_ticket = ticket;
            frame->_readbacks = readbacks[ticket._slot_index];
            RenderPassContext pass{};
            pass._frame = context.GetProducingFrameContext();
            pass._view._width = pass._view._height = 64u;
            check(pass._frame._frame_index == ticket._frame_id && pass._frame._frame_slot == ticket._slot_index &&
                      pass._frame._slot_epoch == ticket._slot_epoch, "Gizmo pass must use its producing ticket, never backend progress");
            for (u32 view = 0u; view < 2u; ++view)
            {
                CommandBuffer commands(view == 0u ? "Gizmo first view snapshot" : "Gizmo second view snapshot");
                const float offset = static_cast<float>(variation);
                const Vector3f world = view == 0u ? Vector3f(1.f + offset, 2.f, 3.f) : Vector3f(4.f + offset, 5.f, 6.f);
                const Vector2f screen = view == 0u ? Vector2f(8.f + offset, 12.f + offset) : Vector2f(24.f + offset, 28.f + offset);
                Gizmo::DrawLine(world, world + Vector3f::kRight, Math::Colors::kRed);
                Gizmo::DrawLine(screen, screen + Vector2f(4.f, 0.f), Math::Colors::kGreen);
                Gizmo::DrawTexture(Rect(static_cast<u16>(screen.x), static_cast<u16>(screen.y), 8u, 8u), Texture::s_p_default_white);
                Gizmo::Submit(&commands, &pass);
                Gizmo::EndFrame();
                const u32 base = view * 3u;
                frame->_positions[base] = {world.x, world.y, world.z};
                frame->_positions[base + 1u] = {screen.x, screen.y, -48.5f};
                frame->_positions[base + 2u] = {screen.x / 32.f - 1.f, 1.f - screen.y / 32.f, 0.f};
                u32 draw_index = base;
                for (const auto *packet : commands.GetCommands())
                {
                    if (packet->GetCmdType() != EGpuCommandType::kDraw)
                        continue;
                    const auto *draw = static_cast<const CommandDraw *>(packet);
                    check(draw_index < base + 3u && draw->_vertex_bindings && draw->_vertex_bindings->_native_bindings,
                          "Gizmo must record exactly world, screen and texture draws per view");
                    const auto *buffer = static_cast<const VertexBuffer *>(GpuResourceRegistry::Get().Resolve(draw->_vb));
                    check(buffer && buffer->GetBindlessSRVIndex() < 0, "Gizmo input-assembler geometry must not allocate a bindless vertex SRV");
                    frame->_vertex_buffers[draw_index] = draw->_vb;
                    frame->_bindings[draw_index++] = draw->_vertex_bindings;
                }
                check(draw_index == base + 3u && commands.SubmissionFrameId() == ticket._frame_id,
                      "Gizmo view lost its producing identity or one of the three geometry snapshots");
            }
            for (u32 draw = 0u; draw < 3u; ++draw)
            {
                check(frame->_vertex_buffers[draw] != frame->_vertex_buffers[draw + 3u] &&
                          frame->_bindings[draw] != frame->_bindings[draw + 3u] &&
                          frame->_bindings[draw]->_native_bindings->NativeResource()._res !=
                              frame->_bindings[draw + 3u]->_native_bindings->NativeResource()._res,
                      "Each Gizmo Submit within a frame must own independent snapshot/native storage");
            }
            verify_mapped(*frame);
            return frame;
        };
        const auto queue_copy = [&](const Ref<FrameSnapshots> &frame, bool delayed)
        {
            auto commands = CommandBufferPool::Get("Gizmo immutable native snapshot GPU readbacks");
            commands->RecordNativeCallback([frame, gate, delayed, byte_count, check](RHICommandBuffer *recording)
            {
                if (delayed)
                {
                    std::unique_lock lock(gate->_mutex);
                    gate->_entered = true;
                    gate->_condition.notify_all();
                    check(gate->_condition.wait_for(lock, std::chrono::seconds(10), [&] { return gate->_released; }),
                          "Gizmo diagnostic CPU gate watchdog expired");
                }
                auto *native = static_cast<RHI::DX12::D3DCommandBuffer *>(recording);
                for (u32 draw = 0u; draw < frame->_bindings.size(); ++draw)
                {
                    auto *source = static_cast<ID3D12Resource *>(frame->_bindings[draw]->_native_bindings->NativeResource()._res);
                    native->RetainResource(source);
                    native->RetainResource(frame->_readbacks[draw].Get());
                    native->NativeCmdList()->CopyBufferRegion(frame->_readbacks[draw].Get(), 0u, source, 0u, byte_count(draw));
                }
            });
            context.ExecuteCommandBuffer(commands);
            CommandBufferPool::Release(commands);
        };
        const auto verify_retired = [&](const Ref<FrameSnapshots> &frame, const FrameSlotState &state, bool report)
        {
            const u64 completed = context.GetFenceValueGPU();
            // NewFrame may already have replaced the slot metadata; the caller retains the old exact ticket/fence value.
            check(state._ticket == frame->_ticket && state._cpu_complete && !state._failed && state._submitted_fence != 0u &&
                      state._submitted_fence != ~u64(0) && completed >= state._submitted_fence,
                  "Gizmo byte validation requires its exact completed CPU/GPU ticket");
            verify_mapped(*frame);
            for (u32 draw = 0u; draw < frame->_bindings.size(); ++draw)
            {
                void *bytes = nullptr;
                const D3D12_RANGE read_range{0u, byte_count(draw)}, no_write{0u, 0u};
                check(SUCCEEDED(frame->_readbacks[draw]->Map(0u, &read_range, &bytes)), "Gizmo GPU readback Map failed");
                const bool matches = std::memcmp(bytes, frame->_positions[draw].data(), byte_count(draw)) == 0;
                frame->_readbacks[draw]->Unmap(0u, &no_write);
                check(matches, "Gizmo GPU consumer read overwritten geometry from another frame/view");
            }
            if (report)
            {
                ++verified_frames;
                rows << frame->_ticket._frame_id << ',' << frame->_ticket._slot_index << ',' << frame->_ticket._slot_epoch << ','
                     << state._submitted_fence << ',' << completed << ",2,6\n";
            }
        };
        StopRenderWorkerForValidation(app, context);
        const auto standalone = manager.GetActiveFrameTicket();
        if (standalone.IsValid() && !manager.CaptureSlotState(standalone)._sealed)
        {
            check(!context.HasSubmissionFrameProtocol(), "Gizmo setup cannot finalize an unrelated explicit producer");
            // Previous geometry oracles leave one live standalone allocation. A real terminal seals it and publishes its actual fence.
            context.EndFrame();
            const auto completed = manager.CaptureSlotState(standalone);
            check(completed._sealed && completed._cpu_complete && !completed._failed && completed._submitted_fence != 0u &&
                      completed._submitted_fence != ~u64(0), "Gizmo setup must finish the preceding standalone ticket");
        }
        context.WaitForGpu();
        g_engine_config._enable_inter_frame_streaming = true;
        try
        {
            for (auto &slot : readbacks)
            {
                for (auto &buffer : slot)
                    buffer = CreateCpuBuffer(native_context.GetDevice(), D3D12_HEAP_TYPE_READBACK);
            }
            app.SetMultiThreadRendering(true);
            check(context.SubmissionFrameCapacity() == 2u, "Gizmo validation requires actual inter-frame capacity two");
            // Resource creation and shader publication are legal finite boundaries, warmed before the one controlled overlap gate.
            for (u32 warmup = 0u; warmup < kSlots; ++warmup)
            {
                const auto ticket = BeginTicketFrameForValidation();
                auto frame = capture(ticket, warmup);
                queue_copy(frame, false);
                const auto state = FinishTicketFrameForValidation(ticket);
                context.WaitForFence(state._submitted_fence);
                verify_retired(frame, state, false);
            }
            context.ProcessPendingShaderUpdates();
            check(!GraphicsPipelineStateMgr::Get().HasPendingShaderCompiles(), "Gizmo startup shader notifications remain before CPU gate");
            FrameTicket first{};
            for (u32 iteration = 0u; iteration < kVerifiedFrames; ++iteration)
            {
                const auto active = manager.GetActiveFrameTicket();
                const u32 target = (active._slot_index + 1u) % kSlots;
                // Reservation waits only true CPU credit. Exact slot retirement is the existing NewFrame boundary.
                const u64 source = context.ReserveSubmissionFrame();
                const auto old_state = retained[target] ? manager.CaptureSlotState(retained[target]->_ticket) : FrameSlotState{};
                manager.NewFrame(source);
                if (retained[target])
                {
                    verify_retired(retained[target], old_state, true);
                    retained[target].reset();
                }
                context.BindSubmissionFrameResource(nullptr);
                context.BeginSubmissionFrame(source);
                const auto ticket = manager.GetActiveFrameTicket();
                check(ticket.IsValid() && ticket._slot_index == target && ticket._slot_epoch > epochs[target], "Gizmo slot wrap lost its epoch");
                epochs[target] = ticket._slot_epoch;
                auto frame = capture(ticket, iteration + kSlots);
                for (const auto &prior : retained)
                {
                    if (prior)
                        verify_mapped(*prior);
                }
                queue_copy(frame, iteration == 0u);
                if (iteration == 0u)
                {
                    first = ticket;
                    std::unique_lock lock(gate->_mutex);
                    check(gate->_condition.wait_for(lock, std::chrono::seconds(5), [&] { return gate->_entered; }),
                          "Gizmo native consumer never entered its diagnostic gate");
                }
                if (iteration == 1u)
                {
                    const auto protocol = context.CaptureSubmissionProtocolSnapshot();
                    check(!manager.CaptureSlotState(first)._cpu_complete && protocol._frame_capacity == 2u &&
                              protocol._reserved_frames + protocol._admitted_frames == 2u,
                          "Gizmo N+1 was not prepared while N remained an actual pending consumer");
                    lead_observed = true;
                    gate->Open();
                }
                context.EndFrame();
                context.SealSubmissionFrame();
                retained[target] = std::move(frame);
            }
            context.DrainSubmissionFrames();
            u64 tail_fence = 0u;
            for (const auto &frame : retained)
                tail_fence = std::max(tail_fence, manager.CaptureSlotState(frame->_ticket)._submitted_fence);
            context.WaitForFence(tail_fence);
            for (auto &frame : retained)
            {
                verify_retired(frame, manager.CaptureSlotState(frame->_ticket), true);
                frame.reset();
            }
            check(verified_frames == kVerifiedFrames && lead_observed, "Gizmo overlap/wrap validation omitted a frame");
            StopRenderWorkerForValidation(app, context);
            context.WaitForGpu();
            g_engine_config._enable_inter_frame_streaming = previous_inter_frame;
            app.SetMultiThreadRendering(previous_multi_thread);
            std::ofstream(directory / "gizmo-dynamic-geometry-validation.json")
                << "{\"status\":\"PASS\",\"actual_cpu_capacity\":2,\"gpu_slots\":3,\"warmup_frames\":3,\"verified_frames\":6,"
                   "\"same_frame_two_submits\":true,\"world_screen_texture\":true,\"native_upload_bytes_preserved\":true,"
                   "\"distinct_vertex_wrappers\":true,\"distinct_native_storage\":true,\"both_views_native_bytes_preserved\":true,"
                   "\"gpu_snapshot_readbacks\":36,\"n_plus_1_prepared_before_n_cpu_complete\":true,\"vertex_bindless_srv_disabled\":true,"
                   "\"scope\":\"native UPLOAD bytes and GPU copy/readback; no Gizmo raster claim\"}\n";
        }
        catch (...)
        {
            gate->Open();
            context.SetMultiThreadRendering(false);
            app.SetMultiThreadRendering(false);
            context.WaitForGpu();
            g_engine_config._enable_inter_frame_streaming = previous_inter_frame;
            throw;
        }
    }
}
