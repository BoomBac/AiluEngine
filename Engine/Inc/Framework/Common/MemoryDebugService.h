#pragma once

#include "Framework/Common/MemoryDebugTypes.h"
#include "Framework/Common/MemoryTelemetryTypes.h"
#include <chrono>
#include <mutex>

namespace Ailu
{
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

        void RecordLifecycleMarker(StringView category, StringView detail = {}, u64 frame = 0u);
        Vector<MemoryLifecycleMarker> RecentMarkers(u32 max_count = kMemoryDebugLifecycleMarkerCapacity) const;
        void ClearLifecycleMarkers();

        EngineMemoryStatsSnapshot CaptureEngineStats(bool include_gpu = true) const;
        EngineMemoryInventorySnapshot CaptureEngineInventory(u32 max_entries = kMemoryInventoryDefaultLimit, u32 offset = 0u,
                                                             bool include_retiring = true) const;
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
