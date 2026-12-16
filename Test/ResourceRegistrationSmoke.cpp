#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Framework/Common/ThreadPool.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetStorage.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "AssetHandlerFixture.h"
#include "Animation/Clip.h"
#include "Assets/ScriptAsset.h"
#include "Assets/AssetHandlers.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "AssetSystemTestAccess.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/2D/SpriteAtlas.h"
#include "Scene/Scene.h"
#include <filesystem>
#include <fstream>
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
            throw std::runtime_error(message);
    }
    void WriteScript(AssetSystem &resources, const Guid &guid, const String &uri, String source = "project://source.lua")
    {
        AssetRecord record;
        record._guid = guid;
        record._uri = uri;
        record._name = "Registration fixture";
        record._type = ScriptAsset::StaticType();
        const auto source_path = AssetSystem::GetResSysPath(source);
        fs::create_directories(source_path.parent_path());
        std::ofstream(source_path, std::ios::binary) << "return {}";
        AssetSaveContext save;
        save._record = &record;
        save._snapshot = MakeRef<ScriptAsset>(source);
        save._storage = &resources.Storage();
        save._database = &resources.Database();
        save._registry = &resources.GetAssetRegistry();
        save._system_path = AssetSystem::GetResSysPath(uri);
        ScriptAssetHandler handler;
        Require(Test::WriteFixtureDocument(save._system_path, static_cast<IAssetHandler &>(handler).Save(save)), "write explicit-identity fixture without publication");
    }
    void CheckStableRegistration(AssetSystem &resources)
    {
        const Guid guid = Guid::Generate();
        const String uri = "project://registration/stable.alasset";
        WriteScript(resources, guid, uri);
        const auto registered = resources.Authoring().RegisterDocument(uri, ScriptAsset::StaticType());
        const auto handle = resources.GetHandle<ScriptAsset>(guid);
        Require(registered._success && registered._guid == guid && resources.Database().Find(uri)->_guid == guid,
                "unloaded metadata registers with the exact persisted URI and GUID");
        Require(handle.IsValid() && !handle.Resolve() && handle.GetRevision() == 0u, "metadata registration creates no fictitious snapshot");
        const auto first = resources.LoadSnapshot<ScriptAsset>(guid);
        Require(first && handle.Resolve().get() == first.get() && handle.GetRevision() == 1u && resources.GetHandle<ScriptAsset>(first->ID()).ResolveMutableSnapshot() == first,
                "first load publishes one snapshot across handle and current object lookup");
        const auto saved = resources.Authoring().MarkModified(guid);
        const auto second = MakeRef<ScriptAsset>("project://second.lua");
        const auto replacement = resources.Authoring().Create(uri, second);
        Require(replacement._success && replacement._guid == guid && handle.Resolve().get() == second.get() && handle.GetRevision() == 2u,
                "overwrite preserves identity and publishes exactly once");
        Require(resources.Authoring().EditState(guid)._revision >= saved && first->SourceFile() == "project://source.lua",
                "publication preserves independent edit history and retained old payload");
        Require(resources.GetAssetGuid(first.get()).IsEmpty() && !resources.GetHandle<ScriptAsset>(first->ID()).ResolveMutableSnapshot() &&
                    resources.GetAssetGuid(second.get()) == guid && resources.GetAssetPath(second.get()) == uri,
                "replacement updates current object identity index without retaining stale current ownership");
        // This suite explicitly invalidates identity lifetime, including dirty fixture publications and deferred listener cleanup.
        resources.Unregister(guid, true);
        Require(!handle.IsValid() && !handle.Resolve() && !resources.Database().Find(uri) && resources.GetAssetGuid(second.get()).IsEmpty(),
                "unregister invalidates identity, current index and handle together");
    }
    void CheckCreateAndMove(AssetSystem &resources)
    {
        const String uri = "project://registration/created.alasset", moved = "project://registration/moved.alasset";
        const auto first = MakeRef<ScriptAsset>("project://source.lua");
        const auto created = resources.Authoring().CreateAndSave(uri, first);
        Require(created._success && !created._guid.IsEmpty(), "authoring allocates explicit persistent identity");
        const auto handle = resources.GetHandle<ScriptAsset>(created._guid);
        const auto revision = handle.GetRevision();
        const auto denied = resources.Authoring().Create(uri, MakeRef<ScriptAsset>("project://denied.lua"), false);
        Require(!denied._success && handle.GetRevision() == revision && handle.Resolve().get() == first.get(), "overwrite=false is nonmutating");
        Require(resources.Authoring().Move(created._guid, moved) && !resources.Database().Find(uri) &&
                    resources.Database().Find(moved)->_guid == created._guid && resources.GetAssetPath(first.get()) == moved,
                "move updates the metadata and current reverse URI without old-key aliases");
        Require(handle.IsValid() && handle.GetRevision() == revision && handle.Resolve().get() == first.get(),
                "move preserves handle generation and exact snapshot revision");
        resources.Unregister(created._guid, true);
        Require(!handle.IsValid(), "moved owner unregister invalidates its old handle");
    }
    void CheckAliases(AssetSystem &resources)
    {
        const auto shared = MakeRef<ScriptAsset>("project://source.lua");
        const auto first = resources.Authoring().Create("project://registration/alias-a.alasset", shared);
        const auto second = resources.Authoring().Create("project://registration/alias-b.alasset", shared);
        Require(first._success && second._success && first._guid != second._guid, "two persistent identities may reference one exact object");
        const auto first_handle = resources.GetHandle<ScriptAsset>(first._guid), second_handle = resources.GetHandle<ScriptAsset>(second._guid);
        const Guid reverse = resources.GetAssetGuid(shared.get());
        const Guid removed = reverse, survivor = reverse == first._guid ? second._guid : first._guid;
        resources.Unregister(removed, true);
        Require(resources.GetAssetGuid(shared.get()) == survivor && resources.GetHandle<ScriptAsset>(survivor).ResolveMutableSnapshot() == shared &&
                    resources.GetHandle<ScriptAsset>(shared->ID()).ResolveMutableSnapshot() == shared, "current reverse ownership reselects a surviving identity");
        resources.Unregister(survivor, true);
        Require(!first_handle.IsValid() && !second_handle.IsValid() && resources.GetAssetGuid(shared.get()).IsEmpty() &&
                    shared->SourceFile() == "project://source.lua", "last unregister retires current cache while exact consumer snapshot remains valid");
    }
    void CheckReentrantNotification(AssetSystem &resources)
    {
        const String uri = "project://registration/observer.alasset";
        const auto initial = resources.Authoring().Create(uri, MakeRef<ScriptAsset>("project://source.lua"));
        const auto handle = resources.GetHandle<ScriptAsset>(initial._guid);
        const auto next = MakeRef<ScriptAsset>("project://next.lua");
        bool observed = false;
        u32 callbacks = 0u;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._asset._index != handle._index)
                return;
            ++callbacks;
            observed = resources.Database().Find(uri)->_guid == initial._guid && handle.Resolve().get() == next.get();
            resources.Unregister(initial._guid, true);
        });
        const auto changed = resources.Authoring().Create(uri, next);
        resources.RemovePublishedListener(listener);
        Require(changed._success && callbacks == 1u && observed, "notification queries observe complete state without deadlock");
        resources.Tick(0.0f);
        Require(!handle.IsValid() && !resources.Database().Find(initial._guid), "listener mutation is deferred through the owner queue");
    }
    void CheckThrowingNotifications(AssetSystem &resources)
    {
        const String uri = "project://registration/throw.alasset";
        const auto initial = resources.Authoring().Create(uri, MakeRef<ScriptAsset>("project://source.lua"));
        const auto handle = resources.GetHandle<ScriptAsset>(initial._guid);
        auto &registry = Ailu::AssetSystemTestAccess::Registry(resources);
        u32 errors = 0u, healthy = 0u;
        const auto throwing = registry.AddPublishedListener([&](const AssetPublishedEvent &)
        {
            ++errors;
            throw std::runtime_error("expected observer error");
        });
        const auto following = registry.AddPublishedListener([&](const AssetPublishedEvent &) { ++healthy; });
        const auto next = MakeRef<ScriptAsset>("project://next.lua");
        const auto result = resources.Authoring().Create(uri, next);
        registry.RemovePublishedListener(throwing);
        registry.RemovePublishedListener(following);
        Require(result._success && errors == 1u && healthy == 1u && handle.Resolve().get() == next.get(),
                "observer failures cannot roll back committed publication or skip later observers");
        resources.Unregister(initial._guid, true);
    }
    void CheckCompleteMetadata(AssetSystem &resources)
    {
        const String uri = "project://registration/complete.alasset";
        const Guid guid = Guid::Generate();
        WriteScript(resources, guid, uri);
        Require(resources.Authoring().RegisterDocument(uri)._success, "register complete fixture metadata");
        const auto handle = resources.GetHandle<ScriptAsset>(guid);
        bool complete = false;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._asset._index == handle._index)
                complete = resources.GetAssetDependencies(guid)._state == EAssetDependencyState::kComplete &&
                           resources.GetAssetRegistry().GetDependencies(handle).empty();
        });
        Require(resources.LoadSnapshot<ScriptAsset>(guid) != nullptr, "complete metadata fixture loads");
        resources.RemovePublishedListener(listener);
        Require(complete, "publication sees complete authoritative dependencies and matching registry projection");
        resources.Unregister(guid, true);
    }
    void CheckDeferredOwnerCallback(AssetSystem &resources)
    {
        const auto object = MakeRef<ScriptAsset>("project://source.lua");
        const auto created = resources.Authoring().Create("project://registration/deferred.alasset", object);
        const auto owner = std::this_thread::get_id();
        bool called = false, owner_callback = false, worker_rejected = false;
        resources.LoadAsync<ScriptAsset>(created._guid, nullptr, [&](Ref<ScriptAsset> loaded)
        {
            called = loaded == object;
            owner_callback = owner == std::this_thread::get_id();
        });
        Require(!called, "async callback defers until owner Tick");
        const Guid missing = Guid::Generate();
        AssetHandle<ScriptAsset> worker_handle, missing_handle;
        std::thread worker([&]
        {
            worker_handle = resources.GetHandle<ScriptAsset>(created._guid);
            missing_handle = resources.GetHandle<ScriptAsset>(missing);
            try { resources.LoadAsync<ScriptAsset>(created._guid); }
            catch (const std::logic_error &) { worker_rejected = true; }
        });
        worker.join();
        Require(worker_rejected && worker_handle.Resolve().get() == object.get() && !missing_handle.IsValid() &&
                    !resources.GetAssetRegistry().FindHandle(missing).IsValid(), "worker handle reads neither access Catalog nor invent identities");
        resources.Tick(0.0f);
        Require(called && owner_callback, "deferred loading callback executes on owner thread");
        resources.Unregister(created._guid, true);
    }
    void CheckUnreadableDependencyDocument(AssetSystem &resources)
    {
        const String uri = "project://registration/missing.alasset";
        const Guid guid = Guid::Generate();
        const auto path = AssetSystem::GetResSysPath(uri);
        fs::create_directories(path.parent_path());
        std::ofstream document(path, std::ios::binary);
        document << "{\"_header\":{\"_format_version\":1,\"_guid\":\"" << guid.ToString()
                 << "\",\"_asset_type\":\"Ailu::SceneManagement::Scene\",\"_asset_name\":\"Missing\",\"_dependencies\":[]},\"_entities\":[]}";
        document.close();
        Require(resources.Authoring().RegisterDocument(uri)._success, "register document fixture");
        fs::remove(AssetSystem::GetResSysPath(uri));
        const auto count = resources.HandlerLoadCount();
        const auto dependencies = resources.GetAssetDependencies(guid);
        Require(dependencies._state == EAssetDependencyState::kError && !dependencies._error.empty() && resources.HandlerLoadCount() == count,
                "unreadable dependency document errors without handler side effects");
        resources.Unregister(guid, true);
    }
    void CheckReloadIdentityConflict(AssetSystem &resources)
    {
        const String uri = "project://registration/conflict.alasset";
        const Guid guid = Guid::Generate();
        WriteScript(resources, guid, uri);
        Require(resources.Authoring().RegisterDocument(uri)._success && resources.LoadSnapshot<ScriptAsset>(guid), "load identity fixture");
        const auto handle = resources.GetHandle<ScriptAsset>(guid);
        const auto old = handle.Resolve();
        const auto revision = handle.GetRevision(), count = resources.HandlerLoadCount();
        WriteScript(resources, Guid::Generate(), uri);
        Require(!resources.ReloadAsset(guid) && handle.Resolve() == old && handle.GetRevision() == revision &&
                    resources.HandlerLoadCount() == count && resources.Database().Find(uri)->_guid == guid,
                "header identity conflict fails before handler work and leaves last known good untouched");
        resources.Unregister(guid, true);
    }
    void CheckAtlasCommit(AssetSystem &resources)
    {
        const auto atlas = MakeRef<Render::SpriteAtlas>("Atlas");
        atlas->Sprites().push_back(MakeRef<Render::Sprite>("First"));
        atlas->Sprites().push_back(MakeRef<Render::Sprite>("Second"));
        const auto created = resources.Authoring().CreateAndSave("project://registration/atlas.alasset", atlas);
        Require(created._success && resources.Database().Children(created._guid).size() == 2u, "Atlas authoring atomically publishes complete group");
        const auto children = resources.Database().Children(created._guid);
        const auto child = resources.GetHandle<Render::Sprite>(children.front());
        Require(resources.ReloadAsset(created._guid), "Atlas reload validates fresh candidates");
        const auto loaded = resources.GetHandle<Render::SpriteAtlas>(created._guid).ResolveMutableSnapshot();
        Require(loaded && loaded != atlas && resources.Database().Children(created._guid) == children &&
                    !resources.GetAssetGuid(loaded->Sprites()[0].get()).IsEmpty() && resources.GetAssetGuid(atlas->Sprites()[0].get()).IsEmpty(),
                "Atlas reload preserves child identities and replaces only current reverse indices");
        resources.Unregister(created._guid, true);
        Require(!child.IsValid() && !resources.Database().Find(children.front()), "owner unregister invalidates child metadata and handles together");
    }
    void CheckDocumentChildCollision(AssetSystem &resources)
    {
        const String uri = "project://registration/collision-owner.alasset", rejected_uri = "project://registration/collision-rejected.alasset";
        auto atlas = MakeRef<Render::SpriteAtlas>("Collision owner");
        atlas->Sprites().push_back(MakeRef<Render::Sprite>("Stable child"));
        const auto created = resources.Authoring().CreateAndSave(uri, atlas);
        Require(created._success, "child collision fixture has a durable published owner group");
        const auto children = resources.Database().Children(created._guid);
        Require(children.size() == 1u, "child collision fixture has one canonical child");
        const auto owner_handle = resources.GetHandle<Render::SpriteAtlas>(created._guid);
        const auto child_handle = resources.GetHandle<Render::Sprite>(children.front());
        const auto old_owner = owner_handle.Resolve();
        const auto old_child = child_handle.Resolve();
        const auto revision = owner_handle.GetRevision(), child_revision = child_handle.GetRevision();
        JsonArchive input;
        input.Load(AssetSystem::GetResSysPath(uri));
        Require(input.IsLoaded(), "reopen valid Atlas document for a conflicting external fixture");
        SpriteAtlasAssetDocument conflict;
        input >> conflict;
        const Guid rejected_guid = Guid::Generate();
        conflict._header._guid = rejected_guid.ToString();
        conflict._header._asset_name = "Conflicting owner";
        JsonArchive output;
        for (const auto &property : conflict.GetType()->GetProperties())
            property.Serialize(&conflict, output);
        const Path rejected_path = AssetSystem::GetResSysPath(rejected_uri);
        Require(output.Save(rejected_path), "external conflict fixture preserves the old child GUID under a different owner");
        const auto read_bytes = [](const Path &path)
        {
            std::ifstream input(path, std::ios::binary);
            return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        };
        const auto *mount = resources.Storage().FindMount(EAssetDomain::kProject);
        const String database_before = read_bytes(mount->_database_path), document_before = read_bytes(rejected_path);
        const auto count = resources.AssetNum();
        u32 notifications = 0u;
        const auto listener = resources.AddPublishedListener([&](const AssetPublishedEvent &) { ++notifications; });
        const auto rejected = resources.Authoring().RegisterDocument(rejected_uri, Render::SpriteAtlas::StaticType());
        resources.RemovePublishedListener(listener);
        Require(!rejected._success && !resources.Database().Find(rejected_guid) && !resources.Database().Find(rejected_uri) &&
                    !resources.GetAssetRegistry().FindHandle(rejected_guid).IsValid() && resources.AssetNum() == count &&
                    resources.Database().Children(created._guid) == children &&
                    resources.Database().Find(children.front())->_sub_asset->_owner_guid == created._guid &&
                    owner_handle.Resolve() == old_owner && child_handle.Resolve() == old_child && owner_handle.GetRevision() == revision &&
                    child_handle.GetRevision() == child_revision && resources.GetAssetGuid(atlas->Sprites().front().get()) == children.front() &&
                    read_bytes(mount->_database_path) == database_before && read_bytes(rejected_path) == document_before && notifications == 0u,
                "late child collision restores the whole Catalog/Registry owner group and exact persisted bytes without success events");
        resources.Unregister(created._guid, true);
    }

    void CheckUnmountAliases(AssetSystem &resources)
    {
        const auto shared = MakeRef<ScriptAsset>("project://source.lua");
        const Guid engine_guid = Guid::Generate();
        WriteScript(resources, engine_guid, "engine://registration/shared.alasset");
        Require(resources.LoadSnapshot<ScriptAsset>("engine://registration/shared.alasset") != nullptr, "engine fixture loads through readonly runtime path");
        AssetCommitEntry engine_candidate;
        engine_candidate._guid = engine_guid;
        engine_candidate._object = shared;
        const auto engine = Ailu::AssetSystemTestAccess::Registry(resources).CommitGroup(engine_guid, {std::move(engine_candidate)}, {},
                                                                          EAssetUpdateReason::kInitialLoad);
        const auto project = resources.Authoring().Create("project://registration/shared.alasset", shared);
        Require(engine._success && project._success, "create cross-domain shared current snapshots");
        const auto engine_handle = resources.GetHandle<ScriptAsset>(engine_guid), project_handle = resources.GetHandle<ScriptAsset>(project._guid);
        resources.UnmountProject();
        Require(!project_handle.IsValid() && !resources.Database().Find(project._guid) && engine_handle.Resolve().get() == shared.get() &&
                    resources.GetAssetGuid(shared.get()) == engine_guid, "project unmount retains engine current ownership and invalidates project identity");
        resources.Unregister(engine_guid, true);
    }
    void CheckClipShutdown(AssetSystem &resources)
    {
        Weak<AnimationClip> observer;
        {
            const auto clip = MakeRef<AnimationClip>();
            observer = clip;
        }
        Require(observer.expired(), "unregistered clips retire with their actual consumer; no legacy static library remains");
        bool ran = false;
        resources.LoadAsync<ScriptAsset>(Guid::Generate(), nullptr, [&](Ref<ScriptAsset>) { resources.BeginShutdown(); });
        resources.LoadAsync<ScriptAsset>(Guid::Generate(), nullptr, [&](Ref<ScriptAsset>) { ran = true; });
        resources.Tick(0.0f);
        Require(!ran, "shutdown callback cancels the remaining deferred queue safely");
        resources.Drain();
        resources.ReleaseRuntimeResources();
        resources.ReleaseRuntimeResources();
    }
}

