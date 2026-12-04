#include "Animation/Clip.h"
#include "Assets/Asset.h"
#include "Assets/AssetDocument.h"
#include "Assets/AssetRegistry.h"
#include "Assets/ScriptAsset.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/TimeMgr.h"
#include "Scene/Scene.h"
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
        if (!condition) throw std::runtime_error(message);
    }

    Scope<Asset> Candidate(const Guid &guid, const String &uri, Ref<ScriptAsset> object = nullptr)
    {
        auto asset = MakeScope<Asset>(guid, ScriptAsset::StaticType(), uri);
        asset->_p_obj = std::move(object);
        return asset;
    }

    void CheckCopyFrom()
    {
        Asset source(Guid::Generate(), ScriptAsset::StaticType(), "editor://registration/copy.alasset");
        source.CandidateRecord()._domain = EAssetDomain::kEditor;
        source._p_obj = MakeRef<ScriptAsset>("project://source.lua");
        source._addi_info = "copy metadata";
        source.CandidateRecord()._source_reference = "project://source.lua";
        source._artifact_key = {11u, 22u, 33u, 4u, 5u};
        source.CandidateRecord()._dependencies.push_back({Guid::Generate(), EAssetDependencyType::kBuildAndRuntime});
        Asset destination;
        const auto editor_revision = destination.MarkModified();
        destination.MarkSaved(editor_revision);
        destination.CopyFrom(source);
        Require(destination.GetGuid() == source.GetGuid() && destination._p_obj == source._p_obj &&
                    destination.Record()._uri == source.Record()._uri && destination.Record()._type == source.Record()._type,
                "CopyFrom transfers persistent identity, type and object");
        Require(destination.Record()._domain == source.Record()._domain && destination._artifact_key == source._artifact_key &&
                    destination.Record()._source_reference == source.Record()._source_reference && destination._addi_info == source._addi_info,
                "CopyFrom transfers domain, artifact key and source metadata");
        Require(destination.Record()._dependencies.size() == 1u && destination.Record()._dependencies[0]._guid == source.Record()._dependencies[0]._guid &&
                    destination.Record()._dependencies[0]._type == EAssetDependencyType::kBuildAndRuntime &&
                    destination.Record()._dependency_state == EAssetDependencyState::kUnknown,
                "CopyFrom retains dependency metadata without claiming an unknown list is complete");
        Require(destination.GetRevision() == editor_revision && destination.GetSavedRevision() == editor_revision && !destination.IsDirty(),
                "CopyFrom preserves the stable destination's editor revision state");
    }

    void CheckStableRegistration(ResourceMgr &resources)
    {
        const Guid guid = Guid::Generate();
        const String uri = "project://registration/stable.alasset";
        const u64 record_count = resources.AssetNum();
        Require(resources.RegisterAsset(Candidate(Guid::EmptyGuid(), "project://registration/no-guid.alasset")) == nullptr &&
                    resources.AssetNum() == record_count, "raw registration rejects an absent GUID without inventing persistent identity");
        auto &registry = resources.GetMutableAssetRegistry();
        const auto handle = registry.GetOrCreateHandle<ScriptAsset>(guid);
        auto *stable = resources.RegisterAsset(Candidate(guid, uri));
        Require(stable != nullptr && resources.GetAsset(guid) == stable && resources.GetAsset(uri) == stable,
                "unloaded metadata registers by URI and GUID");
        Require(handle.IsValid() && !handle.Resolve() && handle.GetRevision() == 0u, "unloaded metadata does not publish a fictitious snapshot");
        const auto saved_revision = stable->MarkModified();
        stable->MarkSaved(saved_revision);
        const auto editor_revision = stable->MarkModified();
        auto first = MakeRef<ScriptAsset>("project://first.lua");
        auto loaded = Candidate(guid, uri, first);
        loaded->_artifact_key = {101u, 102u, 103u, 7u, 8u};
        const AssetArtifactKey first_key = loaded->_artifact_key;
        const Guid dependency = Guid::Generate();
        loaded->CandidateRecord()._dependencies.push_back({dependency, EAssetDependencyType::kBuildAndRuntime});
        Require(resources.RegisterAsset(std::move(loaded)) == stable, "unloaded-to-loaded registration preserves Asset pointer");
        Require(resources.GetRef<ScriptAsset>(uri) == first && resources.Get<ScriptAsset>(guid) == first.get() &&
                    resources.Get<ScriptAsset>(first->ID()) == first.get() && handle.Resolve().get() == first.get(),
                "cache, GUID, ObjectId and registry resolve the same first snapshot");
        Require(handle.GetRevision() == 1u && stable->_artifact_key == first_key && registry.GetArtifactKey(handle) == first_key,
                "first load publishes once with matching artifact metadata");
        Require(stable->Record()._dependencies.size() == 1u && stable->Record()._dependencies[0]._guid == dependency &&
                    stable->Record()._dependencies[0]._type == EAssetDependencyType::kBuildAndRuntime,
                "registration copies candidate runtime dependency metadata");
        auto second = MakeRef<ScriptAsset>("project://second.lua");
        auto replacement = Candidate(guid, uri, second);
        replacement->_artifact_key = {201u, 202u, 203u, 9u, 10u};
        const AssetArtifactKey second_key = replacement->_artifact_key;
        Require(resources.RegisterAsset(std::move(replacement)) == stable, "loaded overwrite also preserves Asset pointer");
        Require(stable->GetRevision() == editor_revision && stable->GetSavedRevision() == saved_revision && stable->IsDirty(),
                "loaded overwrite preserves existing editor modification state");
        Require(resources.GetAsset(uri) == stable && resources.GetAsset(guid) == stable && resources.GetRef<ScriptAsset>(uri) == second &&
                    resources.Get<ScriptAsset>(guid) == second.get() && resources.Get<ScriptAsset>(second->ID()) == second.get() &&
                    handle.Resolve().get() == second.get() && handle.GetRevision() == 2u,
                "loaded overwrite atomically updates every public lookup and publishes once");
        Require(resources.GetAssetGuid(first.get()).IsEmpty() && resources.Get<ScriptAsset>(first->ID()) == nullptr &&
                    resources.GetAssetGuid(second.get()) == guid && resources.GetAssetPath(second.get()) == uri,
                "replaced object loses stale reverse ownership while replacement gains it");
        Require(stable->_artifact_key == second_key && registry.GetArtifactKey(handle) == second_key && stable->Record()._dependencies.empty() &&
                    stable->Record()._dependency_state == EAssetDependencyState::kUnknown,
                "overwrite replaces incomplete dependency metadata and retains its explicit unknown state");
        resources.UnRegisterAsset(stable);
        Require(!handle.IsValid() && !handle.Resolve() && resources.GetAsset(uri) == nullptr && resources.GetAsset(guid) == nullptr &&
                    resources.GetRef<ScriptAsset>(uri) == nullptr && resources.GetAssetGuid(second.get()).IsEmpty(),
                "unregister removes persistent cache, metadata, reverse ownership and handle together");
    }

    void CheckCreateAndMove(ResourceMgr &resources)
    {
        const String original_uri = "project://registration/created.alasset", moved_uri = "project://registration/moved.alasset";
        auto first = MakeRef<ScriptAsset>("project://source.lua");
        auto *stable = resources.CreateAsset(original_uri, first, true, "project://source.lua");
        Require(stable != nullptr && !stable->GetGuid().IsEmpty(), "CreateAsset produces a persistent registration with an explicit new GUID");
        const Guid guid = stable->GetGuid();
        Require(stable->Record()._source_reference == "project://source.lua", "creation commits the source locator before publication");
        const auto handle = resources.GetOrCreateAssetHandle<ScriptAsset>(guid);
        Require(handle.Resolve().get() == first.get() && handle.GetRevision() == 1u, "CreateAsset new snapshot publishes exactly once");
        auto second = MakeRef<ScriptAsset>("project://replacement.lua");
        Require(resources.CreateAsset(original_uri, second, false) == nullptr && handle.GetRevision() == 1u &&
                    resources.GetRef<ScriptAsset>(original_uri) == first,
                "CreateAsset overwrite=false does not mutate a registered object");
        Require(resources.CreateAsset(original_uri, second) == stable && stable->GetGuid() == guid && handle.GetRevision() == 2u &&
                    handle.Resolve().get() == second.get() && resources.GetRef<ScriptAsset>(original_uri) == second,
                "CreateAsset overwrite preserves stable identity and publishes one new revision");
        const auto dependency = Guid::Generate();
        auto &registry = resources.GetMutableAssetRegistry();
        registry.SetDependencies(handle, {{dependency, EAssetDependencyType::kRuntime}});
        const Path source_path = ResourceMgr::GetResSysPath("project://replacement.lua");
        fs::create_directories(source_path.parent_path());
        {
            std::ofstream source(source_path, std::ios::binary);
            source << "return {}";
            Require(source.good(), "persisted move fixture has a real script source");
        }
        fs::create_directories(ResourceMgr::GetResSysPath(original_uri).parent_path());
        Require(resources.SaveAsset(stable), "move operates on a persisted document");
        registry.SetDependencies(handle, {{dependency, EAssetDependencyType::kRuntime}});
        Require(resources.MoveAsset(stable, moved_uri), "MoveAsset updates the URI");
        Require(resources.GetAsset(original_uri) == nullptr && !resources.GetRef<ScriptAsset>(original_uri) &&
                    resources.GetAsset(moved_uri) == stable && resources.GetRef<ScriptAsset>(moved_uri) == second &&
                    resources.GetAssetPath(second.get()) == moved_uri && resources.GuidToAssetPath(guid) == moved_uri,
                "move updates cache and reverse URI without leaving old-key aliases");
        Require(handle.IsValid() && handle.GetRevision() == 2u && handle.Resolve().get() == second.get() &&
                    registry.GetDependencies(handle).size() == 1u,
                "move does not republish or invalidate the snapshot and its dependencies");
        resources.UnRegisterAsset(stable);
        Require(!handle.IsValid() && !resources.GetRef<ScriptAsset>(moved_uri), "created/moved asset cleans up without a stale pending save");
    }

    void CheckAliases(ResourceMgr &resources)
    {
        auto shared = MakeRef<ScriptAsset>("project://shared.lua");
        const Guid first_guid = Guid::Generate(), second_guid = Guid::Generate();
        const String first_uri = "project://registration/alias-a.alasset", second_uri = "project://registration/alias-b.alasset";
        auto *first = resources.RegisterAsset(Candidate(first_guid, first_uri, shared));
        auto *second = resources.RegisterAsset(Candidate(second_guid, second_uri, shared));
        Require(first != nullptr && second != nullptr && first != second, "shared object permits independent persistent GUID aliases");
        const auto first_handle = resources.GetOrCreateAssetHandle<ScriptAsset>(first_guid);
        const auto second_handle = resources.GetOrCreateAssetHandle<ScriptAsset>(second_guid);
        Require(first_handle.Resolve().get() == shared.get() && second_handle.Resolve().get() == shared.get(),
                "both alias handles resolve the same owning object");
        const Guid reverse_guid = resources.GetAssetGuid(shared.get());
        Require(reverse_guid == first_guid || reverse_guid == second_guid, "reverse lookup chooses a registered alias owner");
        auto *removed = reverse_guid == first_guid ? first : second;
        auto *survivor = reverse_guid == first_guid ? second : first;
        const auto removed_handle = reverse_guid == first_guid ? first_handle : second_handle;
        const auto survivor_handle = reverse_guid == first_guid ? second_handle : first_handle;
        const String removed_uri = removed->Record()._uri, survivor_uri = survivor->Record()._uri;
        const Guid survivor_guid = survivor->GetGuid();
        resources.UnRegisterAsset(removed);
        Require(!removed_handle.IsValid() && !resources.GetRef<ScriptAsset>(removed_uri) && survivor_handle.IsValid() &&
                    survivor_handle.GetRevision() == 1u && survivor_handle.Resolve().get() == shared.get() &&
                    resources.GetRef<ScriptAsset>(survivor_uri) == shared,
                "removing one alias leaves the other cache and snapshot intact");
        Require(resources.GetAssetGuid(shared.get()) == survivor_guid && resources.GetAssetPath(shared.get()) == survivor_uri &&
                    resources.GetAsset(resources.GetAssetGuid(shared.get())) == survivor && resources.Get<ScriptAsset>(shared->ID()) == shared.get(),
                "removing the reverse owner reselects the surviving alias without dangling pointers");
        resources.UnRegisterAsset(survivor);
        Require(!survivor_handle.IsValid() && resources.GetAssetGuid(shared.get()).IsEmpty() &&
                    resources.Get<ScriptAsset>(shared->ID()) == nullptr && shared->SourceFile() == "project://shared.lua",
                "last alias removal releases registration while external shared ownership remains alive");
    }

    void CheckReentrantNotification(ResourceMgr &resources)
    {
        auto &registry = resources.GetMutableAssetRegistry();
        const Guid outer_guid = Guid::Generate(), nested_guid = Guid::Generate();
        const String outer_uri = "project://registration/outer.alasset", nested_uri = "project://registration/nested.alasset";
        const auto outer_handle = registry.GetOrCreateHandle<ScriptAsset>(outer_guid);
        auto outer_object = MakeRef<ScriptAsset>("project://outer.lua"), nested_object = MakeRef<ScriptAsset>("project://nested.lua");
        u32 callbacks = 0u;
        bool observed_commit = false;
        Asset *nested = nullptr;
        const auto listener = registry.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._asset._index != outer_handle._index || event._asset._slot_generation != outer_handle._slot_generation) return;
            ++callbacks;
            observed_commit = resources.GetAsset(outer_guid) != nullptr && resources.GetRef<ScriptAsset>(outer_uri) == outer_object &&
                              outer_handle.Resolve().get() == outer_object.get() && outer_handle.GetRevision() == 1u;
            nested = resources.RegisterAsset(Candidate(nested_guid, nested_uri, nested_object));
        });
        auto *outer = resources.RegisterAsset(Candidate(outer_guid, outer_uri, outer_object));
        registry.RemovePublishedListener(listener);
        Require(outer != nullptr && nested != nullptr && callbacks == 1u && observed_commit &&
                    resources.GetAsset(nested_guid) == nested && resources.GetRef<ScriptAsset>(nested_uri) == nested_object,
                "publication observes committed indices and can reenter RegisterAsset without holding the asset mutex");
        resources.UnRegisterAsset(outer);
        resources.UnRegisterAsset(nested);

        const Guid removed_guid = Guid::Generate();
        const String removed_uri = "project://registration/observer-removed.alasset";
        const auto removed_handle = registry.GetOrCreateHandle<ScriptAsset>(removed_guid);
        auto removed_object = MakeRef<ScriptAsset>("project://observer-removed.lua");
        u32 removal_callbacks = 0u;
        const auto removal_listener = registry.AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._asset._index != removed_handle._index || event._asset._slot_generation != removed_handle._slot_generation) return;
            ++removal_callbacks;
            resources.UnRegisterAsset(resources.GetAsset(removed_guid));
        });
        auto *removed = resources.RegisterAsset(Candidate(removed_guid, removed_uri, removed_object));
        registry.RemovePublishedListener(removal_listener);
        Require(removed == nullptr && removal_callbacks == 1u && !removed_handle.IsValid() && !removed_handle.Resolve() &&
                    resources.GetAsset(removed_guid) == nullptr && resources.GetRef<ScriptAsset>(removed_uri) == nullptr &&
                    resources.GetAssetGuid(removed_object.get()).IsEmpty(),
                "publication observer can unregister the committed asset without returning a dangling Asset pointer");
    }

    void CheckThrowingNotifications(ResourceMgr &resources)
    {
        auto &registry = resources.GetMutableAssetRegistry();
        const Guid guid = Guid::Generate();
        const String uri = "project://registration/observer-error.alasset";
        const auto handle = registry.GetOrCreateHandle<ScriptAsset>(guid);
        auto object = MakeRef<ScriptAsset>("project://observer-error.lua");
        u32 throwing_callbacks = 0u, healthy_callbacks = 0u;
        Vector<u64> listeners;
        for (u32 index = 0u; index < 3u; ++index)
            listeners.push_back(registry.AddPublishedListener([&](const AssetPublishedEvent &event)
            {
                if (event._asset._index != handle._index || event._asset._slot_generation != handle._slot_generation) return;
                ++throwing_callbacks;
                throw std::runtime_error("intentional persistent publication observer error");
            }));
        for (u32 index = 0u; index < 2u; ++index)
            listeners.push_back(registry.AddPublishedListener([&](const AssetPublishedEvent &event)
            {
                if (event._asset._index == handle._index && event._asset._slot_generation == handle._slot_generation) ++healthy_callbacks;
            }));
        Asset *committed = nullptr;
        bool registration_threw = false;
        try { committed = resources.RegisterAsset(Candidate(guid, uri, object)); }
        catch (...) { registration_threw = true; }
        for (u64 listener : listeners) registry.RemovePublishedListener(listener);
        Require(!registration_threw && committed != nullptr && resources.GetAsset(guid) == committed &&
                    resources.GetRef<ScriptAsset>(uri) == object && resources.GetAssetGuid(object.get()) == guid &&
                    handle.Resolve().get() == object.get() && handle.GetRevision() == 1u,
                "observer exceptions cannot turn an already committed persistent registration into a failure");
        Require(throwing_callbacks == 3u && healthy_callbacks == 2u, "every publication observer runs even when other observers throw");
        resources.UnRegisterAsset(committed);

        AssetRegistry standalone;
        const auto standalone_handle = standalone.GetOrCreateHandle<ScriptAsset>(Guid::Generate());
        bool default_publish_threw = false;
        standalone.AddPublishedListener([](const AssetPublishedEvent &) { throw std::runtime_error("intentional direct Publish error"); });
        try { standalone.Publish(standalone_handle, object, {}); }
        catch (const std::runtime_error &) { default_publish_threw = true; }
        Require(default_publish_threw && standalone_handle.Resolve().get() == object.get(),
                "default direct Publish preserves observer error propagation after its snapshot commit");
    }

    void CheckUnmountAliases(ResourceMgr &resources)
    {
        auto shared = MakeRef<ScriptAsset>("engine://shared.lua");
        const Guid engine_guid = Guid::Generate(), project_guid = Guid::Generate();
        const String engine_uri = "engine://registration/shared.alasset", project_uri = "project://registration/shared.alasset";
        auto *engine_owner = resources.RegisterAsset(Candidate(engine_guid, engine_uri, shared));
        auto *project_owner = resources.RegisterAsset(Candidate(project_guid, project_uri, shared));
        Require(engine_owner != nullptr && project_owner != nullptr, "project and engine domains can hold persistent aliases to one object");
        const auto engine_handle = resources.GetOrCreateAssetHandle<ScriptAsset>(engine_guid);
        const auto project_handle = resources.GetOrCreateAssetHandle<ScriptAsset>(project_guid);
        resources.UnmountProject();
        Require(!resources.HasMountedDomain(EAssetDomain::kProject) && resources.GetAsset(project_guid) == nullptr &&
                    resources.GetAsset(project_uri) == nullptr && !resources.GetRef<ScriptAsset>(project_uri) &&
                    !project_handle.IsValid() && !project_handle.Resolve(),
                "project unmount removes its alias metadata, cache and handle together");
        Require(resources.GetAsset(engine_guid) == engine_owner && resources.GetAsset(engine_uri) == engine_owner &&
                    resources.GetRef<ScriptAsset>(engine_uri) == shared && resources.Get<ScriptAsset>(engine_guid) == shared.get() &&
                    resources.Get<ScriptAsset>(shared->ID()) == shared.get() && engine_handle.IsValid() &&
                    engine_handle.GetRevision() == 1u && engine_handle.Resolve().get() == shared.get() &&
                    resources.GetAssetGuid(shared.get()) == engine_guid && resources.GetAssetPath(shared.get()) == engine_uri,
                "project unmount preserves every surviving engine alias lookup, snapshot and reverse owner");
        resources.UnRegisterAsset(engine_owner);
        Require(!engine_handle.IsValid() && !resources.GetRef<ScriptAsset>(engine_uri) && resources.GetAssetGuid(shared.get()).IsEmpty(),
                "surviving engine alias unregisters cleanly after project unmount");
    }
    void CheckCompleteMetadata(ResourceMgr &resources)
    {
        const Guid guid = Guid::Generate(), dependency = Guid::Generate();
        const String uri = "project://registration/complete.alasset";
        auto first = Candidate(guid, uri, MakeRef<ScriptAsset>("project://complete.lua"));
        first->CandidateRecord()._dependencies = {{dependency, EAssetDependencyType::kBuildAndRuntime}};
        first->CandidateRecord()._dependency_state = EAssetDependencyState::kComplete;
        auto *asset = resources.RegisterAsset(std::move(first));
        const auto handle = resources.GetOrCreateAssetHandle<ScriptAsset>(guid);
        bool observed_complete = false;
        const auto listener = resources.GetMutableAssetRegistry().AddPublishedListener([&](const AssetPublishedEvent &event)
        {
            if (event._asset._index == handle._index && event._asset._slot_generation == handle._slot_generation)
            {
                const auto dependencies = resources.GetAssetDependencies(guid);
                const auto projected = resources.GetAssetRegistry().GetDependencies(handle);
                observed_complete = dependencies._state == EAssetDependencyState::kComplete && dependencies._dependencies.size() == 1u &&
                    dependencies._dependencies.front()._guid == dependency && projected.size() == 1u && projected.front()._guid == dependency;
            }
        });
        auto incomplete = Candidate(guid, uri, MakeRef<ScriptAsset>("project://incomplete.lua"));
        incomplete->CandidateRecord()._dependencies = {{Guid::Generate(), EAssetDependencyType::kRuntime}};
        Require(resources.RegisterAsset(std::move(incomplete)) == asset, "an incomplete payload candidate replaces the snapshot");
        resources.GetMutableAssetRegistry().RemovePublishedListener(listener);
        Require(observed_complete, "publication sees complete authoritative dependencies and their committed registry projection");
        resources.UnRegisterAsset(asset);
    }

    void CheckDeferredOwnerCallback(ResourceMgr &resources)
    {
        const Guid guid = Guid::Generate();
        auto object = MakeRef<ScriptAsset>("project://deferred.lua");
        auto *asset = resources.RegisterAsset(Candidate(guid, "project://registration/deferred.alasset", object));
        const auto owner = std::this_thread::get_id();
        bool called = false, owner_callback = false, worker_rejected = false;
        resources.LoadAsync<ScriptAsset>(guid, nullptr, [&](Ref<ScriptAsset> loaded)
        {
            called = loaded == object;
            owner_callback = std::this_thread::get_id() == owner;
        });
        Require(!called, "LoadAsync callback is deferred until the owner Tick");
        const Guid missing_guid = Guid::Generate();
        AssetHandle<ScriptAsset> worker_handle, missing_worker_handle;
        std::thread worker([&]
        {
            worker_handle = resources.GetOrCreateAssetHandle<ScriptAsset>(guid);
            missing_worker_handle = resources.GetOrCreateAssetHandle<ScriptAsset>(missing_guid);
            try { resources.LoadAsync<ScriptAsset>(guid); }
            catch (const std::logic_error &) { worker_rejected = true; }
        });
        worker.join();
        Require(worker_rejected, "foreign-thread Catalog work is rejected before queue mutation");
        Require(worker_handle.Resolve().get() == object.get() && !missing_worker_handle.IsValid() &&
                    !resources.GetAssetRegistry().FindHandle(missing_guid).IsValid(),
                "worker handle lookup consumes published identity without querying Catalog or creating an unknown slot");
        resources.Tick(0.0f);
        Require(called && owner_callback, "deferred asset load and callback complete on the Catalog owner thread");
        resources.UnRegisterAsset(asset);
    }

    void CheckUnreadableDependencyDocument(ResourceMgr &resources)
    {
        const Guid guid = Guid::Generate();
        auto *metadata = resources.RegisterAsset(MakeScope<Asset>(guid, SceneManagement::Scene::StaticType(), "project://registration/missing.almap"));
        Require(metadata != nullptr && resources.Database().GetDependencies(guid)._state == EAssetDependencyState::kUnknown,
                "unread Scene dependency metadata starts unknown");
        const u64 handlers = resources.HandlerLoadCount();
        const auto dependencies = resources.GetAssetDependencies(guid);
        Require(dependencies._state == EAssetDependencyState::kError && !dependencies._error.empty() && resources.HandlerLoadCount() == handlers,
                "unreadable typed dependency document returns explicit error without runtime handler work");
        resources.UnRegisterAsset(metadata);
    }

    void CheckReloadIdentityConflict(ResourceMgr &resources)
    {
        const Guid guid = Guid::Generate();
        const String uri = "project://registration/header-conflict.alasset";
        auto object = MakeRef<ScriptAsset>("project://header-conflict.lua");
        auto *asset = resources.RegisterAsset(Candidate(guid, uri, object));
        const auto handle = resources.GetOrCreateAssetHandle<ScriptAsset>(guid);
        const Path path = ResourceMgr::GetResSysPath(uri);
        fs::create_directories(path.parent_path());
        std::ofstream document(path, std::ios::binary);
        document << "{\"_header\":{\"_format_version\":1,\"_guid\":\"" << Guid::Generate().ToString()
                 << "\",\"_asset_type\":\"Ailu::ScriptAsset\",\"_asset_name\":\"Conflict\",\"_dependencies\":[]}}";
        document.close();
        const u64 handlers = resources.HandlerLoadCount(), revision = handle.GetRevision();
        Require(!resources.ReloadAsset(asset) && resources.HandlerLoadCount() == handlers && handle.GetRevision() == revision &&
                    handle.Resolve().get() == object.get() && resources.Database().Find(guid)->_uri == uri,
                "reload header GUID conflict fails before handler work or snapshot publication");
        resources.UnRegisterAsset(asset);
    }

    void CheckAtlasCommit(ResourceMgr &resources)
    {
        auto atlas = MakeRef<Render::SpriteAtlas>("Catalog Atlas");
        atlas->Sprites().push_back(MakeRef<Render::Sprite>("First"));
        atlas->Sprites().push_back(MakeRef<Render::Sprite>("Second"));
        auto result = resources.CreateAndSaveAsset("project://registration/atlas.alasset", atlas);
        Require(result._success && result._asset != nullptr, "Atlas authoring commits its parent and child identities");
        const Guid owner = result._asset->GetGuid();
        const auto children = resources.Database().Children(owner);
        Require(children.size() == 2u && !resources.GetAssetGuid(atlas->Sprites()[0].get()).IsEmpty() &&
                    !resources.GetAssetGuid(atlas->Sprites()[1].get()).IsEmpty(), "Atlas save candidate children gain payload only after parent commit");
        const auto child_handle = resources.GetOrCreateAssetHandle<Render::Sprite>(children.front());
        Require(resources.ReloadAsset(result._asset), "Atlas reload validates a fresh candidate");
        auto loaded = resources.GetRef<Render::SpriteAtlas>("project://registration/atlas.alasset");
        Require(loaded && loaded != atlas && resources.Database().Children(owner) == children &&
                    !resources.GetAssetGuid(loaded->Sprites()[0].get()).IsEmpty() && resources.GetAssetGuid(atlas->Sprites()[0].get()).IsEmpty(),
                "Atlas reload retains child identities and replaces reverse payload ownership");
        resources.UnRegisterAsset(result._asset);
        Require(!child_handle.IsValid() && !resources.Database().Find(children.front()), "parent unregister invalidates child handle and metadata together");
    }

    void CheckClipShutdown(ResourceMgr &resources)
    {
        auto clip = MakeRef<AnimationClip>();
        clip->Name("AssetStreamingShutdown");
        clip->SpriteTrack().AddFrame({0.0f, Guid("11234567-89ab-cdef-0123-456789abcdef")});
        Weak<AnimationClip> clip_observer = clip;
        AnimationClipLibrary::AddClip(clip);
        clip.reset();
        Require(!clip_observer.expired(), "legacy library retains the clip before runtime resource release");
        bool ran_after_shutdown = false;
        resources.LoadAsync<ScriptAsset>(Guid::Generate(), nullptr, [&](Ref<ScriptAsset>) { resources.BeginShutdown(); });
        resources.LoadAsync<ScriptAsset>(Guid::Generate(), nullptr, [&](Ref<ScriptAsset>) { ran_after_shutdown = true; });
        resources.Tick(0.0f);
        Require(!ran_after_shutdown, "shutdown requested by a deferred callback cancels the remaining queue safely");
        resources.Drain();
        resources.ReleaseRuntimeResources();
        Require(clip_observer.expired(), "runtime release destroys legacy clip payload before Allocator shutdown");
        Require(AnimationClipLibrary::Begin() == AnimationClipLibrary::End(), "runtime release empties every legacy clip owner");
        clip_observer.reset();
        resources.ReleaseRuntimeResources();
        Require(AnimationClipLibrary::Begin() == AnimationClipLibrary::End(), "repeated runtime resource release remains safe");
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
    int result = 0;
    try
    {
        ResourceMgr::Init();
        ResourceMgrInitConfig config;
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
        Require(ResourceMgr::Get().Initialize(config) == 0, "isolated CPU-only ResourceMgr initializes");
        CheckCopyFrom();
        CheckStableRegistration(ResourceMgr::Get());
        CheckCreateAndMove(ResourceMgr::Get());
        CheckAliases(ResourceMgr::Get());
        CheckReentrantNotification(ResourceMgr::Get());
        CheckThrowingNotifications(ResourceMgr::Get());
        CheckCompleteMetadata(ResourceMgr::Get());
        CheckDeferredOwnerCallback(ResourceMgr::Get());
        CheckUnreadableDependencyDocument(ResourceMgr::Get());
        CheckReloadIdentityConflict(ResourceMgr::Get());
        CheckAtlasCommit(ResourceMgr::Get());
        CheckUnmountAliases(ResourceMgr::Get());
        CheckClipShutdown(ResourceMgr::Get());
        std::cout << "ResourceRegistrationSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "ResourceRegistrationSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    if (ResourceMgr::TryGet() != nullptr)
    {
        ResourceMgr::Get().BeginShutdown();
        ResourceMgr::Get().Drain();
        ResourceMgr::Get().ReleaseRuntimeResources();
        ResourceMgr::Shutdown();
    }
    JobSystem::Shutdown();
    TimeMgr::Get().Finalize();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    fs::current_path(original_directory);
    return result;
}
