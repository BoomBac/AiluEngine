#pragma once
#ifndef __AILU_GPU_COMMAND_WORKER_H__
#define __AILU_GPU_COMMAND_WORKER_H__

#include "Framework/Common/Container.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/CoreMinimal.h"
#include "Framework/Core/String.h"
#include "Render/RenderingStates.h"
#include "Render/Texture.h"
#include "Render/RenderFrameCompletion.h"

#if AILU_ENABLE_FRAME_DEBUGGER
#include "Render/FrameDebugger/FrameCaptureTypes.h"
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>

namespace Ailu
{
    class Object;
}

namespace Ailu::Render
{
    class GraphicsContext;
    class FrameAllocator;
    class RHICommandBuffer;
    struct GfxCommand;

    /// @brief Opaque RAII payload owned by SubmitParams for backend-specific per-group tokens (e.g. descriptor recording leases).
    struct AILU_API IBackendSubmissionPayload
    {
        virtual ~IBackendSubmissionPayload() = default;
    };

    struct AILU_API SubmitParams
    {
        String _name;
        bool _is_end_frame = false;
        bool _is_render_graph_pass = false;
        u32 _frame_submission_index = 0u;
        u64 _frame_id = kInvalidRenderingFrameId;
        FrameTicket _frame_ticket;
        bool _is_explicit_frame = false;
        Ref<FrameSubmissionCompletion> _frame_completion;
        Ref<FrameAllocator> _snapshot_allocator;
        Scope<IBackendSubmissionPayload> _backend_payload;
        Vector<RTHandle> _released_temp_rts;
        Vector<Ref<GpuResource>> _resource_owners;
        CommandRenderingStatesData _rendering_states_data;
#if AILU_ENABLE_FRAME_DEBUGGER
        FrameDebugger::CapturePassMetadata _capture_pass_metadata;
#endif
        bool _requires_owner_thread = false;
    };

    struct SubmissionFrameSnapshot
    {
        u64 _frame_id = kInvalidRenderingFrameId;
        bool _begun = false;
        bool _sealed = false;
        bool _consuming = false;
        u32 _ordinary_groups = 0u;
        u32 _prelude_groups = 0u;
        u64 _terminal_sequence = 0u;
    };

    struct SubmissionProtocolSnapshot
    {
        u32 _frame_capacity = 1u;
        u32 _reserved_frames = 0u;
        u32 _admitted_frames = 0u;
        u32 _ordinary_groups = 0u;
        u32 _prelude_groups = 0u;
        u32 _terminal_groups = 0u;
        u32 _waiting_frame_credit = 0u;
        u32 _waiting_group_credit = 0u;
        bool _pause_requested = false;
        bool _paused = false;
        u64 _next_sequence = 1u;
        u64 _last_completed_sequence = 0u;
        u64 _last_acknowledged_sequence = 0u;
        u64 _producer_frame_id = kInvalidRenderingFrameId;
        u64 _consumer_frame_id = kInvalidRenderingFrameId;
        u64 _last_admitted_frame_id = kInvalidRenderingFrameId;
        std::array<SubmissionFrameSnapshot, 2u> _frames{};
    };

    class AILU_API GpuCommandWorker
    {
    public:
        static constexpr u32 kTargetBatchCost = 1024u;
        static constexpr u32 kMaxGroupsPerBatch = 8u;
        static constexpr u32 kMaxRecordingBatches = 6u;
        static constexpr std::chrono::microseconds kCoalescingDeadline{200};

        explicit GpuCommandWorker(GraphicsContext *context);
        ~GpuCommandWorker();

        GpuCommandWorker(const GpuCommandWorker &) = delete;
        GpuCommandWorker &operator=(const GpuCommandWorker &) = delete;

        u64 Push(Vector<GfxCommand *> &&cmds, SubmitParams &&params);
        void SetFrameCapacity(u32 capacity);
        u32 FrameCapacity() const;
        bool IsDeferredUntilSeal() const { return _defer_until_seal; }
        void ReserveFrame(u64 frame_id);
        void CancelFrameReservation(u64 frame_id) noexcept;
        void SealFrame(u64 frame_id);
        void WaitForFrame(u64 frame_id);
        void DrainFrames();
        bool HasProducingFrame() const;
        bool HasOutstandingFrames() const;
        bool IsFrameAdmitted(u64 frame_id) const;
        bool IsFrameSealed(u64 frame_id) const;
        void NotifyLegacyFrame();
        SubmissionProtocolSnapshot CaptureProtocolSnapshot() const;
        void BeginFrame(u64 frame_id, FrameTicket ticket = {}, SubmissionFrameTelemetry frontend = {});
        void SealFrame();
        void WaitForFrame();
        bool IsFrameOpen() const;
        bool IsWaitingForSeal() const;
        bool IsFrameSealed() const;
        bool HasExplicitFrame() const;
        bool HasFrameProtocol() const;
        void Pause();
        void Resume() noexcept;
        // Main owner only: drain the admitted prefix without sealing/completing the frame or waiting for GPU idle.
        void FlushPending();
        void RunSync();
        void Start();
        void Stop();
        void SubmitUpdateShader(Object *obj);
        bool HasPendingShaderUpdates() const;
        void ProcessPendingShaderUpdates();
        bool IsRunning() const { return _async_running.load(std::memory_order_acquire); }
        bool IsOwnerThread() const { return std::this_thread::get_id() == _owner_thread; }

