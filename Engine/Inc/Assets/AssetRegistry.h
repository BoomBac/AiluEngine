#pragma once

#include "Assets/AssetArtifact.h"
#include "Assets/AssetCommon.h"
#include "Assets/AssetHandle.h"
#include "Assets/AssetRegistryLifetime.h"
#include "Assets/AssetPublicationTypes.h"
#include "Assets/AssetResidency.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Guid.h"

#include <atomic>
#include <functional>
#include <mutex>
#include <span>
#include <thread>

namespace Ailu
{
    class Object;
    class Type;
    class AssetRegistry;
    struct AILU_API AssetSlot : AssetRegistryReadState
    {
        Ref<Object> _current;
        Vector<AssetDependency> _dependencies;
        std::shared_ptr<AssetResidencyControl> _residency;
        AssetLoadMetrics _load_metrics;
    };
    struct AILU_API AssetResolvedSnapshot
    {
        AssetRegistryReadState _state;
        // Acquisition is synchronized; payload mutation still obeys its concrete type thread contract.
        Ref<Object> _object;
    };
    struct AILU_API AssetResidentEntry
    {
        Guid _guid = Guid::EmptyGuid();
        AssetHandleBase _handle;
        ObjectId _object_id = 0u;
        const Type *_type = nullptr;
        u64 _revision = 0u;
        EAssetLoadState _state = EAssetLoadState::kUnloaded;
    };
    struct AILU_API AssetCurrentIdentity
    {
        Guid _guid = Guid::EmptyGuid();
        u64 _revision = 0u;
    };
    struct AILU_API AssetCommitEntry
    {
        Guid _guid = Guid::EmptyGuid();
        Ref<Object> _object;
        AssetArtifactKey _artifact_key;
        u32 _expected_slot_generation = 0u;
        u64 _requested_revision = 0u;
        Vector<AssetDependency> _dependencies;
    };
    struct AssetDependencyUpdate
    {
        Guid _guid = Guid::EmptyGuid();
        Vector<AssetDependency> _dependencies;
    };
    struct AILU_API AssetRegistryCommitResult
    {
        bool _success = false;
        String _code;
        String _message;
        Vector<AssetPublishedEvent> _events;
        Vector<Ref<Object>> _retired;
    };
    struct AILU_API AssetRegistryOperationCounts
    {
        u64 _slot_updates = 0u;
        u64 _object_index_updates = 0u;
        u64 _dependency_edge_updates = 0u;
    };

