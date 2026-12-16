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

    struct ExternalTexturePrepareStatus
    {
        EAssetRequestState _state = EAssetRequestState::kQueued;
        Ref<const TextureArtifact> _artifact;
        String _source_hash;
        String _error;
        u64 _reserved_bytes = 0u;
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