int wmain(int argc, wchar_t **argv)
{
    if (argc != 2) return 2;
    const fs::path root = fs::path(argv[1]).lexically_normal();
    const auto root_text = root.generic_wstring();
    if (!root.is_absolute() || !root_text.starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root)) return 2;
    fs::create_directories(root);
    const fs::path original_directory = fs::current_path();
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    JobSystem::Init(2u);
    Core::ThreadPool::Init(4u, "AssetSmokeBackground");
    int result = 0;
    try
    {
        AssetSystem::Init();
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
        fs::create_directories(config._engine_root);
        fs::create_directories(config._project_asset_root);
        fs::create_directories(config._project_library_root);
        {
            std::ofstream database(config._engine_root / "assetdb.alasset", std::ios::binary);
            database << "{\"assets\":[]}";
            if (!database.good()) throw std::runtime_error("Cannot write isolated engine asset database");
        }
        Require(AssetSystem::Get().Initialize(config) == 0, "isolated CPU-only ResourceMgr initializes");
        for (const char *source : {"source.lua", "second.lua", "next.lua", "denied.lua"})
        {
            std::ofstream file(config._project_asset_root / source, std::ios::binary);
            file << "return {}";
            Require(file.good(), "registration fixture has a real source for handler dependency validation");
        }
        CheckStableRegistration(AssetSystem::Get());
        CheckCreateAndMove(AssetSystem::Get());
        CheckAliases(AssetSystem::Get());
        CheckReentrantNotification(AssetSystem::Get());
        CheckThrowingNotifications(AssetSystem::Get());
        CheckCompleteMetadata(AssetSystem::Get());
        CheckDeferredOwnerCallback(AssetSystem::Get());
        CheckUnreadableDependencyDocument(AssetSystem::Get());
        CheckReloadIdentityConflict(AssetSystem::Get());
        CheckAtlasCommit(AssetSystem::Get());
        CheckDocumentChildCollision(AssetSystem::Get());
        CheckUnmountAliases(AssetSystem::Get());
        CheckClipShutdown(AssetSystem::Get());
        std::cout << "ResourceRegistrationSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "ResourceRegistrationSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    if (AssetSystem::TryGet() != nullptr)
    {
        AssetSystem::Get().BeginShutdown();
        AssetSystem::Get().Drain();
        AssetSystem::Get().ReleaseRuntimeResources();
        AssetSystem::Shutdown();
    }
    Core::ThreadPool::Shutdown();
    JobSystem::Shutdown();
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    fs::current_path(original_directory);
    return result;
}
