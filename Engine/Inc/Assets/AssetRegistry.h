#pragma once

#include "Assets/AssetArtifact.h"
#include "Assets/AssetCommon.h"
#include "Assets/AssetResidency.h"
#include "Framework/Core/Containers/Map.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Math/Guid.h"

#include <atomic>
#include <functional>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <thread>

namespace Ailu
{
    class Object;
    class Type;
    class AssetRegistry;
    inline constexpr u32 kInvalidAssetSlotIndex = std::numeric_limits<u32>::max();

    enum class EAssetLoadState : u8 { kUnloaded, kQueued, kLoading, kReady, kReloading, kFailed };
    enum class EAssetUpdateReason : u8
    {
        kInitialLoad, kSourceChanged, kImportSettingChanged, kDependencyChanged, kManualReimport, kArtifactChanged, kEvicted,
    };

    // Owner-group runtime observations. Unmeasured values remain empty; eviction preserves these until identity removal.
    struct AssetLoadMetrics
    {
        std::optional<EAssetUpdateReason> _last_load_reason;
        std::optional<f64> _last_load_duration_ms;
        std::optional<u64> _artifact_hit_count;
        std::optional<u64> _artifact_miss_count;
    };

    // Standard allocation is required: escaped handles may outlive the engine allocator and registry.
    struct AILU_API AssetRegistryLifetime final
    {
        [[nodiscard]] u64 PublicationEpoch() const noexcept { return _publication_epoch.load(std::memory_order_acquire); }
    private:
        mutable std::mutex _read_gate;
        AssetRegistry *_owner = nullptr;
        std::atomic<u64> _publication_epoch{0u};
        friend class AssetRegistry;
        friend struct AssetHandleBase;
    };

    struct AILU_API AssetRegistryReadState
    {
        Guid _guid = Guid::EmptyGuid();
        u64 _revision = 0u;
        u64 _requested_revision = 0u;
        u32 _slot_generation = 0u;
        EAssetLoadState _state = EAssetLoadState::kUnloaded;
        bool _last_update_failed = false;
        String _last_error;
        AssetArtifactKey _artifact_key;
    };

    struct AILU_API AssetHandleBase
    {
        [[nodiscard]] bool IsValid() const;
        [[nodiscard]] Ref<const Object> Resolve() const;
        // Thread-safe acquisition does not grant permission to mutate a payload on arbitrary threads.
        [[nodiscard]] Ref<Object> ResolveMutableSnapshot() const;
        [[nodiscard]] AssetRegistryReadState ReadState() const;
        [[nodiscard]] u64 GetRevision() const;
        u32 _index = kInvalidAssetSlotIndex;
        u32 _slot_generation = 0u;
    protected:
        Weak<AssetRegistryLifetime> _lifetime;
        friend class AssetRegistry;
    };

    template<typename T>
    class AssetHandle final : public AssetHandleBase
    {
    public:
        AssetHandle() = default;
        explicit AssetHandle(const AssetHandleBase &handle) : AssetHandleBase(handle) {}
        [[nodiscard]] Ref<const T> Resolve() const { return std::dynamic_pointer_cast<const T>(AssetHandleBase::Resolve()); }
        [[nodiscard]] Ref<T> ResolveMutableSnapshot() const
        {
            return std::dynamic_pointer_cast<T>(AssetHandleBase::ResolveMutableSnapshot());
        }
    };

    template<typename T>
    struct SoftAssetRef
    {
        Guid _guid = Guid::EmptyGuid();
        [[nodiscard]] bool IsAssigned() const { return !_guid.IsEmpty(); }
    };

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
    struct AILU_API AssetPublishedEvent
    {
        AssetHandleBase _asset;
        Guid _guid = Guid::EmptyGuid();
        EAssetLoadState _state = EAssetLoadState::kUnloaded;
        u64 _old_revision = 0u;
        u64 _new_revision = 0u;
        u64 _batch_revision = 0u;
        EAssetUpdateReason _reason = EAssetUpdateReason::kInitialLoad;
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
        using PublishedListener = std::function<void(const AssetPublishedEvent &)>;
        using PublishedGroupListener = std::function<void(std::span<const AssetPublishedEvent>)>;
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
