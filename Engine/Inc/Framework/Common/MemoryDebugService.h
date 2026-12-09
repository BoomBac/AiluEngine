#pragma once

#include "Framework/Common/MemoryDebugTypes.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include <chrono>
#include <mutex>

namespace Ailu
{
    struct GpuOwnerAllocationStats
    {
        ObjectId _owner_id = kInvalidObjectId;
        u64 _live_bytes = 0u, _retiring_bytes = 0u, _placed_bytes = 0u, _committed_bytes = 0u;
        u64 _allocation_count = 0u, _retiring_allocation_count = 0u;
    };

    struct GpuOwnerAllocationSnapshot
    {
        bool _available = false, _partial = false;
        u64 _duplicate_allocation_count = 0u, _conflicting_allocation_count = 0u;
        u64 _unowned_bytes = 0u, _unowned_allocation_count = 0u;
        u64 _unowned_retiring_bytes = 0u;
        u64 _source_allocation_count = 0u, _included_allocation_count = 0u, _truncated_allocation_count = 0u;
        String _coverage_note;
        Vector<GpuOwnerAllocationStats> _owners;
    };

    class AILU_API MemoryDebugService
    {
    public:
        static MemoryDebugService &Get();

        void Tick(f32 delta_time);
        void SetPaused(bool paused) { _paused = paused; }
        void SetRefreshInterval(f32 interval_sec) { _refresh_interval_sec = interval_sec; }
        void SetTrackLeaks(bool track_leaks) { _track_leaks = track_leaks; }
        void SetDetailedCaptureEnabled(bool enabled) { _detailed_capture_enabled = enabled; }
        void NotifyDebugPanelVisible(u64 current_frame);
        // Main-thread explicit refresh; does not change shared sampling/pause settings or save a snapshot.
        void RefreshAllocatorSnapshot();
        bool CaptureAllocatorPage(u64 page_address, AllocatorPageSnapshot &out) const;
        bool IsPaused() const { return _paused; }
        bool IsTrackLeaksEnabled() const { return _track_leaks; }
        bool IsDetailedCaptureEnabled() const { return _detailed_capture_enabled; }
        f32 RefreshInterval() const { return _refresh_interval_sec; }

        const AllocatorSnapshot &CurrentSnapshot() const { return _current_snapshot; }
        const Vector<MemoryTimelineSample> &Timeline() const { return _timeline; }
        const Vector<MemoryDebugEvent> &RecentEvents() const { return _recent_events; }

        u64 CreateSnapshot(bool include_active_allocations = false);
        void ClearSavedSnapshots();
        const Vector<AllocatorSnapshot> &SavedSnapshots() const { return _saved_snapshots; }
        void ClearEvents();

        void RecordLifecycleMarker(StringView category, StringView detail = {}, u64 frame = ~u64(0));
        Vector<MemoryLifecycleMarker> RecentMarkers(u32 max_count = kMemoryDebugLifecycleMarkerCapacity) const;
        void ClearLifecycleMarkers();

        EngineMemoryStatsSnapshot CaptureEngineStats(bool include_gpu = true, u32 cpu_asset_limit = 0u) const;
        // Detailed ledger only. Logical inventory's primary NativeResource never represents all streams or versions.
        static GpuOwnerAllocationSnapshot AggregateGpuAllocations(const GpuMemorySnapshot &snapshot,
                                                                   u32 max_owners = kMemoryInventoryMaxExportLimit);
        EngineMemoryInventorySnapshot CaptureEngineInventory(u32 max_entries = kMemoryInventoryDefaultLimit, u32 offset = 0u,
                                                             bool include_retiring = true, u32 cpu_asset_limit = 0u,
                                                             bool include_objects = true,
                                                             u32 object_limit = kMemoryInventoryMaxExportLimit) const;
        EngineMemoryInventorySnapshot CaptureObjectMemoryInventory(u32 max_objects = kMemoryInventoryMaxExportLimit) const;
        static u64 ProcessMemorySessionId() noexcept;
        static bool CanCompareObjectMemorySessions(u64 left_session_id, u64 right_session_id) noexcept
        { return left_session_id != 0u && left_session_id == right_session_id; }
        static ObjectMemoryCoverageSummary BuildObjectMemoryRows(
            const CpuAssetPayloadStats &payload, const AllocatorOwnerCaptureSnapshot &cpu_owner_capture,
            const Vector<GpuResourceInventoryEntry> &gpu_resources, const GpuResourceInventorySummary &gpu_summary,
            const GpuOwnerAllocationSnapshot &gpu_physical, u32 max_objects, u64 session_id,
            Vector<ObjectMemorySnapshot> &out_objects);
        EngineTelemetrySnapshotRecord CreateTelemetrySnapshot(bool include_gpu = true,
                                                              f64 ttl_sec = kMemoryTelemetrySnapshotDefaultTtlSec) const;
        bool QueryTelemetrySnapshot(StringView snapshot_id, EngineTelemetrySnapshotRecord &out,
                                    String &error_code, String &error_message) const;
        void ClearTelemetrySnapshots() const;
        u32 TelemetrySnapshotCacheCount() const;
        static ProcessMemoryStats QueryProcessMemoryStats();

    private:
        struct CachedTelemetrySnapshot
        {
            EngineTelemetrySnapshotRecord _record;
            std::chrono::steady_clock::time_point _created_steady;
        };

        void Capture(f32 delta_time, bool force, bool capture_detailed);
        void PushTimelineSample(const MemoryTimelineSample &sample);

    private:
        AllocatorSnapshot _current_snapshot;
        Vector<MemoryTimelineSample> _timeline;
        Vector<MemoryDebugEvent> _recent_events;
        Vector<AllocatorSnapshot> _saved_snapshots;
        Vector<MemoryLifecycleMarker> _lifecycle_markers;
        mutable std::mutex _marker_mutex;
        mutable Vector<CachedTelemetrySnapshot> _telemetry_snapshots;
        mutable std::mutex _telemetry_snapshot_mutex;
        mutable u64 _next_telemetry_snapshot_seq = 1u;
        u64 _next_marker_sequence = 1u;
        f32 _refresh_interval_sec = 0.2f;
        f32 _time_since_refresh = 0.0f;
        f64 _time_sec = 0.0;
        u64 _next_snapshot_id = 1u;
        u64 _last_total_alloc_count = 0u;
        u64 _last_total_free_count = 0u;
        u64 _last_panel_visible_frame = 0u;
        bool _has_panel_visible_frame = false;
        bool _paused = false;
        bool _track_leaks = false;
        bool _detailed_capture_enabled = false;
    };
}
