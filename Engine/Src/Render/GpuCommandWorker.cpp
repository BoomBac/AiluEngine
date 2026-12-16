#include "Framework/Common/JobSystem.h"
#include <thread>
#include <chrono>
#include "Render/GpuResourceRegistry.h"
#include "Render/RenderTexturePool.h"
#include "pch.h"
#include "Render/GpuCommandWorker.h"

#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Assert.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/Profiler.h"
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
                {
                    AL_ASSERT(!_active);
                    throw std::logic_error("Synchronous recording cannot re-enter its own command pump");
                }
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
        : _cmds(std::move(other._cmds)), _params(std::move(other._params)), _sequence(other._sequence),
          _enqueue_ns(other._enqueue_ns), _credit(other._credit), _legacy_credit(other._legacy_credit)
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
        _enqueue_ns = other._enqueue_ns;
        _credit = other._credit;
        _legacy_credit = other._legacy_credit;
        other._cmds.clear();
        other._params = SubmitParams{};
        other._sequence = 0u;
        return *this;
    }

    void GpuCommandWorker::CommandGroup::ReleaseOwnedResources()
    {
        CommandPool::Get().DeAllocBatch(std::span<GfxCommand *const>(_cmds.data(), _cmds.size()));
        _cmds.clear();
        for (auto handle : _params._released_temp_rts)
            g_pRenderTexturePool->CancelUnsubmittedRT(handle);
        _params._released_temp_rts.clear();
        _params._backend_payload.reset();
    }

    GpuCommandWorker::GpuCommandWorker(GraphicsContext *context)
        : _wake_state(MakeRef<WakeState>()), _worker_thread(nullptr), _ctx(context), _is_stop(false)
    {
        _wake_state->_legacy._legacy = true;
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
        {
            AL_ASSERT(owner);
            throw std::invalid_argument("Deferred shader update requires an owned object");
        }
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

    GpuCommandWorker::SubmissionFrame *GpuCommandWorker::FindFrameLocked(u64 id) const
    {
        for (auto &frame : _wake_state->_frames)
        {
            if (frame._reserved && frame._frame_id == id)
                return &frame;
        }
        return nullptr;
    }
    GpuCommandWorker::SubmissionFrame *GpuCommandWorker::ProducerLocked() const
    {
        return _wake_state->_producer_index < 2u ? &_wake_state->_frames[_wake_state->_producer_index] : nullptr;
    }
    GpuCommandWorker::SubmissionFrame *GpuCommandWorker::HeadLocked() const
    {
        return _wake_state->_frame_count != 0u ? &_wake_state->_frames[_wake_state->_frame_order[0]] : nullptr;
    }
    void GpuCommandWorker::ResetFrameTelemetryAnchors(SubmissionFrame &frame, bool preserve)
    {
        frame._first_enqueue_ns.store(preserve ? SteadyNowNs() : 0, std::memory_order_release);
        frame._first_record_ns.store(0, std::memory_order_release);
        frame._first_submit_ns.store(0, std::memory_order_release);
        frame._seal_ns.store(0, std::memory_order_release);
        frame._peak_queue_depth.store(0u, std::memory_order_relaxed);
        frame._peak_outstanding_groups.store(0u, std::memory_order_relaxed);
        frame._peak_in_flight_batches.store(0u, std::memory_order_relaxed);
        frame._submit_before_seal_count.store(0u, std::memory_order_relaxed);
        frame._head_of_line_wait_count.store(0u, std::memory_order_relaxed);
    }
    void GpuCommandWorker::ResetRecordLocked(SubmissionFrame &frame, bool legacy)
    {
        // Completion references are detached/pinned by callers before this reset; no external destructor runs under this lock.
        frame._frame_id = kInvalidRenderingFrameId;
        frame._generation = frame._first_sequence = frame._terminal_sequence = 0u;
        frame._ticket = {};
        frame._telemetry = {};
        frame._completed_stats = {};
        frame._completion.reset();
        frame._groups = {};
        frame._submission_count = 0u;
        frame._reserved = frame._begun = frame._sealed = frame._started = frame._consuming = false;
        frame._terminal_completed = frame._terminal_requires_owner = frame._waiting_for_seal = false;
        frame._legacy = legacy;
        ResetFrameTelemetryAnchors(frame, false);
    }
    void GpuCommandWorker::AddOutcomeLocked(Vector<OutcomeRange> &ranges, u64 first, u64 last, EFrameOutcome outcome)
    {
        if (first > last)
            return;
        auto position = std::lower_bound(ranges.begin(), ranges.end(), first,
                                        [](const OutcomeRange &range, u64 id) { return range._first < id; });
        position = ranges.insert(position, OutcomeRange{first, last, outcome});
        if (position != ranges.begin())
        {
            auto previous = position - 1;
            if (previous->_outcome == outcome && previous->_last + 1u >= position->_first)
            {
                previous->_last = std::max(previous->_last, position->_last);
                position = ranges.erase(position) - 1;
            }
        }
        while (position + 1 != ranges.end() && (position + 1)->_outcome == outcome && position->_last + 1u >= (position + 1)->_first)
        {
            position->_last = std::max(position->_last, (position + 1)->_last);
            ranges.erase(position + 1);
        }
    }
    const GpuCommandWorker::OutcomeRange *GpuCommandWorker::FindOutcomeLocked(const Vector<OutcomeRange> &ranges, u64 id) const
    {
        auto next = std::upper_bound(ranges.begin(), ranges.end(), id,
                                    [](u64 value, const OutcomeRange &range) { return value < range._first; });
        if (next == ranges.begin())
            return nullptr;
        --next;
        return id <= next->_last ? &*next : nullptr;
    }
    void GpuCommandWorker::SetFrameCapacity(u32 capacity)
    {
        if (!IsOwnerThread() || _pause_depth != 0u || _owner_pump_active || (capacity != 1u && capacity != 2u))
            throw std::logic_error("Frame capacity requires the quiescent unpaused owner and capacity one or two");
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        u64 through;
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (ProducerLocked() || _wake_state->_frame_count != 0u)
                throw std::logic_error("Frame capacity cannot change while a producer or admitted frame exists");
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (_is_stop.load(std::memory_order_acquire))
                throw std::runtime_error("Frame capacity transition cannot enter during Stop");
            if (capacity == 2u && (!IsRunning() || _defer_until_seal))
                throw std::logic_error("Capacity two requires the asynchronous nondeferred worker");
            if (_wake_state->_frame_capacity == capacity)
                return;
            // Capturing the prefix and closing foreign admission share a lock: no future suffix can slip between them.
            through = CapturePrefixLocked();
            _wake_state->_pause_sequence = through;
            _wake_state->_pause_requested = true;
            ++_wake_state->_wake_epoch;
        }
        _wake_state->_cv.notify_all();
        try
        {
            PauseThrough(through);
            {
                std::lock_guard lock(_wake_state->_mutex);
                if (_stop_epoch.load(std::memory_order_acquire) != epoch || _is_stop.load(std::memory_order_acquire))
                    throw std::runtime_error("Frame capacity transition canceled by Stop");
                if (ProducerLocked() || _wake_state->_frame_count != 0u || _wake_state->_consumer_busy ||
                    !_wake_state->_ingress_queue.empty() || (IsRunning() && !_wake_state->_paused))
                    throw std::logic_error("Frame capacity transition did not reach an empty paused CPU boundary");
                _wake_state->_frame_capacity = capacity;
            }
            Resume();
        }
        catch (...)
        {
            if (_pause_depth != 0u)
                Resume();
            else
            {
                std::lock_guard lock(_wake_state->_mutex);
                _wake_state->_pause_requested = false;
                ++_wake_state->_wake_epoch;
                _wake_state->_cv.notify_all();
            }
            throw;
        }
    }
    u32 GpuCommandWorker::FrameCapacity() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_frame_capacity;
    }
    void GpuCommandWorker::ReserveFrame(u64 id)
    {
        if (!IsOwnerThread() || _pause_depth != 0u || _owner_pump_active || id == kInvalidRenderingFrameId)
            throw std::logic_error("Frame reservation requires a valid ID and the unpaused non-reentrant owner");
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        const bool capture = RenderingStates::IsSubmissionCaptureEnabled();
        i64 wait_ns = 0;
        std::unique_lock lock(_wake_state->_mutex);
        if (_is_stop.load(std::memory_order_acquire))
            throw std::runtime_error("Frame reservation is stopped; retry after the lifecycle boundary");
        if (ProducerLocked())
            throw std::logic_error("A Main producer/reservation already exists");
        if (_wake_state->_last_accepted_id != kInvalidRenderingFrameId && id <= _wake_state->_last_accepted_id)
            throw std::invalid_argument("Submission IDs must be unique and strictly increasing");
        const auto occupied = [&]()
        {
            u32 count = 0u;
            for (const auto &frame : _wake_state->_frames)
                count += frame._reserved ? 1u : 0u;
            return count;
        };
        while (occupied() >= _wake_state->_frame_capacity)
        {
            if (!IsRunning())
                throw std::logic_error("Synchronous frame credit cannot wait on its own unfinished frame");
            ++_wake_state->_waiting_frame_credit;
            const i64 wait_begin = capture ? RenderingStates::SubmissionClockNs() : 0;
            SubmissionTraceScope wait_trace(id, ESubmissionTracePhase::kFrameCreditWait);
            _wake_state->_cv.wait(lock, [&]()
            {
                return occupied() < _wake_state->_frame_capacity || _wake_state->_failure ||
                       _stop_epoch.load(std::memory_order_acquire) != epoch;
            });
            --_wake_state->_waiting_frame_credit;
            if (capture)
                wait_ns += RenderingStates::SubmissionClockNs() - wait_begin;
            if (_stop_epoch.load(std::memory_order_acquire) != epoch)
                throw std::runtime_error("Frame reservation canceled by Stop");
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
        }
        if (_stop_epoch.load(std::memory_order_acquire) != epoch)
            throw std::runtime_error("Frame reservation canceled by Stop");
        if (_wake_state->_failure)
            std::rethrow_exception(_wake_state->_failure);
        if (_wake_state->_last_accepted_id != kInvalidRenderingFrameId && id > _wake_state->_last_accepted_id + 1u)
            AddOutcomeLocked(_wake_state->_outcomes, _wake_state->_last_accepted_id + 1u, id - 1u, EFrameOutcome::kSkipped);
        for (u32 index = 0u; index < 2u; ++index)
        {
            auto &frame = _wake_state->_frames[index];
            if (frame._reserved)
                continue;
            ResetRecordLocked(frame);
            frame._reserved = true;
            frame._frame_id = id;
            frame._generation = ++_wake_state->_record_generation;
            if (capture)
            {
                frame._telemetry._frame_credit_wait_ns = static_cast<u64>(wait_ns);
                frame._telemetry._frontend_begin_ns = RenderingStates::SubmissionClockNs();
                frame._telemetry._effective_capacity = _wake_state->_frame_capacity;
            }
            _wake_state->_producer_index = index;
            break;
        }
        if (capture)
            for (auto &frame : _wake_state->_frames)
                if (frame._reserved)
                    frame._telemetry._peak_cpu_occupied = std::max(frame._telemetry._peak_cpu_occupied, occupied());
        if (_wake_state->_first_accepted_id == kInvalidRenderingFrameId)
            _wake_state->_first_accepted_id = id;
        _wake_state->_last_accepted_id = id;
        _wake_state->_uses_frame_protocol = true;
        ++_wake_state->_wake_epoch;
        _wake_state->_cv.notify_all();
    }
    void GpuCommandWorker::CancelFrameReservation(u64 id) noexcept
    {
        try
        {
            std::lock_guard lock(_wake_state->_mutex);
            auto *frame = ProducerLocked();
            if (frame == nullptr || frame->_frame_id != id || frame->_begun)
                return;
            AddOutcomeLocked(_wake_state->_outcomes, id, id, EFrameOutcome::kCanceled);
            ResetRecordLocked(*frame);
            _wake_state->_producer_index = ~u32(0);
            ++_wake_state->_wake_epoch;
            _wake_state->_cv.notify_all();
        }
        catch (...)
        {
            _is_stop.store(true, std::memory_order_release);
            _stop_epoch.fetch_add(1u, std::memory_order_acq_rel);
            _wake_state->_cv.notify_all();
        }
    }
    void GpuCommandWorker::BeginFrame(u64 id, FrameTicket ticket, SubmissionFrameTelemetry frontend)
    {
        if (!IsOwnerThread() || _pause_depth != 0u || _owner_pump_active)
            throw std::logic_error("Frame Begin requires the unpaused owner");
        bool needs_reservation;
        {
            std::lock_guard lock(_wake_state->_mutex);
            needs_reservation = ProducerLocked() == nullptr;
        }
        if (needs_reservation)
            ReserveFrame(id);
        {
            std::lock_guard lock(_wake_state->_mutex);
            auto *frame = ProducerLocked();
            if (frame == nullptr || frame->_frame_id != id || frame->_begun)
                throw std::logic_error("Begin must match its one unbegun reservation");
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (_is_stop.load(std::memory_order_acquire))
                throw std::runtime_error("Frame Begin was canceled by Stop");
            if (ticket.IsValid() && ticket._frame_id != id)
                throw std::logic_error("Frame ticket does not match its reserved ID");
            if (_wake_state->_legacy_requested > _wake_state->_legacy_retired ||
                _wake_state->_legacy_consumer_active)
                throw std::logic_error("A legacy consumer must retire before normal Begin");
            // Validate before mutating: only owned resource uploads can transfer from an unbound suffix.
            for (const auto &group : _wake_state->_ingress_queue)
            {
                if (group._params._frame_id != kInvalidRenderingFrameId)
                    continue;
                if (group._params._is_end_frame || group._params._is_render_graph_pass || group._params._snapshot_allocator ||
                    group._params._backend_payload || group._params._frame_completion || !group._params._released_temp_rts.empty() ||
                    !std::all_of(group._cmds.begin(), group._cmds.end(), [](const auto *command)
                    { return command != nullptr && command->GetCmdType() == EGpuCommandType::kResourceUpload; }))
                    throw std::logic_error("Normal Begin cannot adopt legacy commands or slot-dependent upload storage");
            }
            frame->_ticket = ticket;
            if (RenderingStates::IsSubmissionCaptureEnabled())
            {
                frontend._frame_credit_wait_ns = frame->_telemetry._frame_credit_wait_ns;
                frontend._frontend_begin_ns = frame->_telemetry._frontend_begin_ns;
                frontend._peak_cpu_occupied = frame->_telemetry._peak_cpu_occupied;
                frontend._effective_capacity = _wake_state->_frame_capacity;
                frontend._explicit_frame = true;
                frontend._slot_index = ticket._slot_index;
                frontend._slot_epoch = ticket._slot_epoch;
                frame->_telemetry = frontend;
            }
            for (auto &group : _wake_state->_ingress_queue)
            {
                if (group._params._frame_id != kInvalidRenderingFrameId)
                    continue;
                group._params._frame_id = id;
                if (group._legacy_credit)
                {
                    --_wake_state->_legacy._groups._prelude;
                    group._legacy_credit = false;
                }
                ++frame->_groups._prelude;
                if (frame->_first_sequence == 0u)
                    frame->_first_sequence = group._sequence;
                SetFirstTimestampNs(frame->_first_enqueue_ns, group._enqueue_ns);
            }
            // A prefix-only legacy lifecycle has no terminal publication. Its drained backend context must not be reused after normal work.
            if (_wake_state->_legacy._groups._prelude == 0u && _wake_state->_legacy._terminal_sequence == 0u)
                ResetRecordLocked(_wake_state->_legacy, true);
            UpdateAtomicMax(frame->_peak_outstanding_groups, frame->_groups._prelude);
            UpdateAtomicMax(frame->_peak_queue_depth, frame->_groups._prelude);
            frame->_begun = true;
            _wake_state->_legacy_wait_target = false;
            _wake_state->_frame_order[_wake_state->_frame_count++] = _wake_state->_producer_index;
            _wake_state->_last_admitted_id = id;
            _wake_state->_is_stop = false;
            _is_stop.store(false, std::memory_order_release);
            ++_wake_state->_wake_epoch;
        }
        PROFILE_BLOCK_CPU(std::format("Frame_{}_Begin", id));
        _wake_state->_cv.notify_all();
    }
    void GpuCommandWorker::AddCredits(CreditCounts &total, CreditCounts value)
    {
        total._ordinary += value._ordinary;
        total._prelude += value._prelude;
        total._terminal += value._terminal;
    }
    GpuCommandWorker::CreditCounts GpuCommandWorker::GroupCredits(const CommandGroup &group)
    {
        CreditCounts credits;
        if (group._credit == EGroupCredit::kOrdinary)
            credits._ordinary = 1u;
        else if (group._credit == EGroupCredit::kPrelude)
            credits._prelude = 1u;
        else
            credits._terminal = 1u;
        return credits;
    }

    u64 GpuCommandWorker::Push(Vector<GfxCommand *> &&cmds, SubmitParams &&params)
    {
        CommandGroup admitted(std::move(cmds), std::move(params), 0u);
        admitted._enqueue_ns = SteadyNowNs();
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        std::unique_lock lock(_wake_state->_mutex);
        if (_wake_state->_failure)
            std::rethrow_exception(_wake_state->_failure);
        if (_is_stop.load(std::memory_order_acquire) || (_wake_state->_pause_requested && !IsOwnerThread()))
            throw std::runtime_error("Command admission is stopped/paused; producer must defer");
        SubmissionFrame *owner = ProducerLocked();
        const bool normal = owner != nullptr && owner->_begun && owner->_terminal_sequence == 0u;
        const bool resource_only = !admitted._params._is_end_frame && !admitted._params._is_render_graph_pass &&
            std::all_of(admitted._cmds.begin(), admitted._cmds.end(), [](const auto *command)
            { return command != nullptr && command->GetCmdType() == EGpuCommandType::kResourceUpload; });
        const bool legacy_terminal = !normal && owner == nullptr && _wake_state->_frame_count == 0u &&
            admitted._params._is_end_frame && admitted._params._frame_id == kInvalidRenderingFrameId;
        if (_wake_state->_uses_frame_protocol && !normal && !legacy_terminal)
        {
            const bool matching_setup = owner != nullptr && !owner->_begun && admitted._params._frame_id == owner->_frame_id;
            if (!resource_only || admitted._params._snapshot_allocator || admitted._params._backend_payload ||
                admitted._params._frame_completion || !admitted._params._released_temp_rts.empty() ||
                (admitted._params._frame_id != kInvalidRenderingFrameId && !matching_setup))
                throw std::logic_error(std::format("Only unbound resource uploads or exact reserved setup uploads may form a Prelude: group='{}'",
                                                   admitted._params._name));
            admitted._params._frame_id = kInvalidRenderingFrameId;
            admitted._credit = EGroupCredit::kPrelude;
            owner = nullptr;
        }
        else if (normal)
        {
            if (admitted._params._frame_id != kInvalidRenderingFrameId && admitted._params._frame_id != owner->_frame_id)
                throw std::logic_error("Command source ID does not match the producing frame");
            admitted._params._frame_id = owner->_frame_id;
            admitted._credit = admitted._params._is_end_frame ? EGroupCredit::kTerminal : EGroupCredit::kOrdinary;
        }
        else
        {
            // Approved bootstrap/direct-context vocabulary is distinct from normal unbound resource Prelude.
            if (admitted._params._frame_id != kInvalidRenderingFrameId)
                throw std::logic_error("An explicitly tagged command requires its admitted producer");
            owner = &_wake_state->_legacy;
            admitted._credit = admitted._params._is_end_frame ? EGroupCredit::kTerminal : EGroupCredit::kPrelude;
            if (owner->_terminal_sequence != 0u && !admitted._params._is_end_frame)
            {
                if (!resource_only || admitted._params._snapshot_allocator || admitted._params._backend_payload ||
                    admitted._params._frame_completion || !admitted._params._released_temp_rts.empty())
                    throw std::logic_error("Only owned resource uploads may follow a queued legacy terminal");
                owner = nullptr; // Future Prelude is not owned by the legacy record being completed.
            }
        }
        admitted._legacy_credit = owner == &_wake_state->_legacy;
        if (admitted._credit == EGroupCredit::kTerminal && owner != nullptr && owner->_terminal_sequence != 0u)
            throw std::logic_error("A submission frame accepts only one terminal");
        while (admitted._credit == EGroupCredit::kOrdinary &&
               (owner->_groups._ordinary >= 256u || _wake_state->_groups._ordinary >= _wake_state->_frame_capacity * 256u))
        {
            if (IsOwnerThread() && (!IsRunning() || _defer_until_seal) && _pause_depth == 0u && !_owner_pump_active)
            {
                lock.unlock();
                FlushPending();
                lock.lock();
            }
            else
            {
                if (!IsOwnerThread() || _pause_depth != 0u || !IsRunning())
                    throw std::overflow_error("Ordinary command credits exhausted; producer must defer");
                ++_wake_state->_waiting_group_credit;
                const bool capture = RenderingStates::IsSubmissionCaptureEnabled();
                const i64 wait_begin = capture ? RenderingStates::SubmissionClockNs() : 0;
                SubmissionTraceScope wait_trace(owner->_frame_id, ESubmissionTracePhase::kGroupCreditWait);
                _wake_state->_cv.wait(lock, [&]()
                {
                    return (owner->_groups._ordinary <= 128u && _wake_state->_groups._ordinary < _wake_state->_frame_capacity * 256u) ||
                           _wake_state->_failure || _stop_epoch.load(std::memory_order_acquire) != epoch;
                });
                --_wake_state->_waiting_group_credit;
                if (capture)
                    owner->_telemetry._group_credit_wait_ns += static_cast<u64>(RenderingStates::SubmissionClockNs() - wait_begin);
            }
            if (_stop_epoch.load(std::memory_order_acquire) != epoch)
                throw std::runtime_error("Command credit wait canceled by Stop");
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (ProducerLocked() != owner || owner->_frame_id != admitted._params._frame_id)
                throw std::logic_error("The producer changed during command credit admission");
        }
        if (admitted._credit == EGroupCredit::kPrelude && _wake_state->_groups._prelude >= 4096u)
            throw std::overflow_error("Bounded Prelude allowance exhausted; producer must defer");
        if (admitted._params._is_end_frame && admitted._params._frame_completion)
        {
            const auto &ticket = admitted._params._frame_completion->_ticket;
            if (owner->_ticket.IsValid() && owner->_ticket != ticket)
                throw std::logic_error("Terminal completion does not match its acquired frame ticket");
        }
        const u64 sequence = _wake_state->_next_sequence;
        admitted._sequence = sequence;
        const auto credits = GroupCredits(admitted);
        const bool terminal = admitted._params._is_end_frame;
        const bool owner_terminal = admitted._params._requires_owner_thread;
        const auto completion = admitted._params._frame_completion;
        _wake_state->_ingress_queue.emplace_back(std::move(admitted));
        ++_wake_state->_next_sequence;
        AddCredits(_wake_state->_groups, credits);
        if (owner != nullptr)
        {
            AddCredits(owner->_groups, credits);
            if (owner->_first_sequence == 0u)
                owner->_first_sequence = sequence;
            SetFirstTimestampNs(owner->_first_enqueue_ns, _wake_state->_ingress_queue.back()._enqueue_ns);
            UpdateAtomicMax(owner->_peak_outstanding_groups, owner->_groups._ordinary + owner->_groups._prelude + owner->_groups._terminal);
            if (terminal)
            {
                owner->_terminal_sequence = sequence;
                owner->_terminal_requires_owner = owner_terminal;
                owner->_completion = completion;
                if (completion)
                    owner->_ticket = completion->_ticket;
                if (owner->_legacy)
                    SetFirstTimestampNs(owner->_seal_ns, SteadyNowNs());
            }
        }
        const u32 depth = _current_queue_depth.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        if (owner != nullptr)
            UpdateAtomicMax(owner->_peak_queue_depth, depth);
        ++_wake_state->_wake_epoch;
        lock.unlock();
        _wake_state->_cv.notify_all();
        return sequence;
    }

    bool GpuCommandWorker::HasProducingFrame() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return ProducerLocked() != nullptr;
    }
    bool GpuCommandWorker::HasOutstandingFrames() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_frame_count != 0u;
    }
    bool GpuCommandWorker::IsFrameAdmitted(u64 id) const
    {
        std::lock_guard lock(_wake_state->_mutex);
        const auto *frame = FindFrameLocked(id);
        return frame != nullptr && frame->_begun;
    }
    bool GpuCommandWorker::IsFrameSealed(u64 id) const
    {
        std::lock_guard lock(_wake_state->_mutex);
        const auto *frame = FindFrameLocked(id);
        return frame != nullptr && frame->_begun && frame->_sealed;
    }
    bool GpuCommandWorker::IsFrameOpen() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_frame_count != 0u || _wake_state->_legacy_requested > _wake_state->_legacy_retired;
    }
    bool GpuCommandWorker::HasExplicitFrame() const { return HasOutstandingFrames(); }
    bool GpuCommandWorker::HasFrameProtocol() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        return _wake_state->_uses_frame_protocol;
    }
    bool GpuCommandWorker::IsFrameSealed() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        if (const auto *producer = ProducerLocked())
            return producer->_begun && producer->_sealed;
        const auto *head = HeadLocked();
        return head != nullptr && head->_sealed;
    }
    bool GpuCommandWorker::IsWaitingForSeal() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        const auto *head = HeadLocked();
        return head != nullptr && head->_waiting_for_seal;
    }
    SubmissionProtocolSnapshot GpuCommandWorker::CaptureProtocolSnapshot() const
    {
        std::lock_guard lock(_wake_state->_mutex);
        SubmissionProtocolSnapshot snapshot;
        snapshot._frame_capacity = _wake_state->_frame_capacity;
        snapshot._admitted_frames = _wake_state->_frame_count;
        snapshot._ordinary_groups = _wake_state->_groups._ordinary;
        snapshot._prelude_groups = _wake_state->_groups._prelude;
        snapshot._terminal_groups = _wake_state->_groups._terminal;
        snapshot._waiting_frame_credit = _wake_state->_waiting_frame_credit;
        snapshot._waiting_group_credit = _wake_state->_waiting_group_credit;
        snapshot._pause_requested = _wake_state->_pause_requested;
        snapshot._paused = _wake_state->_paused;
        snapshot._next_sequence = _wake_state->_next_sequence;
        snapshot._last_completed_sequence = _last_completed_sequence.load(std::memory_order_acquire);
        snapshot._last_acknowledged_sequence = _last_acknowledged_sequence;
        snapshot._consumer_frame_id = _wake_state->_consumer_frame_id;
        snapshot._last_admitted_frame_id = _wake_state->_last_admitted_id;
        if (const auto *producer = ProducerLocked())
            snapshot._producer_frame_id = producer->_frame_id;
        for (u32 index = 0u; index < 2u; ++index)
        {
            const auto &frame = _wake_state->_frames[index];
            snapshot._reserved_frames += frame._reserved && !frame._begun ? 1u : 0u;
            snapshot._frames[index] = {frame._frame_id, frame._begun, frame._sealed, frame._consuming,
                                       frame._groups._ordinary, frame._groups._prelude, frame._terminal_sequence};
        }
        return snapshot;
    }

    void GpuCommandWorker::WaitForFrame(u64 id)
    {
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        std::unique_lock lock(_wake_state->_mutex);
        for (;;)
        {
            if (id == kInvalidRenderingFrameId || _wake_state->_first_accepted_id == kInvalidRenderingFrameId ||
                id < _wake_state->_first_accepted_id || id > _wake_state->_last_accepted_id)
                throw std::invalid_argument("Wait requires a previously admitted frame ID");
            if (const auto *outcome = FindOutcomeLocked(_wake_state->_outcomes, id))
            {
                if (outcome->_outcome == EFrameOutcome::kSkipped)
                    throw std::invalid_argument("The requested frame ID was never admitted");
                throw std::runtime_error(outcome->_outcome == EFrameOutcome::kCanceled ? "Submission frame was canceled" : "Submission frame failed");
            }
            if (_wake_state->_successful_watermark != kInvalidRenderingFrameId && id <= _wake_state->_successful_watermark)
                return;
            const auto *frame = FindFrameLocked(id);
            if (frame == nullptr || !frame->_begun)
                throw std::invalid_argument("The requested identity has not begun submission");
            if (IsOwnerThread() && !frame->_sealed)
                throw std::logic_error("Main cannot wait for its own unsealed frame");
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (_stop_epoch.load(std::memory_order_acquire) != epoch)
                throw std::runtime_error("Submission frame wait canceled by Stop");
            const u64 wake = _wake_state->_wake_epoch;
            _wake_state->_cv.wait(lock, [&]()
            { return _wake_state->_wake_epoch != wake || _stop_epoch.load(std::memory_order_acquire) != epoch; });
        }
    }
    void GpuCommandWorker::WaitForFrame()
    {
        u64 id = kInvalidRenderingFrameId;
        u64 legacy_target = 0u;
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (_wake_state->_legacy_wait_target || _wake_state->_legacy_requested > _wake_state->_legacy_retired)
                legacy_target = _wake_state->_legacy_requested;
            else
                id = _wake_state->_last_admitted_id;
        }
        if (id != kInvalidRenderingFrameId)
        {
            WaitForFrame(id);
            return;
        }
        std::unique_lock lock(_wake_state->_mutex);
        for (;;)
        {
            if (FindOutcomeLocked(_wake_state->_legacy_outcomes, legacy_target))
                throw std::runtime_error("Legacy frame was canceled or failed");
            if (_wake_state->_legacy_completed >= legacy_target)
                return;
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (_stop_epoch.load(std::memory_order_acquire) != epoch)
                throw std::runtime_error("Legacy frame wait canceled by Stop");
            _wake_state->_cv.wait(lock);
        }
    }
    void GpuCommandWorker::DrainFrames()
    {
        std::array<u64, 2u> ids{};
        u32 count = 0u;
        {
            std::lock_guard lock(_wake_state->_mutex);
            for (u32 index = 0u; index < _wake_state->_frame_count; ++index)
            {
                const auto &frame = _wake_state->_frames[_wake_state->_frame_order[index]];
                if (!frame._sealed)
                    throw std::logic_error("Finite drain cannot wait for an unsealed Main producer");
                ids[count++] = frame._frame_id;
            }
        }
        for (u32 index = 0u; index < count; ++index)
            WaitForFrame(ids[index]);
    }
    void GpuCommandWorker::NotifyLegacyFrame()
    {
        std::lock_guard lock(_wake_state->_mutex);
        // Bootstrap/close notifications without a real terminal are wakeups, never phantom lifecycle requests.
        if (!_wake_state->_is_stop && !_wake_state->_failure && _wake_state->_frame_count == 0u &&
            ProducerLocked() == nullptr && _wake_state->_legacy._terminal_sequence != 0u)
        {
            if (_wake_state->_legacy_requested == _wake_state->_legacy_retired)
                ++_wake_state->_legacy_requested;
            _wake_state->_legacy_wait_target = true;
        }
        ++_wake_state->_wake_epoch;
        _wake_state->_cv.notify_all();
    }
    bool GpuCommandWorker::PrefixRetiredLocked(u64 through) const
    {
        return through <= _last_acknowledged_sequence &&
               (_wake_state->_ingress_queue.empty() || _wake_state->_ingress_queue.front()._sequence > through);
    }
    u64 GpuCommandWorker::CapturePrefixLocked(bool allow_future_suffix) const
    {
        u64 through = _wake_state->_next_sequence - 1u;
        if (const auto *producer = ProducerLocked(); producer != nullptr && producer->_begun && !producer->_sealed &&
            producer->_terminal_sequence != 0u)
        {
            if (through > producer->_terminal_sequence && !allow_future_suffix)
                throw std::logic_error("Next-frame Prelude cannot be flushed before its predecessor Seal");
            through = std::min(through, producer->_terminal_sequence - 1u);
        }
        return through;
    }
    void GpuCommandWorker::PauseThrough(u64 through)
    {
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        bool async_drain;
        {
            std::unique_lock lock(_wake_state->_mutex);
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (_is_stop.load(std::memory_order_acquire) || _stop_epoch.load(std::memory_order_acquire) != epoch)
                throw std::runtime_error("Submission pause canceled by Stop");
            async_drain = IsRunning();
            if (async_drain)
            {
                _wake_state->_pause_sequence = through;
                _wake_state->_pause_requested = true;
                ++_wake_state->_wake_epoch;
                _wake_state->_cv.notify_all();
                _wake_state->_cv.wait(lock, [&]()
                { return _wake_state->_paused || _wake_state->_failure || _stop_epoch.load(std::memory_order_acquire) != epoch; });
                if (_stop_epoch.load(std::memory_order_acquire) != epoch)
                    throw std::runtime_error("Submission pause canceled by Stop");
                if (_wake_state->_failure)
                    std::rethrow_exception(_wake_state->_failure);
            }
        }
        if (!async_drain)
        {
            OwnerPumpGuard owner_guard(_owner_pump_active);
            Drive(true, through, true, epoch);
        }
        _pause_depth = 1u;
    }
    void GpuCommandWorker::Pause()
    {
        if (!IsOwnerThread() || _owner_pump_active)
            throw std::logic_error("Submission pause requires the non-reentrant Main owner");
        if (_pause_depth != 0u)
        {
            ++_pause_depth;
            return;
        }
        u64 through;
        {
            std::lock_guard lock(_wake_state->_mutex);
            through = CapturePrefixLocked();
        }
        PauseThrough(through);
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
    void GpuCommandWorker::SealFrame(u64 id)
    {
        if (!IsOwnerThread() || _pause_depth != 0u || _owner_pump_active)
            throw std::logic_error("Frame Seal requires the unpaused owner");
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        bool owner_terminal;
        u64 terminal_sequence;
        {
            std::lock_guard lock(_wake_state->_mutex);
            const auto *frame = ProducerLocked();
            if (frame == nullptr || frame->_frame_id != id || !frame->_begun || frame->_sealed || frame->_terminal_sequence == 0u)
                throw std::logic_error("Seal requires its exact begun producer and one terminal");
            if (_wake_state->_failure)
                std::rethrow_exception(_wake_state->_failure);
            if (_is_stop.load(std::memory_order_acquire) || _stop_epoch.load(std::memory_order_acquire) != epoch)
                throw std::runtime_error("Frame Seal canceled by Stop");
            owner_terminal = frame->_terminal_requires_owner;
            terminal_sequence = frame->_terminal_sequence;
        }
        bool owner_pause_acquired = false;
        if (owner_terminal && IsRunning())
        {
            PauseThrough(terminal_sequence - 1u);
            owner_pause_acquired = true;
        }
        struct ResumeOwnerTerminal
        {
            GpuCommandWorker &_worker;
            bool _paused;
            ~ResumeOwnerTerminal()
            {
                if (_paused)
                    _worker.Resume();
            }
        } resume_guard{*this, owner_pause_acquired};
        {
            std::lock_guard lock(_wake_state->_mutex);
            auto *frame = ProducerLocked();
            if (frame == nullptr || frame->_frame_id != id || _wake_state->_failure || _is_stop.load(std::memory_order_acquire) ||
                _stop_epoch.load(std::memory_order_acquire) != epoch)
                throw std::runtime_error("Producer changed while its owner terminal was preparing");
            frame->_sealed = true;
            if (RenderingStates::IsSubmissionCaptureEnabled())
                frame->_telemetry._frontend_end_ns = RenderingStates::SubmissionClockNs();
            frame->_waiting_for_seal = false;
            SetFirstTimestampNs(frame->_seal_ns, SteadyNowNs());
            _wake_state->_producer_index = ~u32(0);
            ++_wake_state->_wake_epoch;
        }
        _wake_state->_cv.notify_all();
        if (!IsRunning() || owner_terminal)
        {
            OwnerPumpGuard owner_guard(_owner_pump_active);
            Drive(true, terminal_sequence, true, epoch);
        }
        PROFILE_BLOCK_CPU(std::format("Frame_{}_Seal", id));
    }
    void GpuCommandWorker::SealFrame()
    {
        u64 id = kInvalidRenderingFrameId;
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (const auto *frame = ProducerLocked())
                id = frame->_frame_id;
        }
        SealFrame(id);
    }
    void GpuCommandWorker::NoteFirstRecordBegin()
    {
        SetFirstTimestampNs(_consumer_frame->_first_record_ns, SteadyNowNs());
    }
    void GpuCommandWorker::NoteSubmissionDispatched()
    {
        auto &frame = *_consumer_frame;
        PROFILE_BLOCK_CPU(std::format("Frame_{}_SubmitFence_{}", frame._frame_id, _ctx->GetFenceValueCPU()));
        SetFirstTimestampNs(frame._first_submit_ns, SteadyNowNs());
        if (frame._seal_ns.load(std::memory_order_acquire) == 0)
            frame._submit_before_seal_count.fetch_add(1u, std::memory_order_relaxed);
    }

    void GpuCommandWorker::RecordCommandGroup(CommandGroup &group, Ref<RHICommandBuffer> &cmd)
    {
        PROFILE_BLOCK_CPU(std::format("Frame_{}_RecordGroup_{}", group._params._frame_id, group._params._name))
        NoteFirstRecordBegin();
        SubmissionTraceScope record_trace(group._params._frame_id, ESubmissionTracePhase::kWorkerRecord);
        group._params._frame_ticket = _consumer_frame->_ticket;
        group._params._is_explicit_frame = !_consumer_frame->_legacy;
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
                if (task->GetCmdType() == EGpuCommandType::kPresent || task->GetCmdType() == EGpuCommandType::kEndFrame)
                {
                    SubmissionTraceScope terminal_trace(group._params._frame_id, ESubmissionTracePhase::kTerminal);
                    _ctx->ProcessGpuCommand(task, cmd.get());
                    if (RenderingStates::IsSubmissionCaptureEnabled())
                    {
                        _consumer_frame->_telemetry._terminal_return_ns = RenderingStates::SubmissionClockNs();
                        _consumer_frame->_telemetry._terminal_kind = task->GetCmdType() == EGpuCommandType::kPresent ? 1u : 2u;
                    }
                }
                else
                    _ctx->ProcessGpuCommand(task, cmd.get());
            }
            capture_writer->EndEvent(cg_event, FrameDebugger::EFrameEventExecutionResult::kExecuted);
            capture_writer->SetCurrentParentEventId(FrameDebugger::kInvalidFrameEventId);
        }
        else
