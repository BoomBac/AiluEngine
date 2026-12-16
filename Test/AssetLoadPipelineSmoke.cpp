#include "Assets/AssetLoader.h"
#include "Objects/Type.h"
#include "Objects/Object.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Assets/ScriptAsset.h"
#include "Assets/WidgetAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/TimeMgr.h"
#include "Graph/GraphAsset.h"
#include "Input/InputActionAsset.h"
#include "Render/2D/SpriteAtlas.h"
#include "Animation/AnimationControllerAsset.h"
#include "Animation/Clip.h"
#include "Animation/BlendSpace.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#include <map>
#include <mutex>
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
        Require(stream.good(), "write real isolated asset fixture");
    }
    String Document(const Guid &guid, const Type *type, String fields = {}, Vector<AssetDependency> dependencies = {}, String name = "Pipeline")
    {
        String edges;
        for (const auto &edge : dependencies)
        {
            if (!edges.empty())
            {
                edges += ',';
            }
            const char *kind = edge._type == EAssetDependencyType::kBuild ? "kBuild" :
                (edge._type == EAssetDependencyType::kBuildAndRuntime ? "kBuildAndRuntime" : "kRuntime");
            edges += "{\"_guid\":\"" + edge._guid.ToString() + "\",\"_type\":\"" + kind + "\"}";
        }
        return "{\"_header\":{\"_format_version\":1,\"_guid\":\"" + guid.ToString() + "\",\"_asset_type\":\"" + type->FullName() +
            "\",\"_asset_name\":\"" + name + "\",\"_dependencies\":[" + edges + "]}" + (fields.empty() ? String{} : "," + fields) + "}";
    }
    Guid Register(AssetSystem &resources, const String &uri, const Type *type, String fields = {}, Vector<AssetDependency> dependencies = {})
    {
        const Guid guid = Guid::Generate();
        Write(AssetSystem::GetResSysPath(uri), Document(guid, type, std::move(fields), std::move(dependencies)));
        const auto registered = resources.Authoring().RegisterDocument(uri, type);
        if (!registered._success || registered._guid != guid || resources.GetHandle<Object>(guid).ResolveMutableSnapshot())
        {
            std::cerr << "fixture registration uri=" << uri << " code=" << registered._code << " message=" << registered._message << '\n';
        }
        Require(registered._success && registered._guid == guid && !resources.GetHandle<Object>(guid).ResolveMutableSnapshot(),
                "register fixture identity without creating runtime payload");
        return guid;
    }
    void Pump(AssetSystem &resources, const Vector<AssetLoadTicket> &tickets)
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (;;)
        {
            resources.Tick(0.0f);
            const bool terminal = std::all_of(tickets.begin(), tickets.end(), [&](const auto &ticket)
            {
                return resources.QueryLoad(ticket).IsTerminal();
            });
            if (terminal)
            {
                return;
            }
            if (std::chrono::steady_clock::now() >= deadline)
            {
                throw std::runtime_error("pipeline failed to reach terminal requests before deadline");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    struct BackgroundGate
    {
        std::mutex _mutex;
        std::condition_variable _condition;
        u32 _entered = 0u;
        bool _release = false;
        Vector<std::future<void>> _tasks;
        BackgroundGate()
        {
            const u32 count = Core::ThreadPool::Get().ThreadNum();
            for (u32 index = 0u; index < count; ++index)
            {
                _tasks.emplace_back(Core::ThreadPool::Get().Enqueue([this]()
                {
                    std::unique_lock lock(_mutex);
                    ++_entered;
                    _condition.notify_all();
                    _condition.wait(lock, [this]() { return _release; });
                }));
            }
            std::unique_lock lock(_mutex);
            const bool entered = _condition.wait_for(lock, std::chrono::seconds(10), [this, count]() { return _entered == count; });
            lock.unlock();
            if (!entered)
            {
                Release();
            }
            Require(entered, "all background workers are deterministically held outside loader tasks");
        }
        void Release()
        {
            {
                std::lock_guard lock(_mutex);
                _release = true;
            }
            _condition.notify_all();
            for (auto &task : _tasks)
            {
                if (task.valid())
                {
                    task.get();
                }
            }
        }
        ~BackgroundGate() { Release(); }
    };
    void CheckSingleFlight(AssetSystem &resources)
    {
        const Guid child = Guid::Generate();
        const Guid atlas = Register(resources, "project://pipeline/single.alasset", Render::SpriteAtlas::StaticType(),
            "\"_sprites\":[{\"_guid\":\"" + child.ToString() + "\",\"_name\":\"Child\"}]");
        const Guid alias = Guid::Generate();
        // The public Catalog API prepares a legacy-alias fixture; production consumers still see a const Catalog facade.
        Require(const_cast<AssetDatabase &>(resources.Database()).RegisterAlias(alias, child, atlas, Render::Sprite::StaticType())._success,
                "fixture registers a real alias to the canonical owner child");
        const auto before = resources.LoadDiagnostics();
        const auto owner_thread = std::this_thread::get_id();
        u32 callbacks = 0u, group_callbacks = 0u;
        bool owner_callbacks = true;
        bool callback_state_coherent = true;
        bool callback_can_resolve = true;
        const auto publication = resources.AddPublishedGroupListener([&](std::span<const AssetPublishedEvent> events)
        {
            if (std::any_of(events.begin(), events.end(), [&](const auto &event) { return event._guid == atlas; }))
            {
                ++group_callbacks;
                owner_callbacks = owner_callbacks && std::this_thread::get_id() == owner_thread;
                callback_state_coherent = resources.GetHandle<Render::SpriteAtlas>(atlas).ResolveMutableSnapshot() && resources.GetHandle<Render::Sprite>(child).ResolveMutableSnapshot();
                callback_can_resolve = resources.GetHandle<Render::Sprite>(child).Resolve() != nullptr;
            }
        });
        Vector<AssetLoadTicket> tickets;
        for (u32 index = 0u; index < 1000u; ++index)
        {
            auto callback = [&](const AssetLoadStatus &status)
            {
                ++callbacks;
                owner_callbacks = owner_callbacks && std::this_thread::get_id() == owner_thread;
                callback_state_coherent = callback_state_coherent && (status._state == EAssetRequestState::kCancelled ||
                    (status._state == EAssetRequestState::kReady && status._revision == 1u));
                if (status._state == EAssetRequestState::kReady)
                {
                    callback_can_resolve = callback_can_resolve && resources.GetHandle<Render::Sprite>(child).Resolve() != nullptr;
                }
            };
            if (index % 4u == 0u)
            {
                tickets.push_back(resources.RequestLoad(String("project://pipeline/single.alasset"), Render::SpriteAtlas::StaticType(), {}, callback));
            }
            else if (index % 4u == 1u)
            {
                tickets.push_back(resources.RequestLoad(atlas, Render::SpriteAtlas::StaticType(), {}, callback));
            }
            else
            {
                tickets.push_back(resources.RequestLoad(index % 4u == 2u ? child : alias, Render::Sprite::StaticType(), {}, callback));
            }
        }
        Require(callbacks == 0u, "requests do not invoke completions before the owner stable point");
        resources.CancelLoad(tickets[37u]);
        Pump(resources, tickets);
        const auto after = resources.LoadDiagnostics();
        Require(after._prepare_count - before._prepare_count == 1u && after._integrate_count - before._integrate_count == 1u &&
                    after._commit_count - before._commit_count == 1u, "1000 owner URI GUID alias child requests share one physical build and group commit");
        const auto owner = resources.GetHandle<Render::SpriteAtlas>(atlas).ResolveMutableSnapshot();
        const auto sprite = resources.GetHandle<Render::Sprite>(child).ResolveMutableSnapshot();
        for (u32 index = 0u; index < tickets.size(); ++index)
        {
            const auto status = resources.QueryLoad(tickets[index]);
            if (index == 37u)
            {
                Require(status._state == EAssetRequestState::kCancelled && !status._object, "one cancelled waiter terminates independently");
            }
            else
            {
                Require(status._state == EAssetRequestState::kReady && status._revision == 1u &&
                            status._object == (index % 4u < 2u ? std::static_pointer_cast<Object>(owner) : std::static_pointer_cast<Object>(sprite)),
                        "every valid waiter retains the same exact owner or child version");
            }
            resources.ReleaseLoad(tickets[index]);
        }
        Require(owner_callbacks && callback_state_coherent && callback_can_resolve && callbacks >= 999u && group_callbacks == 1u,
                "owner callbacks can resolve the complete published group outside the Registry read gate");
        resources.RemovePublishedGroupListener(publication);
        const auto cache_before = resources.LoadDiagnostics();
        Require(resources.LoadSnapshot<Render::SpriteAtlas>(atlas) == owner, "blocking ready lookup returns the same exact snapshot");
        auto wrong = resources.RequestLoad(atlas, InputActionAsset::StaticType());
        Pump(resources, {wrong});
        Require(resources.QueryLoad(wrong)._state == EAssetRequestState::kFailed &&
                    resources.LoadDiagnostics()._prepare_count == cache_before._prepare_count,
                "ready cache hit still validates requested type and performs no IO");
        resources.ReleaseLoad(wrong);
        resources.Unregister(atlas);
        std::cout << "single_flight requests=1000 prepares=1 integrates=1 commits=1\n";
    }
    void CheckDependencyPlan(AssetSystem &resources)
    {
        const auto leaf = Register(resources, "project://pipeline/leaf.alasset", GraphAsset::StaticType());
        const auto middle = Register(resources, "project://pipeline/middle.alasset", GraphAsset::StaticType(), {}, {{leaf, EAssetDependencyType::kRuntime}});
        const auto parent = Register(resources, "project://pipeline/parent.alasset", GraphAsset::StaticType(), {}, {{middle, EAssetDependencyType::kRuntime}});
        const auto shared = Register(resources, "project://pipeline/shared.alasset", GraphAsset::StaticType(), {}, {{leaf, EAssetDependencyType::kRuntime}});
        const auto before = resources.LoadDiagnostics();
        Vector<Guid> order;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            order.push_back(event._guid);
            if (event._guid == parent)
            {
                Require(resources.GetHandle<GraphAsset>(middle).ResolveMutableSnapshot() && resources.GetHandle<GraphAsset>(leaf).ResolveMutableSnapshot(), "parent publication sees all Required snapshots ready");
            }
        });
        auto first = resources.RequestLoad(parent, GraphAsset::StaticType());
        auto second = resources.RequestLoad(shared, GraphAsset::StaticType());
        Pump(resources, {first, second});
        Require(resources.QueryLoad(first)._state == EAssetRequestState::kReady && resources.QueryLoad(second)._state == EAssetRequestState::kReady,
                "cold Required closure finishes without recursive worker waits");
        auto position = [&](Guid guid) { return std::distance(order.cbegin(), std::find(order.cbegin(), order.cend(), guid)); };
        Require(position(leaf) < position(middle) && position(middle) < position(parent) && position(leaf) < position(shared),
                "leaf before middle before parent publication and shared dependency ordering are correct");
        Require(resources.LoadDiagnostics()._prepare_count - before._prepare_count == 4u && std::count(order.begin(), order.end(), leaf) == 1u,
                "shared Required leaf is physically prepared and published once");
        resources.RemovePublishedListener(listener);
        resources.ReleaseLoad(first);
        resources.ReleaseLoad(second);
        const auto cycle_a = Register(resources, "project://pipeline/cycle-a.alasset", GraphAsset::StaticType());
        const auto cycle_b = Register(resources, "project://pipeline/cycle-b.alasset", GraphAsset::StaticType(), {}, {{cycle_a, EAssetDependencyType::kRuntime}});
        Write(AssetSystem::GetResSysPath("project://pipeline/cycle-a.alasset"),
            Document(cycle_a, GraphAsset::StaticType(), {}, {{cycle_b, EAssetDependencyType::kRuntime}}));
        auto cycle = resources.RequestLoad(cycle_a, GraphAsset::StaticType());
        Pump(resources, {cycle});
        const auto cycle_status = resources.QueryLoad(cycle);
        Require(cycle_status._state == EAssetRequestState::kFailed && !cycle_status._error.empty() &&
                    !resources.GetHandle<Object>(cycle_a).ResolveMutableSnapshot() && !resources.GetHandle<Object>(cycle_b).ResolveMutableSnapshot(), "real Required cycle fails structurally without partial publish or deadlock");
        resources.ReleaseLoad(cycle);
        const String self_uri = "project://pipeline/self-cycle.alasset";
        const auto self_guid = Register(resources, self_uri, GraphAsset::StaticType());
        Write(AssetSystem::GetResSysPath(self_uri), Document(self_guid, GraphAsset::StaticType(), {}, {{self_guid, EAssetDependencyType::kRuntime}}));
        const auto self_before = resources.LoadDiagnostics();
        const auto self_handler_count = resources.HandlerLoadCount();
        const auto self_ticket = resources.RequestLoad(self_guid, GraphAsset::StaticType());
        Pump(resources, {self_ticket});
        const auto self_status = resources.QueryLoad(self_ticket);
        const auto self_after = resources.LoadDiagnostics();
        Require(self_status._state == EAssetRequestState::kFailed && self_status._error.find(self_guid.ToString()) != String::npos &&
                    self_status._error.find("Header.Dependencies") != String::npos &&
                    (self_status._error.find("cycle") != String::npos || self_status._error.find("Cycle") != String::npos) &&
                    !resources.GetHandle<Object>(self_guid).ResolveMutableSnapshot() && resources.HandlerLoadCount() == self_handler_count &&
                    self_after._integrate_count == self_before._integrate_count && self_after._commit_count == self_before._commit_count,
                "top-level Required self-cycle fails with GUID and field origin before handler construction integration or publication");
        resources.ReleaseLoad(self_ticket);
        const Guid missing = Guid::Generate();
        const auto invalid = Register(resources, "project://pipeline/missing.alasset", GraphAsset::StaticType(), {}, {{missing, EAssetDependencyType::kRuntime}});
        auto missing_ticket = resources.RequestLoad(invalid, GraphAsset::StaticType());
        Pump(resources, {missing_ticket});
        Require(resources.QueryLoad(missing_ticket)._state == EAssetRequestState::kFailed && !resources.QueryLoad(missing_ticket)._error.empty() &&
                    !resources.GetHandle<Object>(invalid).ResolveMutableSnapshot(), "missing Required target fails with diagnostics and no parent publication");
        resources.ReleaseLoad(missing_ticket);
        const auto optional = Register(resources, "project://pipeline/ondemand.alasset", AnimationClip::StaticType());
        const auto controller = Register(resources, "project://pipeline/controller.alasset", AnimationControllerAsset::StaticType(),
            "\"_states\":[{\"_name\":\"Unused\",\"_motion\":{\"_asset\":\"" + optional.ToString() + "\"}}]",
            {{optional, EAssetDependencyType::kRuntime}});
        const Guid absent_build = Guid::Generate(), absent_motion = Guid::Generate(), absent_clip = Guid::Generate();
        const auto build_only = Register(resources, "project://pipeline/build-only.alasset", GraphAsset::StaticType(), {},
            {{absent_build, EAssetDependencyType::kBuild}});
        const auto missing_controller = Register(resources, "project://pipeline/missing-motion.alasset", AnimationControllerAsset::StaticType(),
            "\"_states\":[{\"_name\":\"Unused missing motion\",\"_motion\":{\"_asset\":\"" + absent_motion.ToString() + "\"}}]");
        const auto missing_blend = Register(resources, "project://pipeline/missing-blend-clip.alasset", BlendSpaceAsset::StaticType(),
            "\"_samples\":[{\"_clip\":\"" + absent_clip.ToString() + "\"}]");
        const auto soft_before = resources.LoadDiagnostics();
        auto on_demand = resources.RequestLoad(controller, AnimationControllerAsset::StaticType());
        auto build_ticket = resources.RequestLoad(build_only, GraphAsset::StaticType());
        auto missing_motion_ticket = resources.RequestLoad(missing_controller, AnimationControllerAsset::StaticType());
        auto missing_clip_ticket = resources.RequestLoad(missing_blend, BlendSpaceAsset::StaticType());
        Pump(resources, {on_demand, build_ticket, missing_motion_ticket, missing_clip_ticket});
        Require(resources.QueryLoad(on_demand)._state == EAssetRequestState::kReady && !resources.GetHandle<Object>(optional).ResolveMutableSnapshot(),
                "OnDemand dependency remains metadata and is not preloaded");
        Require(resources.QueryLoad(build_ticket)._state == EAssetRequestState::kReady, "build-only dependency does not require a runtime payload");
        Require(resources.QueryLoad(missing_motion_ticket)._state == EAssetRequestState::kReady &&
                    resources.QueryLoad(missing_clip_ticket)._state == EAssetRequestState::kReady,
                "missing OnDemand controller motion and typed BlendSpace clip do not become hard runtime dependencies");
        const auto check_soft_edge = [&](const Guid &owner, const Guid &missing_guid, EAssetDependencyType dependency_type)
        {
            const auto catalog = resources.GetAssetDependencies(owner);
            const auto projected = resources.GetAssetRegistry().GetDependencies(resources.GetHandle<Object>(owner));
            const auto contains = [&](const Vector<AssetDependency> &edges)
            {
                return std::any_of(edges.begin(), edges.end(), [&](const auto &edge)
                {
                    return edge._guid == missing_guid && edge._type == dependency_type;
                });
            };
            Require(catalog._state == EAssetDependencyState::kComplete && contains(catalog._dependencies) && contains(projected),
                    "unresolved soft/build edge survives authoritative Catalog publication and Registry dependency projection");
            Require(!resources.GetAssetRegistry().FindHandle(missing_guid).IsValid(),
                    "unresolved OnDemand/build reference creates neither an invented runtime slot nor a payload");
        };
        check_soft_edge(build_only, absent_build, EAssetDependencyType::kBuild);
        check_soft_edge(missing_controller, absent_motion, EAssetDependencyType::kRuntime);
        check_soft_edge(missing_blend, absent_clip, EAssetDependencyType::kRuntime);
        Require(resources.LoadDiagnostics()._prepare_count - soft_before._prepare_count == 4u,
                "only the four explicitly requested soft-dependency owners perform preparation");
        resources.ReleaseLoad(on_demand);
        resources.ReleaseLoad(build_ticket);
        resources.ReleaseLoad(missing_motion_ticket);
        resources.ReleaseLoad(missing_clip_ticket);
        std::cout << "dependencies cold_chain=3 shared_builds=1 cycle=failed self_cycle=failed missing=failed ondemand=unloaded build_only=unloaded\n";
    }
    void CheckBudgets(AssetSystem &resources)
    {
        resources.SetLoadBudget({2u, 1u, 1000.0});
        Vector<AssetLoadTicket> tickets;
        for (u32 index = 0u; index < 12u; ++index)
        {
            const auto guid = Register(resources, "project://pipeline/budget-" + std::to_string(index) + ".alasset", GraphAsset::StaticType());
            tickets.push_back(resources.RequestLoad(guid, GraphAsset::StaticType(), {static_cast<i32>(index % 3u)}));
        }
        BackgroundGate gate;
        const auto before = resources.LoadDiagnostics();
        resources.Tick(0.0f);
        Require(resources.LoadDiagnostics()._running == 2u, "different GUID requests obey hard concurrent prepare cap before workers run");
        gate.Release();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        for (;;)
        {
            const auto previous = resources.LoadDiagnostics();
            resources.Tick(0.0f);
            const auto next = resources.LoadDiagnostics();
            Require(next._running <= 2u && next._integrate_count - previous._integrate_count <= 1u,
                    "each owner tick respects concurrent workers and hard integrate-count budget");
            if (std::all_of(tickets.begin(), tickets.end(), [&](const auto &ticket) { return resources.QueryLoad(ticket).IsTerminal(); }))
            {
                break;
            }
            Require(std::chrono::steady_clock::now() < deadline, "bounded loads progress to terminal state");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        Require(resources.LoadDiagnostics()._prepare_count - before._prepare_count == tickets.size(), "every distinct queued asset is prepared exactly once");
        for (const auto &ticket : tickets)
        {
            Require(resources.QueryLoad(ticket)._state == EAssetRequestState::kReady, "budgeted load succeeds");
            resources.ReleaseLoad(ticket);
        }
        resources.SetLoadBudget({8u, 8u, 1.0});
    }
    void CheckPriority(AssetSystem &resources)
    {
        resources.SetLoadBudget({1u, 8u, 1000.0});
        const auto raised = Register(resources, "project://pipeline/priority-raised.alasset", GraphAsset::StaticType());
        const auto first = Register(resources, "project://pipeline/priority-first.alasset", GraphAsset::StaticType());
        const auto second = Register(resources, "project://pipeline/priority-second.alasset", GraphAsset::StaticType());
        Vector<Guid> order;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            order.push_back(event._guid);
        });
        Vector<AssetLoadTicket> tickets;
        tickets.push_back(resources.RequestLoad(raised, GraphAsset::StaticType(), {0}));
        tickets.push_back(resources.RequestLoad(first, GraphAsset::StaticType(), {5}));
        tickets.push_back(resources.RequestLoad(second, GraphAsset::StaticType(), {5}));
        tickets.push_back(resources.RequestLoad(raised, GraphAsset::StaticType(), {9}));
        Pump(resources, tickets);
        Require(order == Vector<Guid>{raised, first, second}, "joined highest priority wins and equal-priority requests retain FIFO order");
        for (const auto &ticket : tickets)
        {
            Require(resources.QueryLoad(ticket)._state == EAssetRequestState::kReady, "priority fixture requests all finish");
            resources.ReleaseLoad(ticket);
        }
        resources.RemovePublishedListener(listener);
        resources.SetLoadBudget({8u, 8u, 1.0});
    }
    void CheckCancellationAndGenerations(AssetSystem &resources)
    {
        const auto cancelled = Register(resources, "project://pipeline/cancel-all.alasset", GraphAsset::StaticType());
        const auto before = resources.LoadDiagnostics();
        {
            BackgroundGate gate;
            auto first = resources.RequestLoad(cancelled, GraphAsset::StaticType());
            auto second = resources.RequestLoad(cancelled, GraphAsset::StaticType());
            resources.Tick(0.0f);
            Require(resources.LoadDiagnostics()._running == 1u, "cancel-all fixture has a physically dispatched prepare");
            resources.CancelLoad(first);
            resources.CancelLoad(second);
            gate.Release();
            resources.Drain();
            resources.Tick(0.0f);
            Require(resources.QueryLoad(first)._state == EAssetRequestState::kCancelled && resources.QueryLoad(second)._state == EAssetRequestState::kCancelled &&
                        !resources.GetHandle<Object>(cancelled).ResolveMutableSnapshot() && resources.LoadDiagnostics()._commit_count == before._commit_count,
                    "cancel all terminates every waiter and late worker completion cannot publish");
            resources.ReleaseLoad(first);
            resources.ReleaseLoad(second);
        }
        const auto reload_guid = Register(resources, "project://pipeline/newer.alasset", GraphAsset::StaticType());
        Require(resources.LoadSnapshot<GraphAsset>(reload_guid) != nullptr, "generation fixture loads old current");
        const auto handle = resources.GetHandle<GraphAsset>(reload_guid);
        const auto old = handle.Resolve();
        const auto revision = handle.GetRevision();
        const auto reload_before = resources.LoadDiagnostics();
        {
            BackgroundGate gate;
            auto first = resources.RequestReload(reload_guid);
            resources.Tick(0.0f);
            Require(handle.ReadState()._state == EAssetLoadState::kReloading && handle.Resolve() == old,
                    "in-flight reload retains old current while worker prepare is pending");
            auto second = resources.RequestReload(reload_guid);
            auto third = resources.RequestReload(reload_guid);
            Write(AssetSystem::GetResSysPath("project://pipeline/newer.alasset"), Document(reload_guid, GraphAsset::StaticType(), {}, {}, "Newest"));
            gate.Release();
            Pump(resources, {first, second, third});
            Require(handle.GetRevision() == revision + 1u && handle.Resolve() != old && handle.Resolve()->Name() == "Newest" &&
                        resources.LoadDiagnostics()._commit_count - reload_before._commit_count == 1u,
                    "newer reload generation supersedes late old result and coalesces to one newest publication");
            Require(resources.LoadDiagnostics()._prepare_count - reload_before._prepare_count <= 2u,
                    "repeated reloads create at most the running prepare and one coalesced successor");
            resources.ReleaseLoad(first);
            resources.ReleaseLoad(second);
            resources.ReleaseLoad(third);
        }
        const auto removed = Register(resources, "project://pipeline/delete.alasset", GraphAsset::StaticType());
        auto deletion = resources.RequestLoad(removed, GraphAsset::StaticType());
        {
            BackgroundGate gate;
            resources.Tick(0.0f);
            Require(resources.Authoring().Delete(removed), "authoring delete succeeds while prepare is dispatched");
            gate.Release();
            resources.Drain();
            resources.Tick(0.0f);
        }
        Require(resources.QueryLoad(deletion).IsTerminal() && !resources.QueryLoad(deletion)._object && !resources.Database().Find(removed) &&
                    !resources.GetAssetRegistry().FindHandle(removed).IsValid(), "late completion cannot resurrect deleted metadata or handle");
        resources.ReleaseLoad(deletion);
    }
    void CheckAuthoringReimport(AssetSystem &resources)
    {
        const String uri = "project://pipeline/authoring-reimport.alasset";
        const Guid guid = Register(resources, uri, GraphAsset::StaticType());
        const auto original = resources.LoadSnapshot<GraphAsset>(guid);
        Require(original != nullptr, "authoring reimport fixture loads its initial exact version");
        const auto handle = resources.GetHandle<GraphAsset>(guid);
        const u64 original_revision = handle.GetRevision();
        Write(AssetSystem::GetResSysPath(uri), Document(guid, GraphAsset::StaticType(), {}, {}, "Reimported"));
        Require(resources.Authoring().Reimport(guid), "AssetEditor reimport entry forces the unified loader pipeline");
        const auto reimported = handle.ResolveMutableSnapshot();
        Require(reimported && reimported != original && reimported->Name() == "Reimported" && handle.GetRevision() == original_revision + 1u &&
                    original->Name() == "Pipeline",
                "successful authoring reimport publishes one new version and preserves the old exact snapshot");
        auto diagnostic = resources.GetAssetDiagnostics(false);
        const auto find_metrics = [&]() -> const AssetDiagnosticEntry *
        {
            const auto found = std::find_if(diagnostic._assets.begin(), diagnostic._assets.end(), [&](const AssetDiagnosticEntry &entry)
            {
                return entry._guid == guid;
            });
            return found == diagnostic._assets.end() ? nullptr : &*found;
        };
        const auto *metrics = find_metrics();
        Require(metrics && metrics->_last_load_reason == EAssetUpdateReason::kManualReimport && metrics->_last_load_duration_ms.has_value(),
                "authoring reimport retains its manual reason and terminal latency");

        Write(AssetSystem::GetResSysPath(uri), "not a valid asset document");
        const u64 reimported_revision = handle.GetRevision();
        Require(!resources.Authoring().Reimport(guid), "invalid source is rejected by the same authoring reimport entry");
        diagnostic = resources.GetAssetDiagnostics(false);
        metrics = find_metrics();
        Require(handle.Resolve() == reimported && handle.GetRevision() == reimported_revision && metrics &&
                    metrics->_last_load_reason == EAssetUpdateReason::kManualReimport && metrics->_last_load_duration_ms.has_value(),
                "failed authoring reimport preserves the last-known-good version and reports the failed attempt");
    }
    void CheckListenerReload(AssetSystem &resources)
    {
        const auto guid = Register(resources, "project://pipeline/listener-reload.alasset", GraphAsset::StaticType());
        AssetLoadTicket reload;
        u32 publications = 0u;
        const auto owner = std::this_thread::get_id();
        bool owner_callback = true;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._guid != guid)
            {
                return;
            }
            owner_callback = owner_callback && std::this_thread::get_id() == owner;
            ++publications;
            if (publications == 1u)
            {
                reload = resources.RequestReload(guid);
            }
        });
        const auto initial = resources.RequestLoad(guid, GraphAsset::StaticType());
        Pump(resources, {initial});
        Require(static_cast<bool>(reload), "publication listener can enqueue a same-owner reload ticket");
        Pump(resources, {reload});
        Require(resources.QueryLoad(initial)._state == EAssetRequestState::kReady && resources.QueryLoad(initial)._revision == 1u &&
                    resources.QueryLoad(reload)._state == EAssetRequestState::kReady && resources.QueryLoad(reload)._revision == 2u &&
                    publications == 2u && owner_callback && resources.GetHandle<GraphAsset>(guid).GetRevision() == 2u,
                "old flight completion cannot swallow a listener's new same-GUID reload or its second publication");
        resources.RemovePublishedListener(listener);
        resources.ReleaseLoad(initial);
        resources.ReleaseLoad(reload);
    }
    void CheckFailures(AssetSystem &resources)
    {
        const auto first = Register(resources, "project://pipeline/fail-first.alasset", GraphAsset::StaticType());
        Write(AssetSystem::GetResSysPath("project://pipeline/fail-first.alasset"), "{invalid");
        auto request = resources.RequestLoad(first, GraphAsset::StaticType());
        Pump(resources, {request});
        const auto handle = resources.GetHandle<GraphAsset>(first);
        Require(resources.QueryLoad(request)._state == EAssetRequestState::kFailed && handle.ReadState()._state == EAssetLoadState::kFailed &&
                    handle.GetRevision() == 0u && !handle.ReadState()._last_error.empty(), "initial failure records error and no fictitious publication");
        const auto attempts = resources.LoadDiagnostics()._prepare_count;
        auto no_retry = resources.RequestLoad(first, GraphAsset::StaticType());
        Pump(resources, {no_retry});
        Require(resources.QueryLoad(no_retry)._state == EAssetRequestState::kFailed && resources.LoadDiagnostics()._prepare_count == attempts,
                "ordinary repeated request does not silently retry a failed source every frame");
        resources.ReleaseLoad(request);
        resources.ReleaseLoad(no_retry);
        Write(AssetSystem::GetResSysPath("project://pipeline/fail-first.alasset"), Document(first, GraphAsset::StaticType()));
        auto retry = resources.RequestReload(first);
        Pump(resources, {retry});
        Require(resources.QueryLoad(retry)._state == EAssetRequestState::kReady, "explicit retry recovers failed initial load");
        resources.ReleaseLoad(retry);
        const auto old = handle.Resolve();
        const auto revision = handle.GetRevision();
        Write(AssetSystem::GetResSysPath("project://pipeline/fail-first.alasset"), "{invalid");
        auto failed_reload = resources.RequestReload(first);
        Pump(resources, {failed_reload});
        const auto failed = handle.ReadState();
        Require(resources.QueryLoad(failed_reload)._state == EAssetRequestState::kFailed && failed._state == EAssetLoadState::kReady &&
                    failed._last_update_failed && !failed._last_error.empty() && failed._revision == revision && handle.Resolve() == old,
                "reload failure preserves last-known-good state and exact published revision with error");
        resources.ReleaseLoad(failed_reload);
    }
    void CheckFailedOwnerChildRequests(AssetSystem &resources)
    {
        const String uri = "project://pipeline/failed-owner.alasset";
        const Guid child = Guid::Generate();
        const String fields = "\"_sprites\":[{\"_guid\":\"" + child.ToString() + "\",\"_name\":\"Child\"}]";
        const auto owner = Register(resources, uri, Render::SpriteAtlas::StaticType(), fields);
        const Guid alias = Guid::Generate();
        Require(const_cast<AssetDatabase &>(resources.Database()).RegisterAlias(alias, child, owner, Render::Sprite::StaticType())._success,
                "failed-owner fixture has a canonical child and real alias");
        Write(AssetSystem::GetResSysPath(uri), "{invalid");
        const auto initial = resources.RequestLoad(child, Render::Sprite::StaticType());
        Pump(resources, {initial});
        Require(resources.QueryLoad(initial)._state == EAssetRequestState::kFailed &&
                    resources.GetHandle<Render::SpriteAtlas>(owner).ReadState()._state == EAssetLoadState::kFailed,
                "initial child request records its failed canonical owner task");
        const auto attempts = resources.LoadDiagnostics()._prepare_count;
        Vector<AssetLoadTicket> repeated;
        repeated.push_back(resources.RequestLoad(child, Render::Sprite::StaticType()));
        repeated.push_back(resources.RequestLoad(alias, Render::Sprite::StaticType()));
        repeated.push_back(resources.RequestLoad(owner, Render::SpriteAtlas::StaticType()));
        repeated.push_back(resources.RequestLoad(uri, Render::SpriteAtlas::StaticType()));
        Pump(resources, repeated);
        for (const auto ticket : repeated)
        {
            const auto status = resources.QueryLoad(ticket);
            Require(status._state == EAssetRequestState::kFailed && !status._error.empty(),
                    "child alias GUID and URI all observe the same failed owner without automatic retry");
            resources.ReleaseLoad(ticket);
        }
        Require(resources.LoadDiagnostics()._prepare_count == attempts && !resources.GetHandle<Object>(owner).ResolveMutableSnapshot() && !resources.GetHandle<Object>(child).ResolveMutableSnapshot(),
                "failed owner does not restart IO through an unloaded child or alias slot");
        resources.ReleaseLoad(initial);
        Write(AssetSystem::GetResSysPath(uri), Document(owner, Render::SpriteAtlas::StaticType(), fields));
        const auto retry = resources.RequestReload(owner);
        Pump(resources, {retry});
        Require(resources.QueryLoad(retry)._state == EAssetRequestState::kReady && resources.GetHandle<Render::SpriteAtlas>(owner).ResolveMutableSnapshot() &&
                    resources.GetHandle<Render::Sprite>(child).ResolveMutableSnapshot(), "explicit owner retry recovers the complete child group");
        resources.ReleaseLoad(retry);
    }
    void CheckListenerCancellation(AssetSystem &resources)
    {
        const String trigger_uri = "project://pipeline/listener-cancel.alasset";
        const auto active_guid = Register(resources, "project://pipeline/listener-active.alasset", GraphAsset::StaticType());
        const auto trigger_guid = Register(resources, trigger_uri, GraphAsset::StaticType());
        const auto active = resources.RequestLoad(active_guid, GraphAsset::StaticType());
        AssetLoadTicket cancelled_reload, replacement;
        bool no_exception = true;
        String callback_error;
        u32 publications = 0u;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._guid != trigger_guid)
            {
                return;
            }
            ++publications;
            if (publications != 1u)
            {
                return;
            }
            try
            {
                cancelled_reload = resources.RequestReload(trigger_guid);
                resources.CancelLoad(cancelled_reload);
                resources.CancelLoad(active);
                replacement = resources.RequestReload(trigger_guid);
            }
            catch (const std::exception &error)
            {
                no_exception = false;
                callback_error = error.what();
            }
        });
        {
            BackgroundGate gate;
            resources.Tick(0.0f);
            Require(resources.LoadDiagnostics()._running == 1u, "listener cancellation fixture has a deterministically dispatched active prepare");
            const auto published = resources.Authoring().CreateAndSave(trigger_uri, MakeRef<GraphAsset>("Notification trigger"), true);
            gate.Release();
            Require(published._success, "normal authoring publication triggers listeners while background prepare is held");
        }
        if (!no_exception)
        {
            throw std::runtime_error("notification request/cancellation mutated Registry reentrantly: " + callback_error);
        }
        Require(static_cast<bool>(cancelled_reload) && static_cast<bool>(replacement), "notification queues both cancelled and surviving same-GUID reload tickets");
        Pump(resources, {active, cancelled_reload, replacement});
        Require(resources.QueryLoad(active)._state == EAssetRequestState::kCancelled && !resources.GetHandle<Object>(active_guid).ResolveMutableSnapshot(),
                "publication listener safely cancels an active other-flight waiter before it can publish");
        Require(resources.QueryLoad(cancelled_reload)._state == EAssetRequestState::kCancelled &&
                    resources.QueryLoad(replacement)._state == EAssetRequestState::kReady && resources.QueryLoad(replacement)._revision == 2u &&
                    publications == 2u && resources.GetHandle<GraphAsset>(trigger_guid).GetRevision() == 2u,
                "cancelled notification-time reload cannot publish or swallow a later same-GUID replacement request");
        resources.RemovePublishedListener(listener);
        for (const auto ticket : {active, cancelled_reload, replacement})
        {
            resources.ReleaseLoad(ticket);
        }
    }
    void CheckWidgetRequiredPlan(AssetSystem &resources)
    {
        const auto check_missing = [&](String name, String root)
        {
            const auto guid = Register(resources, "project://pipeline/widget-" + name + ".alasset", WidgetAsset::StaticType(), "\"_root\":" + root);
            const auto before = resources.HandlerLoadCount();
            const auto ticket = resources.RequestLoad(guid, WidgetAsset::StaticType());
            Pump(resources, {ticket});
            Require(resources.QueryLoad(ticket)._state == EAssetRequestState::kFailed && !resources.QueryLoad(ticket)._error.empty() &&
                        resources.HandlerLoadCount() == before && !resources.GetHandle<Object>(guid).ResolveMutableSnapshot(),
                    "cold Widget missing Required Texture fails in dependency planning before any owner Deserialize or recursive Load");
            resources.ReleaseLoad(ticket);
        };
        const String missing = Guid::Generate().ToString();
        check_missing("image", "{\"_type_name\":\"Ailu::UI::Image\",\"_name\":\"Image\",\"_texture_guid\":\"" + missing + "\"}");
        check_missing("progress", "{\"_type_name\":\"Ailu::UI::ProgressBar\",\"_name\":\"Progress\",\"_background\":{\"_type\":2,\"_texture_guid\":\"" + missing + "\"}}");
    }
    void CheckNonresidentSourceChange(AssetSystem &resources)
    {
        const String uri = "project://pipeline/source-recovery.alasset";
        const auto guid = Register(resources, uri, GraphAsset::StaticType());
        Write(AssetSystem::GetResSysPath(uri), "{invalid");
        const auto failed = resources.RequestLoad(guid, GraphAsset::StaticType());
        Pump(resources, {failed});
        const auto handle = resources.GetHandle<GraphAsset>(guid);
        Require(resources.QueryLoad(failed)._state == EAssetRequestState::kFailed && handle.ReadState()._state == EAssetLoadState::kFailed,
                "source event fixture starts with an actual nonresident load failure");
        resources.ReleaseLoad(failed);
        const auto before = resources.LoadDiagnostics();
        Write(AssetSystem::GetResSysPath(uri), Document(guid, GraphAsset::StaticType()));
        resources.MarkAssetForReload(guid);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (handle.ReadState()._state != EAssetLoadState::kUnloaded)
        {
            resources.Tick(0.0f);
            Require(std::chrono::steady_clock::now() < deadline, "nonresident watcher quiet period reaches invalidated metadata state");
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto after = resources.LoadDiagnostics();
        Require(!handle.Resolve() && handle.GetRevision() == 0u && !handle.ReadState()._last_update_failed && handle.ReadState()._last_error.empty() &&
                    after._prepare_count == before._prepare_count && after._commit_count == before._commit_count,
                "nonresident source event clears stale failure without implicit IO prepare or payload publication");
        const auto retry = resources.RequestLoad(guid, GraphAsset::StaticType());
        Pump(resources, {retry});
        Require(resources.QueryLoad(retry)._state == EAssetRequestState::kReady && handle.GetRevision() == 1u,
                "next explicit request after source invalidation can load the corrected document");
        resources.ReleaseLoad(retry);
    }
    void CheckMountAndShutdown(AssetSystem &resources, const AssetSystemInitConfig &config)
    {
        const auto builtin_record = resources.Database().Find("engine://pipeline/kept.alasset");
        Require(builtin_record && builtin_record->_type == GraphAsset::StaticType() && builtin_record->_domain == EAssetDomain::kEngine,
                "readonly engine fixture metadata was populated through initial LoadAssetDB");
        const auto builtin = builtin_record->_guid;
        Require(resources.LoadSnapshot<GraphAsset>(builtin) != nullptr, "unmount fixture has an engine current to retain");
        const auto engine_snapshot = resources.GetHandle<GraphAsset>(builtin).ResolveMutableSnapshot();
        const auto project = Register(resources, "project://pipeline/remount.alasset", GraphAsset::StaticType());
        Require(resources.Authoring().SaveDatabase(EAssetDomain::kProject), "persist remount fixture identity before unmount");
        auto pending = resources.RequestLoad(project, GraphAsset::StaticType());
        {
            BackgroundGate gate;
            resources.Tick(0.0f);
            resources.CancelLoad(pending);
            gate.Release();
            resources.UnmountProject();
        }
        Require(resources.QueryLoad(pending).IsTerminal() && !resources.QueryLoad(pending)._object && !resources.Database().Find(project) &&
                    resources.GetHandle<GraphAsset>(builtin).ResolveMutableSnapshot() == engine_snapshot, "unmount drops pending project work and preserves engine current");
        resources.ReleaseLoad(pending);
        AssetSystemProjectMountConfig mount;
        mount._project_root = config._project_root;
        mount._project_asset_root = config._project_asset_root;
        mount._project_library_root = config._project_library_root;
        mount._project_database_path = config._project_database_path;
        mount._cache_root = config._cache_root;
        Require(resources.MountProject(mount) == 0, "remount restores project roots after drained epoch change");
        Require(resources.Authoring().RegisterDocument("project://pipeline/remount.alasset")._success, "remount re-registers the same persisted identity");
        auto current = resources.RequestLoad(project, GraphAsset::StaticType());
        Pump(resources, {current});
        Require(resources.QueryLoad(current)._state == EAssetRequestState::kReady && resources.QueryLoad(current)._revision == 1u,
                "new mount loads one fresh version without an old completion reviving its former slot");
        resources.ReleaseLoad(current);
        const auto stopping = Register(resources, "project://pipeline/shutdown.alasset", GraphAsset::StaticType());
        auto shutdown = resources.RequestLoad(stopping, GraphAsset::StaticType());
        const auto before = resources.LoadDiagnostics()._commit_count;
        {
            BackgroundGate gate;
            resources.Tick(0.0f);
            resources.BeginShutdown();
            gate.Release();
            resources.Drain();
        }
        Require(resources.QueryLoad(shutdown).IsTerminal() && !resources.QueryLoad(shutdown)._object &&
                    resources.LoadDiagnostics()._commit_count == before && !resources.GetHandle<Object>(stopping).ResolveMutableSnapshot(),
                "shutdown rejects publication of late prepare and terminates waiter before resource release");
        resources.ReleaseLoad(shutdown);
        auto rejected = resources.RequestLoad(builtin, GraphAsset::StaticType());
        Require(resources.QueryLoad(rejected).IsTerminal() && !resources.QueryLoad(rejected)._object, "shutdown rejects even a ready new request");
        resources.ReleaseLoad(rejected);
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2)
    {
        return 2;
    }
    const fs::path root = fs::absolute(argv[1]).lexically_normal();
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
    Core::ThreadPool::Init(4u, "AssetPipelineBackground");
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
    const Guid builtin = Guid::Generate();
    Write(config._engine_root / "pipeline/kept.alasset", Document(builtin, GraphAsset::StaticType()));
    Write(config._engine_root / "assetdb.alasset", "{\"assets\":[{\"guid\":\"" + builtin.ToString() +
        "\",\"path\":\"engine://pipeline/kept.alasset\",\"type\":\"" + GraphAsset::StaticType()->FullName() + "\"}]}");
    fs::create_directories(config._project_asset_root);
    fs::create_directories(config._project_library_root);
    int result = 0;
    try
    {
        AssetSystem resources;
        Require(resources.Initialize(config) == 0, "isolated CPU asset system initializes with real background workers");
        CheckSingleFlight(resources);
        CheckDependencyPlan(resources);
        CheckBudgets(resources);
        CheckPriority(resources);
        CheckCancellationAndGenerations(resources);
        CheckAuthoringReimport(resources);
        CheckListenerReload(resources);
        CheckFailures(resources);
        CheckFailedOwnerChildRequests(resources);
        CheckListenerCancellation(resources);
        CheckWidgetRequiredPlan(resources);
        CheckNonresidentSourceChange(resources);
        CheckMountAndShutdown(resources, config);
        const auto diagnostics = resources.LoadDiagnostics();
        Require(diagnostics._last_worker_thread_id != 0u && diagnostics._last_worker_thread_id !=
                    static_cast<u64>(std::hash<std::thread::id>{}(std::this_thread::get_id())) && diagnostics._discarded_completions > 0u,
                "native diagnostics contain actual worker provenance and rejected late completions");
        std::ofstream report(root / "result.json", std::ios::binary);
        report << "{\"passed\":true,\"checks\":" << s_checks << ",\"prepare_count\":" << diagnostics._prepare_count
               << ",\"integrate_count\":" << diagnostics._integrate_count << ",\"commit_count\":" << diagnostics._commit_count
               << ",\"discarded_completions\":" << diagnostics._discarded_completions
               << ",\"last_worker_thread_id\":" << diagnostics._last_worker_thread_id << "}";
        resources.ReleaseRuntimeResources();
        std::cout << "AssetLoadPipelineSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "AssetLoadPipelineSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
