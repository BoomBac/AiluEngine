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
        void BeginFrame(u64 frame_id, FrameTicket ticket = {});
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
        bool IsRunning() const { return _worker_thread != nullptr; }
        bool IsOwnerThread() const { return std::this_thread::get_id() == _owner_thread; }

    private:
        struct CommandGroup
        {
            Vector<GfxCommand *> _cmds;
            SubmitParams _params;
            u64 _sequence = 0u;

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

            RecordingBatch(u64 first_sequence, u64 last_sequence, Ref<RHICommandBuffer> command_buffer,
                           WaitHandle &&record_job, u64 estimated_cost)
                : _first_sequence(first_sequence), _last_sequence(last_sequence),
                  _command_buffer(std::move(command_buffer)), _record_job(std::move(record_job)),
                  _estimated_cost(estimated_cost) {}
        };

        struct WakeState
        {
            std::mutex _mutex;
            std::condition_variable _cv;
            std::deque<CommandGroup> _ingress_queue;
            u64 _next_sequence = 1u;
            u64 _wake_epoch = 0u;
            bool _is_stop = false;
            u64 _frame_id = 0u;
            u64 _frame_generation = 0u;
            u64 _completed_generation = 0u;
            u64 _terminal_sequence = 0u;
            FrameTicket _frame_ticket;
            Ref<FrameSubmissionCompletion> _frame_completion;
            u64 _pause_sequence = 0u;
            u32 _outstanding_groups = 0u;
            bool _frame_active = false;
            bool _explicit_frame = false;
            bool _uses_frame_protocol = false;
            bool _sealed = false;
            bool _terminal_completed = false;
            bool _terminal_requires_owner = false;
            bool _waiting_for_seal = false;
            bool _pause_requested = false;
            bool _paused = false;
            std::exception_ptr _failure;
        };

        void RecordCommandGroup(CommandGroup &group, Ref<RHICommandBuffer> &cmd);
        u64 EstimateRecordCost(const CommandGroup &group) const;
        bool HasResourceUpload(const CommandGroup &group) const;
        bool HasCustomCommand(const CommandGroup &group) const;
        bool IsBoundaryGroup(const CommandGroup &group) const;
        bool PumpFrame(bool is_sync_mode, u64 through_sequence = 0u, u64 expected_stop_epoch = ~u64(0));
        void RunAsync();
        void EndFrame();
        void DrainIngressQueue();
        void NoteFirstRecordBegin();
        void NoteSubmissionDispatched();
        void ResetFrameTelemetryAnchors(bool preserve_pending_enqueue);
        void CompleteFrame();
        void AcknowledgeGroups(u64 through_sequence);

    private:
        std::deque<Ref<Object>> _pending_update_shaders;
        Ref<WakeState> _wake_state;
        std::thread *_worker_thread = nullptr;
        GraphicsContext *_ctx = nullptr;
        std::mutex _pump_mutex;
        std::thread::id _owner_thread = std::this_thread::get_id();
        bool _owner_pump_active = false;
        bool _defer_until_seal = false; // Temporary paired-diagnostic control; never hot-switched.
        std::atomic<u64> _stop_epoch{0u};
        u64 _last_completed_sequence = 0u;
        u64 _last_acknowledged_sequence = 0u;
        u32 _pause_depth = 0u;
        u64 _frame_submission_count = 0u;
        std::atomic<bool> _is_stop{false};
        std::atomic<i64> _frame_first_enqueue_ns{0};
        std::atomic<i64> _frame_first_record_ns{0};
        std::atomic<i64> _frame_first_submit_ns{0};
        std::atomic<i64> _frame_seal_ns{0};
        std::atomic<u32> _current_queue_depth{0u};
        std::atomic<u32> _peak_ingress_queue_depth{0u};
        std::atomic<u32> _peak_outstanding_groups{0u};
        std::atomic<u32> _peak_in_flight_batches{0u};
        std::atomic<u32> _submit_before_seal_count{0u};
        std::atomic<u32> _head_of_line_wait_count{0u};
    };
} // namespace Ailu::Render

#endif // __AILU_GPU_COMMAND_WORKER_H__
