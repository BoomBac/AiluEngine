#pragma once
#include "Framework/Core/CoreMinimal.h"
#include <algorithm>
#include <atomic>
#include "Framework/Core/Containers/Vector.h"
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace Ailu::Render
{
    inline constexpr u64 kInvalidRenderingFrameId = ~u64(0);

    struct SubmissionFrameTelemetry
    {
        u64 _logic_frame_id = kInvalidRenderingFrameId;
        i64 _logic_begin_ns = 0, _frontend_begin_ns = 0, _frontend_end_ns = 0, _worker_begin_ns = 0;
        i64 _cpu_complete_ns = 0, _terminal_return_ns = 0;
        u64 _frame_credit_wait_ns = 0u, _slot_cpu_wait_ns = 0u, _slot_gpu_wait_ns = 0u, _group_credit_wait_ns = 0u;
        u32 _slot_index = ~u32(0);
        u64 _slot_epoch = 0u, _final_fence = 0u;
        u32 _requested_capacity = 1u, _effective_capacity = 1u, _peak_cpu_occupied = 0u, _compatibility_reason = 0u;
        u64 _special_drain_count = 0u, _special_drain_ns = 0u;
        u32 _terminal_kind = 0u; // 0 unknown, 1 Present, 2 offscreen EndFrame.
        bool _explicit_frame = false;
    };

    enum class ESubmissionTracePhase : u32
    {
        kFrontendSetup, kPrepareViews, kGraph, kViews, kUI, kWorkerRecord, kWorkerSubmit, kTerminal,
        kFrameCreditWait, kSlotCpuWait, kSlotGpuWait, kGroupCreditWait, kSpecialDrain
    };

    struct SubmissionTraceEvent
    {
        u64 _frame_id = kInvalidRenderingFrameId, _target_frame_id = kInvalidRenderingFrameId, _fence = 0u;
        i64 _begin_ns = 0, _end_ns = 0;
        u32 _thread_id = 0u; // Zero at RecordSubmissionTrace means use the calling OS thread ID.
        ESubmissionTracePhase _phase = ESubmissionTracePhase::kFrontendSetup;
        u32 _reason = 0u;
    };

    struct SubmissionGpuSample
    {
        u64 _frame_id = kInvalidRenderingFrameId;
        u32 _slot_index = ~u32(0);
        u64 _slot_epoch = 0u;
        u32 _query_pair = 0u;
        u64 _frequency = 0u, _begin_tick = 0u, _end_tick = 0u, _fence = 0u, _completed_fence = 0u;
        u32 _external_wait_count = 0u;
        bool _valid = false;
        u32 _reason = 0u;
    };

    struct SubmissionCaptureStatus
    {
        bool _enabled = false;
        u64 _frame_overflow = 0u, _event_overflow = 0u, _gpu_overflow = 0u;
    };
    struct RenderingStatesData
    {
        // Counters — accumulated per frame by render thread
        u32 VertexNum       = 0u;
        u32 TriangleNum     = 0u;
        u32 DrawCall        = 0u;
        u32 DispatchCall    = 0u;
        u32 GfxPsoBindCount = 0u;
        u32 GfxResBindCount = 0u;
        u32 GfxPsoDirtyCount = 0u;
        u64 DrawCommandCount = 0u;
        u64 PsoLookupCount = 0u;
        u64 PsoCacheHitCount = 0u;
        u64 PsoCacheMissCount = 0u;
        u64 PsoDrawSkippedCount = 0u;
        u64 VbBindCacheHitCount = 0u;
        u64 VbBindCacheMissCount = 0u;
        u64 MaterialCaptureCount = 0u;
        u64 SceneDrawCount = 0u;
        u64 SceneDrawAdjacentStateMatchCount = 0u;
        u64 DrawSortItemCount = 0u;
        u64 DrawSortCompareCount = 0u;
        u64 DrawBatchCompareCount = 0u;
        u64 DrawStateBucketCount = 0u;
        u64 DrawBatchCount = 0u;
        u64 DrawInstancedBatchCount = 0u;
        u64 DrawInstancedPrimitiveCount = 0u;
        u64 DrawNonContiguousBatchCount = 0u;
        u64 MaterialSubmissionCacheHitCount = 0u;
        u64 MaterialSubmissionCacheMissCount = 0u;
        u64 PipelineInternCount = 0u;
        u64 MaterialInternCount = 0u;
        u64 MaterialBindingResolveCount = 0u;
        u64 MaterialBindingGlobalUpdateCount = 0u;
        u64 MaterialBindingCacheHitCount = 0u;
        u64 PipelineResourceSubmitCount = 0u;
        u64 PipelineResourceOverrideCount = 0u;
        u64 ActualRootSlotBindCount = 0u;
        u64 SkippedRootSlotBindCount = 0u;
        u64 MaterialCBufferUploadCount = 0u;
        u64 MaterialCBufferUploadBytes = 0u;
        u64 MaterialCBufferCacheHitCount = 0u;
        u64 MaterialSamplerIndexResolveCount = 0u;
        u64 MaterialSamplerIndexCacheHitCount = 0u;
        u64 ResourceMarkRequestCount = 0u;
        u64 UniqueResourceMarkCount = 0u;
        u64 DescriptorCacheLookupCount = 0u;
        u64 DescriptorCacheHitCount = 0u;
        u64 DescriptorCacheMissCount = 0u;
        u64 DescriptorCopyCount = 0u;
        u64 DescriptorAllocationCount = 0u;
        u32 CommandGroupCount = 0u;
        u32 CommandListCount = 0u;
        u32 CommandSubmitCount = 0u;
        u32 CommandFenceSignalCount = 0u;
        u32 LastCommandSubmissionIndex = 0u;
        f32 CommandRecordingTimeMs = 0.0f;
        f32 CommandSubmissionTimeMs = 0.0f;
        // Batch wall times sum across parallel jobs; maxima describe individual batches in this frame.
        u32 _record_batch_count = 0u;
        f32 _record_batch_time_ms = 0.0f;
        f32 _record_batch_max_ms = 0.0f;
        f32 _record_batch_queue_ms = 0.0f;
        f32 _record_batch_queue_max_ms = 0.0f;
        // Non-help wait time includes queue search, yield and OS scheduling, not just CPU spin.
        u32 _record_join_count = 0u;
        f32 _record_wait_ms = 0.0f;
        f32 _record_wait_help_ms = 0.0f;
        u64 _record_wait_help_job_count = 0u;
        u64 _record_wait_yield_count = 0u;
        // CPU 命令录制（RenderGraph pass 循环）的累计耗时与图执行次数，用于热路径优化验收。
        f32 CpuRenderRecordingTimeMs = 0.0f;
        u32 CpuRenderRecordingFrameCount = 0u;
        // Streaming submission timeline & queue/batch watermarks (populated per frame by GpuCommandWorker)
        f32 _first_record_begin_ms = 0.0f;
        f32 _first_submit_ms = 0.0f;
        f32 _seal_ms = 0.0f;
        f32 _end_frame_ms = 0.0f;
        u32 _submit_before_seal_count = 0u;
        u32 _peak_ingress_queue_depth = 0u;
        u32 _peak_outstanding_groups = 0u;
        u32 _peak_in_flight_batches = 0u;
        u32 _head_of_line_wait_count = 0u;
        u64 _frame_id = kInvalidRenderingFrameId;
        SubmissionFrameTelemetry _submission;
        u32 _flag = 0u;

        // Properties — set periodically by render thread
        f32 GpuLatency      = 0.0f;
        f32 FrameTime       = 0.0f;
        f32 FrameRate       = 0.0f;
    };

    struct CommandRenderingStatesData
    {
        u32 VertexNum       = 0u;
        u32 TriangleNum     = 0u;
        u32 DrawCall        = 0u;
        u32 DispatchCall    = 0u;
        u32 GfxPsoBindCount = 0u;
        u32 GfxResBindCount = 0u;
        u32 GfxPsoDirtyCount = 0u;
        u64 DrawCommandCount = 0u;
        u64 PsoLookupCount = 0u;
        u64 PsoCacheHitCount = 0u;
        u64 PsoCacheMissCount = 0u;
        u64 PsoDrawSkippedCount = 0u;
        u64 VbBindCacheHitCount = 0u;
        u64 VbBindCacheMissCount = 0u;
        u64 MaterialCaptureCount = 0u;
        u64 SceneDrawCount = 0u;
        u64 SceneDrawAdjacentStateMatchCount = 0u;
        u64 DrawSortItemCount = 0u;
        u64 DrawSortCompareCount = 0u;
        u64 DrawBatchCompareCount = 0u;
        u64 DrawStateBucketCount = 0u;
        u64 DrawBatchCount = 0u;
        u64 DrawInstancedBatchCount = 0u;
        u64 DrawInstancedPrimitiveCount = 0u;
        u64 DrawNonContiguousBatchCount = 0u;
        u64 MaterialSubmissionCacheHitCount = 0u;
        u64 MaterialSubmissionCacheMissCount = 0u;
        u64 PipelineInternCount = 0u;
        u64 MaterialInternCount = 0u;
        u64 MaterialBindingResolveCount = 0u;
        u64 MaterialBindingGlobalUpdateCount = 0u;
        u64 MaterialBindingCacheHitCount = 0u;
        u64 PipelineResourceSubmitCount = 0u;
        u64 PipelineResourceOverrideCount = 0u;
        u64 ActualRootSlotBindCount = 0u;
        u64 SkippedRootSlotBindCount = 0u;
        u64 MaterialCBufferUploadCount = 0u;
        u64 MaterialCBufferUploadBytes = 0u;
        u64 MaterialCBufferCacheHitCount = 0u;
        u64 MaterialSamplerIndexResolveCount = 0u;
        u64 MaterialSamplerIndexCacheHitCount = 0u;
        u64 ResourceMarkRequestCount = 0u;
        u64 UniqueResourceMarkCount = 0u;
        u64 DescriptorCacheLookupCount = 0u;
        u64 DescriptorCacheHitCount = 0u;
        u64 DescriptorCacheMissCount = 0u;
        u64 DescriptorCopyCount = 0u;
        u64 DescriptorAllocationCount = 0u;
        u32 CommandGroupCount = 0u;
        u32 CommandListCount = 0u;
        u32 CommandSubmitCount = 0u;
        u32 CommandFenceSignalCount = 0u;
        u32 LastCommandSubmissionIndex = 0u;
        f32 CommandRecordingTimeMs = 0.0f;
        f32 CommandSubmissionTimeMs = 0.0f;
        u32 _record_batch_count = 0u;
        f32 _record_batch_time_ms = 0.0f;
        f32 _record_batch_max_ms = 0.0f;
        f32 _record_batch_queue_ms = 0.0f;
        f32 _record_batch_queue_max_ms = 0.0f;
        // CPU 命令录制（RenderGraph pass 循环）的累计耗时与图执行次数，用于热路径优化验收。
        f32 CpuRenderRecordingTimeMs = 0.0f;
        u32 CpuRenderRecordingFrameCount = 0u;
        // Only frontend-owned payloads carry this tag; ordinary recording-local counters remain untagged.
        u64 _frontend_frame_id = kInvalidRenderingFrameId;
        u32 _flag = 0u;

        void Reset()
        {
            memset(this, 0, offsetof(CommandRenderingStatesData, _flag));
            _frontend_frame_id = kInvalidRenderingFrameId;
        }

        void Accumulate(const CommandRenderingStatesData &other)
        {
            if (other._frontend_frame_id != kInvalidRenderingFrameId)
            {
                if (_frontend_frame_id != kInvalidRenderingFrameId && _frontend_frame_id != other._frontend_frame_id)
                    throw std::logic_error("Cannot combine frontend rendering statistics from different frames");
                _frontend_frame_id = other._frontend_frame_id;
            }
            VertexNum += other.VertexNum;
            TriangleNum += other.TriangleNum;
            DrawCall += other.DrawCall;
            DispatchCall += other.DispatchCall;
            GfxPsoBindCount += other.GfxPsoBindCount;
            GfxResBindCount += other.GfxResBindCount;
            GfxPsoDirtyCount += other.GfxPsoDirtyCount;
            DrawCommandCount += other.DrawCommandCount;
            PsoLookupCount += other.PsoLookupCount;
            PsoCacheHitCount += other.PsoCacheHitCount;
            PsoCacheMissCount += other.PsoCacheMissCount;
            PsoDrawSkippedCount += other.PsoDrawSkippedCount;
            VbBindCacheHitCount += other.VbBindCacheHitCount;
            VbBindCacheMissCount += other.VbBindCacheMissCount;
            MaterialCaptureCount += other.MaterialCaptureCount;
            SceneDrawCount += other.SceneDrawCount;
            SceneDrawAdjacentStateMatchCount += other.SceneDrawAdjacentStateMatchCount;
            DrawSortItemCount += other.DrawSortItemCount;
            DrawSortCompareCount += other.DrawSortCompareCount;
            DrawBatchCompareCount += other.DrawBatchCompareCount;
            DrawStateBucketCount += other.DrawStateBucketCount;
            DrawBatchCount += other.DrawBatchCount;
            DrawInstancedBatchCount += other.DrawInstancedBatchCount;
            DrawInstancedPrimitiveCount += other.DrawInstancedPrimitiveCount;
            DrawNonContiguousBatchCount += other.DrawNonContiguousBatchCount;
            MaterialSubmissionCacheHitCount += other.MaterialSubmissionCacheHitCount;
            MaterialSubmissionCacheMissCount += other.MaterialSubmissionCacheMissCount;
            PipelineInternCount += other.PipelineInternCount;
            MaterialInternCount += other.MaterialInternCount;
            MaterialBindingResolveCount += other.MaterialBindingResolveCount;
            MaterialBindingGlobalUpdateCount += other.MaterialBindingGlobalUpdateCount;
            MaterialBindingCacheHitCount += other.MaterialBindingCacheHitCount;
            PipelineResourceSubmitCount += other.PipelineResourceSubmitCount;
            PipelineResourceOverrideCount += other.PipelineResourceOverrideCount;
            ActualRootSlotBindCount += other.ActualRootSlotBindCount;
            SkippedRootSlotBindCount += other.SkippedRootSlotBindCount;
            MaterialCBufferUploadCount += other.MaterialCBufferUploadCount;
            MaterialCBufferUploadBytes += other.MaterialCBufferUploadBytes;
            MaterialCBufferCacheHitCount += other.MaterialCBufferCacheHitCount;
            MaterialSamplerIndexResolveCount += other.MaterialSamplerIndexResolveCount;
            MaterialSamplerIndexCacheHitCount += other.MaterialSamplerIndexCacheHitCount;
            ResourceMarkRequestCount += other.ResourceMarkRequestCount;
            UniqueResourceMarkCount += other.UniqueResourceMarkCount;
            DescriptorCacheLookupCount += other.DescriptorCacheLookupCount;
            DescriptorCacheHitCount += other.DescriptorCacheHitCount;
            DescriptorCacheMissCount += other.DescriptorCacheMissCount;
            DescriptorCopyCount += other.DescriptorCopyCount;
            DescriptorAllocationCount += other.DescriptorAllocationCount;
            CommandGroupCount += other.CommandGroupCount;
            CommandListCount += other.CommandListCount;
            CommandSubmitCount += other.CommandSubmitCount;
            CommandFenceSignalCount += other.CommandFenceSignalCount;
            LastCommandSubmissionIndex = other.LastCommandSubmissionIndex > LastCommandSubmissionIndex
                ? other.LastCommandSubmissionIndex : LastCommandSubmissionIndex;
            CommandRecordingTimeMs += other.CommandRecordingTimeMs;
            CommandSubmissionTimeMs += other.CommandSubmissionTimeMs;
            _record_batch_count += other._record_batch_count;
            _record_batch_time_ms += other._record_batch_time_ms;
            _record_batch_max_ms = std::max(_record_batch_max_ms, other._record_batch_max_ms);
            _record_batch_queue_ms += other._record_batch_queue_ms;
            _record_batch_queue_max_ms = std::max(_record_batch_queue_max_ms, other._record_batch_queue_max_ms);
            CpuRenderRecordingTimeMs += other.CpuRenderRecordingTimeMs;
            CpuRenderRecordingFrameCount += other.CpuRenderRecordingFrameCount;
        }

        void MergeTo(RenderingStatesData &data) const
        {
            if (_frontend_frame_id != kInvalidRenderingFrameId && _frontend_frame_id != data._frame_id)
                throw std::logic_error("Frontend rendering statistics do not belong to the recording frame");
            data.VertexNum += VertexNum;
            data.TriangleNum += TriangleNum;
            data.DrawCall += DrawCall;
            data.DispatchCall += DispatchCall;
            data.GfxPsoBindCount += GfxPsoBindCount;
            data.GfxResBindCount += GfxResBindCount;
            data.GfxPsoDirtyCount += GfxPsoDirtyCount;
            data.DrawCommandCount += DrawCommandCount;
            data.PsoLookupCount += PsoLookupCount;
            data.PsoCacheHitCount += PsoCacheHitCount;
            data.PsoCacheMissCount += PsoCacheMissCount;
            data.PsoDrawSkippedCount += PsoDrawSkippedCount;
            data.VbBindCacheHitCount += VbBindCacheHitCount;
            data.VbBindCacheMissCount += VbBindCacheMissCount;
            data.MaterialCaptureCount += MaterialCaptureCount;
            data.SceneDrawCount += SceneDrawCount;
            data.SceneDrawAdjacentStateMatchCount += SceneDrawAdjacentStateMatchCount;
            data.DrawSortItemCount += DrawSortItemCount;
            data.DrawSortCompareCount += DrawSortCompareCount;
            data.DrawBatchCompareCount += DrawBatchCompareCount;
            data.DrawStateBucketCount += DrawStateBucketCount;
            data.DrawBatchCount += DrawBatchCount;
            data.DrawInstancedBatchCount += DrawInstancedBatchCount;
            data.DrawInstancedPrimitiveCount += DrawInstancedPrimitiveCount;
            data.DrawNonContiguousBatchCount += DrawNonContiguousBatchCount;
            data.MaterialSubmissionCacheHitCount += MaterialSubmissionCacheHitCount;
            data.MaterialSubmissionCacheMissCount += MaterialSubmissionCacheMissCount;
            data.PipelineInternCount += PipelineInternCount;
            data.MaterialInternCount += MaterialInternCount;
            data.MaterialBindingResolveCount += MaterialBindingResolveCount;
            data.MaterialBindingGlobalUpdateCount += MaterialBindingGlobalUpdateCount;
            data.MaterialBindingCacheHitCount += MaterialBindingCacheHitCount;
            data.PipelineResourceSubmitCount += PipelineResourceSubmitCount;
            data.PipelineResourceOverrideCount += PipelineResourceOverrideCount;
            data.ActualRootSlotBindCount += ActualRootSlotBindCount;
            data.SkippedRootSlotBindCount += SkippedRootSlotBindCount;
            data.MaterialCBufferUploadCount += MaterialCBufferUploadCount;
            data.MaterialCBufferUploadBytes += MaterialCBufferUploadBytes;
            data.MaterialCBufferCacheHitCount += MaterialCBufferCacheHitCount;
            data.MaterialSamplerIndexResolveCount += MaterialSamplerIndexResolveCount;
            data.MaterialSamplerIndexCacheHitCount += MaterialSamplerIndexCacheHitCount;
            data.ResourceMarkRequestCount += ResourceMarkRequestCount;
            data.UniqueResourceMarkCount += UniqueResourceMarkCount;
            data.DescriptorCacheLookupCount += DescriptorCacheLookupCount;
            data.DescriptorCacheHitCount += DescriptorCacheHitCount;
            data.DescriptorCacheMissCount += DescriptorCacheMissCount;
            data.DescriptorCopyCount += DescriptorCopyCount;
            data.DescriptorAllocationCount += DescriptorAllocationCount;
            data.CommandGroupCount += CommandGroupCount;
            data.CommandListCount += CommandListCount;
            data.CommandSubmitCount += CommandSubmitCount;
            data.CommandFenceSignalCount += CommandFenceSignalCount;
            data.LastCommandSubmissionIndex = LastCommandSubmissionIndex > data.LastCommandSubmissionIndex
                ? LastCommandSubmissionIndex : data.LastCommandSubmissionIndex;
            data.CommandRecordingTimeMs += CommandRecordingTimeMs;
            data.CommandSubmissionTimeMs += CommandSubmissionTimeMs;
            data._record_batch_count += _record_batch_count;
            data._record_batch_time_ms += _record_batch_time_ms;
            data._record_batch_max_ms = std::max(data._record_batch_max_ms, _record_batch_max_ms);
            data._record_batch_queue_ms += _record_batch_queue_ms;
            data._record_batch_queue_max_ms = std::max(data._record_batch_queue_max_ms, _record_batch_queue_max_ms);
            data.CpuRenderRecordingTimeMs += CpuRenderRecordingTimeMs;
            data.CpuRenderRecordingFrameCount += CpuRenderRecordingFrameCount;
        }
    };

    struct AILU_API RenderingStates
    {
        // Main/quiescent configuration. Disable preserves pending records/status; enabling starts a fresh preallocated capture.
        static void ConfigureSubmissionCapture(bool enabled, u32 frame_capacity = 16u, u32 event_capacity = 0u);
        static SubmissionCaptureStatus CaptureSubmissionCaptureStatus();
        static bool IsSubmissionCaptureEnabled() noexcept { return s_submission_capture_enabled.load(std::memory_order_relaxed); }
        static bool IsSubmissionTraceEnabled() noexcept { return s_submission_trace_enabled.load(std::memory_order_relaxed); }
        // CPU-complete caller only, after M2 publication. Reset() never appends completion history.
        static void PublishCompletedSubmission(const RenderingStatesData &data);
        static void DrainCompletedSubmissions(Vector<RenderingStatesData> &out);
        static void RecordSubmissionTrace(SubmissionTraceEvent event);
        static void DrainSubmissionTrace(Vector<SubmissionTraceEvent> &out);
        static void PublishSubmissionGpuSample(const SubmissionGpuSample &sample);
        static void DrainSubmissionGpuSamples(Vector<SubmissionGpuSample> &out);
        // Shared steady-clock nanosecond domain across Main, Worker and recording jobs. Zero denotes unavailable in telemetry.
        static i64 SubmissionClockNs() noexcept;
        // Backend owner only. Recording jobs merge their command-local statistics after join.
        static RenderingStatesData& RenderData()  { return s_render_data; }

        // Main owner only. The sealed payload travels through SubmitParams rather than a shared frontend/backend accumulator.
        static CommandRenderingStatesData &FrontendData(u64 frame_id);
        static CommandRenderingStatesData TakeFrontendData(u64 frame_id);
        static void DiscardFrontendData();

        // Does not clear counters: ordered immediate drains may enter the same backend frame more than once.
        static void BeginBackendFrame(u64 frame_id);
        // Returned by value under the publication mutex; readers never retain a mutable shared-buffer reference.
        static RenderingStatesData DisplayData();
        // Backend CPU-complete boundary only; never called for a partial drain.
        static void Reset();
        // Backend owner, or the coordinator after join. Cancel accumulated work without publishing a completed snapshot.
        static void DiscardBackendData();
    private:
        static std::atomic<bool> s_submission_capture_enabled;
        static std::atomic<bool> s_submission_trace_enabled;
        inline static RenderingStatesData s_render_data;
        inline static RenderingStatesData s_display_data;
    };

    class AILU_API SubmissionTraceScope
    {
    public:
        SubmissionTraceScope(u64 frame_id, ESubmissionTracePhase phase, u32 reason = 0u,
                             u64 target_frame_id = kInvalidRenderingFrameId, u64 fence = 0u) noexcept : _begin_ns(0)
        {
            if (!RenderingStates::IsSubmissionTraceEnabled())
                return;
            _frame_id = frame_id;
            _target_frame_id = target_frame_id;
            _fence = fence;
            _phase = phase;
            _reason = reason;
            _begin_ns = RenderingStates::SubmissionClockNs();
        }
        ~SubmissionTraceScope() noexcept;
        SubmissionTraceScope(const SubmissionTraceScope &) = delete;
        SubmissionTraceScope &operator=(const SubmissionTraceScope &) = delete;
    private:
        i64 _begin_ns;
        u64 _frame_id, _target_frame_id, _fence;
        ESubmissionTracePhase _phase;
        u32 _reason;
    };
}
