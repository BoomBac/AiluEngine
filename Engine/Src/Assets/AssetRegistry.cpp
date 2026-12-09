#include "Assets/AssetRegistry.h"
#include "Objects/Object.h"
#include "Objects/Type.h"

#include <algorithm>
#include <exception>
#include <unordered_set>
#include <stdexcept>

namespace Ailu
{
    bool AssetHandleBase::IsValid() const
    {
        const auto lifetime = _lifetime.lock();
        if (!lifetime)
        {
            return false;
        }
        std::lock_guard lock(lifetime->_read_gate);
        return lifetime->_owner != nullptr && lifetime->_owner->TryGetSlotLocked(*this) != nullptr;
    }
    Ref<const Object> AssetHandleBase::Resolve() const { return ResolveMutableSnapshot(); }
    Ref<Object> AssetHandleBase::ResolveMutableSnapshot() const
    {
        const auto lifetime = _lifetime.lock();
        if (!lifetime)
        {
            return nullptr;
        }
        std::lock_guard lock(lifetime->_read_gate);
        const auto *slot = lifetime->_owner == nullptr ? nullptr : lifetime->_owner->TryGetSlotLocked(*this);
        return slot == nullptr ? nullptr : slot->_current;
    }
    AssetRegistryReadState AssetHandleBase::ReadState() const
    {
        const auto lifetime = _lifetime.lock();
        if (!lifetime)
        {
            return {};
        }
        std::lock_guard lock(lifetime->_read_gate);
        const auto *slot = lifetime->_owner == nullptr ? nullptr : lifetime->_owner->TryGetSlotLocked(*this);
        return slot == nullptr ? AssetRegistryReadState{} : static_cast<const AssetRegistryReadState &>(*slot);
    }
    u64 AssetHandleBase::GetRevision() const { return ReadState()._revision; }

