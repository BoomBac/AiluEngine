#pragma once

#include "Assets/AssetDocument.h"
#include "Assets/AssetLoader.h"
#include "Assets/AssetReferences.h"
#include "Assets/AssetRef.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Math/Geometry.h"
#include "Scene/EntitySerializer.h"
#include "Scene/SceneLifetimeReference.h"

#include <memory>
#include <thread>

namespace Ailu::SceneManagement
{
    struct AILU_API SceneStreamingGroupDescriptor
    {
        Guid _root_guid = Guid::EmptyGuid();
        Vector<u32> _document_indices;
        Vector<Guid> _entity_guids;
        EEntityStreamingPolicy _policy = EEntityStreamingPolicy::kAlwaysLoaded;
        AABB _world_bounds;
        bool _bounds_valid = false;
        f32 _load_distance = 100.0f;
        f32 _unload_distance = 130.0f;
        Vector<Guid> _required_dependencies;
        Vector<AssetReference> _required_references;
    };

    enum class EEntityStreamingState : u8
    {
        kUnloaded,
        kQueued,
        kLoading,
        kReady,
        kLoaded,
        kUnloading,
        kFailed
    };

    struct StreamingRequest
    {
        u64 _id = 0u;
        std::weak_ptr<const u8> _owner;
        explicit operator bool() const { return _id != 0u; }
    };

    struct SceneStreamingBudget
    {
        u32 _max_concurrent_groups = 8u;
        u32 _max_entity_creations_per_frame = 32u;
        u32 _max_entity_destructions_per_frame = 64u;
        f32 _integration_budget_ms = 1.0f;
        f32 _scan_interval_seconds = 0.2f;
    };

    struct StreamingGroupSnapshot
    {
        Guid _root_guid = Guid::EmptyGuid();
        EEntityStreamingState _state = EEntityStreamingState::kUnloaded;
        u32 _entity_count = 0u;
        u32 _manual_request_count = 0u;
        bool _desired = false;
        bool _distance_desired = false;
        String _error;
    };

    struct SceneStreamingStats
    {
        u32 _group_count = 0u;
        u32 _queued_count = 0u;
        u32 _loading_count = 0u;
        u32 _ready_count = 0u;
        u32 _loaded_count = 0u;
        u32 _failed_count = 0u;
        u32 _active_requests = 0u;
        u32 _peak_loading_count = 0u;
        u32 _peak_pending_group_count = 0u;
        u32 _last_created_entities = 0u;
        u32 _last_destroyed_entities = 0u;
        f64 _last_tick_ms = 0.0;
        f64 _last_creation_ms = 0.0;
        f64 _last_destruction_ms = 0.0;
        f64 _last_deferred_updates_ms = 0.0;
        u64 _oversized_load_groups = 0u;
        u64 _oversized_unload_groups = 0u;
        u64 _integration_overruns = 0u;
        u64 _generation = 0u;
    };

    struct StreamingReadyGroup
    {
        Guid _root_guid = Guid::EmptyGuid();
        Vector<u32> _document_indices;
        Ref<const ResolvedAssetSet> _assets;
    };

    // Owner-thread request coordinator for one runtime Scene. It never mutates ECS or runs callbacks on workers.
    class AILU_API SceneStreamingSystem final
    {
    public:
        // Pure document operations shared by runtime startup, authoring capture and CPU-only build validation.
        static bool BuildGroupIndex(const SceneAssetDocument &document, Vector<SceneStreamingGroupDescriptor> &out_groups,
                                    HashMap<Guid, Guid, GuidHasher> &out_entity_to_root, String *error = nullptr);
        static bool ValidateDocument(const SceneAssetDocument &document, const Vector<SceneStreamingGroupDescriptor> &groups,
                                     const HashMap<Guid, Guid, GuidHasher> &entity_to_root, String *error = nullptr);
        static bool BakeGroupBounds(const SceneAssetDocument &document, Vector<SceneStreamingGroupDescriptor> &groups,
                                    const HashMap<Guid, AABB, GuidHasher> &mesh_local_bounds, String *error = nullptr);

