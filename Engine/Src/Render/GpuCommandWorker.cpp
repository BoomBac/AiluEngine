#include "pch.h"
#include "Render/GpuCommandWorker.h"

#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
#include "Framework/Common/Utils.h"
#include "Render/CommandBuffer.h"
#include "Render/GfxCommand.h"
#include "Render/FrameResource.h"
#include "Render/GpuResource.h"
#include "Render/GraphicsContext.h"
#include "Render/Material.h"
#include "Render/RayTracing/RayTracingShader.h"
#include "Render/Shader.h"
#include "Render/ShaderArtifactCache.h"

#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureService.h"
#include "Render/FrameDebugger/FrameCaptureSession.h"
#include "Render/FrameDebugger/FrameCaptureWriter.h"
#endif

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <format>
#include <stdexcept>

namespace Ailu::Render
{
    namespace
    {
        struct OwnerPumpGuard
        {
            explicit OwnerPumpGuard(bool &active) : _active(active)
            {
                if (_active)
                    throw std::logic_error("Synchronous recording cannot re-enter its own command pump");
                _active = true;
            }
            ~OwnerPumpGuard() { _active = false; }
            bool &_active;
        };

        i64 SteadyNowNs()
        {
            return std::chrono::duration_cast<std::chrono::nanoseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                .count();
        }

        void SetFirstTimestampNs(std::atomic<i64> &target, i64 now_ns)
        {
            i64 expected = 0;
            target.compare_exchange_strong(expected, now_ns, std::memory_order_acq_rel, std::memory_order_relaxed);
        }

        void UpdateAtomicMax(std::atomic<u32> &target, u32 value)
        {
            u32 observed = target.load(std::memory_order_relaxed);
            while (observed < value && !target.compare_exchange_weak(observed, value, std::memory_order_relaxed)) {}
        }

        f32 ElapsedMs(i64 start_ns, i64 end_ns)
        {
            if (start_ns <= 0 || end_ns <= start_ns)
                return 0.0f;
            return static_cast<f32>(static_cast<double>(end_ns - start_ns) * 1e-6);
        }

#if AILU_ENABLE_FRAME_DEBUGGER
        // Snapshot values are owned by the queued packet; graph pools may already have been recycled.
        u32 RecordRenderGraphPassCapture(FrameDebugger::FrameCaptureWriter &writer,
                                         const FrameDebugger::CapturePassMetadata &meta)
        {
            if (!meta._graph_snapshot || meta._sorted_index >= meta._graph_snapshot->_passes.size())
                return FrameDebugger::kInvalidFrameEventId;
            const auto &graph = *meta._graph_snapshot;
            const auto &pass = graph._passes[meta._sorted_index];
            FrameDebugger::RenderGraphPassCapture pass_cap;
            pass_cap._name = writer.InternString(pass._name);
            pass_cap._pass_type = static_cast<u8>(pass._type);
            pass_cap._submission_index = meta._submission_index;
            pass_cap._allow_parallel_recording = meta._allow_parallel_recording;
            pass_cap._view_id = graph._view_id;
            pass_cap._graph_execution_id = graph._execution_id;
            pass_cap._pass_record_index = pass._record_index;
            pass_cap._sorted_index = pass._sorted_index;
            pass_cap._is_debugger_internal = pass._is_debugger_internal;
            const auto record_accesses = [&](bool is_output)
            {
                const u32 begin = writer.RGResourceAccessDataIndex();
                for (const auto &record : pass._accesses)
                {
                    if (record._is_output != is_output)
                        continue;
                    FrameDebugger::RenderGraphResourceAccessCapture access_cap;
                    const auto name = writer.InternString(record._resource_name);
                    access_cap._resource_id = writer.RegisterObject(
                        reinterpret_cast<void *>(record._runtime_instance_id),
                        record._is_texture ? FrameDebugger::ECaptureObjectType::kTexture : FrameDebugger::ECaptureObjectType::kBuffer,
                        name);
                    access_cap._resource_name = name;
                    access_cap._handle_id = record._handle._id;
                    access_cap._handle_version = record._handle._version;
                    access_cap._usage = static_cast<u32>(record._access._usage);
                    access_cap._load_action = static_cast<u8>(record._access._load);
                    access_cap._store_action = static_cast<u8>(record._access._store);
                    access_cap._mip_level = record._access._mip_level;
                    access_cap._mip_count = record._access._mip_count;
                    access_cap._array_slice = record._access._array_slice;
                    access_cap._array_slice_count = record._access._array_slice_count;
                    access_cap._all_sub_resources = record._access._all_sub_resources;
                    writer.RecordRenderGraphResourceAccess(access_cap);
                }
                return static_cast<u16>(writer.RGResourceAccessDataIndex() - begin);
            };
            pass_cap._input_range_begin = writer.RGResourceAccessDataIndex();
            pass_cap._input_count = record_accesses(false);
            pass_cap._output_range_begin = writer.RGResourceAccessDataIndex();
            pass_cap._output_count = record_accesses(true);
            return writer.RecordRenderGraphPassEvent(pass_cap);
        }
#endif
    } // namespace

    GpuCommandWorker::CommandGroup::~CommandGroup()
    {
        ReleaseOwnedResources();
    }

    GpuCommandWorker::CommandGroup::CommandGroup(CommandGroup &&other) noexcept
        : _cmds(std::move(other._cmds)), _params(std::move(other._params)), _sequence(other._sequence)
    {
        other._cmds.clear();
        other._params = SubmitParams{};
        other._sequence = 0u;
    }

    GpuCommandWorker::CommandGroup &GpuCommandWorker::CommandGroup::operator=(CommandGroup &&other) noexcept
    {
        if (this == &other)
            return *this;
        ReleaseOwnedResources();
        _cmds = std::move(other._cmds);
        _params = std::move(other._params);
        _sequence = other._sequence;
        other._cmds.clear();
        other._params = SubmitParams{};
        other._sequence = 0u;
        return *this;
    }

    void GpuCommandWorker::CommandGroup::ReleaseOwnedResources()
    {
        for (auto &c : _cmds)
            CommandPool::Get().DeAlloc(c);
        _cmds.clear();
        for (auto handle : _params._released_temp_rts)
            g_pRenderTexturePool->CancelUnsubmittedRT(handle);
        _params._released_temp_rts.clear();
        _params._backend_payload.reset();
    }

    GpuCommandWorker::GpuCommandWorker(GraphicsContext *context)
        : _wake_state(MakeRef<WakeState>()), _worker_thread(nullptr), _ctx(context), _is_stop(false)
    {
        const char *defer = std::getenv("AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL");
        _defer_until_seal = defer != nullptr && defer[0] == '1' && defer[1] == '\0';
        if (_defer_until_seal)
        {
            LOG_INFO("Render submission diagnostic: defer normal consumption until Seal; ordered Pause/backpressure can drain a prefix");
        }
    }

    GpuCommandWorker::~GpuCommandWorker()
    {
        Stop();
        LOG_INFO("Destory GpuCommandWorker");
    }

    void GpuCommandWorker::SubmitUpdateShader(Object *obj)
    {
        if (obj == nullptr)
            return;
        LOG_INFO("Submit shader update for {}", obj->Name());
        auto owner = obj->SharedFromThis();
        if (!owner)
            throw std::invalid_argument("Deferred shader update requires an owned object");
        std::lock_guard lock(_wake_state->_mutex);
        if (_pending_update_shaders.size() >= 64u)
            throw std::overflow_error("Pending shader update capacity exhausted");
        _pending_update_shaders.push_back(std::move(owner));
    }

