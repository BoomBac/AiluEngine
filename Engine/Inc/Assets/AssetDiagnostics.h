#pragma once

#include "Assets/AssetCommon.h"
#include "Assets/AssetRegistry.h"

#include <optional>

namespace Ailu
{
    struct AssetSystemStats
    {
        u64 _registered_count = 0u;
        u64 _resident_count = 0u;
        u64 _in_flight_count = 0u;
        u64 _failed_count = 0u;
        u64 _evictable_count = 0u;
        u64 _cpu_live_payload_bytes = 0u;
        u64 _gpu_live_payload_bytes = 0u;
        u64 _evictable_payload_bytes = 0u;
        u64 _retired_cpu_payload_bytes = 0u;
        u64 _retired_gpu_payload_bytes = 0u;
        u64 _pending_retire_bytes = 0u;
        u64 _pending_retire_count = 0u;
        bool _payload_measurement_available = false;
        bool _gpu_payload_available = false;
        bool _gpu_payload_complete = false;
        bool _pending_retire_available = false;
        u64 _untracked_cpu_payload_count = 0u;
        u64 _untracked_gpu_payload_count = 0u;
        u64 _retirement_tracking_failures = 0u;
    };

    struct AssetDiagnosticEntry
    {
        Guid _guid = Guid::EmptyGuid();
        Guid _owner_guid = Guid::EmptyGuid();
        String _uri;
        String _name;
        String _type;
        String _last_error;
        String _eviction_block_reason;
        EAssetDomain _domain = EAssetDomain::kProject;
        EAssetLoadState _state = EAssetLoadState::kUnloaded;
        u64 _revision = 0u;
        u64 _requested_revision = 0u;
        bool _resident = false;
        bool _evictable = false;
        AssetResidencyState _residency;
        std::optional<u64> _cpu_payload_bytes;
        std::optional<u64> _gpu_payload_bytes;
        // Canonical owner-group attempt, including queue/dependency/integration latency; empty until measured.
        std::optional<EAssetUpdateReason> _last_load_reason;
        std::optional<f64> _last_load_duration_ms;
        std::optional<u64> _artifact_hit_count;
        std::optional<u64> _artifact_miss_count;
    };

    struct AssetDiagnosticSnapshot
    {
        AssetSystemStats _stats;
        Vector<AssetDiagnosticEntry> _assets;
    };
}
