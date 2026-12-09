#pragma once
#include "Framework/Core/CoreMinimal.h"
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <stdexcept>

namespace Ailu::Render
{
    inline constexpr u64 kInvalidRenderingFrameId = ~u64(0);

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
        inline static RenderingStatesData s_render_data;
        inline static RenderingStatesData s_display_data;
    };
}