    private:
        enum class EGroupCredit : u8 { kOrdinary, kPrelude, kTerminal };
        enum class EFrameOutcome : u8 { kSkipped, kCanceled, kFailed };
        struct OutcomeRange
        {
            u64 _first = 0u;
            u64 _last = 0u;
            EFrameOutcome _outcome = EFrameOutcome::kSkipped;
        };
        struct CreditCounts
        {
            u32 _ordinary = 0u;
            u32 _prelude = 0u;
            u32 _terminal = 0u;
        };
        struct SubmissionFrame
        {
            u64 _frame_id = kInvalidRenderingFrameId;
            u64 _generation = 0u;
            u64 _first_sequence = 0u;
            u64 _terminal_sequence = 0u;
            FrameTicket _ticket;
            SubmissionFrameTelemetry _telemetry;
            RenderingStatesData _completed_stats;
            Ref<FrameSubmissionCompletion> _completion;
            CreditCounts _groups;
            u32 _submission_count = 0u;
            bool _reserved = false;
            bool _begun = false;
            bool _sealed = false;
            bool _started = false;
            bool _consuming = false;
            bool _terminal_completed = false;
            bool _terminal_requires_owner = false;
            bool _waiting_for_seal = false;
            bool _legacy = false;
            std::atomic<i64> _first_enqueue_ns{0};
            std::atomic<i64> _first_record_ns{0};
            std::atomic<i64> _first_submit_ns{0};
            std::atomic<i64> _seal_ns{0};
            std::atomic<u32> _peak_queue_depth{0u};
            std::atomic<u32> _peak_outstanding_groups{0u};
            std::atomic<u32> _peak_in_flight_batches{0u};
            std::atomic<u32> _submit_before_seal_count{0u};
            std::atomic<u32> _head_of_line_wait_count{0u};
        };
        struct CommandGroup
        {
            Vector<GfxCommand *> _cmds;
            SubmitParams _params;
            u64 _sequence = 0u;
            i64 _enqueue_ns = 0;
            EGroupCredit _credit = EGroupCredit::kOrdinary;
            bool _legacy_credit = false;
            CommandGroup() = default;
            CommandGroup(Vector<GfxCommand *> &&cmds, SubmitParams &&params, u64 sequence)
                : _cmds(std::move(cmds)), _params(std::move(params)), _sequence(sequence) {}
            ~CommandGroup();
            CommandGroup(const CommandGroup &) = delete;
            CommandGroup &operator=(const CommandGroup &) = delete;
            CommandGroup(CommandGroup &&other) noexcept;
            CommandGroup &operator=(CommandGroup &&other) noexcept;
            void ReleaseOwnedResources();
        };
        struct RecordingBatch
        {
            u64 _first_sequence = 0u;
            u64 _last_sequence = 0u;
            Ref<RHICommandBuffer> _command_buffer;
            WaitHandle _record_job;
            u64 _estimated_cost = 0u;
            bool _job_consumed = false;
            u64 _frame_id = kInvalidRenderingFrameId;
            CreditCounts _credits;
            RecordingBatch(u64 first, u64 last, Ref<RHICommandBuffer> command_buffer, WaitHandle &&job, u64 cost,
                           u64 frame_id, CreditCounts credits)
                : _first_sequence(first), _last_sequence(last), _command_buffer(std::move(command_buffer)),
                  _record_job(std::move(job)), _estimated_cost(cost), _frame_id(frame_id), _credits(credits) {}
        };
        struct WakeState
        {
            std::mutex _mutex;
            std::condition_variable _cv;
            std::deque<CommandGroup> _ingress_queue;
            std::array<SubmissionFrame, 2u> _frames;
            SubmissionFrame _legacy;
            std::array<u32, 2u> _frame_order{};
            u32 _frame_count = 0u;
            u32 _frame_capacity = 1u;
            u32 _producer_index = ~u32(0);
            u32 _waiting_frame_credit = 0u;
            u32 _waiting_group_credit = 0u;
            CreditCounts _groups;
            u64 _next_sequence = 1u;
            u64 _wake_epoch = 0u;
            u64 _record_generation = 0u;
            u64 _first_accepted_id = kInvalidRenderingFrameId;
            u64 _last_accepted_id = kInvalidRenderingFrameId;
            u64 _last_admitted_id = kInvalidRenderingFrameId;
            u64 _successful_watermark = kInvalidRenderingFrameId;
            Vector<OutcomeRange> _outcomes;
            Vector<OutcomeRange> _legacy_outcomes;
            u64 _legacy_requested = 0u;
            u64 _legacy_completed = 0u;
            u64 _legacy_retired = 0u;
            u64 _pause_sequence = 0u;
            u64 _consumer_frame_id = kInvalidRenderingFrameId;
            bool _uses_frame_protocol = false;
            bool _legacy_wait_target = false;
            bool _is_stop = false;
            bool _pause_requested = false;
            bool _paused = false;
            bool _consumer_busy = false;
            bool _legacy_consumer_active = false;
            std::exception_ptr _failure;
        };
        class ConsumerGuard
        {
        public:
            explicit ConsumerGuard(GpuCommandWorker &worker);
            ~ConsumerGuard();
        private:
            GpuCommandWorker &_worker;
        };
        SubmissionFrame *FindFrameLocked(u64 frame_id) const;
        SubmissionFrame *ProducerLocked() const;
        SubmissionFrame *HeadLocked() const;
        void ResetRecordLocked(SubmissionFrame &frame, bool legacy = false);
        void AddOutcomeLocked(Vector<OutcomeRange> &ranges, u64 first, u64 last, EFrameOutcome outcome);
        const OutcomeRange *FindOutcomeLocked(const Vector<OutcomeRange> &ranges, u64 id) const;
        bool PrefixRetiredLocked(u64 through) const;
        u64 CapturePrefixLocked(bool allow_future_suffix = false) const;
        void PauseThrough(u64 through);
        void Drive(bool is_sync_mode, u64 through_sequence, bool limited, u64 stop_epoch);
        bool PumpFrame(SubmissionFrame &frame, bool is_sync_mode, u64 through_sequence = 0u, u64 expected_stop_epoch = ~u64(0));
        void CompleteFrame(SubmissionFrame &frame);
        void EndFrame();
        void RunAsync();
        void DrainIngressQueue(EFrameOutcome outcome = EFrameOutcome::kCanceled);
        void PublishFailure(std::exception_ptr failure, bool is_sync_mode);
        void AcknowledgeGroups(SubmissionFrame &frame, u64 through_sequence, CreditCounts credits);
        static CreditCounts GroupCredits(const CommandGroup &group);
        static void AddCredits(CreditCounts &total, CreditCounts value);
        void RecordCommandGroup(CommandGroup &group, Ref<RHICommandBuffer> &cmd);
        u64 EstimateRecordCost(const CommandGroup &group) const;
        bool HasResourceUpload(const CommandGroup &group) const;
        bool HasCustomCommand(const CommandGroup &group) const;
        bool IsBoundaryGroup(const CommandGroup &group) const;
        void NoteFirstRecordBegin();
        void NoteSubmissionDispatched();
        void ResetFrameTelemetryAnchors(SubmissionFrame &frame, bool preserve_pending_enqueue);

    private:
        std::deque<Ref<Object>> _pending_update_shaders;
        Ref<WakeState> _wake_state;
        std::thread *_worker_thread = nullptr; // Lifecycle owner joins/deletes; cross-thread queries use _async_running.
        std::atomic<bool> _async_running{false};
        GraphicsContext *_ctx = nullptr;
        std::mutex _pump_mutex;
        std::thread::id _owner_thread = std::this_thread::get_id();
        SubmissionFrame *_consumer_frame = nullptr; // Only while the exclusive consumer is inside its pump/job scope.
        bool _owner_pump_active = false;
        bool _defer_until_seal = false;
        std::atomic<u64> _stop_epoch{0u};
        std::atomic<u64> _last_completed_sequence{0u};
        u64 _last_acknowledged_sequence = 0u; // Protocol mutex.
        u32 _pause_depth = 0u;
        std::atomic<bool> _is_stop{false};
        std::atomic<u32> _current_queue_depth{0u};
    };
} // namespace Ailu::Render

#endif // __AILU_GPU_COMMAND_WORKER_H__
