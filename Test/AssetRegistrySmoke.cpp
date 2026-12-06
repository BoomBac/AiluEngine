#include "Assets/AssetRef.h"
#include "Assets/AssetRegistry.h"
#include "Objects/Object.h"

#include <array>
#include <atomic>
#include <format>
#include <iostream>
#include <stdexcept>
#include <thread>
#if defined(_WIN32) && defined(_DEBUG)
#include <crtdbg.h>
#endif

namespace
{
    using namespace Ailu;
    u32 s_checks = 0u;
    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }
    AssetCommitEntry Entry(const Guid &guid, String name)
    {
        AssetCommitEntry entry;
        entry._guid = guid;
        entry._object = std::make_shared<Object>(name);
        return entry;
    }
    struct RetirementProbe
    {
        AssetHandleBase _handle;
        bool *_destroyed = nullptr;
        ~RetirementProbe()
        {
            (void)_handle.Resolve();
            *_destroyed = true;
        }
    };
    class RetiringObject final : public Object
    {
    public:
        AssetHandleBase _handle;
        bool *_destroyed = nullptr;
        ~RetiringObject() override
        {
            (void)_handle.Resolve();
            *_destroyed = true;
        }
    };

    void CheckLoadStateTransitions()
    {
        AssetRegistry registry;
        const Guid guid("registry-load-state");
        const auto handle = registry.RegisterIdentity(guid);
        const auto first = registry.MarkUpdating(handle);
        Require(first == 1u && handle.ReadState()._state == EAssetLoadState::kQueued && handle.GetRevision() == 0u,
                "first request queues without publishing a revision");
        registry.MarkLoading(handle, first);
        Require(handle.ReadState()._state == EAssetLoadState::kLoading && handle.ReadState()._requested_revision == first,
                "dispatch changes only load state, retaining the request generation");
        registry.MarkLoadCancelled(handle, first);
        Require(handle.ReadState()._state == EAssetLoadState::kUnloaded && !handle.ReadState()._last_update_failed,
                "cancelled initial request restores unloaded without a failure");
        const auto second = registry.MarkUpdating(handle);
        registry.MarkLoading(handle, first);
        registry.MarkLoadCancelled(handle, first);
        Require(handle.ReadState()._state == EAssetLoadState::kQueued && handle.ReadState()._requested_revision == second,
                "stale dispatch and cancellation cannot change a newer request");
        registry.MarkUpdateFailed(handle, "initial failure", second);
        Require(handle.ReadState()._state == EAssetLoadState::kFailed && handle.ReadState()._last_error == "initial failure" &&
                    handle.GetRevision() == 0u, "first failure keeps the unpublished revision and error");
        registry.MarkSourceChanged(handle);
        const auto source_changed = handle.ReadState();
        Require(source_changed._state == EAssetLoadState::kUnloaded && source_changed._revision == 0u &&
                    source_changed._requested_revision == second + 1u && !source_changed._last_update_failed && source_changed._last_error.empty(),
                "nonresident source change permits explicit retry without loading or publishing");
        registry.MarkUpdateFailed(handle, "late old failure", second);
        Require(handle.ReadState()._state == EAssetLoadState::kUnloaded && handle.ReadState()._last_error.empty(),
                "source invalidation rejects an old request failure");
        const auto object = std::make_shared<Object>("last-known-good");
        const auto third = registry.MarkUpdating(handle);
        Require(registry.Publish(handle, object, {}, EAssetUpdateReason::kInitialLoad, third), "publish first successful request");
        const auto published = handle.GetRevision();
        const auto reload = registry.MarkUpdating(handle);
        Require(handle.ReadState()._state == EAssetLoadState::kReloading && handle.Resolve().get() == object.get(),
                "reload retains its exact last-known-good object");
        registry.MarkLoading(handle, reload);
        Require(handle.ReadState()._state == EAssetLoadState::kReloading, "reload dispatch preserves visible reloading state");
        registry.MarkLoadCancelled(handle, reload);
        Require(handle.ReadState()._state == EAssetLoadState::kReady && handle.GetRevision() == published &&
                    handle.Resolve().get() == object.get(), "reload cancellation preserves current and published revision");
        const auto newer_reload = registry.MarkUpdating(handle);
        registry.MarkUpdateFailed(handle, "reload failure", newer_reload);
        const auto failed = handle.ReadState();
        Require(failed._state == EAssetLoadState::kReady && failed._last_update_failed && failed._last_error == "reload failure" &&
                    failed._revision == published && handle.Resolve().get() == object.get(), "failed reload keeps last-known-good and exact revision");
        registry.MarkSourceChanged(handle);
        const auto resident_changed = handle.ReadState();
        Require(resident_changed._state == EAssetLoadState::kReady && resident_changed._revision == published &&
                    resident_changed._requested_revision == newer_reload + 1u && !resident_changed._last_update_failed &&
                    resident_changed._last_error.empty() && handle.Resolve().get() == object.get(),
                "resident source invalidation preserves exact current and published revision while clearing prior failure");
        Require(!registry.Publish(handle, std::make_shared<Object>("late old candidate"), {}, EAssetUpdateReason::kSourceChanged, newer_reload) &&
                    handle.Resolve().get() == object.get(), "source invalidation prevents an older requested candidate from publishing");
        registry.Unregister(guid);
        registry.MarkSourceChanged(handle);
        registry.MarkLoading(handle, newer_reload);
        registry.MarkLoadCancelled(handle, newer_reload);
        Require(!handle.IsValid(), "late request transitions cannot revive an unregistered identity");
    }

    void CheckTransactionAndLifetime()
    {
        const Guid owner("registry-owner"), child("registry-child"), removed("registry-removed");
        AssetHandle<Object> escaped;
        Ref<const AssetRegistryLifetime> escaped_token;
        {
            AssetRegistry registry;
            const AssetHandle<Object> owner_handle(registry.RegisterIdentity(owner));
            const AssetHandle<Object> child_handle(registry.RegisterIdentity(child));
            escaped = owner_handle;
            escaped_token = registry.GetLifetime();
            const std::array<AssetHandleBase, 2> handles{owner_handle, child_handle};
            auto first = Entry(owner, "old");
            first._dependencies.emplace_back(child, EAssetDependencyType::kRuntime);
            auto initial = registry.CommitGroup(owner, {first, Entry(child, "old"), Entry(removed, "obsolete")}, {},
                                                EAssetUpdateReason::kInitialLoad);
            Require(initial._success && initial._events.size() == 3u && initial._events[0]._batch_revision == initial._events[1]._batch_revision,
                    "group publication emits one common batch revision");
            const auto old = owner_handle.Resolve();
            const auto old_id = old->ID();
            const auto epoch = escaped_token->PublicationEpoch();
            auto invalid = Entry(owner, "invalid");
            invalid._expected_slot_generation = owner_handle._slot_generation + 1u;
            auto rejected = registry.CommitGroup(owner, {invalid, Entry(child, "invalid")}, {}, EAssetUpdateReason::kSourceChanged);
            Require(!rejected._success && owner_handle.Resolve() == old && child_handle.Resolve()->Name() == "old" &&
                        owner_handle.GetRevision() == 1u && escaped_token->PublicationEpoch() == epoch &&
                        registry.GetDependencies(owner_handle).size() == 1u && registry.FindCurrent(old_id)._guid == owner,
                    "failed group leaves objects, revisions, indices, edges and epoch unchanged");
            u32 group_calls = 0u, member_calls = 0u;
            bool reentrant_rejected = false;
            registry.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> events)
            {
                ++group_calls;
                const auto state = registry.ResolveGroup(handles);
                Require(events.size() == 2u && state[0]._object->Name() == "new" && state[1]._object->Name() == "new",
                        "group listener sees the complete committed group");
                auto nested = registry.CommitGroup(owner, {Entry(owner, "forbidden")}, {}, EAssetUpdateReason::kManualReimport);
                reentrant_rejected = !nested._success && nested._code == "reentrant_commit";
            });
            registry.AddPublishedListener([&](const AssetPublishedEvent &) { ++member_calls; });
            auto updated = Entry(owner, "new");
            updated._dependencies.emplace_back(child, EAssetDependencyType::kBuild);
            updated._dependencies.emplace_back(child, EAssetDependencyType::kRuntime);
            const std::array<Guid, 1> removals{removed};
            auto committed = registry.CommitGroup(owner, {updated, Entry(child, "new")}, removals, EAssetUpdateReason::kSourceChanged);
            Require(committed._success && committed._retired.size() == 3u && !registry.FindHandle(removed).IsValid() &&
                        old->Name() == "old" && registry.FindCurrent(old_id)._guid.IsEmpty(),
                    "group replacement preserves retained old versions and incrementally removes their current index");
            registry.NotifyPublishedGroup(committed._events);
            Require(group_calls == 1u && member_calls == 2u && reentrant_rejected &&
                        registry.GetDependencies(owner_handle)[0]._type == EAssetDependencyType::kBuildAndRuntime,
                    "one group notification, member notifications and merged dependency flags share one commit");
            bool worker_rejected = false;
            std::thread worker([&]
            {
                try { (void)registry.RegisterIdentity(Guid("worker-forbidden")); }
                catch (const std::logic_error &) { worker_rejected = true; }
            });
            worker.join();
            Require(worker_rejected && !registry.FindHandle(Guid("worker-forbidden")).IsValid(), "worker cannot mutate registry identity");
            bool listener_destroyed = false;
            auto probe = std::make_shared<RetirementProbe>();
            probe->_handle = owner_handle;
            probe->_destroyed = &listener_destroyed;
            const auto listener = registry.AddPublishedListener([probe](const AssetPublishedEvent &) {});
            probe.reset();
            registry.RemovePublishedListener(listener);
            Require(listener_destroyed, "last callback capture retires outside the read gate");
            bool object_destroyed = false;
            auto retiring = std::make_shared<RetiringObject>();
            retiring->_handle = owner_handle;
            retiring->_destroyed = &object_destroyed;
            AssetCommitEntry retiring_entry;
            retiring_entry._guid = owner;
            retiring_entry._object = retiring;
            auto retirement_commit = registry.CommitGroup(owner, {retiring_entry}, {}, EAssetUpdateReason::kSourceChanged);
            retiring_entry._object.reset();
            retiring.reset();
            auto retirement = registry.UnregisterGroup(std::span(&owner, 1u));
            Require(!object_destroyed && !owner_handle.IsValid(), "unregister returns ownership for caller retirement after outer locks");
            retirement.clear();
            Require(object_destroyed, "last payload reference retires outside registry locks");
            const auto replacement_identity = registry.RegisterIdentity(owner);
            Require(replacement_identity._index == owner_handle._index &&
                        replacement_identity._slot_generation != owner_handle._slot_generation && !owner_handle.IsValid() &&
                        replacement_identity.IsValid() && !replacement_identity.Resolve(),
                    "reused slot cannot revive an earlier generation handle");
        }
        Require(!escaped.IsValid() && !escaped.Resolve() && !escaped.ResolveMutableSnapshot() && escaped.GetRevision() == 0u &&
                    escaped_token->PublicationEpoch() > 0u, "escaped handle and epoch token remain safe after registry destruction");
    }

    void CheckConcurrentGroupRead()
    {
        AssetRegistry registry;
        const Guid owner("concurrent-owner"), child("concurrent-child");
        const std::array<AssetHandleBase, 2> handles{registry.RegisterIdentity(owner), registry.RegisterIdentity(child)};
        auto initial = registry.CommitGroup(owner, {Entry(owner, "0"), Entry(child, "0")}, {}, EAssetUpdateReason::kInitialLoad);
        std::atomic<bool> done{false}, coherent{true};
        std::atomic<u64> reads{0u};
        std::thread reader([&]
        {
            while (!done.load(std::memory_order_acquire))
            {
                const auto snapshot = registry.ResolveGroup(handles);
                if (!snapshot[0]._object || !snapshot[1]._object || snapshot[0]._object->Name() != snapshot[1]._object->Name() ||
                    snapshot[0]._state._revision != snapshot[1]._state._revision)
                {
                    coherent.store(false, std::memory_order_relaxed);
                }
                reads.fetch_add(1u, std::memory_order_release);
            }
        });
        while (reads.load(std::memory_order_acquire) == 0u)
        {
            std::this_thread::yield();
        }
        for (u32 iteration = 1u; iteration <= 100u; ++iteration)
        {
            const auto name = std::to_string(iteration);
            auto result = registry.CommitGroup(owner, {Entry(owner, name), Entry(child, name)}, {}, EAssetUpdateReason::kSourceChanged);
            if (!result._success)
            {
                coherent.store(false);
            }
        }
        done.store(true, std::memory_order_release);
        reader.join();
        Require(coherent.load() && reads.load() > 0u, "concurrent group readers observe only complete old or new versions");
    }

    void CheckReferenceAndSharedObject()
    {
        AssetRegistry registry;
        const Guid a("shared-a"), b("shared-b");
        auto shared = std::make_shared<Object>("shared");
        AssetCommitEntry first, second;
        first._guid = a;
        first._object = shared;
        second._guid = b;
        second._object = shared;
        auto result = registry.CommitGroup(a, {first, second}, {}, EAssetUpdateReason::kInitialLoad);
        Require(result._success && registry.FindCurrent(shared->ID())._guid == a, "reverse identity is deterministic for shared current payloads");
        registry.Unregister(a);
        Require(registry.FindCurrent(shared->ID())._guid == b, "removing one current identity preserves the other shared-object membership");
        AssetReferenceRuntime::SetBindingResolver([&](const Guid &guid, EAssetPinReason reason)
        {
            const auto handle = registry.FindHandle(guid);
            return AssetReferenceBinding{guid, handle, registry.AcquirePin(handle, reason)};
        });
        AssetRef<Object> reference;
        reference.Set(b, shared);
        Require(reference.Get() == shared, "AssetRef uses the explicit mutable snapshot query");
        registry.Unregister(b);
        Require(reference.IsMissing() && !reference.Get(), "persistent reference cannot fall back to an old unregistered payload");
        reference.Set(Guid::EmptyGuid(), shared);
        Require(!reference.IsAssigned() && !reference.Get(), "AssetRef rejects unregistered fallback ownership");
        Ref<Object> nonasset_owner = shared;
        Require(nonasset_owner == shared, "nonassets remain alive through their concrete strong owner");
        AssetReferenceRuntime::SetBindingResolver({});
    }

    void CheckClearAndStopRetirement()
    {
        AssetRegistry registry;
        const Guid guid("clear-retirement");
        const AssetHandle<Object> handle(registry.RegisterIdentity(guid));
        bool payload_destroyed = false, listener_destroyed = false;
        auto object = std::make_shared<RetiringObject>();
        object->_handle = handle;
        object->_destroyed = &payload_destroyed;
        AssetCommitEntry entry;
        entry._guid = guid;
        entry._object = object;
        auto committed = registry.CommitGroup(guid, {entry}, {}, EAssetUpdateReason::kInitialLoad);
        entry._object.reset();
        object.reset();
        auto probe = std::make_shared<RetirementProbe>();
        probe->_handle = handle;
        probe->_destroyed = &listener_destroyed;
        registry.AddPublishedListener([probe](const AssetPublishedEvent &) {});
        probe.reset();
        registry.Clear();
        Require(payload_destroyed && listener_destroyed && !handle.IsValid() && registry.QueryResident().empty(),
                "Clear retires last payload and callback refs outside the read gate and invalidates old handles");
        const auto replacement = registry.RegisterIdentity(guid);
        Require(replacement.IsValid() && !handle.IsValid() && replacement._slot_generation != handle._slot_generation,
                "Clear cannot revive an escaped handle when its index is reused");
        payload_destroyed = false;
        object = std::make_shared<RetiringObject>();
        object->_handle = replacement;
        object->_destroyed = &payload_destroyed;
        entry._object = object;
        auto restarted = registry.CommitGroup(guid, {entry}, {}, EAssetUpdateReason::kInitialLoad);
        entry._object.reset();
        object.reset();
        registry.Stop();
        Require(payload_destroyed && !replacement.IsValid() && !registry.FindHandle(guid).IsValid() && registry.QueryResident().empty(),
                "Stop invalidates lifetime before lock-free last payload destruction");
    }