        SceneStreamingSystem(AssetSystem &assets, std::weak_ptr<SceneLifetimeReference> scene_lifetime,
                             Vector<SceneStreamingGroupDescriptor> groups,
                             HashMap<Guid, Guid, GuidHasher> entity_to_root = {}, SceneStreamingBudget budget = {});
        ~SceneStreamingSystem();
        SceneStreamingSystem(const SceneStreamingSystem &) = delete;
        SceneStreamingSystem &operator=(const SceneStreamingSystem &) = delete;

        StreamingRequest RequestLoad(const Guid &entity_guid);
        void ReleaseRequest(StreamingRequest request);
        bool Retry(const Guid &entity_guid);
        void SetSourcePosition(const Vector3f &position);
        void ClearSource();
        void Tick(f32 delta_time);
        Vector<StreamingReadyGroup> ReadyGroups();
        Vector<Guid> UnloadGroups() const;
        bool MarkLoaded(const Guid &root_guid);
        bool MarkFailed(const Guid &root_guid, String error);
        bool MarkUnloading(const Guid &root_guid);
        bool MarkUnloaded(const Guid &root_guid);
        void RecordIntegration(u32 created, u32 destroyed, f64 creation_ms, f64 destruction_ms, bool overrun);
        void RecordGroupBudgetOverrun(bool loading);
        void RecordDeferredUpdates(f64 elapsed_ms);
        StreamingGroupSnapshot Query(const Guid &entity_guid) const;
        Vector<StreamingGroupSnapshot> GetGroups() const;
        const SceneStreamingBudget &GetBudget() const { return _budget; }
        bool HasFailure() const;
        bool IsSettled() const;
        SceneStreamingStats GetStats() const;
        void Stop();

    private:
        struct GroupState
        {
            struct PendingDependency
            {
                AssetLoadTicket _ticket;
                Guid _authored_guid = Guid::EmptyGuid();
                bool _allow_unresolved = false;
            };
            SceneStreamingGroupDescriptor _descriptor;
            EEntityStreamingState _state = EEntityStreamingState::kUnloaded;
            u64 _request_generation = 0u;
            u32 _manual_request_count = 0u;
            bool _distance_desired = false;
            String _error;
            Vector<PendingDependency> _tickets;
            Ref<ResolvedAssetSet> _prepared_assets;
            HashMap<Guid, u64, GuidHasher> _asset_revisions;
        };
        struct RequestOwner
        {
            Guid _root_guid = Guid::EmptyGuid();
        };

        void CheckOwner() const;
        bool IsSceneAlive() const;
        GroupState *FindGroup(const Guid &entity_guid);
        const GroupState *FindGroup(const Guid &entity_guid) const;
        void CancelPending(GroupState &group);
        bool BeginLoading(GroupState &group);
        void AddSnapshot(ResolvedAssetSet &assets, const Guid &authored_guid, const Guid &canonical_guid, Ref<Object> object);
        void UpdateGroup(GroupState &group);
        void UpdateDesired(GroupState &group);

        AssetSystem &_assets;
        std::weak_ptr<SceneLifetimeReference> _scene_lifetime;
        std::thread::id _owner_thread;
        Vector<GroupState> _groups;
        HashMap<Guid, size_t, GuidHasher> _root_to_index;
        HashMap<Guid, Guid, GuidHasher> _entity_to_root;
        HashMap<u64, RequestOwner> _requests;
        std::shared_ptr<const u8> _request_owner = std::make_shared<const u8>(0u);
        SceneStreamingBudget _budget;
        Vector3f _source_position = Vector3f::kZero;
        f32 _scan_elapsed = 0.0f;
        u64 _next_request_id = 1u;
        u64 _generation = 1u;
        u64 _oversized_load_groups = 0u;
        u64 _oversized_unload_groups = 0u;
        u64 _integration_overruns = 0u;
        u32 _peak_loading_count = 0u;
        u32 _peak_pending_group_count = 0u;
        u32 _last_created_entities = 0u;
        u32 _last_destroyed_entities = 0u;
        f64 _last_tick_ms = 0.0;
        f64 _last_creation_ms = 0.0;
        f64 _last_destruction_ms = 0.0;
        f64 _last_deferred_updates_ms = 0.0;
        bool _has_source = false;
        bool _stopped = false;
    };
}