#endif
        {
            for (auto *task : group._cmds)
            {
                if (task->GetCmdType() == EGpuCommandType::kPresent || task->GetCmdType() == EGpuCommandType::kEndFrame)
                {
                    SubmissionTraceScope terminal_trace(group._params._frame_id, ESubmissionTracePhase::kTerminal);
                    _ctx->ProcessGpuCommand(task, cmd.get());
                    if (RenderingStates::IsSubmissionCaptureEnabled())
                    {
                        _consumer_frame->_telemetry._terminal_return_ns = RenderingStates::SubmissionClockNs();
                        _consumer_frame->_telemetry._terminal_kind = task->GetCmdType() == EGpuCommandType::kPresent ? 1u : 2u;
                    }
                }
                else
                    _ctx->ProcessGpuCommand(task, cmd.get());
            }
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

    GpuCommandWorker::ConsumerGuard::ConsumerGuard(GpuCommandWorker &worker) : _worker(worker)
    {
        std::lock_guard lock(_worker._wake_state->_mutex);
        if (_worker._wake_state->_consumer_busy)
            throw std::logic_error("The submission consumer is already active");
        _worker._wake_state->_consumer_busy = true;
    }
    GpuCommandWorker::ConsumerGuard::~ConsumerGuard()
    {
        _worker._consumer_frame = nullptr;
        std::lock_guard lock(_worker._wake_state->_mutex);
        _worker._wake_state->_consumer_frame_id = kInvalidRenderingFrameId;
        _worker._wake_state->_consumer_busy = false;
        _worker._wake_state->_legacy_consumer_active = false;
        ++_worker._wake_state->_wake_epoch;
        _worker._wake_state->_cv.notify_all();
    }
    void GpuCommandWorker::AcknowledgeGroups(SubmissionFrame &frame, u64 through, CreditCounts credits)
    {
        std::lock_guard lock(_wake_state->_mutex);
        const auto retire = [&](CreditCounts &counts)
        {
            if (counts._ordinary < credits._ordinary || counts._prelude < credits._prelude || counts._terminal < credits._terminal)
                throw std::logic_error("Submission group credit was acknowledged twice");
            counts._ordinary -= credits._ordinary;
            counts._prelude -= credits._prelude;
            counts._terminal -= credits._terminal;
        };
        retire(_wake_state->_groups);
        retire(frame._groups);
        _last_acknowledged_sequence = std::max(_last_acknowledged_sequence, through);
        ++_wake_state->_wake_epoch;
        _wake_state->_cv.notify_all();
    }
    void GpuCommandWorker::CompleteFrame(SubmissionFrame &frame)
    {
        const u64 id = frame._frame_id;
        const u64 generation = frame._generation;
        const bool legacy = frame._legacy;
        Ref<FrameSubmissionCompletion> completion;
        FrameTicket ticket;
        u64 terminal;
        {
            std::lock_guard lock(_wake_state->_mutex);
            completion = frame._completion;
            ticket = frame._ticket;
            terminal = frame._terminal_sequence;
        }
        if (completion)
        {
            const u64 fence = completion->_submitted_fence.load(std::memory_order_acquire);
            if (fence == 0u || fence == ~u64(0))
                throw std::logic_error("CPU completion requires the actual terminal submission fence");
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
                throw std::logic_error("CPU completion has no matching frame ticket");
            auto *manager = FrameResourceManager::TryGet();
            if (manager == nullptr)
                throw std::logic_error("Frame resource owner disappeared before CPU completion");
            manager->PublishFrameCompletion(ticket, terminal, completion->_submitted_fence.load(std::memory_order_acquire));
        }
        if (completion)
            completion->_cpu_completed.store(true, std::memory_order_release);
        if (RenderingStates::IsSubmissionCaptureEnabled() && !legacy)
        {
            {
                std::lock_guard lock(_wake_state->_mutex);
                frame._completed_stats._submission = frame._telemetry;
            }
            frame._completed_stats._submission._cpu_complete_ns = RenderingStates::SubmissionClockNs();
            frame._completed_stats._submission._final_fence =
                completion ? completion->_submitted_fence.load(std::memory_order_acquire) : 0u;
            RenderingStates::PublishCompletedSubmission(frame._completed_stats);
        }
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (frame._frame_id != id || frame._generation != generation || !frame._terminal_completed)
                throw std::logic_error("Consuming frame identity changed before completion publication");
            if (legacy)
            {
                for (auto &group : _wake_state->_ingress_queue)
                {
                    if (group._sequence <= terminal || !group._legacy_credit)
                        continue;
                    if (group._credit != EGroupCredit::kPrelude)
                        throw std::logic_error("A legacy terminal has a non-resource suffix");
                    group._legacy_credit = false;
                    group._params._frame_id = kInvalidRenderingFrameId;
                }
                _wake_state->_legacy_completed = _wake_state->_legacy_requested;
                _wake_state->_legacy_retired = _wake_state->_legacy_requested;
            }
            else
            {
                if (HeadLocked() != &frame)
                    throw std::logic_error("Submission completion reordered the head frame");
                _wake_state->_successful_watermark = id;
                for (u32 index = 1u; index < _wake_state->_frame_count; ++index)
                    _wake_state->_frame_order[index - 1u] = _wake_state->_frame_order[index];
                --_wake_state->_frame_count;
            }
            ResetRecordLocked(frame, legacy);
            _wake_state->_legacy_consumer_active = false;
            _wake_state->_consumer_frame_id = kInvalidRenderingFrameId;
            ++_wake_state->_wake_epoch;
        }
        PROFILE_BLOCK_CPU(std::format("Frame_{}_CPUComplete", id));
        _wake_state->_cv.notify_all();
        _ctx->NotifyWorkerFrameComplete();
    }
    void GpuCommandWorker::DrainIngressQueue(EFrameOutcome outcome)
    {
        std::deque<CommandGroup> drained;
        std::array<Ref<FrameSubmissionCompletion>, 3u> completions;
        std::array<FrameTicket, 3u> tickets{};
        {
            std::lock_guard lock(_wake_state->_mutex);
            drained.swap(_wake_state->_ingress_queue);
            for (u32 index = 0u; index < 2u; ++index)
            {
                auto &frame = _wake_state->_frames[index];
                if (frame._reserved)
                    AddOutcomeLocked(_wake_state->_outcomes, frame._frame_id, frame._frame_id,
                                     frame._begun ? outcome : EFrameOutcome::kCanceled);
                tickets[index] = frame._ticket;
                completions[index] = std::move(frame._completion);
                ResetRecordLocked(frame);
            }
            tickets[2] = _wake_state->_legacy._ticket;
            completions[2] = std::move(_wake_state->_legacy._completion);
            ResetRecordLocked(_wake_state->_legacy, true);
            if (_wake_state->_legacy_requested > _wake_state->_legacy_retired)
                AddOutcomeLocked(_wake_state->_legacy_outcomes, _wake_state->_legacy_retired + 1u,
                                 _wake_state->_legacy_requested, outcome);
            _wake_state->_legacy_retired = _wake_state->_legacy_requested;
            _wake_state->_frame_count = 0u;
            _wake_state->_producer_index = ~u32(0);
            _wake_state->_groups = {};
            _last_acknowledged_sequence = _wake_state->_next_sequence - 1u;
            _wake_state->_uses_frame_protocol = false;
            _wake_state->_pause_requested = false;
            _wake_state->_paused = false;
            _wake_state->_is_stop = true;
            _wake_state->_consumer_frame_id = kInvalidRenderingFrameId;
            _current_queue_depth.store(0u, std::memory_order_release);
            ++_wake_state->_wake_epoch;
        }
        _wake_state->_cv.notify_all();
        drained.clear();
        for (const auto &ticket : tickets)
        {
            if (!ticket.IsValid())
                continue;
            if (auto *manager = FrameResourceManager::TryGet())
                manager->FailFrameResources(ticket);
            if (g_pRenderTexturePool != nullptr)
                g_pRenderTexturePool->FailFrameRTs(ticket);
        }
        for (auto &completion : completions)
            completion.reset();
    }
    void GpuCommandWorker::PublishFailure(std::exception_ptr failure, bool is_sync_mode)
    {
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (!_wake_state->_failure)
                _wake_state->_failure = failure;
            _wake_state->_is_stop = true;
            ++_wake_state->_wake_epoch;
        }
        _is_stop.store(true, std::memory_order_release);
        _wake_state->_cv.notify_all();
        DrainIngressQueue(EFrameOutcome::kFailed);
        _ctx->OnWorkerAbortFrame(!is_sync_mode, "GpuCommandWorker consuming failure");
    }
    void GpuCommandWorker::Drive(bool is_sync_mode, u64 through, bool limited, u64 epoch)
    {
        ConsumerGuard consumer_guard(*this);
        try
        {
            for (;;)
            {
                if (_is_stop.load(std::memory_order_acquire) || _stop_epoch.load(std::memory_order_acquire) != epoch)
                    throw std::runtime_error("Command prefix flush canceled by Stop");
                SubmissionFrame *frame = nullptr;
                bool begin = false;
                const u64 legacy_id = _ctx->GetFrameCount();
                {
                    std::lock_guard lock(_wake_state->_mutex);
                    if (limited && PrefixRetiredLocked(through))
                        return;
                    if (!is_sync_mode && _wake_state->_pause_requested)
                    {
                        through = _wake_state->_pause_sequence;
                        limited = true;
                        if (PrefixRetiredLocked(through))
                            return;
                    }
                    frame = HeadLocked();
                    if (frame == nullptr)
                    {
                        if (_wake_state->_ingress_queue.empty())
                            return;
                        if (!limited && _wake_state->_legacy_requested <= _wake_state->_legacy_retired)
                            return;
                        frame = &_wake_state->_legacy;
                        if (frame->_frame_id == kInvalidRenderingFrameId)
                        {
                            frame->_frame_id = legacy_id;
                            frame->_generation = ++_wake_state->_record_generation;
                        }
                        frame->_legacy = true;
                        frame->_begun = true;
                        frame->_sealed = true;
                        if (frame->_terminal_sequence != 0u && _wake_state->_legacy_requested == _wake_state->_legacy_retired)
                        {
                            ++_wake_state->_legacy_requested;
                            _wake_state->_legacy_wait_target = true;
                        }
                    }
                    if (limited && !_wake_state->_ingress_queue.empty() && _wake_state->_ingress_queue.front()._sequence > through)
                        return;
                    begin = !frame->_started;
                    frame->_started = frame->_consuming = true;
                    _wake_state->_legacy_consumer_active = frame->_legacy;
                    _wake_state->_consumer_frame_id = frame->_legacy ? kInvalidRenderingFrameId : frame->_frame_id;
                }
                if (begin)
                {
                    if (RenderingStates::IsSubmissionCaptureEnabled())
                        frame->_telemetry._worker_begin_ns = RenderingStates::SubmissionClockNs();
                    _ctx->OnWorkerBeginFrame(is_sync_mode, frame->_frame_id);
                }
                bool progressed;
                {
                    std::lock_guard pump_lock(_pump_mutex);
                    _consumer_frame = frame;
                    try
                    {
                        GpuResourceRegistry::ReadScope readers(GpuResourceRegistry::Get());
                        progressed = PumpFrame(*frame, is_sync_mode, limited ? through : 0u, epoch);
                    }
                    catch (...)
                    {
                        _consumer_frame = nullptr;
                        throw;
                    }
                    _consumer_frame = nullptr;
                }
                if (!progressed)
                    return;
                bool completed;
                {
                    std::lock_guard lock(_wake_state->_mutex);
                    completed = frame->_terminal_completed;
                }
                if (completed)
                {
                    // No pump lock, borrowed Registry scope, job or command owner survives into slot completion publication.
                    CompleteFrame(*frame);
                    continue;
                }
                return;
            }
        }
        catch (...)
        {
            if (_stop_epoch.load(std::memory_order_acquire) == epoch)
                PublishFailure(std::current_exception(), is_sync_mode);
            throw;
        }
    }

    bool GpuCommandWorker::PumpFrame(SubmissionFrame &frame, bool is_sync_mode, u64 through_sequence, u64 expected_stop_epoch)
    {
        const u64 stop_epoch = expected_stop_epoch == ~u64(0) ? _stop_epoch.load(std::memory_order_acquire) : expected_stop_epoch;
        const auto check_flush_stop = [&]()
        {
            if (_is_stop.load(std::memory_order_acquire) || _stop_epoch.load(std::memory_order_acquire) != stop_epoch)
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
            CreditCounts credits;
            for (const auto &group : accumulating_groups)
                AddCredits(credits, GroupCredits(*group));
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
            in_flight_batches.emplace_back(first_seq, last_seq, std::move(cmd), std::move(wait_handle), batch_cost, frame._frame_id, credits);
            UpdateAtomicMax(frame._peak_in_flight_batches, static_cast<u32>(in_flight_batches.size()));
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
            u64 submitted_fence;
            {
                SubmissionTraceScope submit_trace(frame._frame_id, ESubmissionTracePhase::kWorkerSubmit);
                submitted_fence = _ctx->ExecuteRHICommandBuffers(raw_cmds);
            }
            if (submitted_fence > previous_fence)
                NoteSubmissionDispatched();
            _last_completed_sequence = in_flight_batches[ready_count - 1u]._last_sequence;
            CreditCounts credits;
            for (size_t index = 0u; index < ready_count; ++index)
                AddCredits(credits, in_flight_batches[index]._credits);
            AcknowledgeGroups(frame, _last_completed_sequence.load(std::memory_order_acquire), credits);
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
                terminal_allowed = frame._sealed;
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
                       (frame._legacy || _wake_state->_ingress_queue.front()._params._frame_id == frame._frame_id) &&
                       (through_sequence == 0u || _wake_state->_ingress_queue.front()._sequence <= through_sequence) &&
                       (is_sync_mode || !_wake_state->_pause_requested || _wake_state->_ingress_queue.front()._sequence <= _wake_state->_pause_sequence))
                {
                    local_ingress.emplace_back(std::move(_wake_state->_ingress_queue.front()));
                    auto &pulled = local_ingress.back();
                    if (frame._legacy && !pulled._legacy_credit)
                    {
                        AddCredits(frame._groups, GroupCredits(pulled));
                        pulled._legacy_credit = true;
                    }
                    auto &group_frame = pulled._params._frame_id;
                    if (group_frame == kInvalidRenderingFrameId)
                        group_frame = frame._frame_id;
                    else if (group_frame != frame._frame_id)
                        throw std::logic_error("Recording group does not match its consuming frame");
                    if (local_ingress.back()._params._frame_submission_index == 0u)
                    {
                        if (frame._submission_count == UINT32_MAX)
                        {
                            AL_ASSERT(frame._submission_count != UINT32_MAX);
                            throw std::overflow_error("Frame command-group capture index capacity exceeded");
                        }
                        local_ingress.back()._params._frame_submission_index = static_cast<u32>(++frame._submission_count);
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
                    (!frame._legacy && _wake_state->_ingress_queue.front()._params._frame_id != frame._frame_id) ||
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
                    {
                    SubmissionTraceScope submit_trace(frame._frame_id, ESubmissionTracePhase::kWorkerSubmit);
                    _ctx->ExecuteRHICommandBuffer(cmd.get());
                }
                    if (_ctx->GetFenceValueCPU() > previous_fence)
                        NoteSubmissionDispatched();
                    _last_completed_sequence = serial_group._sequence;
                    AcknowledgeGroups(frame, serial_group._sequence, GroupCredits(serial_group));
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
                if (boundary._params._requires_owner_thread && !IsOwnerThread())
                    throw std::logic_error("An owner-only terminal escaped its Main compatibility boundary");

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
                {
                    SubmissionTraceScope submit_trace(frame._frame_id, ESubmissionTracePhase::kWorkerSubmit);
                    _ctx->ExecuteRHICommandBuffer(cmd.get());
                }
                if (_ctx->GetFenceValueCPU() > previous_fence)
                    NoteSubmissionDispatched();
                _last_completed_sequence = boundary._sequence;
                AcknowledgeGroups(frame, boundary._sequence, GroupCredits(boundary));
                _ctx->ReleaseWorkerCommandBuffer(cmd);
                made_progress = true;

                if (is_end_frame)
                {
                    PROFILE_BLOCK_CPU("EndFrame")
                    EndFrame();
                    {
                        std::lock_guard lock(_wake_state->_mutex);
                        frame._terminal_completed = true;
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
                frame._waiting_for_seal = true;
                if (is_sync_mode)
                    throw std::logic_error("An unsealed terminal cannot be executed by a synchronous prefix drain");
            }

            // 4. Wait for ingress, job completion, stop, or coalescing deadline.
            if (is_sync_mode)
            {
                if (!in_flight_batches.empty())
                {
                    PROFILE_BLOCK_CPU("GpuCommandWorker_WaitRecordJobs");
                    frame._head_of_line_wait_count.fetch_add(1u, std::memory_order_relaxed);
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
                    frame._head_of_line_wait_count.fetch_add(1u, std::memory_order_relaxed);
                std::unique_lock lock(_wake_state->_mutex);
                const auto can_wake = [&]()
                {
                    return _wake_state->_is_stop ||
                           (!local_saw_terminal && !_wake_state->_ingress_queue.empty() &&
                            (frame._legacy || _wake_state->_ingress_queue.front()._params._frame_id == frame._frame_id) &&
                            (through_sequence == 0u || _wake_state->_ingress_queue.front()._sequence <= through_sequence) &&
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

    void GpuCommandWorker::ProcessPendingShaderUpdates()
    {
        if (!IsOwnerThread())
        {
            AL_ASSERT(IsOwnerThread());
            throw std::logic_error("Shader/material publication requires the constructing thread");
        }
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
        auto &frame = *_consumer_frame;
        _ctx->OnWorkerEndFrame(IsOwnerThread());
        const i64 now_ns = SteadyNowNs();
        const i64 enqueue_ns = frame._first_enqueue_ns.load(std::memory_order_acquire);
        auto &render_stats = RenderingStates::RenderData();
        render_stats._first_record_begin_ms = ElapsedMs(enqueue_ns, frame._first_record_ns.load(std::memory_order_acquire));
        render_stats._first_submit_ms = ElapsedMs(enqueue_ns, frame._first_submit_ns.load(std::memory_order_acquire));
        render_stats._seal_ms = ElapsedMs(enqueue_ns, frame._seal_ns.load(std::memory_order_acquire));
        render_stats._end_frame_ms = ElapsedMs(enqueue_ns, now_ns);
        render_stats._submit_before_seal_count = frame._submit_before_seal_count.load(std::memory_order_relaxed);
        render_stats._peak_ingress_queue_depth = frame._peak_queue_depth.load(std::memory_order_relaxed);
        render_stats._peak_outstanding_groups = frame._peak_outstanding_groups.load(std::memory_order_relaxed);
        render_stats._peak_in_flight_batches = frame._peak_in_flight_batches.load(std::memory_order_relaxed);
        render_stats._head_of_line_wait_count = frame._head_of_line_wait_count.load(std::memory_order_relaxed);
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (RenderingStates::IsSubmissionCaptureEnabled())
            {
                frame._completed_stats = render_stats;
                frame._completed_stats._submission = frame._telemetry;
            }
        }
        RenderingStates::Reset();
#if AILU_ENABLE_FRAME_DEBUGGER
        FrameDebugger::FrameCaptureService::FinalizeFrame();
#endif
    }
    void GpuCommandWorker::RunAsync()
    {
        const u64 run_epoch = _stop_epoch.load(std::memory_order_acquire);
        const auto fail_unexpected = [&]()
        {
            bool failed;
            {
                std::lock_guard lock(_wake_state->_mutex);
                failed = _wake_state->_failure != nullptr;
            }
            if (!failed && _stop_epoch.load(std::memory_order_acquire) == run_epoch)
                PublishFailure(std::current_exception(), false);
        };
        try
        {
            for (;;)
            {
                u64 epoch;
                bool pause;
                u64 through;
                {
                    std::unique_lock lock(_wake_state->_mutex);
                    _wake_state->_cv.wait(lock, [&]()
                    {
                        if (_wake_state->_is_stop || _wake_state->_failure || _wake_state->_pause_requested)
                            return true;
                        auto *head = HeadLocked();
                        if (head != nullptr)
                        {
                            if (_defer_until_seal && !head->_sealed)
                            {
                                head->_waiting_for_seal = true;
                                return false;
                            }
                            return true;
                        }
                        return _wake_state->_legacy_requested > _wake_state->_legacy_retired;
                    });
                    if (_wake_state->_is_stop || _wake_state->_failure)
                        break;
                    epoch = _stop_epoch.load(std::memory_order_acquire);
                    pause = _wake_state->_pause_requested;
                    through = _wake_state->_pause_sequence;
                }
                // Application Exit is deliberately not a cancellation predicate: Finalize drains healthy sealed records first.
                Drive(false, through, pause, epoch);
                {
                    std::unique_lock lock(_wake_state->_mutex);
                    if (_wake_state->_is_stop || _wake_state->_failure)
                        break;
                    if (_wake_state->_pause_requested)
                    {
                        if (!PrefixRetiredLocked(_wake_state->_pause_sequence))
                            throw std::logic_error("Submission pause did not retire its exact CPU prefix");
                        _wake_state->_paused = true;
                        ++_wake_state->_wake_epoch;
                        _wake_state->_cv.notify_all();
                        _wake_state->_cv.wait(lock, [&]()
                        { return !_wake_state->_pause_requested || _wake_state->_is_stop || _wake_state->_failure; });
                        _wake_state->_paused = false;
                    }
                }
            }
        }
        catch (const std::exception &error)
        {
            fail_unexpected();
            LOG_ERROR("GpuCommandWorker stopped: {}", error.what());
        }
        catch (...)
        {
            fail_unexpected();
            LOG_ERROR("GpuCommandWorker stopped by an unknown failure");
        }
        bool failed;
        {
            std::lock_guard lock(_wake_state->_mutex);
            failed = _wake_state->_failure != nullptr;
        }
        DrainIngressQueue(failed ? EFrameOutcome::kFailed : EFrameOutcome::kCanceled);
    }
    void GpuCommandWorker::Start()
    {
        if (!IsOwnerThread() || _owner_pump_active || _pause_depth != 0u)
            throw std::logic_error("Worker Start requires the unpaused Main owner");
        if (IsRunning())
            return;
        std::exception_ptr old_failure;
        {
            std::lock_guard lock(_wake_state->_mutex);
            if (_wake_state->_consumer_busy)
                throw std::logic_error("Cannot Start while an owner consumer is active");
            std::swap(old_failure, _wake_state->_failure);
            _wake_state->_is_stop = false;
            _wake_state->_pause_requested = false;
            _wake_state->_paused = false;
            ++_wake_state->_wake_epoch;
        }
        _is_stop.store(false, std::memory_order_release);
        _async_running.store(true, std::memory_order_release);
        try
        {
            _worker_thread = AL_NEW_TAG(EMemoryTag::kJobSystem, std::thread, &GpuCommandWorker::RunAsync, this);
        }
        catch (...)
        {
            _async_running.store(false, std::memory_order_release);
            throw;
        }
    }
    void GpuCommandWorker::Stop()
    {
        if (IsOwnerThread() && _owner_pump_active)
        {
            AL_ASSERT(!_owner_pump_active);
            throw std::logic_error("Cannot Stop a command worker from inside its synchronous pump");
        }
        _stop_epoch.fetch_add(1u, std::memory_order_acq_rel);
        _is_stop.store(true, std::memory_order_release);
        {
            std::lock_guard lock(_wake_state->_mutex);
            _wake_state->_is_stop = true;
            ++_wake_state->_wake_epoch;
        }
        _wake_state->_cv.notify_all();
        _ctx->NotifyWorkerWake();
        if (IsRunning())
        {
            if (_worker_thread->joinable())
                _worker_thread->join();
            AL_DELETE(_worker_thread);
            _worker_thread = nullptr;
            _async_running.store(false, std::memory_order_release);
            LOG_INFO("Exit RenderThread");
        }
        {
            std::unique_lock lock(_wake_state->_mutex);
            _wake_state->_cv.wait(lock, [&]() { return !_wake_state->_consumer_busy; });
        }
        // Finalization also runs outside the pump mutex; consumer_busy covers it until every borrower is gone.
        {
            std::lock_guard pump_lock(_pump_mutex);
            DrainIngressQueue();
            _ctx->OnWorkerAbortFrame(false, "GpuCommandWorker::Stop");
        }
        std::exception_ptr old_failure;
        {
            std::lock_guard lock(_wake_state->_mutex);
            std::swap(old_failure, _wake_state->_failure);
            _wake_state->_frame_capacity = 1u;
        }
        _is_stop.store(false, std::memory_order_release);
    }
    void GpuCommandWorker::FlushPending()
    {
        if (!IsOwnerThread())
        {
            AL_ASSERT(IsOwnerThread());
            throw std::logic_error("Command prefix drain requires the non-reentrant Main owner");
        }
        if (_owner_pump_active)
            throw std::logic_error("Command prefix drain requires the non-reentrant Main owner");
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        if (_is_stop.load(std::memory_order_acquire))
            throw std::runtime_error("Command prefix drain cannot enter during Stop");
        if (_pause_depth != 0u)
            return;
        if (IsRunning())
        {
            Pause();
            Resume();
            if (_stop_epoch.load(std::memory_order_acquire) != epoch)
                throw std::runtime_error("Command prefix drain canceled by Stop");
            return;
        }
        OwnerPumpGuard owner_guard(_owner_pump_active);
        u64 through;
        {
            std::lock_guard lock(_wake_state->_mutex);
            through = CapturePrefixLocked();
        }
        Drive(true, through, true, epoch);
    }
    void GpuCommandWorker::RunSync()
    {
        if (!IsOwnerThread())
        {
            AL_ASSERT(IsOwnerThread());
            throw std::logic_error("Synchronous recording requires the exclusive Main consumer");
        }
        if (IsRunning() && _pause_depth == 0u)
            throw std::logic_error("Synchronous recording requires the exclusive Main consumer");
        const u64 epoch = _stop_epoch.load(std::memory_order_acquire);
        if (_is_stop.load(std::memory_order_acquire))
            throw std::runtime_error("Synchronous recording cannot enter during Stop");
        OwnerPumpGuard owner_guard(_owner_pump_active);
        u64 through;
        {
            std::lock_guard lock(_wake_state->_mutex);
            const auto *head = HeadLocked();
            if (head != nullptr && !head->_sealed)
                throw std::logic_error("RunSync cannot execute an unsealed frame terminal");
            through = CapturePrefixLocked();
        }
        Drive(true, through, true, epoch);
    }
} // namespace Ailu::Render
