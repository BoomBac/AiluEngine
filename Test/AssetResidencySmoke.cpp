#include "Assets/AssetRef.h"
#include "Objects/Type.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Graph/GraphAsset.h"
#include "Animation/AnimationControllerAsset.h"
#include "Animation/Clip.h"
#include "Render/2D/SpriteAtlas.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;
    void Require(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }
    void Write(const Path &path, const String &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        stream.write(text.data(), text.size());
        Require(stream.good(), "write isolated residency fixture");
    }
    Guid Register(AssetSystem &resources, const String &uri, const Type *type, String fields = {}, Vector<AssetDependency> dependencies = {})
    {
        const auto guid = Guid::Generate();
        String edges;
        for (const auto &edge : dependencies)
        {
            if (!edges.empty())
            {
                edges += ',';
            }
            edges += "{\"_guid\":\"" + edge._guid.ToString() + "\",\"_type\":\"kRuntime\"}";
        }
        Write(AssetSystem::GetResSysPath(uri), "{\"_header\":{\"_format_version\":1,\"_guid\":\"" + guid.ToString() +
            "\",\"_asset_type\":\"" + type->FullName() + "\",\"_asset_name\":\"Residency\",\"_dependencies\":[" + edges + "]}" + (fields.empty() ? String{} : "," + fields) + "}");
        const auto result = resources.Authoring().RegisterDocument(uri, type);
        Require(result._success && result._guid == guid && !resources.GetHandle<Object>(guid).ResolveMutableSnapshot(), "metadata-only registration has no resident payload");
        return guid;
    }
    void Pump(AssetSystem &resources, AssetLoadTicket ticket)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (!resources.QueryLoad(ticket).IsTerminal())
        {
            resources.Tick(0.0f);
            Require(std::chrono::steady_clock::now() < deadline, "request terminates before residency test deadline");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    struct BackgroundGate
    {
        std::atomic<u32> _entered{0u};
        std::promise<void> _release;
        Vector<std::future<void>> _tasks;
        bool _released = false;
        BackgroundGate()
        {
            const auto resume = _release.get_future().share();
            const auto count = Core::ThreadPool::Get().ThreadNum();
            for (u32 index = 0u; index < count; ++index)
            {
                _tasks.emplace_back(Core::ThreadPool::Get().Enqueue([this, resume]()
                {
                    _entered.fetch_add(1u, std::memory_order_release);
                    resume.wait();
                }));
            }
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (_entered.load(std::memory_order_acquire) != count && std::chrono::steady_clock::now() < deadline)
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (_entered.load(std::memory_order_acquire) != count)
            {
                Release();
                throw std::runtime_error("residency worker gate did not start");
            }
        }
        void Release()
        {
            if (!_released)
            {
                _released = true;
                _release.set_value();
                for (auto &task : _tasks)
                {
                    task.get();
                }
            }
        }
        ~BackgroundGate() { Release(); }
    };
    void CheckPinValueSemantics()
    {
        AssetResidencyPin escaped;
        AssetHandleBase old_handle;
        {
            AssetRegistry registry;
            const auto guid = Guid::Generate();
            const auto handle = registry.RegisterIdentity(guid);
            old_handle = handle;
            Require(registry.QueryResidency(handle)._pin_count == 0u, "a handle is nonowning and creates no residency demand");
            auto pin = registry.AcquirePin(handle);
            Require(pin.IsActive() && registry.QueryResidency(handle)._pin_count == 1u, "new owner pin accounts one consumer");
            const u64 demanded_epoch = registry.ResidencyEpoch();
            auto copied = pin;
            Require(registry.QueryResidency(handle)._pin_count == 2u, "copy creates exactly one demand");
            Require(registry.ResidencyEpoch() == demanded_epoch, "copying an already demanded group does not invalidate residency observation");
            copied = copied;
            pin = pin;
            Require(registry.QueryResidency(handle)._pin_count == 2u, "copy self-assignment has no net effect");
            auto moved = std::move(copied);
            Require(!copied && moved && registry.QueryResidency(handle)._pin_count == 2u, "move transfers demand without increment");
            Vector<AssetResidencyPin> pins;
            pins.push_back(pin);
            pins.push_back(std::move(moved));
            pins.reserve(64u);
            Require(!moved && registry.QueryResidency(handle)._pin_count == 3u, "container relocation preserves exact pin count");
            pins.erase(pins.begin());
            Require(registry.QueryResidency(handle)._pin_count == 2u, "container erase releases one demand");
            auto worker = std::async(std::launch::async, [pin]() mutable
            {
                auto worker_copy = pin;
                Require(worker_copy.IsActive(), "worker may copy existing residency demand without owner access");
                worker_copy.Reset();
                pin.Reset();
            });
            worker.get();
            Require(registry.QueryResidency(handle)._pin_count == 2u, "worker copies and late release balance without creating a request");
            pins.clear();
            auto dependency = registry.AcquirePin(handle, EAssetPinReason::kDependency);
            auto keep = registry.AcquirePin(handle, EAssetPinReason::kExplicitKeep);
            const auto reasons = registry.QueryResidency(handle);
            Require(reasons._counts[static_cast<size_t>(EAssetPinReason::kConsumer)] == 1u &&
                    reasons._counts[static_cast<size_t>(EAssetPinReason::kDependency)] == 1u &&
                    reasons._counts[static_cast<size_t>(EAssetPinReason::kExplicitKeep)] == 1u, "demand reasons are counted independently");
            escaped = pin;
            pin.Reset();
            dependency.Reset();
            keep.Reset();
            registry.Clear();
            Require(!escaped.IsActive() && !handle.IsValid(), "clear invalidates escaped demand and identity");
            const auto replacement = registry.RegisterIdentity(guid);
            auto new_pin = registry.AcquirePin(replacement);
            escaped.Reset();
            Require(new_pin.IsActive() && registry.QueryResidency(replacement)._pin_count == 1u &&
                        replacement._slot_generation != handle._slot_generation, "old generation release cannot decrement a replacement slot");
            escaped = std::move(new_pin);
        }
        Require(!old_handle.IsValid() && !escaped.IsActive(), "late pin survives registry destruction as inactive independent control");
        escaped.Reset();
        Require(!escaped, "late destructor/reset accesses no destroyed registry or allocator");
    }
    void CheckAssetRefValueSemantics()
    {
        AssetRef<Object> escaped;
        {
            AssetRegistry registry;
            const auto guid = Guid::Generate();
            const auto handle = registry.RegisterIdentity(guid);
            auto object = std::make_shared<Object>("Exact snapshot");
            Require(registry.Publish(handle, object, {}), "publish exact snapshot for AssetRef value semantics");
            AssetReferenceRuntime::SetBindingResolver([&](const Guid &requested, EAssetPinReason reason)
            {
                const auto identity = registry.FindHandle(requested);
                return AssetReferenceBinding{requested, identity, registry.AcquirePin(identity, reason)};
            });
            AssetRef<Object> a;
            a.SetGuid(guid);
            auto b = a;
            b = b;
            auto c = std::move(b);
            Require(!b.IsAssigned() && c.Get() == object && registry.QueryResidency(handle)._pin_count == 2u,
                    "AssetRef copy/self-copy/move preserve identity snapshot and exact demand");
            Vector<AssetRef<Object>> references;
            references.push_back(c);
            references.reserve(128u);
            c = a;
            c = std::move(c);
            Require(registry.QueryResidency(handle)._pin_count == 3u, "AssetRef container relocation and assignment do not double-pin or release self");
            references.clear();
            a.Reset();
            escaped = std::move(c);
            Require(registry.QueryResidency(handle)._pin_count == 1u, "AssetRef move assignment transfers one remaining consumer");
            auto exact = escaped.Resolve();
            Require(exact == object && registry.QueryResidency(handle)._pin_count == 1u, "exact Ref resolve adds no business pin");
            AssetReferenceRuntime::SetBindingResolver({});
        }
        Require(escaped.IsAssigned() && escaped.IsMissing() && !escaped.Get(), "escaped AssetRef safely preserves stale identity after registry destruction");
        escaped.Reset();
    }
    void CheckAcquireNoImplicitIO(AssetSystem &resources)
    {
        const auto guid = Register(resources, "project://acquire.alasset", GraphAsset::StaticType());
        const auto handle = resources.GetHandle<GraphAsset>(guid);
        const auto before = resources.LoadDiagnostics()._prepare_count;
        auto identity_pin = resources.PinAsset(guid, EAssetPinReason::kExplicitKeep);
        Require(identity_pin && !handle.Resolve() && resources.LoadDiagnostics()._prepare_count == before, "identity-only pin does not request payload IO");
        auto acquired = resources.Acquire<GraphAsset>(guid);
        auto copied = acquired;
        static_cast<void>(copied.Resolve());
        Require(acquired.IsAssigned() && !acquired.Get() && resources.LoadDiagnostics()._prepare_count == before,
                "Acquire is nonblocking and copying/Resolve do not pump pending IO");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (!acquired.Get())
        {
            resources.Tick(0.0f);
            Require(std::chrono::steady_clock::now() < deadline, "Acquire eventually resolves through owner tick and existing loader");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Require(resources.LoadDiagnostics()._prepare_count == before + 1u && acquired.Get() == copied.Get(), "copied demand shares one physical load and current version");
        acquired.Reset();
        copied.Reset();
        identity_pin.Reset();
        resources.EvictUnused();
    }

    void CheckDiagnosticsAreReadOnly(AssetSystem &resources)
    {
        const auto guid = Register(resources, "project://diagnostics-unloaded.alasset", GraphAsset::StaticType());
        const auto epoch_before = resources.GetAssetRegistry().ResidencyEpoch();
        const auto loads_before = resources.LoadDiagnostics();
        const auto snapshot = resources.GetAssetDiagnostics(false);
        const auto loads_after = resources.LoadDiagnostics();

        const auto entry = std::find_if(snapshot._assets.begin(), snapshot._assets.end(), [&](const AssetDiagnosticEntry &item)
        {
            return item._guid == guid;
        });
        Require(entry != snapshot._assets.end() && !entry->_resident && !entry->_evictable && entry->_state == EAssetLoadState::kUnloaded,
                "diagnostic query reports unloaded registered metadata without resolving payload");
        Require(snapshot._stats._registered_count == resources.Database().Size(), "diagnostic registered count matches catalog size");
        Require(resources.GetAssetRegistry().ResidencyEpoch() == epoch_before && loads_after._prepare_count == loads_before._prepare_count &&
                    loads_after._commit_count == loads_before._commit_count,
                "diagnostic query does not pin or start asset loading");
    }
    void CheckGroupAndSnapshots(AssetSystem &resources)
    {
        const auto child = Guid::Generate();
        const auto owner = Register(resources, "project://group.alasset", Render::SpriteAtlas::StaticType(),
            "\"_sprites\":[{\"_guid\":\"" + child.ToString() + "\",\"_name\":\"Pinned child\"}]");
        auto a = resources.Load<Render::SpriteAtlas>(owner);
        const auto alias = Guid::Generate();
        Require(const_cast<AssetDatabase &>(resources.Database()).RegisterAlias(alias, child, owner, Render::Sprite::StaticType())._success,
                "transient Catalog alias installed after owner publication points at the existing child group");
        auto b = resources.Load<Render::Sprite>(alias);
        const auto owner_handle = resources.GetHandle<Render::SpriteAtlas>(owner);
        const auto child_handle = resources.GetHandle<Render::Sprite>(child);
        std::cout << "RESIDENCY_GROUP a_assigned=" << a.IsAssigned() << " a_resolved=" << static_cast<bool>(a.Get())
                  << " b_assigned=" << b.IsAssigned() << " b_resolved=" << static_cast<bool>(b.Get())
                  << " owner_pins=" << resources.GetAssetRegistry().QueryResidency(owner_handle)._pin_count << '\n';
        Require(a.Get() && b.Get() && resources.GetAssetRegistry().QueryResidency(owner_handle)._pin_count == 2u,
                "owner and aliased child consumers aggregate into exactly one canonical control");
        const auto revision = owner_handle.GetRevision();
        auto exact = a.Get();
        a.Reset();
        resources.EvictUnused();
        Require(owner_handle.Resolve() == exact && b.Get() && child_handle.GetRevision() == revision,
                "releasing A cannot evict shared B or its complete group");
        b.Reset();
        resources.EvictUnused();
        const auto preserved_alias = resources.Database().Find(alias);
        Require(owner_handle.IsValid() && child_handle.IsValid() && !owner_handle.Resolve() && !child_handle.Resolve() &&
                    owner_handle.ReadState()._state == EAssetLoadState::kUnloaded && owner_handle.GetRevision() > revision &&
                    preserved_alias && preserved_alias->_guid == child, "last-pin eviction preserves identity alias child locator and advances revisions");
        Require(exact && exact->Sprites().size() == 1u, "old concrete snapshot remains usable after cache eviction");
        // SpriteAtlas has no persisted legacy-alias field; owner reload correctly rebuilds aliases from its document.
        // This transient alias checks eviction preservation above. Reload uses the persistent canonical child locator.
        auto reloaded = resources.Load<Render::Sprite>(child);
        Require(reloaded.Get() && owner_handle.GetRevision() > revision + 1u && reloaded.Get() != exact->Sprites().front(),
                "same pipeline reloads an evicted child as a genuinely new owner group version");
        const auto before = resources.LoadDiagnostics()._prepare_count;
        for (u32 iteration = 0u; iteration < 10u; ++iteration)
        {
            static_cast<void>(reloaded.Resolve());
            static_cast<void>(reloaded.Handle());
        }
        Require(resources.LoadDiagnostics()._prepare_count == before, "Resolve and Handle do not issue IO or new loads");
        reloaded.Reset();
        exact.reset();
        resources.EvictUnused();
    }
    void CheckGraceBudgetAndCycles(AssetSystem &resources)
    {
        const auto guid = Register(resources, "project://cycles.alasset", GraphAsset::StaticType());
        const auto handle = resources.GetHandle<GraphAsset>(guid);
        AssetResidencyBudget budget;
        budget._grace_seconds = 0.03;
        resources.SetResidencyBudget(budget);
        auto consumer = resources.Load<GraphAsset>(guid);
        consumer.Reset();
        resources.Tick(0.0f);
        Require(handle.Resolve() != nullptr, "automatic trim starts grace conservatively at owner observation");
        consumer = resources.Load<GraphAsset>(guid);
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
        resources.Tick(0.0f);
        Require(handle.Resolve() != nullptr, "reacquisition cancels grace while demand is active");
        consumer.Reset();
        resources.Tick(0.0f);
        Require(handle.Resolve() != nullptr, "release after reacquire starts a new grace interval");
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
        resources.Tick(0.0f);
        Require(!handle.Resolve(), "automatic owner tick evicts after newly observed last-use grace");
        budget._grace_seconds = 10.0;
        resources.SetResidencyBudget(budget);
        u64 previous_revision = handle.GetRevision();
        for (u32 iteration = 0u; iteration < 20u; ++iteration)
        {
            auto pin = resources.Load<GraphAsset>(guid);
            auto snapshot = pin.Get();
            Weak<GraphAsset> weak = snapshot;
            Require(snapshot && handle.GetRevision() > previous_revision, "each reloaded cycle publishes a newer version");
            previous_revision = handle.GetRevision();
            pin.Reset();
            resources.EvictUnused();
            Require(!handle.Resolve() && !weak.expired(), "eviction removes current while an exact consumer remains live");
            snapshot.reset();
            Require(weak.expired(), "cycle concrete payload is destroyed after its actual final owner releases");
            Require(resources.GetAssetRegistry().QueryResidency(handle)._pin_count == 0u, "cycle leaves no stale residency count");
            previous_revision = handle.GetRevision();
        }
        auto keep = resources.Load<GraphAsset>(guid);
        auto explicit_keep = resources.PinAsset(guid, EAssetPinReason::kExplicitKeep);
        keep.Reset();
        resources.EvictUnused();
        Require(handle.Resolve() && resources.GetAssetRegistry().QueryResidency(handle)._pin_count == 1u,
                "explicit keep blocks forced trim even without consumer demand");
        explicit_keep.Reset();
        resources.EvictUnused();
        Require(!handle.Resolve(), "explicit keep release makes group collectible");
    }
    void CheckStableTickObservations(AssetSystem &resources)
    {
        AssetResidencyBudget budget;
        budget._grace_seconds = 3600.0;
        resources.SetResidencyBudget(budget);
        const auto guid = Register(resources, "project://stable-tick.alasset", GraphAsset::StaticType());
        auto consumer = resources.Load<GraphAsset>(guid);
        const auto handle = consumer.Handle();
        Require(consumer.Get() != nullptr, "stable tick fixture is a genuinely loaded asset");
        resources.Tick(0.0f);
        resources.Tick(0.0f);
        const u64 pinned_scans = resources.ResidencyDiagnostics()._trim_scan_count;
        for (u32 index = 0u; index < 128u; ++index)
        {
            auto copy = consumer;
            copy.Reset();
            resources.Tick(0.0f);
        }
        Require(resources.ResidencyDiagnostics()._trim_scan_count == pinned_scans,
                "unchanged owner ticks and nonzero pin copies perform no resident scans");
        auto release = std::async(std::launch::async, [consumer = std::move(consumer)]() mutable { consumer.Reset(); });
        release.get();
        resources.Tick(0.0f);
        const u64 unused_scans = resources.ResidencyDiagnostics()._trim_scan_count;
        Require(unused_scans > pinned_scans && handle.Resolve(), "worker last-pin release is observed on the next tick and starts grace");
        for (u32 index = 0u; index < 128u; ++index)
        {
            resources.Tick(0.0f);
        }
        Require(resources.ResidencyDiagnostics()._trim_scan_count == unused_scans && handle.Resolve(),
                "unused unchanged assets need no resident rescan before their grace deadline");
        auto &registry = Ailu::AssetSystemTestAccess::Registry(resources);
        const u64 requested_revision = registry.MarkUpdating(handle);
        resources.Tick(0.0f);
        Require(resources.ResidencyDiagnostics()._trim_scan_count > unused_scans && handle.Resolve(),
                "Reloading state invalidates observation and retains its current payload");
        registry.MarkLoadCancelled(handle, requested_revision);
        resources.Tick(0.0f);
        budget._grace_seconds = 0.03;
        resources.SetResidencyBudget(budget);
        resources.Tick(0.0f);
        Require(handle.Resolve() != nullptr, "returning to Ready restarts observation without prematurely consuming grace");
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
        resources.Tick(0.0f);
        Require(!handle.Resolve(), "grace expiry triggers collection without any additional state or pin mutation");
        budget._grace_seconds = 10.0;
        resources.SetResidencyBudget(budget);
    }
    void CheckObservationBatch(AssetSystem &resources)
    {
        AssetResidencyBudget budget;
        budget._grace_seconds = 3600.0;
        resources.SetResidencyBudget(budget);
        const auto clean_guid = Register(resources, "project://batch-clean.alasset", GraphAsset::StaticType());
        const auto dirty_guid = Register(resources, "project://batch-dirty.alasset", GraphAsset::StaticType());
        auto clean = resources.Load<GraphAsset>(clean_guid);
        auto dirty = resources.Load<GraphAsset>(dirty_guid);
        const auto clean_handle = clean.Handle();
        const auto dirty_handle = dirty.Handle();
        Require(clean.Get() && dirty.Get(), "batch fixture has two resident assets");
        resources.Authoring().MarkModified(dirty_guid);
        dirty.Reset();
        resources.Tick(0.0f);
        const auto scans = resources.ResidencyDiagnostics()._trim_scan_count;
        const auto outer = resources.BeginResidencyObservationBatch();
        const auto inner = resources.BeginResidencyObservationBatch();
        Require(outer != 0u && inner != 0u && outer != inner, "batch tokens are distinct");
        for (u32 index = 0u; index < 8u; ++index)
        {
            resources.Tick(0.0f);
        }
        Require(resources.ResidencyDiagnostics()._trim_scan_count == scans, "automatic scans are deferred inside a batch");
        resources.EndResidencyObservationBatch(inner);
        resources.EndResidencyObservationBatch(inner);
        resources.EndResidencyObservationBatch(UINT64_MAX);
        resources.Tick(0.0f);
        Require(resources.ResidencyDiagnostics()._trim_scan_count == scans, "nested and stale tokens cannot end the outer batch");
        resources.EvictUnused();
        Require(resources.ResidencyDiagnostics()._trim_scan_count > scans && clean_handle.Resolve() && dirty_handle.Resolve(),
                "forced trim remains active and protects pinned and dirty assets");
        budget._cpu_payload_budget_bytes = 1u;
        resources.SetResidencyBudget(budget);
        const auto before_budget = resources.ResidencyDiagnostics()._trim_scan_count;
        resources.Tick(0.0f);
        Require(resources.ResidencyDiagnostics()._trim_scan_count > before_budget && clean_handle.Resolve() && dirty_handle.Resolve(),
                "enabled budget continues observing during a batch and preserves protected assets");
        budget._cpu_payload_budget_bytes = 0u;
        resources.SetResidencyBudget(budget);
        resources.EndResidencyObservationBatch(outer);
        const auto before_end = resources.ResidencyDiagnostics()._trim_scan_count;
        resources.Tick(0.0f);
        const auto after_end = resources.ResidencyDiagnostics()._trim_scan_count;
        Require(after_end == before_end + 1u, "last token schedules exactly one scan at the next stable tick");
        resources.Tick(0.0f);
        Require(resources.ResidencyDiagnostics()._trim_scan_count == after_end, "completed batch does not scan again without changes");
        clean.Reset();
        Require(resources.Authoring().Save(dirty_guid), "batch dirty fixture saves normally");
        resources.EvictUnused();
    }
    void CheckGraceReacquireFromEvictionCallback(AssetSystem &resources)
    {
        const auto left = Register(resources, "project://callback-grace-left.alasset", GraphAsset::StaticType());
        const auto right = Register(resources, "project://callback-grace-right.alasset", GraphAsset::StaticType());
        const auto first = left < right ? left : right;
        const auto second = left < right ? right : left;
        auto first_pin = resources.Load<GraphAsset>(first);
        auto second_pin = resources.Load<GraphAsset>(second);
        const auto first_handle = first_pin.Handle();
        const auto second_handle = second_pin.Handle();
        Require(first_pin.Get() && second_pin.Get(), "callback grace fixture has two genuinely Ready Graph assets");
        first_pin.Reset();
        second_pin.Reset();
        AssetResidencyBudget budget;
        budget._grace_seconds = 0.03;
        resources.SetResidencyBudget(budget);
        u32 callback_count = 0u;
        bool reacquired_ready = false;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._reason != EAssetUpdateReason::kEvicted || event._guid != first)
            {
                return;
            }
            ++callback_count;
            auto reacquired = resources.Acquire<GraphAsset>(second);
            reacquired_ready = reacquired.IsAssigned() && reacquired.Get() != nullptr;
            reacquired.Reset();
        });
        resources.Tick(0.0f);
        Require(first_handle.Resolve() && second_handle.Resolve(), "same owner tick starts both unused grace intervals without evicting them");
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
        resources.Tick(0.0f);
        Require(callback_count == 1u && reacquired_ready && !first_handle.Resolve() && second_handle.Resolve(),
                "A eviction callback reacquire/reset invalidates B's stale candidate timer so B cannot be grace-evicted in that same trim");
        resources.Tick(0.0f);
        Require(second_handle.Resolve() && second_handle.ReadState()._state == EAssetLoadState::kReady,
                "next owner tick starts a fresh grace interval after callback reacquisition and release");
        std::this_thread::sleep_for(std::chrono::milliseconds(45));
        resources.Tick(0.0f);
        Require(!second_handle.Resolve() && second_handle.ReadState()._state == EAssetLoadState::kUnloaded,
                "B is reclaimed only after its newly observed grace interval elapses");
        resources.RemovePublishedListener(listener);
        resources.SetResidencyBudget({});
    }
    void CheckVersionDependencyLifetime(AssetSystem &resources)
    {
        const auto leaf = Register(resources, "project://dependency-leaf.alasset", GraphAsset::StaticType(),
            "\"_schema_type\":\"Residency payload deliberately exceeds small string inline storage\"");
        const auto middle = Register(resources, "project://dependency-middle.alasset", GraphAsset::StaticType(), {}, {{leaf, EAssetDependencyType::kRuntime}});
        const auto parent = Register(resources, "project://dependency-parent.alasset", GraphAsset::StaticType(), {}, {{middle, EAssetDependencyType::kRuntime}});
        auto consumer = resources.Load<GraphAsset>(parent);
        auto old_version = consumer.Get();
        const auto middle_handle = resources.GetHandle<GraphAsset>(middle);
        const auto leaf_handle = resources.GetHandle<GraphAsset>(leaf);
        Require(old_version && middle_handle.Resolve() && leaf_handle.Resolve(), "Required DAG fully materializes before consumer publication");
        Require(resources.ReloadAsset(parent) && consumer.Get() != old_version, "same identity reload publishes V2 while concrete V1 survives");
        consumer.Reset();
        resources.EvictUnused();
        resources.EvictUnused();
        Require(middle_handle.Resolve() && leaf_handle.Resolve() && resources.GetAssetRegistry().QueryResidency(middle_handle)._pin_count > 0u,
                "retired V1 retains its Required dependency demand after V2 and parent current are evicted");
        old_version.reset();
        for (u32 iteration = 0u; iteration < 4u; ++iteration)
        {
            resources.EvictUnused();
        }
        Require(!middle_handle.Resolve() && !leaf_handle.Resolve(), "last concrete V1 release permits bounded next-trim DAG reclamation");
        const auto optional = Register(resources, "project://ondemand-clip.alasset", AnimationClip::StaticType());
        const auto controller = Register(resources, "project://ondemand-controller.alasset", AnimationControllerAsset::StaticType(),
            "\"_states\":[{\"_name\":\"Idle\",\"_motion\":{\"_asset\":\"" + optional.ToString() + "\"}}]", {{optional, EAssetDependencyType::kRuntime}});
        auto control = resources.Load<AnimationControllerAsset>(controller);
        Require(control.Get() && !resources.GetHandle<Object>(optional).ResolveMutableSnapshot() &&
                    resources.GetAssetRegistry().QueryResidency(resources.GetHandle<AnimationClip>(optional))._pin_count == 0u,
                "OnDemand document edge neither preloads nor pins unused clip");
        control.Reset();
        resources.EvictUnused();
        auto pinned = resources.Load<GraphAsset>(leaf);
        AssetResidencyBudget budget;
        budget._cpu_payload_budget_bytes = 1u;
        resources.SetResidencyBudget(budget);
        resources.Tick(0.0f);
        const auto blocked = resources.ResidencyDiagnostics();
        Require(leaf_handle.Resolve() && blocked._blocked_cpu_payload_bytes > 1u, "unreachable CPU budget reports pinned payload as blocked instead of releasing it");
        pinned.Reset();
        resources.Tick(0.0f);
        Require(!leaf_handle.Resolve(), "budget pressure may reclaim unused payload without waiting for grace");
        resources.SetResidencyBudget({});
    }
    void CheckEditing(AssetSystem &resources)
    {
        const auto guid = Register(resources, "project://dirty.alasset", GraphAsset::StaticType());
        auto pin = resources.Load<GraphAsset>(guid);
        const auto handle = pin.Handle();
        resources.Authoring().MarkModified(guid);
        pin.Reset();
        resources.EvictUnused();
        Require(handle.Resolve() && resources.Authoring().EditState(guid).IsDirty(), "dirty asset is retained after Inspector consumer closes");
        const auto dirty_object_id = handle.Resolve()->ID();
        const auto dirty_revision = handle.GetRevision();
        resources.Unregister(guid);
        Require(handle.IsValid() && handle.Resolve() && handle.Resolve()->ID() == dirty_object_id && handle.GetRevision() == dirty_revision &&
                    resources.Database().Find(guid).has_value() && resources.Authoring().EditState(guid).IsDirty(),
                "default Unregister refuses to discard dirty current identity payload or edit state without explicit invalidation");
        const auto revision = handle.GetRevision();
        Require(!resources.ReloadAsset(guid) && handle.GetRevision() == revision, "reload cannot silently replace unsaved dirty current");
        Require(resources.Authoring().Save(guid), "explicit save writes dirty asset successfully");
        resources.EvictUnused();
        Require(!handle.Resolve() && !resources.Authoring().EditState(guid).IsDirty(), "save removes dirty demand and permits eviction");
        auto session = resources.Authoring().BeginEdit(guid);
        Require(session && session->_working, "real edit session clones the current Graph payload");
        resources.EvictUnused();
        Require(handle.Resolve() && resources.GetAssetRegistry().QueryResidency(handle)._pin_count > 0u,
                "edit session retains residency independently of transient snapshot and Inspector visibility");
        const auto clean_revision = handle.GetRevision();
        Require(!resources.ReloadAsset(guid) && handle.GetRevision() == clean_revision,
                "clean active edit session rejects reload rather than invalidating its authoring base");
        session.reset();
        Require(resources.ReloadAsset(guid) && handle.GetRevision() > clean_revision,
                "closing clean edit session permits a new normal reload");
        resources.EvictUnused();
        Require(!handle.Resolve(), "closing clean edit session releases only its own demand");
    }
    void CheckInFlightMountShutdown(AssetSystem &resources, const AssetSystemInitConfig &config)
    {
        const auto guid = Register(resources, "project://inflight.alasset", GraphAsset::StaticType());
        const auto handle = resources.GetHandle<GraphAsset>(guid);
        const auto ticket = resources.RequestLoad(guid, GraphAsset::StaticType());
        resources.EvictUnused();
        Pump(resources, ticket);
        Require(resources.QueryLoad(ticket)._state == EAssetRequestState::kReady && handle.Resolve(), "forced trim cannot invalidate a demanded in-flight load");
        resources.ReleaseLoad(ticket);
        auto last_known_good = resources.GetHandle<GraphAsset>(guid).ResolveMutableSnapshot();
        const auto reload_revision = handle.GetRevision();
        const auto before_cancel = resources.LoadDiagnostics();
        {
            BackgroundGate gate;
            const auto reload = resources.RequestReload(guid);
            resources.Tick(0.0f);
            Require(resources.LoadDiagnostics()._running > 0u && handle.ReadState()._state == EAssetLoadState::kReloading,
                    "reload really dispatches a prepare behind the deterministic worker gate");
            resources.EvictUnused();
            Require(handle.Resolve() == last_known_good && handle.GetRevision() == reload_revision,
                    "forced trim preserves last-known-good current during a demanded reload");
            resources.CancelLoad(reload);
            Require(resources.QueryLoad(reload)._state == EAssetRequestState::kCancelled, "reload waiter cancellation is explicit before release");
            resources.ReleaseLoad(reload);
            resources.EvictUnused();
            Require(!handle.Resolve() && handle.GetRevision() == reload_revision + 1u,
                    "cancelled reload releases in-flight demand and allows current eviction");
            gate.Release();
        }
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (resources.LoadDiagnostics()._running > 0u)
        {
            resources.Tick(0.0f);
            Require(std::chrono::steady_clock::now() < deadline, "cancelled reload completion drains before deadline");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Require(!handle.Resolve() && handle.GetRevision() == reload_revision + 1u &&
                    resources.LoadDiagnostics()._commit_count == before_cancel._commit_count &&
                    resources.LoadDiagnostics()._discarded_completions > before_cancel._discarded_completions &&
                    resources.GetAssetRegistry().QueryResidency(handle)._pin_count == 0u,
                "actual late cancelled prepare cannot republish evicted current or retain stale pins");
        last_known_good.reset();
        auto pin = resources.Load<GraphAsset>(guid);
        Require(resources.Authoring().SaveDatabase(EAssetDomain::kProject), "remount identity is persisted before explicit project unload");
        const auto old_batch = resources.BeginResidencyObservationBatch();
        Require(old_batch != 0u, "pre-unmount batch is active");
        resources.UnmountProject();
        Require(!handle.IsValid() && !pin.Get(), "explicit project unmount invalidates escaped old project identity");
        AssetSystemProjectMountConfig mount;
        mount._project_root = config._project_root;
        mount._project_asset_root = config._project_asset_root;
        mount._project_library_root = config._project_library_root;
        mount._project_database_path = config._project_database_path;
        mount._cache_root = config._cache_root;
        Require(resources.MountProject(mount) == 0 && resources.Authoring().RegisterDocument("project://inflight.alasset")._success,
                "remount restores same persistent GUID through metadata registration");
        auto current = resources.Load<GraphAsset>(guid);
        const auto new_batch = resources.BeginResidencyObservationBatch();
        Require(new_batch != 0u && new_batch != old_batch, "remount uses a fresh batch token");
        const auto before_stale_end = resources.ResidencyDiagnostics()._trim_scan_count;
        resources.EndResidencyObservationBatch(old_batch);
        resources.Tick(0.0f);
        Require(resources.ResidencyDiagnostics()._trim_scan_count == before_stale_end, "unmounted token cannot end a new batch");
        resources.EndResidencyObservationBatch(new_batch);
        pin.Reset();
        const auto new_handle = current.Handle();
        Require(current.Get() && resources.GetAssetRegistry().QueryResidency(new_handle)._pin_count == 1u,
                "old project demand release does not affect new mount control");
        resources.BeginShutdown();
        auto denied = resources.Acquire<GraphAsset>(guid);
        Require(!denied.IsAssigned(), "BeginShutdown rejects new residency demand");
        resources.Drain();
        resources.ReleaseRuntimeResources();
        Require(!new_handle.IsValid() && !current.Get(), "shutdown invalidates identity before escaped AssetRef destruction");
        current.Reset();
    }
}
int main(int argc, char **argv)
{
    using namespace Ailu;
    namespace fs = std::filesystem;
    if (argc != 2)
    {
        return 2;
    }
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
    {
        return 2;
    }
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "AssetResidencyBackground");
    int result = 0;
    try
    {
        CheckPinValueSemantics();
        CheckAssetRefValueSemantics();
        AssetSystemInitConfig config;
        config._engine_root = root / "Engine";
        config._project_root = root / "project";
        config._project_asset_root = config._project_root / "Assets";
        config._project_library_root = config._project_root / "Library";
        config._project_database_path = config._project_library_root / "AssetDatabase.json";
        config._cache_root = config._project_library_root;
        config._mount_project = true;
        config._mount_editor = false;
        config._cpu_only = true;
        Write(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        AssetSystem resources;
        Require(resources.Initialize(config) == 0, "CPU-only owner initializes residency with normal background loader");
        CheckDiagnosticsAreReadOnly(resources);
        CheckAcquireNoImplicitIO(resources);
        CheckGroupAndSnapshots(resources);
        CheckGraceBudgetAndCycles(resources);
        CheckStableTickObservations(resources);
        CheckObservationBatch(resources);
        CheckGraceReacquireFromEvictionCallback(resources);
        CheckVersionDependencyLifetime(resources);
        CheckEditing(resources);
        CheckInFlightMountShutdown(resources, config);
        std::ofstream report(root / "result.json", std::ios::binary);
        report << "{\"milestone\":\"M4\",\"passed\":true,\"checks\":" << s_checks << ",\"load_evict_cycles\":20,\"scope\":\"CPU RAII/group/grace/dirty/edit/inflight/remount/shutdown\"}";
        Require(report.good(), "persist independent CPU acceptance result");
        std::cout << "AssetResidencySmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "AssetResidencySmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