    class AILU_API AssetRegistry final
    {
    public:
        using PublishedListener = AssetPublishedListener;
        using PublishedGroupListener = AssetPublishedGroupListener;
        AssetRegistry();
        ~AssetRegistry();
        AssetRegistry(const AssetRegistry &) = delete;
        AssetRegistry &operator=(const AssetRegistry &) = delete;
        [[nodiscard]] AssetHandleBase RegisterIdentity(const Guid &guid);
        template<typename T>
        AssetHandle<T> GetOrCreateHandle(const Guid &guid) { return AssetHandle<T>(RegisterIdentity(guid)); }
        [[nodiscard]] AssetHandleBase FindHandle(const Guid &guid) const;
        [[nodiscard]] bool IsValid(const AssetHandleBase &handle) const;
        [[nodiscard]] Ref<const Object> Resolve(const AssetHandleBase &handle) const;
        [[nodiscard]] Ref<Object> ResolveMutableSnapshot(const AssetHandleBase &handle) const;
        [[nodiscard]] AssetRegistryReadState ReadState(const AssetHandleBase &handle) const;
        [[nodiscard]] AssetLoadMetrics GetLoadMetrics(const AssetHandleBase &handle) const;
        [[nodiscard]] Vector<AssetResolvedSnapshot> ResolveGroup(std::span<const AssetHandleBase> handles) const;
        [[nodiscard]] Vector<AssetResidentEntry> QueryResident(const Type *type_filter = nullptr) const;
        [[nodiscard]] AssetCurrentIdentity FindCurrent(ObjectId object_id) const;
        [[nodiscard]] Ref<const AssetRegistryLifetime> GetLifetime() const { return _lifetime; }
        [[nodiscard]] AssetRegistryOperationCounts OperationCounts() const;
        [[nodiscard]] u64 ResidencyEpoch() const noexcept { return _residency_epoch->load(std::memory_order_acquire); }
        // The facade supplies the canonical owner handle for aliases and children.
        [[nodiscard]] AssetResidencyPin AcquirePin(const AssetHandleBase &canonical_owner, EAssetPinReason reason = EAssetPinReason::kConsumer);
        [[nodiscard]] AssetResidencyState QueryResidency(const AssetHandleBase &canonical_owner) const;
        [[nodiscard]] AssetRegistryCommitResult EvictGroup(std::span<const Guid> guids);
        void BeginResidencyShutdown();
        [[nodiscard]] u64 GetRevision(const AssetHandleBase &handle) const;
        [[nodiscard]] AssetArtifactKey GetArtifactKey(const AssetHandleBase &handle) const;
        [[nodiscard]] EAssetLoadState GetState(const AssetHandleBase &handle) const;
        [[nodiscard]] u64 MarkUpdating(const AssetHandleBase &handle);
        void MarkLoading(const AssetHandleBase &handle, u64 requested_revision);
        void MarkLoadCancelled(const AssetHandleBase &handle, u64 requested_revision);
        void MarkSourceChanged(const AssetHandleBase &handle);
        void MarkUpdateFailed(const AssetHandleBase &handle, String error, u64 requested_revision = 0u);
        void SetDependencies(const AssetHandleBase &handle, const Vector<AssetDependency> &dependencies);
        [[nodiscard]] Vector<AssetDependency> GetDependencies(const AssetHandleBase &handle) const;
        [[nodiscard]] Vector<AssetDependency> GetDependents(const AssetHandleBase &handle) const;
        [[nodiscard]] AssetRegistryCommitResult CommitGroup(const Guid &owner_guid, Vector<AssetCommitEntry> entries,
                                                           std::span<const Guid> removed, EAssetUpdateReason reason,
                                                           std::span<const AssetDependencyUpdate> dependency_updates = {});
        [[nodiscard]] AssetRegistryCommitResult CommitMetadata(std::span<const Guid> identities,
                                                              std::span<const AssetDependencyUpdate> dependency_updates = {},
                                                              std::span<const Guid> removed = {});
        bool Publish(const AssetHandleBase &handle, Ref<Object> candidate, const AssetArtifactKey &artifact_key,
                     EAssetUpdateReason reason = EAssetUpdateReason::kInitialLoad, u64 requested_revision = 0u,
                     AssetPublishedEvent *deferred_event = nullptr);
        void NotifyPublished(const AssetPublishedEvent &event);
        void NotifyPublishedGroup(std::span<const AssetPublishedEvent> events);
        u64 AddPublishedGroupListener(PublishedGroupListener listener);
        void RemovePublishedGroupListener(u64 listener_id);
        u64 AddPublishedListener(PublishedListener listener);
        void RemovePublishedListener(u64 listener_id);
        [[nodiscard]] Vector<Ref<Object>> UnregisterGroup(std::span<const Guid> guids);
        void Unregister(const Guid &guid);
        void Clear();
        void Stop();
    private:
        friend class AssetLoader;
        void BeginLoadMetrics(const AssetHandleBase &handle, u64 requested_revision, EAssetUpdateReason reason);
        void FinishLoadMetrics(const AssetHandleBase &handle, u64 requested_revision, f64 duration_ms);
        void RecordArtifactLookup(const AssetHandleBase &handle, u64 requested_revision, EAssetArtifactLookupResult result);
        void RequireOwner() const;
        AssetHandleBase MakeHandleLocked(u32 index) const;
        AssetSlot *TryGetSlotLocked(const AssetHandleBase &handle) const;
        u32 RegisterIdentityLocked(const Guid &guid);
        AssetRegistryCommitResult ApplyGroup(Vector<AssetCommitEntry> entries, std::span<const Guid> removed,
                                             std::span<const AssetDependencyUpdate> dependency_updates, EAssetUpdateReason reason,
                                             std::span<const Guid> identities = {});
        Ref<AssetRegistryLifetime> _lifetime;
        // Standard allocation survives the Registry when escaped pins are released on other threads or after shutdown.
        std::shared_ptr<std::atomic<u64>> _residency_epoch = std::make_shared<std::atomic<u64>>(0u);
        std::thread::id _owner_thread;
        Vector<Scope<AssetSlot>> _slots;
        Vector<u32> _free_slots;
        HashMap<Guid, u32, GuidHasher> _guid_to_slot;
        HashMap<ObjectId, Map<Guid, u64>> _object_to_current;
        HashMap<Guid, HashMap<Guid, EAssetDependencyType, GuidHasher>, GuidHasher> _reverse_dependencies;
        Map<u64, Ref<PublishedListener>> _published_listeners;
        Map<u64, Ref<PublishedGroupListener>> _published_group_listeners;
        u64 _next_listener_id = 0u;
        u64 _batch_revision = 0u;
        bool _notifying = false;
        bool _residency_stopping = false;
        AssetRegistryOperationCounts _operation_counts;
        friend struct AssetHandleBase;
    };
}