    bool GpuCommandWorker::HasPendingShaderUpdates() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return !_pending_update_shaders.empty();
    }

    void GpuCommandWorker::NoteFirstRecordBegin()
    {
        SetFirstTimestampNs(_frame_first_record_ns, SteadyNowNs());
    }

    void GpuCommandWorker::NoteSubmissionDispatched()
    {
        PROFILE_BLOCK_CPU(std::format("Frame_{}_SubmitFence_{}", _wake_state->_frame_id, _ctx->GetFenceValueCPU()));
        SetFirstTimestampNs(_frame_first_submit_ns, SteadyNowNs());
        if (_frame_seal_ns.load(std::memory_order_acquire) == 0)
            _submit_before_seal_count.fetch_add(1u, std::memory_order_relaxed);
    }

    void GpuCommandWorker::ResetFrameTelemetryAnchors(bool preserve_pending_enqueue)
    {
        if (preserve_pending_enqueue)
        {
            _frame_first_enqueue_ns.store(SteadyNowNs(), std::memory_order_release);
        }
        else
        {
            _current_queue_depth.store(0u, std::memory_order_release);
            _frame_first_enqueue_ns.store(0, std::memory_order_release);
        }
        _frame_first_record_ns.store(0, std::memory_order_release);
        _frame_first_submit_ns.store(0, std::memory_order_release);
        _frame_seal_ns.store(0, std::memory_order_release);
        _peak_ingress_queue_depth.store(0u, std::memory_order_release);
        _peak_outstanding_groups.store(0u, std::memory_order_release);
        _peak_in_flight_batches.store(0u, std::memory_order_release);
        _submit_before_seal_count.store(0u, std::memory_order_release);
        _head_of_line_wait_count.store(0u, std::memory_order_release);
    }

    u64 GpuCommandWorker::Push(Vector<GfxCommand *> &&cmds, SubmitParams &&params)
    {
        const i64 now_ns = SteadyNowNs();
        const bool is_end_frame = params._is_end_frame;
        CommandGroup admitted(std::move(cmds), std::move(params), 0u);
        u64 sequence = 0u;
        {
            std::unique_lock lock(_wake_state->_mutex);
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (_is_stop.load(std::memory_order_acquire) && !IsOwnerThread())
                throw std::runtime_error("Command admission after worker stop");
            if (_wake_state->_pause_requested && !IsOwnerThread())
                throw std::runtime_error("Command admission is paused; background producers must defer or retry");
            const bool next_prelude = _wake_state->_uses_frame_protocol && _wake_state->_terminal_sequence != 0u;
            if (next_prelude && (is_end_frame || admitted._params._is_render_graph_pass ||
                std::any_of(admitted._cmds.begin(), admitted._cmds.end(), [](const auto *command)
                { return command != nullptr && command->GetCmdType() == EGpuCommandType::kDraw; })))
                throw std::logic_error("Frame drawing cannot follow its terminal packet");
            // Credits cover queue, local ingress, accumulating groups and submitted-prefix-blocked batches.
            constexpr u32 kActiveHighWatermark = 256u;
            constexpr u32 kPreludeCapacity = 4096u;
            constexpr u32 kLowWatermark = 128u;
            const u32 high_watermark = _wake_state->_explicit_frame && !next_prelude ? kActiveHighWatermark : kPreludeCapacity;
            while (!is_end_frame && _wake_state->_outstanding_groups >= high_watermark)
            {
                if (IsOwnerThread() && (_worker_thread == nullptr || _defer_until_seal) && _wake_state->_frame_active && !next_prelude &&
                    _pause_depth == 0u && !_owner_pump_active)
                {
                    // Sync consumes here; the deferred diagnostic requests an ordered Pause. Neither seals nor advances the frame.
                    lock.unlock();
                    FlushPending();
                    lock.lock();
                    continue;
                }
                const bool can_block = IsOwnerThread() && _worker_thread != nullptr && _wake_state->_frame_active &&
                    !next_prelude && _pause_depth == 0u;
                if (!can_block)
                    throw std::overflow_error("Command admission capacity exhausted; producer must defer or retry");
                PROFILE_BLOCK_CPU("GpuCommandWorker_ProducerBackpressure");
                _wake_state->_cv.wait(lock, [&]()
                {
                    return _wake_state->_outstanding_groups <= kLowWatermark || _wake_state->_is_stop || _wake_state->_failure;
                });
                if (_wake_state->_failure)
                    std::rethrow_exception(_wake_state->_failure);
                if (_wake_state->_is_stop)
                    throw std::runtime_error("Command admission canceled by Stop");
            }
            if (_wake_state->_explicit_frame && !next_prelude)
            {
                if (admitted._params._frame_id != kInvalidRenderingFrameId && admitted._params._frame_id != _wake_state->_frame_id)
                    throw std::logic_error("Command group belongs to a different render frame");
                admitted._params._frame_id = _wake_state->_frame_id;
            }
            else if (next_prelude)
                admitted._params._frame_id = kInvalidRenderingFrameId;
            if (is_end_frame && admitted._params._frame_completion)
            {
                const auto &ticket = admitted._params._frame_completion->_ticket;
                if (_wake_state->_frame_ticket.IsValid() && _wake_state->_frame_ticket != ticket)
                    throw std::logic_error("Terminal does not match the acquired frame slot");
                _wake_state->_frame_ticket = ticket;
                _wake_state->_frame_completion = admitted._params._frame_completion;
            }
            sequence = _wake_state->_next_sequence++;
            admitted._sequence = sequence;
            _wake_state->_ingress_queue.emplace_back(std::move(admitted));
            ++_wake_state->_outstanding_groups;
            UpdateAtomicMax(_peak_outstanding_groups, _wake_state->_outstanding_groups);
            ++_wake_state->_wake_epoch;
            if (!next_prelude)
                SetFirstTimestampNs(_frame_first_enqueue_ns, now_ns);
            const u32 depth = _current_queue_depth.fetch_add(1u, std::memory_order_acq_rel) + 1u;
            UpdateAtomicMax(_peak_ingress_queue_depth, depth);
            if (is_end_frame)
            {
                _wake_state->_terminal_sequence = sequence;
                _wake_state->_terminal_requires_owner = _wake_state->_ingress_queue.back()._params._requires_owner_thread;
                if (!_wake_state->_explicit_frame)
                    SetFirstTimestampNs(_frame_seal_ns, now_ns);
            }
        }
        _wake_state->_cv.notify_all();
        return sequence;
    }

    bool GpuCommandWorker::IsFrameOpen() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_frame_active;
    }

    bool GpuCommandWorker::HasExplicitFrame() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_explicit_frame;
    }

    bool GpuCommandWorker::HasFrameProtocol() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_uses_frame_protocol;
    }

    bool GpuCommandWorker::IsFrameSealed() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_frame_active && _wake_state->_sealed;
    }

    bool GpuCommandWorker::IsWaitingForSeal() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_waiting_for_seal;
    }

    void GpuCommandWorker::BeginFrame(u64 frame_id, FrameTicket ticket)
    {
        if (!IsOwnerThread() || _pause_depth != 0u)
            throw std::logic_error("Frame Begin requires the unpaused main owner");
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (_wake_state->_frame_active)
                throw std::logic_error("Previous submission frame has not completed");
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (ticket.IsValid() && ticket._frame_id != frame_id)
                throw std::logic_error("Frame slot ticket does not match submission Begin");
            _wake_state->_frame_ticket = ticket;
            _wake_state->_frame_completion.reset();
            _wake_state->_frame_id = frame_id;
            for (auto &group : _wake_state->_ingress_queue)
            {
                if (group._params._frame_id != kInvalidRenderingFrameId && group._params._frame_id != frame_id)
                    throw std::logic_error("Pending Prelude belongs to a different render frame");
                group._params._frame_id = frame_id;
            }
            ++_wake_state->_frame_generation;
            _wake_state->_frame_active = true;
            _wake_state->_explicit_frame = true;
            _wake_state->_uses_frame_protocol = true;
            _wake_state->_sealed = false;
            _wake_state->_terminal_completed = false;
            _wake_state->_terminal_requires_owner = false;
            _wake_state->_waiting_for_seal = false;
            _wake_state->_terminal_sequence = 0u;
            _wake_state->_is_stop = false;
            _is_stop.store(false, std::memory_order_release);
            ResetFrameTelemetryAnchors(!_wake_state->_ingress_queue.empty());
            ++_wake_state->_wake_epoch;
        }
        PROFILE_BLOCK_CPU(std::format("Frame_{}_Begin", frame_id));
        if (_worker_thread == nullptr)
            _ctx->OnWorkerBeginFrame(true, _wake_state->_frame_id);
        if (_worker_thread != nullptr)
            _ctx->NotifyWorkerWake();
        _wake_state->_cv.notify_all();
    }

    void GpuCommandWorker::SealFrame()
    {
        bool owner_terminal = false;
        {
            std::lock_guard lock(_wake_state->_mutex);
            owner_terminal = _wake_state->_terminal_requires_owner && _worker_thread != nullptr;
        }
        if (owner_terminal)
            Pause();
        struct OwnerTerminalGuard
        {
            GpuCommandWorker &_worker;
            bool _paused;
            ~OwnerTerminalGuard()
            {
                if (_paused)
                    _worker.Resume();
            }
        } owner_guard{*this, owner_terminal};
        if (!IsOwnerThread() || (_pause_depth != 0u && !owner_terminal))
            throw std::logic_error("Frame Seal requires the unpaused main owner");
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (!_wake_state->_frame_active || !_wake_state->_explicit_frame || _wake_state->_terminal_sequence == 0u)
                throw std::logic_error("Frame Seal requires an active frame and its terminal packet");
            if (_wake_state->_sealed)
                throw std::logic_error("Submission frame was already sealed");
            _wake_state->_sealed = true;
            _wake_state->_waiting_for_seal = false;
            SetFirstTimestampNs(_frame_seal_ns, SteadyNowNs());
            ++_wake_state->_wake_epoch;
        }
        PROFILE_BLOCK_CPU(std::format("Frame_{}_Seal", _wake_state->_frame_id));
        _wake_state->_cv.notify_all();
        if (_worker_thread == nullptr || owner_terminal)
            RunSync();
        if (owner_terminal)
            _ctx->NotifyWorkerFrameComplete();
    }

    void GpuCommandWorker::WaitForFrame()
    {
        std::unique_lock lock(_wake_state->_mutex);
        const u64 generation = _wake_state->_frame_generation;
        const u64 stop_epoch = _stop_epoch.load(std::memory_order_acquire);
        if (!_wake_state->_frame_active && _wake_state->_completed_generation < generation && !_wake_state->_failure)
            throw std::runtime_error("Submission frame was aborted before completion");
        _wake_state->_cv.wait(lock, [&]()
        {
            return _wake_state->_completed_generation >= generation || _wake_state->_failure ||
                _wake_state->_is_stop || _stop_epoch.load(std::memory_order_acquire) != stop_epoch;
        });
        if (_wake_state->_failure)
            std::rethrow_exception(_wake_state->_failure);
        if (_wake_state->_completed_generation < generation)
            throw std::runtime_error("Submission frame was stopped before completion");
    }

    void GpuCommandWorker::CompleteFrame()
    {
        Ref<FrameSubmissionCompletion> completion;
        FrameTicket ticket;
        u64 terminal_sequence = 0u;
        {
            std::lock_guard lock(_wake_state->_mutex);
            completion = _wake_state->_frame_completion;
            ticket = _wake_state->_frame_ticket;
            terminal_sequence = _wake_state->_terminal_sequence;
        }
        // PumpFrame has returned: jobs, group owners, cleanup and registry read scopes are gone.
        // Never enter a slot lock while holding the worker protocol lock.
        if (completion)
        {
            const u64 fence = completion->_submitted_fence.load(std::memory_order_acquire);
            if (fence == 0u || fence == ~u64(0))
                throw std::logic_error("CPU completion requires its actual terminal submission fence");
            if (g_pRenderTexturePool != nullptr)
            {
                if (ticket.IsValid())
                    g_pRenderTexturePool->RetireFrameRTs(ticket, fence);
                g_pRenderTexturePool->RetireStandaloneRTs(completion->_standalone_rts, fence);
            }
        }
        if (ticket.IsValid())
        {
            if (!completion || completion->_ticket != ticket)
                throw std::logic_error("CPU completion has no matching terminal fence record");
            auto *manager = FrameResourceManager::TryGet();
            if (manager == nullptr)
                throw std::logic_error("Frame resource owner disappeared before CPU completion");
            const u64 submitted_fence = completion->_submitted_fence.load(std::memory_order_acquire);
            manager->PublishFrameCompletion(ticket, terminal_sequence, submitted_fence);
            PROFILE_BLOCK_CPU(std::format("Frame_{}_Slot_{}_Epoch_{}_FinalFence_{}", ticket._frame_id, ticket._slot_index,
                                          ticket._slot_epoch, submitted_fence));
        }
        if (completion)
            completion->_cpu_completed.store(true, std::memory_order_release);
        PROFILE_BLOCK_CPU(std::format("Frame_{}_CPUComplete", _wake_state->_frame_id));
        {
            std::lock_guard lock(_wake_state->_mutex);
            _wake_state->_frame_ticket = {};
            _wake_state->_frame_completion.reset();
            _wake_state->_completed_generation = _wake_state->_frame_generation;
            _wake_state->_frame_active = false;
            _wake_state->_explicit_frame = false;
            _wake_state->_waiting_for_seal = false;
            ++_wake_state->_wake_epoch;
        }
        _wake_state->_cv.notify_all();
    }

    void GpuCommandWorker::AcknowledgeGroups(u64 through_sequence)
    {
        std::lock_guard lock(_wake_state->_mutex);
        if (through_sequence > _last_acknowledged_sequence)
        {
            const u64 count = through_sequence - _last_acknowledged_sequence;
            _wake_state->_outstanding_groups -= static_cast<u32>(std::min<u64>(count, _wake_state->_outstanding_groups));
            _last_acknowledged_sequence = through_sequence;
            ++_wake_state->_wake_epoch;
            _wake_state->_cv.notify_all();
        }
    }

    void GpuCommandWorker::Pause()
    {
        if (!IsOwnerThread() || _owner_pump_active)
            throw std::logic_error("Submission pause requires the non-reentrant main owner");
        if (_pause_depth != 0u)
        {
            ++_pause_depth;
            return;
        }
        bool drain_on_owner = true;
        {
            std::unique_lock lock(_wake_state->_mutex);
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (_worker_thread != nullptr && _wake_state->_frame_active)
            {
                if (_wake_state->_sealed)
                {
                    lock.unlock();
                    WaitForFrame();
                    lock.lock();
                }
                else
                {
                    _wake_state->_pause_sequence = _wake_state->_next_sequence - 1u;
                    if (_wake_state->_terminal_sequence != 0u)
                    {
                        if (_wake_state->_pause_sequence > _wake_state->_terminal_sequence)
                            throw std::logic_error("Next-frame prelude cannot be flushed before its Begin");
                        _wake_state->_pause_sequence = _wake_state->_terminal_sequence - 1u;
                    }
                    _wake_state->_pause_requested = true;
                    ++_wake_state->_wake_epoch;
                    _wake_state->_cv.notify_all();
                    _wake_state->_cv.wait(lock, [&]()
                    { return _wake_state->_paused || _wake_state->_is_stop || _wake_state->_failure; });
                    if (_wake_state->_failure)
                        std::rethrow_exception(_wake_state->_failure);
                    if (_wake_state->_is_stop)
                        throw std::runtime_error("Submission pause canceled by Stop");
                    drain_on_owner = false;
                }
            }
        }
        if (drain_on_owner)
            FlushPending();
        _pause_depth = 1u;
    }

    void GpuCommandWorker::Resume() noexcept
    {
        if (_pause_depth == 0u || --_pause_depth != 0u)
            return;
        std::lock_guard lock(_wake_state->_mutex);
        _wake_state->_pause_requested = false;
        ++_wake_state->_wake_epoch;
        _wake_state->_cv.notify_all();
    }

    void GpuCommandWorker::RecordCommandGroup(CommandGroup &group, Ref<RHICommandBuffer> &cmd)
    {
        PROFILE_BLOCK_CPU(std::format("Frame_{}_RecordGroup_{}", group._params._frame_id, group._params._name))
        NoteFirstRecordBegin();
        auto begin_time = std::chrono::high_resolution_clock::now();
        _ctx->BeginCommandGroupRecording(cmd.get(), group._params, group._sequence);
        auto &stats = cmd->RecordingContext().RenderingStatesData();
        // Present/EndFrame may submit the list from ProcessGpuCommand; sealed frontend counters must already be attached.
        stats.Accumulate(group._params._rendering_states_data);
        ++stats.CommandGroupCount;
        stats.LastCommandSubmissionIndex = group._params._frame_submission_index;

#if AILU_ENABLE_FRAME_DEBUGGER
        FrameDebugger::FrameCaptureSession *capture_session = FrameDebugger::FrameCaptureService::ActiveSession();
        FrameDebugger::FrameCaptureWriter *capture_writer = nullptr;
        if (capture_session != nullptr)
            capture_writer = capture_session->CreateWriter(group._params._frame_submission_index, group._params._name);
        // Command buffers are pooled. Always overwrite the previous frame's writer so a non-capture frame cannot
        // dereference a writer that was released when the preceding capture session was finalized.
        cmd->SetCaptureWriter(capture_writer);

        if (capture_writer != nullptr)
        {
            u32 parent_event_id = RecordRenderGraphPassCapture(*capture_writer, group._params._capture_pass_metadata);
            u32 cg_event = capture_writer->BeginEvent(FrameDebugger::EFrameEventType::kCommandGroup,
                                                       capture_writer->InternString(group._params._name), parent_event_id);
            capture_writer->SetCurrentParentEventId(cg_event);
            for (auto *task : group._cmds)
            {
                capture_writer->IncrementCommandIndex();
                capture_writer->ResetSubEventIndex();
                _ctx->ProcessGpuCommand(task, cmd.get());
            }
            capture_writer->EndEvent(cg_event, FrameDebugger::EFrameEventExecutionResult::kExecuted);
            capture_writer->SetCurrentParentEventId(FrameDebugger::kInvalidFrameEventId);
        }
        else
#endif
        {
            for (auto *task : group._cmds)
                _ctx->ProcessGpuCommand(task, cmd.get());
        }

        _ctx->EndCommandGroupRecording(cmd.get(), group._params);
        auto end_time = std::chrono::high_resolution_clock::now();
        f32 elapsed_ms = std::chrono::duration<f32, std::milli>(end_time - begin_time).count();
        if (cmd->IsExecuted())
            RenderingStates::RenderData().CommandRecordingTimeMs += elapsed_ms;
        else
            stats.CommandRecordingTimeMs += elapsed_ms;
    }

    u64 GpuCommandWorker::EstimateRecordCost(const CommandGroup &group) const
    {
        u64 cost = 0u;
        for (const auto *command : group._cmds)
        {
            if (command == nullptr)
                continue;
            switch (command->GetCmdType())
            {
            case EGpuCommandType::kDraw: cost += 16u; break;
            case EGpuCommandType::kDispatch: cost += 14u; break;
            case EGpuCommandType::kDispatchRays: cost += 20u; break;
            case EGpuCommandType::kBuildAS: cost += 20u; break;
            case EGpuCommandType::kResourceUpload: cost += 12u; break;
            case EGpuCommandType::kReadBack: cost += 12u; break;
            case EGpuCommandType::kReadBackTexture: cost += 16u; break;
            case EGpuCommandType::kRequireResourceState: cost += 4u; break;
            case EGpuCommandType::kUavBarrier: cost += 2u; break;
            default: cost += 1u; break;
            }
        }
        return cost;
    }

    bool GpuCommandWorker::HasResourceUpload(const CommandGroup &group) const
    {
        return std::any_of(group._cmds.begin(), group._cmds.end(), [](const auto *command)
        {
            return command != nullptr && command->GetCmdType() == EGpuCommandType::kResourceUpload;
        });
    }

    bool GpuCommandWorker::HasCustomCommand(const CommandGroup &group) const
    {
        return std::any_of(group._cmds.begin(), group._cmds.end(), [](const auto *command)
        {
            return command != nullptr && command->GetCmdType() == EGpuCommandType::kCustom;
        });
    }

    bool GpuCommandWorker::IsBoundaryGroup(const CommandGroup &group) const
    {
        return group._params._is_end_frame || HasResourceUpload(group);
    }

    void GpuCommandWorker::DrainIngressQueue()
    {
        std::deque<CommandGroup> drained;
        FrameTicket aborted_ticket;
        Ref<FrameSubmissionCompletion> aborted_completion;
        {
            std::lock_guard lock(_wake_state->_mutex);
            aborted_ticket = _wake_state->_frame_ticket;
            _wake_state->_frame_ticket = {};
            aborted_completion = std::move(_wake_state->_frame_completion);
            drained.swap(_wake_state->_ingress_queue);
            _current_queue_depth.store(0u, std::memory_order_release);
            _wake_state->_outstanding_groups = 0u;
            _last_acknowledged_sequence = _wake_state->_next_sequence - 1u;
            _wake_state->_frame_active = false;
            _wake_state->_explicit_frame = false;
            _wake_state->_uses_frame_protocol = false;
            _wake_state->_terminal_sequence = 0u;
            _wake_state->_waiting_for_seal = false;
            _wake_state->_pause_requested = false;
            _wake_state->_paused = false;
            _wake_state->_is_stop = true;
            ++_wake_state->_wake_epoch;
        }
        _wake_state->_cv.notify_all();
        drained.clear();
        if (aborted_ticket.IsValid())
        {
            if (auto *manager = FrameResourceManager::TryGet())
                manager->FailFrameResources(aborted_ticket);
            if (g_pRenderTexturePool != nullptr)
                g_pRenderTexturePool->FailFrameRTs(aborted_ticket);
        }
        aborted_completion.reset();
        _frame_submission_count = 0u;
        ResetFrameTelemetryAnchors(false);
    }

    bool GpuCommandWorker::PumpFrame(bool is_sync_mode, u64 through_sequence, u64 expected_stop_epoch)
    {
        const u64 stop_epoch = expected_stop_epoch == ~u64(0) ? _stop_epoch.load(std::memory_order_acquire) : expected_stop_epoch;
        const auto check_flush_stop = [&]()
        {
            if (through_sequence != 0u && _stop_epoch.load(std::memory_order_acquire) != stop_epoch)
                throw std::runtime_error("Command prefix flush canceled by Stop");
        };
        std::deque<CommandGroup> local_ingress;
        Vector<Ref<CommandGroup>> accumulating_groups;
        u64 accumulating_cost = 0u;
        std::deque<RecordingBatch> in_flight_batches;
        bool local_saw_terminal = false;
        bool has_coalescing_deadline = false;
        std::chrono::steady_clock::time_point coalescing_deadline{};

        struct FrameBatchGuard
        {
            GraphicsContext *_ctx = nullptr;
            std::deque<RecordingBatch> &_in_flight_batches;
            Vector<Ref<CommandGroup>> &_accumulating_groups;
            std::deque<CommandGroup> &_local_ingress;
            bool _completed = false;

            ~FrameBatchGuard()
            {
                if (_completed)
                    return;
                // Stop/error cleanup must join dispatched record jobs before releasing or canceling their lists.
                for (auto &batch : _in_flight_batches)
                {
                    if (!batch._job_consumed && batch._record_job.IsValid())
                        JobSystem::Get().Wait(batch._record_job);
                }
                for (auto &batch : _in_flight_batches)
                {
                    if (batch._command_buffer)
                        _ctx->ReleaseWorkerCommandBuffer(batch._command_buffer);
                }
                _in_flight_batches.clear();
                _accumulating_groups.clear();
                _local_ingress.clear();
            }
        } batch_guard{_ctx, in_flight_batches, accumulating_groups, local_ingress};

        const auto dispatch_accumulating = [&]()
        {
            if (accumulating_groups.empty())
                return;
            PROFILE_BLOCK_CPU("GpuCommandWorker_DispatchBatch");
            const u64 first_seq = accumulating_groups.front()->_sequence;
            const u64 last_seq = accumulating_groups.back()->_sequence;
            const u64 batch_cost = accumulating_cost;
            auto cmd = _ctx->AcquireWorkerCommandBuffer(accumulating_groups.front()->_params._name);
            const auto queued_at = std::chrono::steady_clock::now();
            auto *record_job = JobSystem::Get().CreateJob(
                "RecordCommandBatch",
                [this, groups = std::move(accumulating_groups), cmd, queued_at]() mutable
                {
                    PROFILE_BLOCK_CPU("RecordCommandBatch");
                    const auto record_begin = std::chrono::steady_clock::now();
                    for (auto &group : groups)
                        RecordCommandGroup(*group, cmd);
                    const auto elapsed_ms = std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - record_begin).count();
                    const auto queue_ms = std::chrono::duration<f32, std::milli>(record_begin - queued_at).count();
                    auto &stats = cmd->RecordingContext().RenderingStatesData();
                    ++stats._record_batch_count;
                    stats._record_batch_time_ms += elapsed_ms;
                    stats._record_batch_max_ms = std::max(stats._record_batch_max_ms, elapsed_ms);
                    stats._record_batch_queue_ms += queue_ms;
                    stats._record_batch_queue_max_ms = std::max(stats._record_batch_queue_max_ms, queue_ms);
                });
            accumulating_groups.clear();
            accumulating_cost = 0u;
            if (record_job == nullptr)
            {
                _ctx->ReleaseWorkerCommandBuffer(cmd);
                throw std::runtime_error("JobSystem job pool exhausted while creating RecordCommandBatch");
            }
            Ref<WakeState> wake_state = _wake_state;
            record_job->SetPostPromiseHook([wake_state]()
            {
                {
                    std::lock_guard lock(wake_state->_mutex);
                    ++wake_state->_wake_epoch;
                }
                wake_state->_cv.notify_all();
            });
            WaitHandle wait_handle = JobSystem::Get().Dispatch(record_job);
            in_flight_batches.emplace_back(first_seq, last_seq, std::move(cmd), std::move(wait_handle), batch_cost);
            UpdateAtomicMax(_peak_in_flight_batches, static_cast<u32>(in_flight_batches.size()));
        };

        const auto submit_ready_prefix = [&](size_t ready_count)
        {
            if (ready_count == 0u)
                return;
            PROFILE_BLOCK_CPU("GpuCommandWorker_BatchedExecute");
            for (size_t index = 0u; index < ready_count; ++index)
            {
                in_flight_batches[index]._job_consumed = true;
                in_flight_batches[index]._record_job.Get();
            }
            Vector<RHICommandBuffer *> raw_cmds;
            raw_cmds.reserve(ready_count);
            for (size_t index = 0u; index < ready_count; ++index)
                raw_cmds.emplace_back(in_flight_batches[index]._command_buffer.get());
            check_flush_stop();
            const u64 previous_fence = _ctx->GetFenceValueCPU();
            const u64 submitted_fence = _ctx->ExecuteRHICommandBuffers(raw_cmds);
            if (submitted_fence > previous_fence)
                NoteSubmissionDispatched();
            _last_completed_sequence = in_flight_batches[ready_count - 1u]._last_sequence;
            AcknowledgeGroups(_last_completed_sequence);
            for (size_t index = 0u; index < ready_count; ++index)
            {
                _ctx->ReleaseWorkerCommandBuffer(in_flight_batches.front()._command_buffer);
                in_flight_batches.pop_front();
            }
            has_coalescing_deadline = false;
        };

        while (true)
        {
            check_flush_stop();
            if (through_sequence != 0u && _last_completed_sequence >= through_sequence)
            {
                batch_guard._completed = true;
                return true;
            }
            if (!is_sync_mode && _is_stop.load(std::memory_order_acquire))
                return false;

            u64 observed_epoch = 0u;
            bool ingress_empty_after_pull = false;
            bool terminal_allowed = true;
            {
                std::lock_guard lock(_wake_state->_mutex);
                if (!is_sync_mode && _wake_state->_is_stop)
                    return false;
                terminal_allowed = !_wake_state->_explicit_frame || _wake_state->_sealed;
                if (!is_sync_mode && _wake_state->_pause_requested && accumulating_groups.empty() && in_flight_batches.empty() &&
                    (local_ingress.empty() || local_ingress.front()._sequence > _wake_state->_pause_sequence) &&
                    (_wake_state->_ingress_queue.empty() || _wake_state->_ingress_queue.front()._sequence > _wake_state->_pause_sequence))
                {
                    // Return only at a fully drained CPU boundary. Readers/pump are released by RunAsync before its ack.
                    while (!local_ingress.empty())
                    {
                        _wake_state->_ingress_queue.emplace_front(std::move(local_ingress.back()));
                        local_ingress.pop_back();
                        _current_queue_depth.fetch_add(1u, std::memory_order_acq_rel);
                    }
                    batch_guard._completed = true;
                    return true;
                }
                while (!local_saw_terminal && local_ingress.size() < kMaxGroupsPerBatch && !_wake_state->_ingress_queue.empty() &&
                       (through_sequence == 0u || _wake_state->_ingress_queue.front()._sequence <= through_sequence) &&
                       (is_sync_mode || !_wake_state->_pause_requested || _wake_state->_ingress_queue.front()._sequence <= _wake_state->_pause_sequence))
                {
                    local_ingress.emplace_back(std::move(_wake_state->_ingress_queue.front()));
                    auto &group_frame = local_ingress.back()._params._frame_id;
                    if (group_frame == kInvalidRenderingFrameId)
                        group_frame = _wake_state->_frame_id;
                    else if (group_frame != _wake_state->_frame_id)
                        throw std::logic_error("Recording group does not match its consuming frame");
                    if (local_ingress.back()._params._frame_submission_index == 0u)
                    {
                        if (_frame_submission_count == UINT32_MAX)
                            throw std::overflow_error("Frame command-group capture index capacity exceeded");
                        local_ingress.back()._params._frame_submission_index = static_cast<u32>(++_frame_submission_count);
                    }
                    _wake_state->_ingress_queue.pop_front();
                    _current_queue_depth.fetch_sub(1u, std::memory_order_acq_rel);
                    if (local_ingress.back()._params._is_end_frame)
                    {
                        local_saw_terminal = true;
                        break;
                    }
                }
                observed_epoch = _wake_state->_wake_epoch;
                ingress_empty_after_pull = local_saw_terminal || _wake_state->_ingress_queue.empty() ||
                    (through_sequence != 0u && _wake_state->_ingress_queue.front()._sequence > through_sequence) ||
                    (!is_sync_mode && _wake_state->_pause_requested && _wake_state->_ingress_queue.front()._sequence > _wake_state->_pause_sequence);
            }

            if (is_sync_mode && local_ingress.empty() && in_flight_batches.empty() && accumulating_groups.empty() && ingress_empty_after_pull)
            {
                batch_guard._completed = true;
                return true;
            }

            bool made_progress = false;
            const bool graphics_jobs = _ctx->IsWorkerGraphicsJobsEnabled();

            // 1. Consume available ordinary groups into bounded dynamic batches.
            while (!local_ingress.empty())
            {
                auto &front = local_ingress.front();
                if (IsBoundaryGroup(front))
                {
                    if (graphics_jobs && !accumulating_groups.empty() && in_flight_batches.size() < kMaxRecordingBatches)
                    {
                        dispatch_accumulating();
                        made_progress = true;
                    }
                    break;
                }

                if (!graphics_jobs)
                {
                    if (!in_flight_batches.empty() || !accumulating_groups.empty())
                        break;
                    PROFILE_BLOCK_CPU("GpuCommandWorker_PrepareGroup");
                    CommandGroup serial_group = std::move(local_ingress.front());
                    local_ingress.pop_front();
                    auto cmd = _ctx->AcquireWorkerCommandBuffer(serial_group._params._name);
                    struct SerialCmdGuard
                    {
                        GraphicsContext *_ctx;
                        Ref<RHICommandBuffer> &_cmd;
                        ~SerialCmdGuard()
                        {
                            if (_cmd)
                                _ctx->ReleaseWorkerCommandBuffer(_cmd);
                        }
                    } serial_guard{_ctx, cmd};
                    const u64 previous_fence = _ctx->GetFenceValueCPU();
                    RecordCommandGroup(serial_group, cmd);
                    PROFILE_BLOCK_CPU(serial_group._params._name + "_Execute")
                    check_flush_stop();
                    _ctx->ExecuteRHICommandBuffer(cmd.get());
                    if (_ctx->GetFenceValueCPU() > previous_fence)
                        NoteSubmissionDispatched();
                    _last_completed_sequence = serial_group._sequence;
                    AcknowledgeGroups(_last_completed_sequence);
                    _ctx->ReleaseWorkerCommandBuffer(cmd);
                    made_progress = true;
                    continue;
                }

                const bool is_custom = HasCustomCommand(front);
                if (is_custom)
                {
                    if (!accumulating_groups.empty())
                    {
                        if (in_flight_batches.size() >= kMaxRecordingBatches)
                            break;
                        dispatch_accumulating();
                        made_progress = true;
                    }
                    if (in_flight_batches.size() >= kMaxRecordingBatches)
                        break;
                    auto custom_holder = MakeRef<CommandGroup>(std::move(local_ingress.front()));
                    local_ingress.pop_front();
                    accumulating_cost = EstimateRecordCost(*custom_holder);
                    accumulating_groups.emplace_back(std::move(custom_holder));
                    dispatch_accumulating();
                    made_progress = true;
                    continue;
                }

                if (in_flight_batches.size() >= kMaxRecordingBatches)
                    break;

                auto group_holder = MakeRef<CommandGroup>(std::move(local_ingress.front()));
                local_ingress.pop_front();
                accumulating_cost += EstimateRecordCost(*group_holder);
                accumulating_groups.emplace_back(std::move(group_holder));

                const bool next_breaks_batch = !local_ingress.empty() &&
                                               (IsBoundaryGroup(local_ingress.front()) || HasCustomCommand(local_ingress.front()));
                const bool queue_drained_for_now = local_ingress.empty() && ingress_empty_after_pull;
                if (accumulating_cost >= kTargetBatchCost ||
                    accumulating_groups.size() >= kMaxGroupsPerBatch ||
                    next_breaks_batch ||
                    queue_drained_for_now)
                {
                    dispatch_accumulating();
                    made_progress = true;
                }
            }

            // 2. Harvest contiguous ready prefix at head of in_flight_batches.
            size_t ready_prefix_count = 0u;
            while (ready_prefix_count < in_flight_batches.size() &&
                   in_flight_batches[ready_prefix_count]._record_job.IsReady())
            {
                ++ready_prefix_count;
            }

            if (ready_prefix_count > 0u)
            {
                const bool all_in_flight_ready = (ready_prefix_count == in_flight_batches.size());
                const bool boundary_waiting = !local_ingress.empty() && IsBoundaryGroup(local_ingress.front());
                const bool at_capacity = in_flight_batches.size() >= kMaxRecordingBatches;
                const bool drained_all_work = all_in_flight_ready && local_ingress.empty() && accumulating_groups.empty() && ingress_empty_after_pull;
                const auto now = std::chrono::steady_clock::now();
                const bool deadline_expired = !is_sync_mode && has_coalescing_deadline && now >= coalescing_deadline;
                const bool should_submit = is_sync_mode
                    ? (at_capacity || all_in_flight_ready)
                    : (boundary_waiting || at_capacity || drained_all_work || deadline_expired);

                if (should_submit)
                {
                    submit_ready_prefix(ready_prefix_count);
                    made_progress = true;
                }
                else if (!is_sync_mode && !has_coalescing_deadline)
                {
                    has_coalescing_deadline = true;
                    coalescing_deadline = now + kCoalescingDeadline;
                }
            }
            else
            {
                has_coalescing_deadline = false;
            }

            // 3. Execute boundary group once all preceding work is fully submitted.
            if (!local_ingress.empty() && IsBoundaryGroup(local_ingress.front()) &&
                accumulating_groups.empty() && in_flight_batches.empty() &&
                (!local_ingress.front()._params._is_end_frame || terminal_allowed))
            {
                CommandGroup boundary = std::move(local_ingress.front());
                local_ingress.pop_front();
                const bool is_end_frame = boundary._params._is_end_frame;

                PROFILE_BLOCK_CPU("GpuCommandWorker_PrepareGroup");
                auto cmd = _ctx->AcquireWorkerCommandBuffer(boundary._params._name);
                struct BoundaryCmdGuard
                {
                    GraphicsContext *_ctx;
                    Ref<RHICommandBuffer> &_cmd;
                    ~BoundaryCmdGuard()
                    {
                        if (_cmd)
                            _ctx->ReleaseWorkerCommandBuffer(_cmd);
                    }
                } boundary_guard{_ctx, cmd};
                const u64 previous_fence = _ctx->GetFenceValueCPU();
                RecordCommandGroup(boundary, cmd);
                PROFILE_BLOCK_CPU(boundary._params._name + "_Execute")
                check_flush_stop();
                _ctx->ExecuteRHICommandBuffer(cmd.get());
                if (_ctx->GetFenceValueCPU() > previous_fence)
                    NoteSubmissionDispatched();
                _last_completed_sequence = boundary._sequence;
                AcknowledgeGroups(_last_completed_sequence);
                _ctx->ReleaseWorkerCommandBuffer(cmd);
                made_progress = true;

                if (is_end_frame)
                {
                    PROFILE_BLOCK_CPU("EndFrame")
                    EndFrame();
                    {
                        std::lock_guard lock(_wake_state->_mutex);
                        _wake_state->_terminal_completed = true;
                    }
                    batch_guard._completed = true;
                    return true;
                }
                continue;
            }

            if (made_progress)
                continue;

            if (!local_ingress.empty() && local_ingress.front()._params._is_end_frame && !terminal_allowed &&
                accumulating_groups.empty() && in_flight_batches.empty())
            {
                std::lock_guard lock(_wake_state->_mutex);
                _wake_state->_waiting_for_seal = true;
                if (is_sync_mode)
                    throw std::logic_error("An unsealed terminal cannot be executed by a synchronous prefix drain");
            }

            // 4. Wait for ingress, job completion, stop, or coalescing deadline.
            if (is_sync_mode)
            {
                if (!in_flight_batches.empty())
                {
                    PROFILE_BLOCK_CPU("GpuCommandWorker_WaitRecordJobs");
                    _head_of_line_wait_count.fetch_add(1u, std::memory_order_relaxed);
                    const auto wait_begin = std::chrono::steady_clock::now();
                    JobSystem::WaitStats wait_stats;
                    while (!in_flight_batches.front()._record_job.IsReady())
                    {
                        check_flush_stop();
                        if (!JobSystem::Get().TryHelpOnce(&wait_stats))
                        {
                            ++wait_stats._yield_count;
                            std::unique_lock lock(_wake_state->_mutex);
                            const auto wait_until = has_coalescing_deadline
                                ? std::min(coalescing_deadline, std::chrono::steady_clock::now() + std::chrono::microseconds(100))
                                : std::chrono::steady_clock::now() + std::chrono::microseconds(100);
                            _wake_state->_cv.wait_until(lock, wait_until, [&]()
                            {
                                return _wake_state->_wake_epoch != observed_epoch;
                            });
                            break;
                        }
                    }
                    auto &stats = RenderingStates::RenderData();
                    ++stats._record_join_count;
                    stats._record_wait_ms += std::chrono::duration<f32, std::milli>(std::chrono::steady_clock::now() - wait_begin).count();
                    stats._record_wait_help_ms += static_cast<f32>(wait_stats._help_time_ms);
                    stats._record_wait_help_job_count += wait_stats._help_job_count;
                    stats._record_wait_yield_count += wait_stats._yield_count;
                }
            }
            else
            {
                PROFILE_BLOCK_CPU("GpuCommandWorker_WaitForCommand")
                if (!in_flight_batches.empty() && !in_flight_batches.front()._record_job.IsReady())
                    _head_of_line_wait_count.fetch_add(1u, std::memory_order_relaxed);
                std::unique_lock lock(_wake_state->_mutex);
                const auto can_wake = [&]()
                {
                    return _wake_state->_is_stop ||
                           (!local_saw_terminal && !_wake_state->_ingress_queue.empty() &&
                            (!_wake_state->_pause_requested || _wake_state->_ingress_queue.front()._sequence <= _wake_state->_pause_sequence)) ||
                           _wake_state->_wake_epoch != observed_epoch;
                };
                if (!can_wake())
                {
                    if (has_coalescing_deadline)
                        _wake_state->_cv.wait_until(lock, coalescing_deadline, can_wake);
                    else
                        _wake_state->_cv.wait(lock, can_wake);
                }
            }
        }
    }

    void GpuCommandWorker::RunAsync()
    {
        SetThreadName("RenderThread");
        try
        {
            while (!_is_stop.load(std::memory_order_acquire))
            {
                if (_ctx->IsWorkerExitRequested())
                {
                    _is_stop.store(true, std::memory_order_release);
                    break;
                }
                PROFILE_BLOCK_CPU("GpuCommandWorker_FrameLoop")
                {
                    PROFILE_BLOCK_CPU("GpuCommandWorker_WaitForMain");
                    _ctx->WaitForWorkerFrameStart();
                    if (_ctx->IsWorkerExitRequested())
                    {
                        _is_stop.store(true, std::memory_order_release);
                        break;
                    }
                }
                // Stop wakes WaitForMain only to join the worker, not to begin another resource-sync/frame.
                if (_is_stop.load(std::memory_order_acquire))
                    break;
                {
                    std::lock_guard lock(_wake_state->_mutex);
                    if (!_wake_state->_frame_active)
                    {
                        // Direct context users retain the old terminal/notification lifecycle.
                        ++_wake_state->_frame_generation;
                        _wake_state->_frame_id = _ctx->GetFrameCount();
                        _wake_state->_frame_active = true;
                        _wake_state->_sealed = true;
                        _wake_state->_terminal_completed = false;
                    }
                }
                _ctx->OnWorkerBeginFrame(false, _wake_state->_frame_id);
                const u64 frame_generation = _wake_state->_frame_generation;
                bool completed = false;
                bool completed_on_owner = false;
                while (!_is_stop.load(std::memory_order_acquire))
                {
                    if (_defer_until_seal)
                    {
                        std::unique_lock lock(_wake_state->_mutex);
                        if (_wake_state->_explicit_frame && !_wake_state->_sealed && !_wake_state->_pause_requested && !_wake_state->_is_stop)
                        {
                            PROFILE_BLOCK_CPU("GpuCommandWorker_DiagnosticWaitForSeal");
                            _wake_state->_waiting_for_seal = true;
                            _wake_state->_cv.notify_all();
                            _wake_state->_cv.wait(lock, [&]()
                            { return _wake_state->_sealed || _wake_state->_pause_requested || _wake_state->_is_stop; });
                            _wake_state->_waiting_for_seal = false;
                        }
                        if (_wake_state->_is_stop)
                            break;
                    }
                    {
                        std::lock_guard pump_lock(_pump_mutex);
                        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
                        PROFILE_BLOCK_CPU("GpuCommandWorker_RunAsync")
                        if (!PumpFrame(false))
                            break;
                    }
                    std::unique_lock lock(_wake_state->_mutex);
                    if (_wake_state->_terminal_completed)
                    {
                        completed = true;
                        break;
                    }
                    if (_wake_state->_pause_requested)
                    {
                        _wake_state->_paused = true;
                        _wake_state->_cv.notify_all();
                        _wake_state->_cv.wait(lock, [&]() { return !_wake_state->_pause_requested || _wake_state->_is_stop; });
                        _wake_state->_paused = false;
                        if (_wake_state->_completed_generation >= frame_generation)
                        {
                            completed = true;
                            completed_on_owner = true;
                            break;
                        }
                    }
                }
                if (!completed)
                    break;
                // All raw borrowers and the CPU pump have retired before waking the next frontend frame.
                if (!completed_on_owner)
                {
                    CompleteFrame();
                    _ctx->NotifyWorkerFrameComplete();
                }
            }
        }
        catch (const std::exception &error)
        {
            LOG_ERROR("GPU command recording/submission failed: {}", error.what());
            {
                std::lock_guard lock(_wake_state->_mutex);
                _wake_state->_is_stop = true;
                _wake_state->_failure = std::current_exception();
                ++_wake_state->_wake_epoch;
            }
            _wake_state->_cv.notify_all();
            _is_stop.store(true, std::memory_order_release);
            _ctx->OnWorkerAbortFrame(true, error.what());
        }
        catch (...)
        {
            LOG_ERROR("GPU command recording/submission failed with an unknown exception");
            {
                std::lock_guard lock(_wake_state->_mutex);
                _wake_state->_is_stop = true;
                _wake_state->_failure = std::current_exception();
                ++_wake_state->_wake_epoch;
            }
            _wake_state->_cv.notify_all();
            _is_stop.store(true, std::memory_order_release);
            _ctx->OnWorkerAbortFrame(true, "GpuCommandWorker::RunAsync unknown exception");
        }
        LOG_MODULE_DEBUG(ELogModule::kRHI, "GpuCommandWorker::RunAsync: Release un-executed commands");
        DrainIngressQueue();
    }

    void GpuCommandWorker::ProcessPendingShaderUpdates()
    {
        if (std::this_thread::get_id() != _owner_thread)
            throw std::logic_error("Shader/material publication requires the constructing thread");
        std::deque<Ref<Object>> pending;
        {
            std::lock_guard lock(_wake_state->_mutex);
            pending.swap(_pending_update_shaders);
        }
        u16 compiled_shader_num = 0u, compiled_compute_shader_num = 0u, compiled_raytracing_shader_num = 0u;
        while (!pending.empty())
        {
            auto obj = std::move(pending.front());
            pending.pop_front();
            if (obj)
            {
                if (Shader *shader = dynamic_cast<Shader *>(obj.get()); shader != nullptr)
                {
                    if (shader->PreProcessShader())
                    {
                        bool is_all_succeed = true;
                        is_all_succeed = shader->Compile(EShaderCompilePolicy::kForceCompile);
                        for (auto &mat : shader->GetAllReferencedMaterials())
                        {
                            mat->ConstructKeywords(shader);
                            if (is_all_succeed)
                                mat->ChangeShader(shader);
                        }
                        ++compiled_shader_num;
                    }
                }
                else if (ComputeShader *shader = dynamic_cast<ComputeShader *>(obj.get()); shader != nullptr)
                {
                    if (shader->Preprocess())
                    {
                        shader->_is_compiling.store(true);
                        shader->Compile(EShaderCompilePolicy::kForceCompile);
                        ++compiled_compute_shader_num;
                    }
                }
                else if (RayTracingShader *shader = dynamic_cast<RayTracingShader *>(obj.get()); shader != nullptr)
                {
                    shader->_is_compiling.store(true);
                    shader->Compile(EShaderCompilePolicy::kForceCompile);
                    ++compiled_raytracing_shader_num;
                }
            }
        }
        if (compiled_shader_num + compiled_compute_shader_num + compiled_raytracing_shader_num > 0u)
        {
            LOG_INFO("Compiled {} shaders, {} compute shaders and {} ray tracing shaders!", compiled_shader_num,
                     compiled_compute_shader_num, compiled_raytracing_shader_num);
            ShaderArtifactCache::Get().LogStats();
        }
    }

    void GpuCommandWorker::EndFrame()
    {
        _frame_submission_count = 0u;
        _ctx->OnWorkerEndFrame(!_ctx->IsWorkerMultiThreadRendering());
        {
            const i64 now_ns = SteadyNowNs();
            const i64 enqueue_ns = _frame_first_enqueue_ns.load(std::memory_order_acquire);
            const i64 record_ns = _frame_first_record_ns.load(std::memory_order_acquire);
            const i64 submit_ns = _frame_first_submit_ns.load(std::memory_order_acquire);
            const i64 seal_ns = _frame_seal_ns.load(std::memory_order_acquire);
            auto &render_stats = RenderingStates::RenderData();
            render_stats._first_record_begin_ms = ElapsedMs(enqueue_ns, record_ns);
            render_stats._first_submit_ms = ElapsedMs(enqueue_ns, submit_ns);
            render_stats._seal_ms = ElapsedMs(enqueue_ns, seal_ns);
            render_stats._end_frame_ms = ElapsedMs(enqueue_ns, now_ns);
            render_stats._submit_before_seal_count = _submit_before_seal_count.load(std::memory_order_relaxed);
            render_stats._peak_ingress_queue_depth = _peak_ingress_queue_depth.load(std::memory_order_relaxed);
            render_stats._peak_outstanding_groups = _peak_outstanding_groups.load(std::memory_order_relaxed);
            render_stats._peak_in_flight_batches = _peak_in_flight_batches.load(std::memory_order_relaxed);
            render_stats._head_of_line_wait_count = _head_of_line_wait_count.load(std::memory_order_relaxed);
            // Next-frame producers may already be enqueuing. Reset frame anchors only at the next admitted Begin.
            if (!HasExplicitFrame())
                ResetFrameTelemetryAnchors(_current_queue_depth.load(std::memory_order_acquire) > 0u);
        }
        RenderingStates::Reset();
#if AILU_ENABLE_FRAME_DEBUGGER
        FrameDebugger::FrameCaptureService::FinalizeFrame();
#endif
    }

    void GpuCommandWorker::Start()
    {
        if (_worker_thread != nullptr)
            return;
        {
            std::lock_guard lock(_wake_state->_mutex);
            _wake_state->_is_stop = false;
            _wake_state->_failure = nullptr;
            _wake_state->_pause_requested = false;
            _wake_state->_paused = false;
            ++_wake_state->_wake_epoch;
        }
        _is_stop.store(false, std::memory_order_release);
        _worker_thread = AL_NEW_TAG(EMemoryTag::kJobSystem, std::thread, &GpuCommandWorker::RunAsync, this);
    }

    void GpuCommandWorker::Stop()
    {
        if (std::this_thread::get_id() == _owner_thread && _owner_pump_active)
            throw std::logic_error("Cannot stop a command worker from inside its synchronous pump");
        if (IsOwnerThread() && _worker_thread != nullptr && HasExplicitFrame() && IsFrameSealed() &&
            !_is_stop.load(std::memory_order_acquire))
            WaitForFrame();
        _stop_epoch.fetch_add(1u, std::memory_order_acq_rel);
        _is_stop.store(true, std::memory_order_release);
        if (_worker_thread != nullptr)
        {
            {
                std::lock_guard lock(_wake_state->_mutex);
                _wake_state->_is_stop = true;
                ++_wake_state->_wake_epoch;
            }
            _ctx->NotifyWorkerWake();
            _wake_state->_cv.notify_all();
            if (_worker_thread->joinable())
                _worker_thread->join();
            AL_DELETE(_worker_thread);
            _worker_thread = nullptr;
            LOG_INFO("Exit RenderThread")
        }
        else
        {
            std::lock_guard lock(_wake_state->_mutex);
            _wake_state->_is_stop = true;
        }
        // The command pool and descriptor manager are still alive here, including in single-thread mode.
        std::lock_guard pump_lock(_pump_mutex);
        DrainIngressQueue();
        _ctx->OnWorkerAbortFrame(false, "GpuCommandWorker::Stop");
        {
            std::lock_guard lock(_wake_state->_mutex);
            // Explicit stop acknowledges the old failure; its generation remains incomplete for existing waiters.
            _wake_state->_failure = nullptr;
        }
        // Join/drain has finished. The surviving context can now accept synchronous or next-frame prelude producers.
        _is_stop.store(false, std::memory_order_release);
    }

    void GpuCommandWorker::FlushPending()
    {
        if (std::this_thread::get_id() != _owner_thread)
            throw std::logic_error("Synchronous command prefix drain requires the worker's constructing thread");
        // Pause already drained its fixed prefix. Commands admitted inside that scope remain deferred until Resume.
        if (_pause_depth != 0u)
            return;
        if (_pause_depth == 0u && _worker_thread != nullptr && IsFrameOpen())
        {
            Pause();
            Resume();
            return;
        }
        OwnerPumpGuard owner_guard(_owner_pump_active);
        const u64 stop_epoch = _stop_epoch.load(std::memory_order_acquire);
        std::lock_guard pump_lock(_pump_mutex);
        u64 through_sequence = 0u;
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (!_wake_state->_explicit_frame && !_wake_state->_frame_active)
                _wake_state->_frame_id = _ctx->GetFrameCount();
            through_sequence = _wake_state->_next_sequence - 1u;
            if (_wake_state->_explicit_frame && !_wake_state->_sealed && _wake_state->_terminal_sequence != 0u)
            {
                if (through_sequence > _wake_state->_terminal_sequence)
                    throw std::logic_error("Next-frame prelude cannot be flushed before its Begin");
                through_sequence = std::min(through_sequence, _wake_state->_terminal_sequence - 1u);
            }
            // Stop/abort retires canceled CPU ownership without claiming those sequences were executed.
            // The pump lock excludes active local groups. An unsealed terminal beyond this fixed prefix may remain queued.
            const bool prefix_empty = _wake_state->_ingress_queue.empty() || _wake_state->_ingress_queue.front()._sequence > through_sequence;
            if (prefix_empty && through_sequence <= _last_acknowledged_sequence)
                return;
        }
        if (through_sequence <= _last_completed_sequence)
            return;
        if (!HasExplicitFrame())
            _ctx->OnWorkerBeginFrame(true, _wake_state->_frame_id);
        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
        try
        {
            if (!PumpFrame(true, through_sequence, stop_epoch) || _last_completed_sequence < through_sequence)
                throw std::runtime_error("Command prefix drain did not reach the requested sequence");
        }
        catch (...)
        {
            DrainIngressQueue();
            _ctx->OnWorkerAbortFrame(false, "GpuCommandWorker::FlushPending");
            RenderingStates::DiscardFrontendData();
            throw;
        }
    }

    void GpuCommandWorker::RunSync()
    {
        PROFILE_BLOCK_CPU("GpuCommandWorker::RunSync")
        if (std::this_thread::get_id() != _owner_thread)
            throw std::logic_error("Synchronous frame recording requires the worker's constructing thread");
        OwnerPumpGuard owner_guard(_owner_pump_active);
        std::lock_guard pump_lock(_pump_mutex);
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (!_wake_state->_explicit_frame)
            {
                ++_wake_state->_frame_generation;
                _wake_state->_frame_id = _ctx->GetFrameCount();
                _wake_state->_frame_active = true;
                _wake_state->_sealed = true;
                _wake_state->_terminal_completed = false;
            }
        }
        if (!HasExplicitFrame())
            _ctx->OnWorkerBeginFrame(true, _wake_state->_frame_id);
        try
        {
            {
                GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
                (void) PumpFrame(true);
            }
            if (_wake_state->_terminal_completed)
                CompleteFrame();
        }
        catch (...)
        {
            DrainIngressQueue();
            _ctx->OnWorkerAbortFrame(false, "GpuCommandWorker::RunSync");
            RenderingStates::DiscardFrontendData();
            throw;
        }
    }
} // namespace Ailu::Render
