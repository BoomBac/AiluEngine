#pragma once

#include "Framework/Common/AssetSystem.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetLoader.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Queue.h"
#include <chrono>
#include <set>

namespace Ailu
{
    // Private to the Facade and its existing collaborating implementation/test access paths.
    struct AssetSystem::Impl
    {
        explicit Impl(AssetSystem &system) : _editor(system), _loader(std::make_unique<AssetLoader>(system)) {}

        struct PendingAssetReload
        {
            EAssetUpdateReason _reason = EAssetUpdateReason::kSourceChanged;
            std::chrono::steady_clock::time_point _last_dirty = std::chrono::steady_clock::now();
        };
        AssetDatabase _database;
        AssetRegistry _asset_registry;
        AssetStorage _storage;
        AssetEditor _editor;
        Scope<AssetLoader> _loader;
        Map<const Type *, Scope<IAssetHandler>> _handlers;
        Queue<std::function<void()>> _sync_tasks;
        Queue<Guid> _pending_artifact_cleanup_guids;
        HashMap<Guid, PendingAssetReload, GuidHasher> _pending_reload_requests;
        Map<u64, AssetReloadedCallback> _reload_listeners;
        u64 _next_reload_listener_id = 0u;
        u64 _handler_load_count = 0u;
        AssetResidencyBudget _residency_budget;
        HashMap<Guid, AssetResidencyPin, GuidHasher> _dirty_pins;
        HashMap<Guid, std::chrono::steady_clock::time_point, GuidHasher> _unused_since;
        u64 _observed_residency_epoch = UINT64_MAX;
        u64 _observed_catalog_revision = UINT64_MAX;
        std::chrono::steady_clock::time_point _earliest_unused_observation = std::chrono::steady_clock::time_point::max();
        u64 _trim_scan_count = 0u;
        u64 _next_residency_batch_token = 0u;
        std::set<u64> _residency_batch_tokens;
        bool _residency_batch_scan_pending = false;
        Vector<Weak<Object>> _retired_versions;
        u64 _evicted_groups = 0u;
        u64 _retirement_tracking_failures = 0u;
        u64 _dirty_pin_failures = 0u;
        bool _is_trimming = false;
        bool _unmounting_project = false;
        bool _is_shutting_down = false;
        bool _is_committing = false;
        bool _is_notifying = false;
        bool _cpu_only = false;
        bool _read_only = false;
        bool _project_mounted = false;
    };
}
