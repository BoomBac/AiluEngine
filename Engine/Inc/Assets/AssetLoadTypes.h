#pragma once

#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"
#include "Framework/Math/Guid.h"

#include <functional>

namespace Ailu
{
    class Object;
    struct TextureArtifact;
    // CPU preparation only; no Catalog identity, Registry publication or GPU work is implied by Ready.
    struct ExternalTexturePrepareTicket
    {
        u64 _request_id = 0u;
        explicit operator bool() const { return _request_id != 0u; }
    };

    enum class EExternalTextureSourceValidation : u8
    {
        kSha256, // Match an exact caller-provided content snapshot (default).
        kReadLease, // First cold preview only: no digest, stable read lease and structural checks.
        kComputeSha256 // Full-resolution refinement of an unverified preview: acquire a new verified content snapshot on the worker.
    };

    struct AssetLoadOptions
    {
        i32 _priority = 0;
        bool _defer_shader_compile = false;
    };

    struct AssetLoadTicket
    {
        Guid _guid = Guid::EmptyGuid();
        u64 _request_id = 0u;
        explicit operator bool() const { return _request_id != 0u; }
    };

    enum class EAssetRequestState : u8
    {
        kQueued,
        kLoading,
        kReady,
        kFailed,
        kCancelled
    };

    // Completed-ticket elapsed wall microseconds, not CPU usage. Worker subphases are nested inside worker_us.
    // Lifecycle partition: request_setup + admission_wait + pool_wait + worker + completion_wait ~= total.
    // Admission includes owner tick cadence and workspace/concurrency limits; completion_wait ends at owner collection, not GPU Ready.
    struct ExternalTexturePrepareTimings
    {
        u64 _request_setup_us = 0u, _admission_wait_us = 0u, _pool_wait_us = 0u, _worker_us = 0u;
        u64 _hash_before_us = 0u, _hash_after_us = 0u, _header_estimate_us = 0u;
        u64 _source_decode_us = 0u, _decompress_us = 0u, _resize_us = 0u, _mips_us = 0u, _pack_us = 0u;
        u64 _completion_wait_us = 0u, _total_us = 0u;
        bool _worker_started = false, _worker_finished = false;
    };

    struct ExternalTexturePrepareStatus
    {
        EAssetRequestState _state = EAssetRequestState::kQueued;
        Ref<const TextureArtifact> _artifact;
        String _source_hash;
        String _error;
        // Loading: admitted workspace. Ready preview: retained capacities + overhead; Ready original: unchanged workspace.
        u64 _reserved_bytes = 0u;
        // Immutable header estimate, including after Ready releases transient workspace.
        u64 _estimated_peak_bytes = 0u;
        bool _source_hash_verified = false;
        ExternalTexturePrepareTimings _timings;
        bool IsTerminal() const
        { return _state == EAssetRequestState::kReady || _state == EAssetRequestState::kFailed || _state == EAssetRequestState::kCancelled; }
    };

    struct ExternalTexturePrepareDiagnostics
    {
        u32 _queued = 0u;
        u32 _running = 0u;
        u32 _peak_running = 0u;
        u32 _retained = 0u;
        u64 _reserved_bytes = 0u;
        u64 _peak_reserved_bytes = 0u;
        u64 _rejected = 0u;
        u64 _discarded_completions = 0u;
        // Cumulative collected workers, including failed/cancelled results; independent of ticket Release.
        // Sums overlap across workers and must not be added to main-thread or preview-ready wall time.
        u64 _completed_workers = 0u;
        ExternalTexturePrepareTimings _timings;
    };

    struct AssetLoadStatus
    {
        EAssetRequestState _state = EAssetRequestState::kQueued;
        u64 _revision = 0u;
        Ref<Object> _object;
        String _error;
        bool IsTerminal() const
        { return _state == EAssetRequestState::kReady || _state == EAssetRequestState::kFailed || _state == EAssetRequestState::kCancelled; }
    };

    struct AssetLoadBudget
    {
        u32 _max_concurrent_loads = 8u;
        u32 _max_integrate_count = 8u;
        f64 _integration_budget_ms = 1.0;
    };

    struct AssetLoadDiagnostics
    {
        u64 _prepare_count = 0u;
        u64 _integrate_count = 0u;
        u64 _commit_count = 0u;
        u64 _discarded_completions = 0u;
        u64 _integration_overruns = 0u;
        u64 _last_worker_thread_id = 0u;
        u64 _texture_worker_prepares = 0u;
        u64 _mesh_worker_prepares = 0u;
        u64 _worker_payload_bytes = 0u;
        u64 _native_decode_prepares = 0u;
        u64 _artifact_hydration_prepares = 0u;
        u32 _running = 0u;
        u32 _peak_running = 0u;
        u32 _in_flight_count = 0u;
        f64 _last_integration_ms = 0.0;
        String _last_integration_type;
    };

    using AssetLoadCompletion = std::function<void(const AssetLoadStatus &)>;
}
