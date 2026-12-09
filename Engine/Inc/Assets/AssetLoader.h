#pragma once
#include "Assets/AssetCommon.h"
#include "Assets/AssetRegistry.h"
#include <functional>

namespace Ailu
{
    class AssetSystem;
    class AssetEditor;
    struct AssetEditSession;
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
    // Concrete request coordinator owned by AssetSystem. No additional identity or current-version cache.
    class AILU_API AssetLoader final
    {
    public:
        using Completion = std::function<void(const AssetLoadStatus &)>;
        explicit AssetLoader(AssetSystem &system);
        ~AssetLoader();
        AssetLoadTicket Request(const Guid &guid, const Type *type, AssetLoadOptions options = {}, Completion callback = {}, bool reload = false,
                                bool force_reimport = false, EAssetUpdateReason reason = EAssetUpdateReason::kInitialLoad, bool auto_release = false);
        AssetLoadTicket Reject(const Guid &guid, String error, Completion callback = {}, bool auto_release = false);
        AssetLoadStatus Query(AssetLoadTicket ticket) const;
        void Cancel(AssetLoadTicket ticket);
        void Release(AssetLoadTicket ticket);
        AssetLoadStatus Wait(AssetLoadTicket ticket);
        void Tick();
        void Invalidate(const Guid &owner_guid);
        void UnmountProject();
        void BeginShutdown();
        void Drain();
        void SetBudget(AssetLoadBudget budget);
        AssetLoadDiagnostics Diagnostics() const;

    private:
        friend class AssetEditor;
        AssetLoadTicket RequestDiscard(const AssetEditSession &session);
        AssetLoadTicket RequestImpl(const Guid &guid, const Type *type, AssetLoadOptions options, Completion callback, bool reload,
                                   bool force_reimport, EAssetUpdateReason reason, bool auto_release, const AssetEditSession *discard_session);
        struct Impl;
        Scope<Impl> _impl;
    };
}// namespace Ailu