    AssetRegistry::AssetRegistry() : _lifetime(std::make_shared<AssetRegistryLifetime>()), _owner_thread(std::this_thread::get_id())
    {
        _lifetime->_owner = this;
    }
    AssetRegistry::~AssetRegistry() { Stop(); }
    AssetResidencyPin AssetRegistry::AcquirePin(const AssetHandleBase &canonical_owner, EAssetPinReason reason)
    {
        RequireOwner();
        if (static_cast<size_t>(reason) >= kAssetPinReasonCount)
            throw std::invalid_argument("Invalid asset residency pin reason");
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(canonical_owner);
        if (!slot || _residency_stopping)
            return {};
        if (!slot->_residency)
        {
            slot->_residency = std::make_shared<AssetResidencyControl>();
            slot->_residency->_residency_epoch = _residency_epoch;
        }
        if (!slot->_residency->_active.load(std::memory_order_acquire))
            return {};
        return AssetResidencyPin(slot->_residency, reason);
    }
    AssetResidencyState AssetRegistry::QueryResidency(const AssetHandleBase &canonical_owner) const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        const auto *slot = TryGetSlotLocked(canonical_owner);
        AssetResidencyState state;
        if (!slot)
            return state;
        state._active = !_residency_stopping;
        if (slot->_residency)
        {
            state._active = slot->_residency->_active.load(std::memory_order_acquire);
            state._pin_count = slot->_residency->_pin_count.load(std::memory_order_acquire);
            for (size_t index = 0u; index < kAssetPinReasonCount; ++index)
                state._counts[index] = slot->_residency->_counts[index].load(std::memory_order_acquire);
        }
        return state;
    }
    void AssetRegistry::BeginResidencyShutdown()
    {
        RequireOwner();
        std::lock_guard lock(_lifetime->_read_gate);
        _residency_stopping = true;
        for (const auto &slot : _slots)
        {
            if (slot->_residency)
                slot->_residency->_active.store(false, std::memory_order_release);
        }
    }
    AssetRegistryCommitResult AssetRegistry::EvictGroup(std::span<const Guid> guids)
    {
        RequireOwner();
        AssetRegistryCommitResult result;
        if (_notifying)
        {
            result._code = "reentrant_eviction";
            result._message = "Eviction must be queued outside publication notifications.";
            return result;
        }
        struct SlotChange
        {
            u32 _index;
            Scope<AssetSlot> _next;
        };
        Vector<SlotChange> changes;
        changes.reserve(guids.size());
        result._events.reserve(guids.size());
        result._retired.reserve(guids.size());
        {
            std::lock_guard lock(_lifetime->_read_gate);
            if (_lifetime->_owner != this || _residency_stopping)
            {
                result._code = "stopped";
                return result;
            }
            std::unordered_set<Guid, GuidHasher> seen;
            // Prepare every allocation and validate the entire group before changing any published slot.
            for (const auto &guid : guids)
            {
                if (!seen.insert(guid).second)
                    continue;
                const auto found = _guid_to_slot.find(guid);
                if (found == _guid_to_slot.end())
                {
                    result._code = "identity_missing";
                    result._events.clear();
                    result._retired.clear();
                    return result;
                }
                const auto &previous = *_slots[found->second];
                if ((previous._residency && previous._residency->_pin_count.load(std::memory_order_acquire) != 0u) ||
                    previous._state == EAssetLoadState::kQueued || previous._state == EAssetLoadState::kLoading ||
                    previous._state == EAssetLoadState::kReloading)
                {
                    result._code = "residency_blocked";
                    result._events.clear();
                    result._retired.clear();
                    return result;
                }
                if (!previous._current)
                    continue;
                if (previous._state != EAssetLoadState::kReady || previous._revision == std::numeric_limits<u64>::max() ||
                    _batch_revision == std::numeric_limits<u64>::max())
                {
                    result._code = "state_not_evictable";
                    result._events.clear();
                    result._retired.clear();
                    return result;
                }
                auto next = MakeScope<AssetSlot>(previous);
                next->_current.reset();
                ++next->_revision;
                next->_state = EAssetLoadState::kUnloaded;
                next->_last_update_failed = false;
                next->_last_error.clear();
                AssetPublishedEvent event;
                event._asset = MakeHandleLocked(found->second);
                event._guid = guid;
                event._state = EAssetLoadState::kUnloaded;
                event._old_revision = previous._revision;
                event._new_revision = next->_revision;
                event._batch_revision = _batch_revision + 1u;
                event._reason = EAssetUpdateReason::kEvicted;
                result._events.push_back(std::move(event));
                result._retired.push_back(previous._current);
                changes.push_back({found->second, std::move(next)});
            }
            for (auto &change : changes)
            {
                const auto &previous = *_slots[change._index];
                const auto found = _object_to_current.find(previous._current->ID());
                if (found != _object_to_current.end())
                {
                    found->second.erase(previous._guid);
                    if (found->second.empty())
                        _object_to_current.erase(found);
                }
                _slots[change._index].swap(change._next);
                ++_operation_counts._slot_updates;
                ++_operation_counts._object_index_updates;
            }
            if (!changes.empty())
            {
                ++_batch_revision;
                _lifetime->_publication_epoch.fetch_add(1u, std::memory_order_release);
                _residency_epoch->fetch_add(1u, std::memory_order_release);
            }
            result._success = true;
        }
        // Both the old slot owners and the returned retirement owners leave the gate before any final destruction.
        return result;
    }
    void AssetRegistry::RequireOwner() const
    {
        if (std::this_thread::get_id() != _owner_thread)
        {
            throw std::logic_error("AssetRegistry mutation requires its owner thread");
        }
    }
    AssetHandleBase AssetRegistry::MakeHandleLocked(u32 index) const
    {
        AssetHandleBase handle;
        handle._index = index;
        handle._slot_generation = _slots[index]->_slot_generation;
        handle._lifetime = _lifetime;
        return handle;
    }
    AssetSlot *AssetRegistry::TryGetSlotLocked(const AssetHandleBase &handle) const
    {
        if (_lifetime->_owner != this || handle._lifetime.lock() != _lifetime || handle._index >= _slots.size())
        {
            return nullptr;
        }
        AssetSlot *slot = _slots[handle._index].get();
        return !slot->_guid.IsEmpty() && slot->_slot_generation == handle._slot_generation ? slot : nullptr;
    }
    u32 AssetRegistry::RegisterIdentityLocked(const Guid &guid)
    {
        const auto existing = _guid_to_slot.find(guid);
        if (existing != _guid_to_slot.end())
            return existing->second;
        const bool reused = !_free_slots.empty();
        const u32 index = reused ? _free_slots.back() : static_cast<u32>(_slots.size());
        auto slot = MakeScope<AssetSlot>();
        slot->_guid = guid;
        slot->_slot_generation = reused ? _slots[index]->_slot_generation : 1u;
        HashMap<Guid, u32, GuidHasher> identity;
        identity.emplace(guid, index);
        if (_guid_to_slot.size() + 1u > _guid_to_slot.bucket_count() * _guid_to_slot.max_load_factor())
            _guid_to_slot.reserve(std::max(_guid_to_slot.size() + 1u, _guid_to_slot.size() * 2u));
        if (!reused && _slots.size() == _slots.capacity())
            _slots.reserve(std::max(_slots.size() + 1u, _slots.capacity() * 2u));
        // All allocation and string copies precede identity installation.
        _guid_to_slot.insert(identity.extract(identity.begin()));
        if (reused)
        {
            _slots[index].swap(slot);
            _free_slots.pop_back();
        }
        else
        {
            _slots.emplace_back(std::move(slot));
        }
        return index;
    }
    AssetHandleBase AssetRegistry::RegisterIdentity(const Guid &guid)
    {
        RequireOwner();
        if (_notifying)
        {
            throw std::logic_error("AssetRegistry publication listener cannot mutate identities");
        }
        if (guid.IsEmpty())
        {
            return {};
        }
        std::lock_guard lock(_lifetime->_read_gate);
        if (_lifetime->_owner != this)
        {
            return {};
        }
        return MakeHandleLocked(RegisterIdentityLocked(guid));
    }
    AssetHandleBase AssetRegistry::FindHandle(const Guid &guid) const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        if (_lifetime->_owner != this)
            return {};
        const auto existing = _guid_to_slot.find(guid);
        return existing != _guid_to_slot.end() ? MakeHandleLocked(existing->second) : AssetHandleBase{};
    }
    bool AssetRegistry::IsValid(const AssetHandleBase &handle) const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        return TryGetSlotLocked(handle) != nullptr;
    }
    Ref<const Object> AssetRegistry::Resolve(const AssetHandleBase &handle) const { return ResolveMutableSnapshot(handle); }
    Ref<Object> AssetRegistry::ResolveMutableSnapshot(const AssetHandleBase &handle) const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        const auto *slot = TryGetSlotLocked(handle);
        return slot == nullptr ? nullptr : slot->_current;
    }
    AssetRegistryReadState AssetRegistry::ReadState(const AssetHandleBase &handle) const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        const auto *slot = TryGetSlotLocked(handle);
        return slot == nullptr ? AssetRegistryReadState{} : static_cast<const AssetRegistryReadState &>(*slot);
    }
    AssetLoadMetrics AssetRegistry::GetLoadMetrics(const AssetHandleBase &handle) const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        const auto *slot = TryGetSlotLocked(handle);
        return slot ? slot->_load_metrics : AssetLoadMetrics{};
    }
    void AssetRegistry::BeginLoadMetrics(const AssetHandleBase &handle, u64 requested_revision, EAssetUpdateReason reason)
    {
        RequireOwner();
        if (_notifying)
            throw std::logic_error("Asset load metrics require an owner stable point");
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(handle);
        if (!slot || requested_revision == 0u || requested_revision != slot->_requested_revision)
            return;
        slot->_load_metrics._last_load_reason = reason;
        slot->_load_metrics._last_load_duration_ms.reset();
    }
    void AssetRegistry::FinishLoadMetrics(const AssetHandleBase &handle, u64 requested_revision, f64 duration_ms)
    {
        RequireOwner();
        if (_notifying)
            throw std::logic_error("Asset load metrics require an owner stable point");
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(handle);
        if (!slot || requested_revision == 0u || requested_revision != slot->_requested_revision)
            return;
        slot->_load_metrics._last_load_duration_ms = duration_ms;
    }
    void AssetRegistry::RecordArtifactLookup(const AssetHandleBase &handle, u64 requested_revision, EAssetArtifactLookupResult result)
    {
        if (result == EAssetArtifactLookupResult::kNotAttempted)
            return;
        RequireOwner();
        if (_notifying)
            throw std::logic_error("Asset load metrics require an owner stable point");
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(handle);
        if (!slot || requested_revision == 0u || requested_revision != slot->_requested_revision)
            return;
        auto &metrics = slot->_load_metrics;
        metrics._artifact_hit_count = metrics._artifact_hit_count.value_or(0u) + (result == EAssetArtifactLookupResult::kHit ? 1u : 0u);
        metrics._artifact_miss_count = metrics._artifact_miss_count.value_or(0u) + (result == EAssetArtifactLookupResult::kMiss ? 1u : 0u);
    }
    Vector<AssetResolvedSnapshot> AssetRegistry::ResolveGroup(std::span<const AssetHandleBase> handles) const
    {
        Vector<AssetResolvedSnapshot> result;
        result.reserve(handles.size());
        std::lock_guard lock(_lifetime->_read_gate);
        for (const auto &handle : handles)
        {
            const auto *slot = TryGetSlotLocked(handle);
            result.emplace_back(slot == nullptr ? AssetResolvedSnapshot{} :
                AssetResolvedSnapshot{static_cast<const AssetRegistryReadState &>(*slot), slot->_current});
        }
        return result;
    }
    Vector<AssetResidentEntry> AssetRegistry::QueryResident(const Type *type_filter) const
    {
        Vector<AssetResidentEntry> result;
        std::lock_guard lock(_lifetime->_read_gate);
        if (_lifetime->_owner != this)
            return result;
        for (const auto &[guid, index] : _guid_to_slot)
        {
            const auto &slot = *_slots[index];
            if (!slot._current)
            {
                continue;
            }
            const Type *type = slot._current->GetType();
            const Type *matching_type = type;
            while (matching_type != nullptr && type_filter != nullptr && matching_type != type_filter)
            {
                matching_type = matching_type->BaseType();
            }
            if (type_filter != nullptr && matching_type == nullptr)
            {
                continue;
            }
            result.emplace_back(AssetResidentEntry{guid, MakeHandleLocked(index), slot._current->ID(), type, slot._revision, slot._state});
        }
        std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) { return a._guid < b._guid; });
        return result;
    }
    AssetCurrentIdentity AssetRegistry::FindCurrent(ObjectId object_id) const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        if (_lifetime->_owner != this)
            return {};
        const auto found = _object_to_current.find(object_id);
        if (found == _object_to_current.end() || found->second.empty())
        {
            return {};
        }
        const auto &[guid, revision] = *found->second.begin();
        return {guid, revision};
    }
    AssetRegistryOperationCounts AssetRegistry::OperationCounts() const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        return _operation_counts;
    }
    u64 AssetRegistry::GetRevision(const AssetHandleBase &handle) const { return ReadState(handle)._revision; }
    AssetArtifactKey AssetRegistry::GetArtifactKey(const AssetHandleBase &handle) const { return ReadState(handle)._artifact_key; }
    EAssetLoadState AssetRegistry::GetState(const AssetHandleBase &handle) const { return ReadState(handle)._state; }
    u64 AssetRegistry::MarkUpdating(const AssetHandleBase &handle)
    {
        RequireOwner();
        if (_notifying)
        {
            throw std::logic_error("AssetRegistry publication listener cannot start updates");
        }
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(handle);
        if (slot == nullptr)
        {
            return 0u;
        }
        slot->_state = slot->_current ? EAssetLoadState::kReloading : EAssetLoadState::kQueued;
        _residency_epoch->fetch_add(1u, std::memory_order_release);
        return ++slot->_requested_revision;
    }
    void AssetRegistry::MarkLoading(const AssetHandleBase &handle, u64 requested_revision)
    {
        RequireOwner();
        if (_notifying)
        {
            throw std::logic_error("AssetRegistry publication listener cannot dispatch loads");
        }
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(handle);
        if (slot == nullptr || requested_revision == 0u || requested_revision != slot->_requested_revision)
        {
            return;
        }
        if (slot->_state == EAssetLoadState::kQueued)
        {
            slot->_state = EAssetLoadState::kLoading;
            _residency_epoch->fetch_add(1u, std::memory_order_release);
        }
    }
    void AssetRegistry::MarkLoadCancelled(const AssetHandleBase &handle, u64 requested_revision)
    {
        RequireOwner();
        if (_notifying)
        {
            throw std::logic_error("AssetRegistry publication listener cannot cancel loads");
        }
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(handle);
        if (slot == nullptr || requested_revision == 0u || requested_revision != slot->_requested_revision)
        {
            return;
        }
        slot->_state = slot->_current ? EAssetLoadState::kReady : EAssetLoadState::kUnloaded;
        _residency_epoch->fetch_add(1u, std::memory_order_release);
    }
    void AssetRegistry::MarkSourceChanged(const AssetHandleBase &handle)
    {
        RequireOwner();
        if (_notifying)
        {
            throw std::logic_error("AssetRegistry publication listener cannot invalidate source state");
        }
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(handle);
        if (slot == nullptr)
        {
            return;
        }
        ++slot->_requested_revision;
        slot->_state = slot->_current ? EAssetLoadState::kReady : EAssetLoadState::kUnloaded;
        slot->_last_update_failed = false;
        slot->_last_error.clear();
        _residency_epoch->fetch_add(1u, std::memory_order_release);
    }
    void AssetRegistry::MarkUpdateFailed(const AssetHandleBase &handle, String error, u64 requested_revision)
    {
        RequireOwner();
        if (_notifying)
        {
            throw std::logic_error("AssetRegistry publication listener cannot finish updates");
        }
        std::lock_guard lock(_lifetime->_read_gate);
        auto *slot = TryGetSlotLocked(handle);
        if (slot == nullptr || (requested_revision != 0u && requested_revision != slot->_requested_revision))
        {
            return;
        }
        slot->_last_update_failed = true;
        slot->_last_error = std::move(error);
        slot->_state = slot->_current ? EAssetLoadState::kReady : EAssetLoadState::kFailed;
        _residency_epoch->fetch_add(1u, std::memory_order_release);
    }
    void AssetRegistry::SetDependencies(const AssetHandleBase &handle, const Vector<AssetDependency> &dependencies)
    {
        RequireOwner();
        if (_notifying)
            throw std::logic_error("AssetRegistry publication listener cannot change dependencies");
        const auto state = ReadState(handle);
        if (state._guid.IsEmpty())
            return;
        const AssetDependencyUpdate update{state._guid, dependencies};
        const auto result = ApplyGroup({}, {}, std::span(&update, 1u), EAssetUpdateReason::kDependencyChanged);
        if (!result._success)
            throw std::logic_error(result._message);
    }
    Vector<AssetDependency> AssetRegistry::GetDependencies(const AssetHandleBase &handle) const
    {
        std::lock_guard lock(_lifetime->_read_gate);
        const auto *slot = TryGetSlotLocked(handle);
        return slot == nullptr ? Vector<AssetDependency>{} : slot->_dependencies;
    }
    Vector<AssetDependency> AssetRegistry::GetDependents(const AssetHandleBase &handle) const
    {
        Vector<AssetDependency> result;
        std::lock_guard lock(_lifetime->_read_gate);
        const auto *slot = TryGetSlotLocked(handle);
        if (slot == nullptr)
        {
            return result;
        }
        const auto reverse = _reverse_dependencies.find(slot->_guid);
        if (reverse != _reverse_dependencies.end())
        {
            for (const auto &[guid, type] : reverse->second)
            {
                result.emplace_back(guid, type);
            }
        }
        std::sort(result.begin(), result.end(), [](const auto &a, const auto &b) { return a._guid < b._guid; });
        return result;
    }
    AssetRegistryCommitResult AssetRegistry::CommitGroup(const Guid &owner_guid, Vector<AssetCommitEntry> entries,
                                                        std::span<const Guid> removed, EAssetUpdateReason reason,
                                                        std::span<const AssetDependencyUpdate> dependency_updates)
    {
        RequireOwner();
        AssetRegistryCommitResult result;
        if (_notifying || owner_guid.IsEmpty())
        {
            result._code = _notifying ? "reentrant_commit" : "empty_owner";
            result._message = "A publication requires a nonempty owner and cannot reenter notification.";
            return result;
        }
        std::unordered_set<Guid, GuidHasher> seen;
        bool has_owner = false;
        for (const auto &entry : entries)
        {
            if (entry._guid.IsEmpty() || !entry._object || !seen.insert(entry._guid).second)
            {
                result._code = "invalid_candidate";
                result._message = "Candidates require unique nonempty GUIDs and owned objects.";
                return result;
            }
            has_owner = has_owner || entry._guid == owner_guid;
        }
        if (!has_owner)
        {
            result._code = "missing_owner";
            result._message = "The publication group must contain its owner candidate.";
            return result;
        }
        for (const auto &guid : removed)
        {
            if (guid.IsEmpty() || !seen.insert(guid).second)
            {
                result._code = "conflicting_removal";
                result._message = "Removal identities must be unique and cannot also be published.";
                return result;
            }
        }
        for (const auto &update : dependency_updates)
        {
            if (update._guid.IsEmpty() || !seen.insert(update._guid).second)
            {
                result._code = "conflicting_dependency_update";
                result._message = "Dependency-only updates must name distinct identities outside the published group.";
                return result;
            }
        }
        return ApplyGroup(std::move(entries), removed, dependency_updates, reason);
    }

    AssetRegistryCommitResult AssetRegistry::CommitMetadata(std::span<const Guid> identities,
                                                           std::span<const AssetDependencyUpdate> dependency_updates, std::span<const Guid> removed)
    {
        RequireOwner();
        AssetRegistryCommitResult result;
        if (_notifying)
        {
            result._code = "reentrant_commit";
            result._message = "Metadata changes must be queued during publication notification.";
            return result;
        }
        std::unordered_set<Guid, GuidHasher> registered, removed_ids, updated;
        for (const auto &guid : identities)
        {
            if (guid.IsEmpty())
            {
                result._code = "empty_identity";
                return result;
            }
            registered.insert(guid);
        }
        for (const auto &guid : removed)
        {
            if (guid.IsEmpty() || registered.contains(guid) || !removed_ids.insert(guid).second)
            {
                result._code = "conflicting_removal";
                return result;
            }
        }
        for (const auto &update : dependency_updates)
        {
            if (update._guid.IsEmpty() || removed_ids.contains(update._guid) || !updated.insert(update._guid).second)
            {
                result._code = "conflicting_dependency_update";
                return result;
            }
        }
        return ApplyGroup({}, removed, dependency_updates, EAssetUpdateReason::kDependencyChanged, identities);
    }

    AssetRegistryCommitResult AssetRegistry::ApplyGroup(Vector<AssetCommitEntry> entries, std::span<const Guid> removed,
                                                       std::span<const AssetDependencyUpdate> dependency_updates, EAssetUpdateReason reason,
                                                       std::span<const Guid> identity_guids)
    {
        // Stage only changed slots and the adjacency/index keys they touch. No whole-registry copy or scan.
        struct SlotChange
        {
            u32 _index = 0u;
            Scope<AssetSlot> _next;
            bool _removed = false;
        };
        AssetRegistryCommitResult result;
        Vector<SlotChange> slots;
        HashMap<Guid, u32, GuidHasher> identities;
        HashMap<Guid, AssetSlot *, GuidHasher> new_identity_slots;
        HashMap<ObjectId, Map<Guid, u64>> objects;
        HashMap<Guid, HashMap<Guid, EAssetDependencyType, GuidHasher>, GuidHasher> reverse;
        slots.reserve(entries.size() + removed.size() + dependency_updates.size() + identity_guids.size());
        result._events.reserve(entries.size());
        result._retired.reserve(entries.size() + removed.size());
        {
            std::lock_guard lock(_lifetime->_read_gate);
            if (_lifetime->_owner != this)
            {
                result._code = "stopped";
                result._message = "The registry has stopped accepting mutations.";
                return result;
            }
            AssetRegistryOperationCounts operations = _operation_counts;
            size_t free_used = 0u, appended = 0u, removed_count = 0u;
            const u64 batch_revision = _batch_revision + (entries.empty() ? 0u : 1u);
            const auto object_index = [&](ObjectId id) -> Map<Guid, u64> &
            {
                const auto staged = objects.find(id);
                if (staged != objects.end())
                    return staged->second;
                const auto current = _object_to_current.find(id);
                return objects.emplace(id, current == _object_to_current.end() ? Map<Guid, u64>{} : current->second).first->second;
            };
            const auto reverse_index = [&](const Guid &guid) -> HashMap<Guid, EAssetDependencyType, GuidHasher> &
            {
                const auto staged = reverse.find(guid);
                if (staged != reverse.end())
                    return staged->second;
                const auto current = _reverse_dependencies.find(guid);
                return reverse.emplace(guid, current == _reverse_dependencies.end() ? HashMap<Guid, EAssetDependencyType, GuidHasher>{} :
                                                                                      current->second).first->second;
            };
            const auto stage_dependencies = [&](const AssetSlot *previous, AssetSlot &next, const Vector<AssetDependency> &dependencies)
            {
                Map<Guid, EAssetDependencyType> merged;
                for (const auto &dependency : dependencies)
                {
                    if (dependency._guid.IsEmpty() || dependency._guid == next._guid)
                        continue;
                    auto [found, inserted] = merged.emplace(dependency._guid, dependency._type);
                    if (!inserted && found->second != dependency._type)
                        found->second = EAssetDependencyType::kBuildAndRuntime;
                }
                next._dependencies.clear();
                next._dependencies.reserve(merged.size());
                if (previous)
                {
                    for (const auto &dependency : previous->_dependencies)
                    {
                        reverse_index(dependency._guid).erase(previous->_guid);
                        ++operations._dependency_edge_updates;
                    }
                }
                for (const auto &[guid, type] : merged)
                {
                    next._dependencies.emplace_back(guid, type);
                    reverse_index(guid)[next._guid] = type;
                    ++operations._dependency_edge_updates;
                }
            };
            for (const auto &entry : entries)
            {
                const auto found = _guid_to_slot.find(entry._guid);
                const auto *previous = found == _guid_to_slot.end() ? nullptr : _slots[found->second].get();
                if ((entry._expected_slot_generation && (!previous || previous->_slot_generation != entry._expected_slot_generation)) ||
                    (entry._requested_revision && (!previous || previous->_requested_revision != entry._requested_revision)))
                {
                    result._events.clear();
                    result._retired.clear();
                    result._code = "stale_candidate";
                    result._message = "Candidate slot generation or requested revision is stale.";
                    return result;
                }
                u32 index;
                auto next = previous ? MakeScope<AssetSlot>(*previous) : MakeScope<AssetSlot>();
                if (previous)
                {
                    index = found->second;
                }
                else
                {
                    const bool reused = free_used < _free_slots.size();
                    index = reused ? _free_slots[_free_slots.size() - 1u - free_used++] : static_cast<u32>(_slots.size() + appended++);
                    next->_slot_generation = reused ? _slots[index]->_slot_generation : 1u;
                    next->_guid = entry._guid;
                    identities.emplace(entry._guid, index);
                }
                if (previous && previous->_current)
                {
                    object_index(previous->_current->ID()).erase(previous->_guid);
                    result._retired.push_back(previous->_current);
                    ++operations._object_index_updates;
                }
                next->_current = entry._object;
                ++next->_revision;
                next->_artifact_key = entry._artifact_key;
                next->_state = EAssetLoadState::kReady;
                next->_last_update_failed = false;
                next->_last_error.clear();
                stage_dependencies(previous, *next, entry._dependencies);
                object_index(next->_current->ID())[next->_guid] = next->_revision;
                ++operations._object_index_updates;
                ++operations._slot_updates;
                AssetPublishedEvent event;
                event._asset._index = index;
                event._asset._slot_generation = next->_slot_generation;
                event._asset._lifetime = _lifetime;
                event._guid = next->_guid;
                event._old_revision = previous ? previous->_revision : 0u;
                event._new_revision = next->_revision;
                event._batch_revision = batch_revision;
                event._reason = reason;
                event._state = EAssetLoadState::kReady;
                result._events.push_back(std::move(event));
                slots.push_back({index, std::move(next), false});
            }
            for (const auto &guid : identity_guids)
            {
                if (_guid_to_slot.contains(guid) || identities.contains(guid))
                    continue;
                const bool reused = free_used < _free_slots.size();
                const u32 index = reused ? _free_slots[_free_slots.size() - 1u - free_used++] : static_cast<u32>(_slots.size() + appended++);
                auto next = MakeScope<AssetSlot>();
                next->_guid = guid;
                next->_slot_generation = reused ? _slots[index]->_slot_generation : 1u;
                identities.emplace(guid, index);
                new_identity_slots.emplace(guid, next.get());
                slots.push_back({index, std::move(next), false});
            }
            std::unordered_set<Guid, GuidHasher> removed_seen;
            for (const auto &guid : removed)
            {
                if (!removed_seen.insert(guid).second)
                    continue;
                const auto found = _guid_to_slot.find(guid);
                if (found == _guid_to_slot.end())
                    continue;
                const auto &previous = *_slots[found->second];
                auto next = MakeScope<AssetSlot>();
                next->_slot_generation = previous._slot_generation + 1u;
                stage_dependencies(&previous, *next, {});
                if (previous._current)
                {
                    object_index(previous._current->ID()).erase(guid);
                    result._retired.push_back(previous._current);
                    ++operations._object_index_updates;
                }
                slots.push_back({found->second, std::move(next), true});
                ++removed_count;
                ++operations._slot_updates;
            }
            for (const auto &update : dependency_updates)
            {
                const auto staged = new_identity_slots.find(update._guid);
                if (staged != new_identity_slots.end())
                {
                    stage_dependencies(nullptr, *staged->second, update._dependencies);
                    continue;
                }
                const auto found = _guid_to_slot.find(update._guid);
                if (found == _guid_to_slot.end())
                    continue;
                const auto &previous = *_slots[found->second];
                auto next = MakeScope<AssetSlot>(previous);
                stage_dependencies(&previous, *next, update._dependencies);
                slots.push_back({found->second, std::move(next), false});
            }
            const size_t slot_count = _slots.size() + appended;
            const size_t free_count = _free_slots.size() - free_used + removed_count;
            if (slot_count > _slots.capacity())
                _slots.reserve(std::max(slot_count, _slots.capacity() * 2u));
            if (free_count > _free_slots.capacity())
                _free_slots.reserve(std::max(free_count, _free_slots.capacity() * 2u));
            const auto reserve_nodes = [](auto &target, const auto &staged)
            {
                size_t new_nodes = 0u;
                for (const auto &[key, value] : staged)
                {
                    if (!target.contains(key))
                        ++new_nodes;
                }
                const size_t required = target.size() + new_nodes;
                if (required > target.bucket_count() * target.max_load_factor())
                    target.reserve(std::max(required, target.size() * 2u));
            };
            reserve_nodes(_guid_to_slot, identities);
            reserve_nodes(_object_to_current, objects);
            reserve_nodes(_reverse_dependencies, reverse);

            // Allocation-free installation. Guid hashing/comparison examines immutable strings without allocation.
            // Existing inner maps swap; new outer keys transfer preallocated nodes after reserving bucket capacity.
            const auto install_indices = [](auto &target, auto &staged)
            {
                for (auto current = staged.begin(); current != staged.end();)
                {
                    const auto next = current++;
                    const auto previous = target.find(next->first);
                    if (previous != target.end())
                    {
                        previous->second.swap(next->second);
                        if (previous->second.empty())
                            target.erase(previous);
                    }
                    else if (!next->second.empty())
                    {
                        target.insert(staged.extract(next));
                    }
                }
            };
            install_indices(_object_to_current, objects);
            install_indices(_reverse_dependencies, reverse);
            _guid_to_slot.merge(identities);
            _slots.resize(_slots.size() + appended);
            for (size_t index = 0u; index < free_used; ++index)
                _free_slots.pop_back();
            for (auto &change : slots)
            {
                if (change._removed)
                {
                    if (_slots[change._index]->_residency)
                        _slots[change._index]->_residency->_active.store(false, std::memory_order_release);
                    _guid_to_slot.erase(_slots[change._index]->_guid);
                    _free_slots.push_back(change._index);
                }
                _slots[change._index].swap(change._next);
            }
            _batch_revision = batch_revision;
            _operation_counts = operations;
            if (!entries.empty() || removed_count != 0u)
                _lifetime->_publication_epoch.fetch_add(1u, std::memory_order_release);
            _residency_epoch->fetch_add(1u, std::memory_order_release);
            result._success = true;
        }
        // Old slot refs, metadata and uninstalled candidates are destroyed after releasing the read gate.
        return result;
    }
    bool AssetRegistry::Publish(const AssetHandleBase &handle, Ref<Object> candidate, const AssetArtifactKey &artifact_key,
                                EAssetUpdateReason reason, u64 requested_revision, AssetPublishedEvent *deferred_event)
    {
        const auto state = ReadState(handle);
        AssetCommitEntry entry{state._guid, std::move(candidate), artifact_key, handle._slot_generation, requested_revision, GetDependencies(handle)};
        auto result = CommitGroup(state._guid, {std::move(entry)}, {}, reason);
        if (!result._success)
        {
            return false;
        }
        if (deferred_event != nullptr)
        {
            *deferred_event = result._events.front();
        }
        else { NotifyPublishedGroup(result._events); }
        return true;
    }
    void AssetRegistry::NotifyPublished(const AssetPublishedEvent &event) { NotifyPublishedGroup(std::span(&event, 1u)); }
    void AssetRegistry::NotifyPublishedGroup(std::span<const AssetPublishedEvent> events)
    {
        RequireOwner();
        if (_notifying)
        {
            throw std::logic_error("AssetRegistry publication notification cannot reenter");
        }
        Vector<Ref<PublishedListener>> listeners;
        Vector<Ref<PublishedGroupListener>> group_listeners;
        {
            std::lock_guard lock(_lifetime->_read_gate);
            for (const auto &[id, listener] : _published_listeners)
            {
                listeners.emplace_back(listener);
            }
            for (const auto &[id, listener] : _published_group_listeners)
            {
                group_listeners.emplace_back(listener);
            }
        }
        _notifying = true;
        std::exception_ptr first_error;
        for (const auto &listener : group_listeners)
        {
            try
            {
                (*listener)(events);
            }
            catch (...)
            {
                if (!first_error)
                {
                    first_error = std::current_exception();
                }
            }
        }
        for (const auto &event : events)
        {
            for (const auto &listener : listeners)
            {
                try
                {
                    (*listener)(event);
                }
                catch (...)
                {
                    if (!first_error)
                    {
                        first_error = std::current_exception();
                    }
                }
            }
        }
        _notifying = false;
        if (first_error)
        {
            std::rethrow_exception(first_error);
        }
    }
    u64 AssetRegistry::AddPublishedListener(PublishedListener listener)
    {
        RequireOwner();
        if (!listener)
        {
            return 0u;
        }
        auto stored = std::make_shared<PublishedListener>(std::move(listener));
        std::lock_guard lock(_lifetime->_read_gate);
        if (_lifetime->_owner != this)
        {
            return 0u;
        }
        const u64 id = ++_next_listener_id;
        _published_listeners.emplace(id, std::move(stored));
        return id;
    }
    u64 AssetRegistry::AddPublishedGroupListener(PublishedGroupListener listener)
    {
        RequireOwner();
        if (!listener)
        {
            return 0u;
        }
        auto stored = std::make_shared<PublishedGroupListener>(std::move(listener));
        std::lock_guard lock(_lifetime->_read_gate);
        if (_lifetime->_owner != this)
        {
            return 0u;
        }
        const u64 id = ++_next_listener_id;
        _published_group_listeners.emplace(id, std::move(stored));
        return id;
    }
    void AssetRegistry::RemovePublishedListener(u64 listener_id)
    {
        RequireOwner();
        Ref<PublishedListener> retired;
        {
            std::lock_guard lock(_lifetime->_read_gate);
            const auto found = _published_listeners.find(listener_id);
            if (found != _published_listeners.end())
            {
                retired = std::move(found->second);
                _published_listeners.erase(found);
            }
        }
    }
    void AssetRegistry::RemovePublishedGroupListener(u64 listener_id)
    {
        RequireOwner();
        Ref<PublishedGroupListener> retired;
        {
            std::lock_guard lock(_lifetime->_read_gate);
            const auto found = _published_group_listeners.find(listener_id);
            if (found != _published_group_listeners.end())
            {
                retired = std::move(found->second);
                _published_group_listeners.erase(found);
            }
        }
    }
    Vector<Ref<Object>> AssetRegistry::UnregisterGroup(std::span<const Guid> guids)
    {
        RequireOwner();
        if (_notifying)
            throw std::logic_error("AssetRegistry publication listener cannot unregister");
        auto result = ApplyGroup({}, guids, {}, EAssetUpdateReason::kArtifactChanged);
        return std::move(result._retired);
    }
    void AssetRegistry::Unregister(const Guid &guid)
    {
        auto retired = UnregisterGroup(std::span(&guid, 1u));
    }
    void AssetRegistry::Clear()
    {
        RequireOwner();
        if (_notifying)
            throw std::logic_error("AssetRegistry publication listener cannot clear");
        Vector<Scope<AssetSlot>> slots;
        Vector<u32> free_slots;
        HashMap<Guid, u32, GuidHasher> identities;
        HashMap<ObjectId, Map<Guid, u64>> objects;
        HashMap<Guid, HashMap<Guid, EAssetDependencyType, GuidHasher>, GuidHasher> reverse;
        Map<u64, Ref<PublishedListener>> listeners;
        Map<u64, Ref<PublishedGroupListener>> groups;
        {
            std::lock_guard lock(_lifetime->_read_gate);
            slots.reserve(_slots.size());
            free_slots.reserve(_slots.size());
            auto operations = _operation_counts;
            for (u32 index = 0u; index < _slots.size(); ++index)
            {
                const auto &previous = *_slots[index];
                if (!previous._guid.IsEmpty())
                {
                    ++operations._slot_updates;
                    operations._object_index_updates += previous._current ? 1u : 0u;
                    operations._dependency_edge_updates += previous._dependencies.size();
                }
                auto empty = MakeScope<AssetSlot>();
                empty->_slot_generation = previous._slot_generation + 1u;
                slots.push_back(std::move(empty));
                free_slots.push_back(index);
            }
            for (const auto &slot : _slots)
            {
                if (slot->_residency)
                    slot->_residency->_active.store(false, std::memory_order_release);
            }
            _slots.swap(slots);
            _free_slots.swap(free_slots);
            _guid_to_slot.swap(identities);
            _object_to_current.swap(objects);
            _reverse_dependencies.swap(reverse);
            _published_listeners.swap(listeners);
            _published_group_listeners.swap(groups);
            _operation_counts = operations;
            _lifetime->_publication_epoch.fetch_add(1u, std::memory_order_release);
            _residency_epoch->fetch_add(1u, std::memory_order_release);
        }
    }
    void AssetRegistry::Stop()
    {
        RequireOwner();
        if (_notifying)
            throw std::logic_error("AssetRegistry publication listener cannot stop");
        {
            std::lock_guard lock(_lifetime->_read_gate);
            _residency_stopping = true;
            for (const auto &slot : _slots)
            {
                if (slot->_residency)
                    slot->_residency->_active.store(false, std::memory_order_release);
            }
            _lifetime->_owner = nullptr;
            _lifetime->_publication_epoch.fetch_add(1u, std::memory_order_release);
            _residency_epoch->fetch_add(1u, std::memory_order_release);
        }
        // Every synchronized read now exits before accessing storage. Owner shutdown already drained writers.
        // Clearing directly after invalidation requires no retirement allocations in the destructor.
        _slots.clear();
        _free_slots.clear();
        _guid_to_slot.clear();
        _object_to_current.clear();
        _reverse_dependencies.clear();
        _published_listeners.clear();
        _published_group_listeners.clear();
    }
}