#if defined(_WIN32) && defined(_DEBUG)
    thread_local long s_fail_after = -1;
    _CRT_ALLOC_HOOK s_previous_hook = nullptr;
    int __cdecl RejectAllocation(int operation, void *data, size_t bytes, int kind, long request, const unsigned char *file, int line)
    {
        // Debug STL moves allocate iterator proxies even inside noexcept constructors. Those terminate before a mutation can catch bad_alloc.
        // The size filter also excludes unrelated allocations of this size; report that boundary rather than claiming every allocation is covered.
        if (operation == _HOOK_ALLOC && kind != _CRT_BLOCK && bytes != sizeof(std::_Container_proxy) && s_fail_after >= 0)
        {
            if (s_fail_after-- == 0)
            {
                s_fail_after = -1;
                return 0;
            }
        }
        return s_previous_hook ? s_previous_hook(operation, data, bytes, kind, request, file, line) : 1;
    }
    class AllocationFailureScope final
    {
    public:
        explicit AllocationFailureScope(long successful_allocations)
        {
            s_previous_hook = _CrtSetAllocHook(RejectAllocation);
            s_fail_after = successful_allocations;
        }
        ~AllocationFailureScope()
        {
            s_fail_after = -1;
            _CrtSetAllocHook(s_previous_hook);
            s_previous_hook = nullptr;
        }
    };
    void CheckAllocationFailures()
    {
        std::cout << "registry_fault_excluded_allocation_size=" << sizeof(std::_Container_proxy) << std::endl;
        for (u32 mode = 0u; mode < 4u; ++mode)
        {
            u32 rejected = 0u;
            bool completed = false;
            for (long allocation = 0; allocation < 512; ++allocation)
            {
                AssetRegistry registry;
                const Guid owner("allocation-owner"), child("allocation-child"), removed("allocation-remove");
                const Guid added("allocation-added"), free("allocation-free");
                auto initial_owner = Entry(owner, "old");
                initial_owner._dependencies.emplace_back(child, EAssetDependencyType::kRuntime);
                auto initial = registry.CommitGroup(owner, {initial_owner, Entry(child, "old"), Entry(removed, "obsolete")}, {},
                                                    EAssetUpdateReason::kInitialLoad);
                const auto owner_handle = registry.FindHandle(owner), child_handle = registry.FindHandle(child), removed_handle = registry.FindHandle(removed);
                const auto free_handle = registry.RegisterIdentity(free);
                registry.Unregister(free);
                const auto old = owner_handle.Resolve(), old_child = child_handle.Resolve(), old_removed = removed_handle.Resolve();
                const auto operations = registry.OperationCounts();
                const auto epoch = registry.GetLifetime()->PublicationEpoch();
                auto next_owner = Entry(owner, "new");
                next_owner._dependencies.emplace_back(added, EAssetDependencyType::kBuild);
                Vector<AssetCommitEntry> candidates{next_owner, Entry(added, "new")};
                const std::array<Guid, 1> removed_group{removed};
                const std::array<Guid, 2> unregister_group{owner, removed};
                const AssetDependencyUpdate update{child, {{added, EAssetDependencyType::kRuntime}}};
                const std::array<Guid, 1> metadata_ids{added};
                const std::array<AssetDependencyUpdate, 2> metadata_updates{update, AssetDependencyUpdate{added, {{owner, EAssetDependencyType::kRuntime}}}};
                AssetRegistryCommitResult result;
                Vector<Ref<Object>> retirement;
                bool failed = false;
                try
                {
                    AllocationFailureScope failure(allocation);
                    if (mode == 0u)
                        result = registry.CommitGroup(owner, std::move(candidates), removed_group, EAssetUpdateReason::kSourceChanged, std::span(&update, 1u));
                    else if (mode == 1u)
                        retirement = registry.UnregisterGroup(unregister_group);
                    else if (mode == 2u)
                        registry.Clear();
                    else
                        result = registry.CommitMetadata(metadata_ids, metadata_updates, removed_group);
                }
                catch (const std::bad_alloc &)
                {
                    failed = true;
                }
                if (failed)
                {
                    ++rejected;
                    const auto after = registry.OperationCounts();
                    Require(owner_handle.Resolve() == old && child_handle.Resolve() == old_child && removed_handle.Resolve() == old_removed &&
                                !registry.FindHandle(added).IsValid() && owner_handle.GetRevision() == 1u && child_handle.GetRevision() == 1u &&
                                registry.FindCurrent(old->ID())._guid == owner && registry.QueryResident().size() == 3u &&
                                registry.GetDependencies(owner_handle).size() == 1u && registry.GetDependencies(owner_handle)[0]._guid == child &&
                                registry.GetDependencies(child_handle).empty() && registry.GetDependents(child_handle).size() == 1u &&
                                registry.GetLifetime()->PublicationEpoch() == epoch && after._slot_updates == operations._slot_updates &&
                                after._object_index_updates == operations._object_index_updates &&
                                after._dependency_edge_updates == operations._dependency_edge_updates,
                            "allocation failure preserves complete old slots, generations, identity/index/edges, counters and epoch");
                    continue;
                }
                completed = true;
                if (mode == 0u)
                {
                    const auto added_handle = registry.FindHandle(added);
                    Require(result._success && result._events.size() == 2u && owner_handle.GetRevision() == 2u && !removed_handle.IsValid() &&
                                child_handle.Resolve() == old_child && child_handle.GetRevision() == 1u &&
                                registry.GetDependencies(child_handle).size() == 1u && registry.GetDependencies(child_handle)[0]._guid == added &&
                                added_handle._index == free_handle._index && added_handle._slot_generation != free_handle._slot_generation,
                            "retry installs publication/removal and dependency-only updates atomically without advancing the external asset revision");
                }
                else if (mode == 1u)
                {
                    Require(!owner_handle.IsValid() && !removed_handle.IsValid() && child_handle.Resolve() == old_child && retirement.size() == 2u,
                            "unregister retry removes the requested group and returns exact retired snapshots");
                }
                else if (mode == 2u)
                {
                    Require(!owner_handle.IsValid() && !child_handle.IsValid() && !removed_handle.IsValid() && registry.QueryResident().empty(),
                            "Clear retry invalidates the entire old registry state");
                }
                else
                {
                    const auto added_handle = registry.FindHandle(added);
                    Require(result._success && result._events.empty() && owner_handle.Resolve() == old && owner_handle.GetRevision() == 1u &&
                                child_handle.Resolve() == old_child && child_handle.GetRevision() == 1u && !removed_handle.IsValid() &&
                                added_handle.IsValid() && !added_handle.Resolve() && added_handle.GetRevision() == 0u &&
                                registry.GetDependencies(child_handle)[0]._guid == added && registry.GetDependencies(added_handle)[0]._guid == owner,
                            "metadata retry installs unloaded identities and alias-derived edges without republishing resident assets");
                }
                break;
            }
            Require(completed && rejected > 0u, "Debug CRT injected real allocation failures inside each registry mutation path");
            std::cout << "registry_allocation_failure_mode=" << mode << " rejected_points=" << rejected << '\n';
        }
    }
#else
    void CheckAllocationFailures()
    {
        std::cout << "registry_allocation_failure_sweep=NOT_RUN requires Windows Debug CRT\n";
    }
#endif

    void CheckLinearOperations(u32 count)
    {
        AssetRegistry registry;
        Vector<AssetCommitEntry> entries;
        entries.reserve(count);
        Vector<Guid> identities;
        identities.reserve(count);
        for (u32 index = 0u; index < count; ++index)
        {
            auto entry = Entry(Guid(std::format("linear-{:05}", index)), "linear");
            if (index > 0u)
            {
                entry._dependencies.emplace_back(entries.back()._guid, EAssetDependencyType::kRuntime);
            }
            identities.push_back(entry._guid);
            entries.emplace_back(std::move(entry));
        }
        const auto owner = entries.front()._guid;
        auto result = registry.CommitGroup(owner, std::move(entries), {}, EAssetUpdateReason::kInitialLoad);
        const auto operations = registry.OperationCounts();
        Require(result._success && operations._slot_updates == count && operations._object_index_updates == count &&
                    operations._dependency_edge_updates == count - 1u && registry.QueryResident().size() == count,
                    "fixed-degree publication counts are linear without scanning prior residents");
        auto retired = registry.UnregisterGroup(identities);
        const auto removed_operations = registry.OperationCounts();
        Require(retired.size() == count && registry.QueryResident().empty() &&
                    removed_operations._slot_updates - operations._slot_updates == count &&
                    removed_operations._object_index_updates - operations._object_index_updates == count &&
                    removed_operations._dependency_edge_updates - operations._dependency_edge_updates == count - 1u,
                "fixed-degree removal counts remain linear and retire all current snapshots outside the gate");
        std::cout << "registry_count=" << count << " slot_updates=" << operations._slot_updates << " object_index_updates="
                  << operations._object_index_updates << " edge_updates=" << operations._dependency_edge_updates << '\n';
    }
}

int main()
{
    try
    {
        CheckLoadStateTransitions();
        CheckTransactionAndLifetime();
        CheckConcurrentGroupRead();
        CheckReferenceAndSharedObject();
        CheckClearAndStopRetirement();
        CheckAllocationFailures();
        CheckLinearOperations(1000u);
        CheckLinearOperations(10000u);
        std::cout << "AssetRegistrySmoke PASS checks=" << s_checks << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "AssetRegistrySmoke FAIL: " << error.what() << '\n';
        return 1;
    }
}
