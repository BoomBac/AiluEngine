#include "Assets/AssetDocument.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "AssetSystemTestAccess.h"
#include "Render/Material.h"
#include "Render/Mesh.h"
#include "Graph/GraphAsset.h"
#include "Scene/Scene.h"
#include "Scene/SceneStreamingSystem.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::SceneManagement;
    namespace fs = std::filesystem;
    u32 s_checks = 0u;

    void Require(bool condition, const String &message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    SceneEntityDocument MakeEntity(const Guid &guid, const Guid &parent = Guid::EmptyGuid())
    {
        SceneEntityDocument entity;
        entity._entity_guid = guid;
        entity._has_transform_component = true;
        entity._has_hierarchy_component = true;
        entity._hierarchy_component._parent_guid = parent;
        return entity;
    }

    SceneAssetDocument MakeDocument()
    {
        SceneAssetDocument document;
        document._header._guid = Guid::Generate().ToString();
        document._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        return document;
    }

    void CheckGroupIndexAndPolicy()
    {
        auto document = MakeDocument();
        const Guid root_guid = Guid::Generate();
        const Guid child_guid = Guid::Generate();
        const Guid independent_guid = Guid::Generate();
        auto root = MakeEntity(root_guid);
        root._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        auto child = MakeEntity(child_guid, root_guid);
        auto independent = MakeEntity(independent_guid);
        document._streaming_enabled = true;
        document._entities = {root, child, independent};

        Vector<SceneStreamingGroupDescriptor> groups;
        HashMap<Guid, Guid, GuidHasher> entity_to_root;
        String error;
        Require(SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, &error), "valid document builds streaming groups");
        Require(groups.size() == 2u && groups[0]._document_indices.size() == 2u && groups[1]._document_indices.size() == 1u,
                "each root and its complete subtree form a deterministic group");
        Require(entity_to_root.at(child_guid) == root_guid && entity_to_root.at(independent_guid) == independent_guid,
                "all persistent GUIDs map to their root group");
        Require(SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, &error), "manual static groups need no distance bounds");

        document._entities[1]._has_script_component = true;
        Require(!SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, &error) && error.find("ScriptComponent") != String::npos,
                "runtime script component rejects the whole streaming group with an actionable error");
        document._entities[1]._has_script_component = false;
        document._entities[1]._unknown_component_fields.push_back("_has_future_runtime_component");
        Require(!SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, &error) &&
                    error.find("_has_future_runtime_component") != String::npos,
                "unknown serialized component fields cannot silently enter a streaming group");
        document._entities[1]._unknown_component_fields.clear();
        document._entities[1]._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        Require(!SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, &error) && error.find("Only group root") != String::npos,
                "only the group root may own streaming settings");

        document._entities[1]._streaming_settings = {};
        document._entities[0]._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kDistance);
        groups.clear();
        entity_to_root.clear();
        Require(SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, &error), "distance group index builds");
        Require(!SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, &error) && error.find("baked bounds") != String::npos,
                "distance policy requires valid baked bounds before use");

        const Guid mesh_guid = Guid::Generate();
        document._entities[0]._has_static_mesh_component = true;
        document._entities[0]._static_mesh_component._mesh_guid = mesh_guid.ToString();
        HashMap<Guid, AABB, GuidHasher> mesh_bounds;
        mesh_bounds.emplace(mesh_guid, AABB(Vector3f(-1.0f), Vector3f(1.0f)));
        Require(SceneStreamingSystem::BakeGroupBounds(document, groups, mesh_bounds, &error), "distance group bounds bake from supplied mesh geometry");
        Require(groups[0]._bounds_valid && SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, &error),
                "baked bounds make a valid distance group");
        mesh_bounds.clear();
        groups[0]._bounds_valid = false;
        Require(!SceneStreamingSystem::BakeGroupBounds(document, groups, mesh_bounds, &error) && error.find("cannot bake mesh bounds") != String::npos,
                "missing real mesh bounds fail without inventing a fallback box");

        document._entities[0]._streaming_settings._load_distance = 130.0f;
        document._entities[0]._streaming_settings._unload_distance = 130.0f;
        groups.clear();
        entity_to_root.clear();
        Require(SceneStreamingSystem::BuildGroupIndex(document, groups, entity_to_root, &error), "invalid distance values remain diagnosable");
        groups[0]._bounds_valid = true;
        groups[0]._world_bounds = AABB(Vector3f(-1.0f), Vector3f(1.0f));
        Require(!SceneStreamingSystem::ValidateDocument(document, groups, entity_to_root, &error) && error.find("distances") != String::npos,
                "distance hysteresis requires unload distance beyond load distance");

        auto legacy = MakeDocument();
        legacy._entities.push_back(MakeEntity(Guid::Generate()));
        Require(SceneStreamingSystem::BuildGroupIndex(legacy, groups, entity_to_root, &error) &&
                    SceneStreamingSystem::ValidateDocument(legacy, groups, entity_to_root, &error),
                "streaming-disabled legacy documents keep the eager default policy");
    }

    void CheckRequestAndDistanceState(AssetSystem &assets)
    {
        Scene scene("Streaming CPU fixture", false);
        const Guid manual_root = Guid::Generate();
        const Guid manual_child = Guid::Generate();
        const Guid distance_root = Guid::Generate();
        const Guid always_root = Guid::Generate();
        SceneStreamingGroupDescriptor manual_group;
        manual_group._root_guid = manual_root;
        manual_group._document_indices = {0u, 1u};
        manual_group._policy = EEntityStreamingPolicy::kManual;
        SceneStreamingGroupDescriptor distance_group;
        distance_group._root_guid = distance_root;
        distance_group._document_indices = {2u};
        distance_group._policy = EEntityStreamingPolicy::kDistance;
        distance_group._world_bounds = AABB(Vector3f(-1.0f), Vector3f(1.0f));
        distance_group._bounds_valid = true;
        distance_group._load_distance = 5.0f;
        distance_group._unload_distance = 10.0f;
        SceneStreamingGroupDescriptor always_group;
        always_group._root_guid = always_root;
        always_group._document_indices = {3u};
        always_group._policy = EEntityStreamingPolicy::kAlwaysLoaded;
        HashMap<Guid, Guid, GuidHasher> entity_to_root;
        entity_to_root.emplace(manual_root, manual_root);
        entity_to_root.emplace(manual_child, manual_root);
        entity_to_root.emplace(distance_root, distance_root);
        entity_to_root.emplace(always_root, always_root);
        SceneStreamingSystem streaming(assets, scene.LifetimeReference(), {manual_group, distance_group, always_group}, entity_to_root);
        SceneStreamingSystem other_streaming(assets, scene.LifetimeReference(), {manual_group},
                                             {{manual_root, manual_root}, {manual_child, manual_root}});

        const auto first_owner_request = streaming.RequestLoad(manual_root);
        const auto second_owner_request = other_streaming.RequestLoad(manual_root);
        Require(first_owner_request._id == second_owner_request._id,
                "independent Scene coordinators may allocate the same local request number");
        other_streaming.ReleaseRequest(first_owner_request);
        Require(other_streaming.Query(manual_root)._manual_request_count == 1u,
                "request token from another Scene coordinator cannot release its demand");
        other_streaming.ReleaseRequest(second_owner_request);
        streaming.ReleaseRequest(first_owner_request);
        Require(other_streaming.Query(manual_root)._manual_request_count == 0u,
                "request releases only through its owning Scene coordinator");
        streaming.Tick(0.0f);
        streaming.Tick(0.0f);
        Require(streaming.Query(always_root)._state == EEntityStreamingState::kReady && streaming.MarkLoaded(always_root),
                "AlwaysLoaded startup group becomes ready through the normal owner pipeline");
        Require(streaming.Query(always_root)._state == EEntityStreamingState::kLoaded && streaming.UnloadGroups().empty(),
                "integrated AlwaysLoaded group is not an unload candidate");

        Require(streaming.Query(distance_root)._state == EEntityStreamingState::kUnloaded,
                "distance group remains unloaded without a valid source, including at the origin");
        const auto first = streaming.RequestLoad(manual_child);
        const auto second = streaming.RequestLoad(manual_root);
        Require(first && second && streaming.Query(manual_root)._manual_request_count == 2u,
                "requests for members share their group demand count");
        streaming.ReleaseRequest(first);
        streaming.ReleaseRequest(first);
        Require(streaming.Query(manual_root)._manual_request_count == 1u,
                "releasing the same token twice does not underflow group demand");
        streaming.ReleaseRequest(second);
        streaming.Tick(0.0f);
        Require(streaming.Query(manual_root)._state == EEntityStreamingState::kUnloaded,
                "releasing all demand before owner tick cancels queued creation");

        const auto loading_request = streaming.RequestLoad(manual_root);
        streaming.Tick(0.0f);
        Require(streaming.Query(manual_root)._state == EEntityStreamingState::kLoading,
                "manual request enters asynchronous Loading before owner readiness");
        streaming.ReleaseRequest(loading_request);
        streaming.Tick(0.0f);
        Require(streaming.Query(manual_root)._state == EEntityStreamingState::kUnloaded && streaming.ReadyGroups().empty(),
                "cancelling Loading invalidates the generation and never publishes a stale ready group");

        const auto failed_request = streaming.RequestLoad(manual_root);
        const auto surviving_request = streaming.RequestLoad(manual_child);
        streaming.Tick(0.0f);
        streaming.Tick(0.0f);
        Require(streaming.Query(manual_root)._state == EEntityStreamingState::kReady,
                "empty-dependency manual group reaches owner-ready without blocking waits");
        Require(streaming.ReadyGroups().size() == 1u, "ready group remains available until Scene integration");
        Require(streaming.MarkFailed(manual_root, "fixture asset integration failure"), "fixture can record an explicit group failure");
        streaming.ReleaseRequest(failed_request);
        streaming.Tick(0.0f);
        Require(streaming.Query(manual_root)._state == EEntityStreamingState::kFailed &&
                    streaming.Query(manual_root)._manual_request_count == 1u,
                "releasing one of two manual demands does not implicitly retry a failed group");
        const auto retry_request = streaming.RequestLoad(manual_root);
        Require(retry_request && streaming.Query(manual_root)._state == EEntityStreamingState::kQueued,
                "a new explicit load request retries a failed group");
        streaming.Tick(0.0f);
        streaming.Tick(0.0f);
        Require(streaming.Query(manual_root)._state == EEntityStreamingState::kReady,
                "explicit retry returns the failed group to owner readiness");
        Require(streaming.MarkLoaded(manual_root), "successful Scene integration acknowledges the group");
        streaming.ReleaseRequest(surviving_request);
        streaming.ReleaseRequest(retry_request);
        const auto unload_candidates = streaming.UnloadGroups();
        Require(unload_candidates.size() == 1u && unload_candidates.front() == manual_root &&
                    std::find(unload_candidates.begin(), unload_candidates.end(), always_root) == unload_candidates.end() &&
                    streaming.MarkUnloading(manual_root),
                "manual group becomes an unload candidate after final request release");
        Require(streaming.MarkUnloaded(manual_root), "group reaches unloaded after actual empty-scene deletion check");

        streaming.SetSourcePosition(Vector3f(6.0f, 0.0f, 0.0f));
        streaming.Tick(0.0f);
        Require(streaming.Query(distance_root)._distance_desired, "exact load-distance boundary enters the load radius");
        streaming.Tick(0.0f);
        Require(streaming.Query(distance_root)._state == EEntityStreamingState::kReady,
                "distance group progresses to ready through normal owner ticks");
        streaming.SetSourcePosition(Vector3f(7.0f, 0.0f, 0.0f));
        streaming.Tick(0.2f);
        Require(streaming.Query(distance_root)._distance_desired,
                "intermediate distance band preserves the previous desired state");
        streaming.SetSourcePosition(Vector3f(11.0f, 0.0f, 0.0f));
        streaming.Tick(0.2f);
        Require(!streaming.Query(distance_root)._distance_desired && streaming.Query(distance_root)._state == EEntityStreamingState::kUnloaded,
                "exact unload-distance boundary clears distance demand and cancels unintegrated readiness");
        streaming.SetSourcePosition(Vector3f::kZero);
        streaming.Tick(0.2f);
        streaming.Tick(0.0f);
        Require(streaming.Query(distance_root)._state == EEntityStreamingState::kReady,
                "reentry from outside the unload radius starts a fresh group generation");
        streaming.MarkFailed(distance_root, "fixture integration rejection");
        Require(streaming.Query(distance_root)._state == EEntityStreamingState::kFailed && streaming.Retry(distance_root),
                "failed ready integration requires an explicit retry");
        streaming.ClearSource();
        Require(!streaming.Query(distance_root)._distance_desired && streaming.Query(distance_root)._state == EEntityStreamingState::kUnloaded,
                "clearing source cancels distance demand and discards pending ready payload");
        streaming.Stop();

        SceneStreamingBudget budget;
        budget._max_concurrent_groups = 8u;
        Vector<SceneStreamingGroupDescriptor> large_groups;
        large_groups.reserve(2000u);
        Vector<StreamingRequest> requests;
        requests.reserve(2000u);
        for (u32 index = 0u; index < 2000u; ++index)
        {
            SceneStreamingGroupDescriptor group;
            group._root_guid = Guid::Generate();
            group._document_indices = {index};
            group._policy = EEntityStreamingPolicy::kManual;
            large_groups.push_back(std::move(group));
        }
        SceneStreamingSystem large_streaming(assets, scene.LifetimeReference(), std::move(large_groups), {}, budget);
        for (const auto &group : large_streaming.GetGroups())
            requests.push_back(large_streaming.RequestLoad(group._root_guid));
        large_streaming.Tick(0.0f);
        Require(large_streaming.GetStats()._loading_count == budget._max_concurrent_groups,
                "2000-group fixture respects the concurrent group loading budget");
        large_streaming.Tick(0.0f);
        Require(large_streaming.GetStats()._peak_loading_count <= budget._max_concurrent_groups &&
                    large_streaming.GetStats()._ready_count == budget._max_concurrent_groups,
                "2k groups progress in bounded waves without exceeding active preparation budget");
        for (const auto request_token : requests)
            large_streaming.ReleaseRequest(request_token);
        large_streaming.Stop();
    }

    AssetSystemInitConfig MakeCpuConfig(const Path &root)
    {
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
        std::ofstream database(config._engine_root / "assetdb.alasset", std::ios::binary);
        database << "{\"assets\":[]}";
        if (!database.good())
            throw std::runtime_error("write isolated empty engine asset database");
        return config;
    }

    void WriteSceneFixture(AssetSystem &assets, const String &uri, SceneAssetDocument &document)
    {
        JsonArchive archive;
        document.Serialize(archive);
        const Path path = AssetSystem::GetResSysPath(uri);
        fs::create_directories(path.parent_path());
        std::ofstream stream(path, std::ios::binary);
        const String bytes = archive.SaveToString();
        stream.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        stream.close();
        Require(stream.good(), "write isolated streaming Scene document");
        const auto registration = assets.Authoring().RegisterDocument(uri, SceneAssetDocument::StaticType());
        Require(registration._success && registration._guid == Guid(document._header._guid),
                "register isolated streaming Scene metadata without constructing runtime entities");
    }

    SceneAssetDocument MakePlayerFixture(Guid &always_guid, Guid &manual_root_guid, Vector<Guid> &manual_child_guids,
                                         Guid &distance_guid)
    {
        SceneAssetDocument document = MakeDocument();
        document._header._asset_type = AssetTypeName(SceneAssetDocument::StaticType());
        document._header._asset_name = "Streaming Player CPU Fixture";
        document._streaming_enabled = true;

        always_guid = Guid::Generate();
        auto always_entity = MakeEntity(always_guid);
        always_entity._tag_component._name = "Always";
        always_entity._hierarchy_component._sibling_index = 1u;
        document._entities.emplace_back(std::move(always_entity));

        manual_root_guid = Guid::Generate();
        auto manual_root = MakeEntity(manual_root_guid);
        manual_root._tag_component._name = "Manual Root";
        manual_root._hierarchy_component._sibling_index = 2u;
        manual_root._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        document._entities.emplace_back(std::move(manual_root));
        for (u32 index = 0u; index < 39u; ++index)
        {
            const Guid child_guid = Guid::Generate();
            auto child = MakeEntity(child_guid, manual_root_guid);
            child._tag_component._name = std::format("Manual Child {}", index);
            child._hierarchy_component._sibling_index = index;
            child._transform_component._position = Vector3f(static_cast<f32>(index), 1.0f, 2.0f);
            manual_child_guids.emplace_back(child_guid);
            document._entities.emplace_back(std::move(child));
        }

        distance_guid = Guid::Generate();
        auto distance = MakeEntity(distance_guid);
        distance._tag_component._name = "Distance Without Mesh";
        distance._hierarchy_component._sibling_index = 0u;
        distance._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        document._entities.emplace_back(std::move(distance));
        return document;
    }

    SceneAssetDocument MakeBudgetFixture(Vector<Guid> &group_roots, const Guid &shared_mesh_guid, const Guid &shared_material_guid)
    {
        auto document = MakeDocument();
        document._header._asset_type = AssetTypeName(SceneAssetDocument::StaticType());
        document._header._asset_name = "Streaming Budget CPU Fixture";
        document._streaming_enabled = true;
        group_roots.reserve(64u);
        for (u32 group_index = 0u; group_index < 64u; ++group_index)
        {
            const Guid root_guid = Guid::Generate();
            group_roots.emplace_back(root_guid);
            auto group_root = MakeEntity(root_guid);
            group_root._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
            group_root._tag_component._name = std::format("Budget Group {}", group_index);
            if (group_index < 2u)
            {
                group_root._has_static_mesh_component = true;
                group_root._static_mesh_component._mesh_guid = shared_mesh_guid.ToString();
                group_root._static_mesh_component._material_guids.push_back(shared_material_guid.ToString());
            }
            document._entities.emplace_back(std::move(group_root));
            for (u32 child_index = 0u; child_index < 31u; ++child_index)
            {
                const Guid child_guid = Guid::Generate();
                auto child = MakeEntity(child_guid, root_guid);
                child._hierarchy_component._sibling_index = child_index;
                child._tag_component._name = std::format("Budget Group {} Child {}", group_index, child_index);
                document._entities.emplace_back(std::move(child));
            }
        }
        return document;
    }

    AssetHandleBase RegisterResidentRuntimeAsset(AssetSystem &assets, const String &uri, const Guid &guid,
                                                  const Type *type, Ref<Object> object)
    {
        const Path path = AssetSystem::GetResSysPath(uri);
        fs::create_directories(path.parent_path());
        std::ofstream document(path, std::ios::binary);
        document << "{\"_header\":{\"_format_version\":1,\"_guid\":\"" << guid.ToString()
                 << "\",\"_asset_type\":\"" << AssetTypeName(type) << "\",\"_asset_name\":\"" << type->Name()
                 << "\",\"_dependencies\":[]}}";
        document.close();
        Require(document.good(), "write registered CPU runtime asset metadata into isolated project");
        const auto registration = assets.Authoring().RegisterDocument(uri, type);
        Require(registration._success && registration._guid == guid, "register CPU runtime asset metadata without loading its handler");
        auto &registry = AssetSystemTestAccess::Registry(assets);
        const auto handle = registry.RegisterIdentity(guid);
        Require(handle.IsValid() && registry.Publish(handle, std::move(object), {}),
                "publish a concrete CPU asset payload through the existing AssetRegistry");
        return handle;
    }

    void CheckSceneMgrStreaming(AssetSystem &assets, const Path &root)
    {
        Guid always_guid;
        Guid manual_root_guid;
        Vector<Guid> manual_child_guids;
        manual_child_guids.reserve(39u);
        Guid distance_guid;
        auto document = MakePlayerFixture(always_guid, manual_root_guid, manual_child_guids, distance_guid);
        const String uri = "project://Scenes/StreamingPlayer.almap";
        WriteSceneFixture(assets, uri, document);

        SceneManagement::SceneMgr manager;
        String error;
        const Guid missing_runtime_guid = Guid::Generate();
        auto missing_runtime_document = MakeDocument();
        missing_runtime_document._header._asset_type = AssetTypeName(SceneAssetDocument::StaticType());
        missing_runtime_document._header._asset_name = "Missing Runtime Header Dependency";
        missing_runtime_document._streaming_enabled = true;
        missing_runtime_document._header._dependencies.push_back({missing_runtime_guid, EAssetDependencyType::kRuntime});
        const String missing_runtime_uri = "project://Scenes/MissingRuntimeHeaderDependency.almap";
        WriteSceneFixture(assets, missing_runtime_uri, missing_runtime_document);
        error.clear();
        Require(!manager.OpenPlayerScene(missing_runtime_uri, &error) && error.find(missing_runtime_guid.ToString()) != String::npos,
                "missing runtime-only Scene header dependency fails Player startup with its GUID");

        const Guid ready_header_guid = Guid::Generate();
        auto ready_header_asset = MakeRef<GraphAsset>("Ready Header Graph");
        const auto ready_header_handle = RegisterResidentRuntimeAsset(assets, "project://Graphs/ReadyHeaderGraph.alasset", ready_header_guid,
                                                                      GraphAsset::StaticType(), ready_header_asset);
        auto header_dependency_document = MakeDocument();
        header_dependency_document._header._asset_type = AssetTypeName(SceneAssetDocument::StaticType());
        header_dependency_document._header._asset_name = "Header Dependency Scene";
        header_dependency_document._streaming_enabled = true;
        header_dependency_document._header._dependencies = {
            {ready_header_guid, EAssetDependencyType::kRuntime}, {Guid::Generate(), EAssetDependencyType::kBuild}};
        const String header_dependency_uri = "project://Scenes/HeaderDependency.almap";
        WriteSceneFixture(assets, header_dependency_uri, header_dependency_document);
        error.clear();
        Require(manager.OpenPlayerScene(header_dependency_uri, &error),
                "registered Ready Scene header dependency loads while a missing Build-only dependency is ignored: " + error);
        Require(ready_header_handle.Resolve() != nullptr && assets.GetAssetRegistry().QueryResidency(ready_header_handle)._pin_count > 0u,
                "Scene-lifetime owner pins a header-only Runtime dependency while Player Scene is active");
        manager.ExitPlayMode();
        Require(assets.GetAssetRegistry().QueryResidency(ready_header_handle)._pin_count == 0u,
                "Scene-lifetime header dependency pin releases with Player Scene teardown");

        Require(manager.OpenPlayerScene(uri, &error), "Player opens streaming document directly and loads initially required groups: " + error);
        auto *scene = manager.ActiveScene();
        Require(scene != nullptr && scene->EntityNum() == 1u && scene->FindEntity(always_guid) != ECS::kInvalidEntity,
                "Player startup instantiates AlwaysLoaded entities only");
        Require(scene->FindEntity(manual_root_guid) == ECS::kInvalidEntity && scene->FindEntity(distance_guid) == ECS::kInvalidEntity,
                "non-Always groups have no eager ECS placeholders");

        const u64 initial_structure_revision = scene->StructureRevision();
        const auto request = manager.Streaming()->RequestLoad(manual_child_guids[10u]);
        Require(static_cast<bool>(request), "member GUID resolves to its manual root group request");
        Require(manager.WaitForStreamingReady(10.0f, &error), "SceneMgr integrates a complete manual group: " + error);
        Require(scene->EntityNum() == 41u && scene->StructureRevision() == initial_structure_revision + 1u,
                "40-entity subtree commits atomically with one structure revision despite the default count budget");
        Require(manager.Streaming()->GetStats()._oversized_load_groups == 1u,
                "one indivisible group larger than the entity budget is recorded as oversized and still progresses");
        const ECS::Entity old_root = scene->FindEntity(manual_root_guid);
        Require(old_root != ECS::kInvalidEntity, "manual group root is active after load");
        const auto *root_hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(old_root);
        Require(root_hierarchy != nullptr, "manual root hierarchy is present");
        ECS::Entity child = root_hierarchy->_first_child;
        for (u32 index = 0u; index < manual_child_guids.size(); ++index)
        {
            Require(child != ECS::kInvalidEntity && scene->GetEntityGuid(child) == manual_child_guids[index],
                    "manual subtree preserves sibling order and persistent GUID identity");
            const auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(child);
            Require(transform != nullptr && transform->_local_transform._position.x == static_cast<f32>(index),
                    "manual subtree preserves authored local transforms");
            const auto *hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(child);
            child = hierarchy != nullptr ? hierarchy->_next_sibling : ECS::kInvalidEntity;
        }
        Require(child == ECS::kInvalidEntity, "manual group contains exactly the authored 40 siblings");

        const auto distance_request = manager.Streaming()->RequestLoad(distance_guid);
        Require(distance_request && manager.WaitForStreamingReady(10.0f, &error),
                "an independent manual group can be requested after another root is active: " + error);
        Require(scene->EntityNum() == 42u, "independent manual group loads without a Mesh asset");
        const auto *scene_root_hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(scene->SceneRoot());
        ECS::Entity scene_child = scene_root_hierarchy != nullptr ? scene_root_hierarchy->_first_child : ECS::kInvalidEntity;
        const Guid expected_roots[]{distance_guid, always_guid, manual_root_guid};
        for (const Guid &expected_root : expected_roots)
        {
            Require(scene_child != ECS::kInvalidEntity && scene->GetEntityGuid(scene_child) == expected_root,
                    "independently arriving top-level groups restore authored SceneRoot sibling order");
            const auto *hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(scene_child);
            scene_child = hierarchy != nullptr ? hierarchy->_next_sibling : ECS::kInvalidEntity;
        }
        Require(scene_child == ECS::kInvalidEntity, "top-level runtime sibling chain has no duplicate or omitted roots");
        manager.Streaming()->ReleaseRequest(distance_request);
        Require(manager.WaitForStreamingReady(10.0f, &error) && scene->EntityNum() == 41u,
                "independent group's explicit request release destroys only that group: " + error);

        manager.Streaming()->ReleaseRequest(request);
        Require(manager.WaitForStreamingReady(10.0f, &error), "final demand release destroys the loaded subtree: " + error);
        Require(scene->EntityNum() == 1u && scene->FindEntity(manual_root_guid) == ECS::kInvalidEntity &&
                    scene->StructureRevision() == initial_structure_revision + 4u,
                "unload waits for actual entity deletion and batches it as one structural change");
        const auto reload = manager.Streaming()->RequestLoad(manual_root_guid);
        Require(reload && manager.WaitForStreamingReady(10.0f, &error), "same authored GUID can be loaded again after deletion: " + error);
        const ECS::Entity new_root = scene->FindEntity(manual_root_guid);
        Require(new_root != ECS::kInvalidEntity && new_root != old_root,
                "reloaded persistent identity receives a fresh ECS handle generation");

        manager.ExitPlayMode();
        auto editing = manager.OpenScene(uri);
        Require(editing != nullptr && editing->EntityNum() == 42u,
                "editing Scene retains the complete document, including groups not active in Player");
        EntityStreamingSettings authored_manual_settings;
        authored_manual_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        Require(editing->SetEntityStreamingSettings(distance_guid, authored_manual_settings) && editing->HasUnsavedEdits(),
                "author an unsaved Manual policy for the meshless CPU fixture before streaming Play capture");
        const ECS::Entity editing_always = editing->FindEntity(always_guid);
        Require(editing->RenameEntity(editing_always, "Unsaved Always Edit"), "make an unsaved editing Scene change");
        auto anonymous_mesh = MakeRef<Render::Mesh>("Unsaved Anonymous Always Mesh");
        auto anonymous_material = MakeRef<Render::Material>(nullptr, "Unsaved Anonymous Always Material");
        auto &always_component = editing->GetRegister().AddComponent<ECS::StaticMeshComponent>(editing_always);
        always_component._p_mesh = anonymous_mesh;
        always_component._p_mats = {anonymous_material};
        editing->MarkEdited();

        const Guid old_mesh_guid = Guid::Generate();
        const Guid registered_material_guid = Guid::Generate();
        auto old_mesh = MakeRef<Render::Mesh>("Source Exact Old Mesh");
        auto source_material = MakeRef<Render::Material>(nullptr, "Source Registered Material");
        Weak<Render::Mesh> weak_old_mesh = old_mesh;
        const auto old_mesh_handle = RegisterResidentRuntimeAsset(assets, "project://Meshes/PlaySourceMesh.alasset", old_mesh_guid,
                                                                   Render::Mesh::StaticType(), old_mesh);
        RegisterResidentRuntimeAsset(assets, "project://Materials/PlaySourceMaterial.alasset", registered_material_guid,
                                     Render::Material::StaticType(), source_material);
        const ECS::Entity editing_manual_root = editing->FindEntity(manual_root_guid);
        auto &manual_component = editing->GetRegister().AddComponent<ECS::StaticMeshComponent>(editing_manual_root);
        manual_component._mesh_guid = old_mesh_guid;
        manual_component._p_mesh = old_mesh;
        manual_component._material_guids = {registered_material_guid};
        manual_component._p_mats = {source_material};
        editing->MarkEdited();
        editing->GetRegister().AddComponent<ECS::AudioSourceComponent>(editing_manual_root);
        editing->MarkEdited();
        SceneAssetDocument unsafe_capture;
        String capture_error;
        const bool unsafe_capture_succeeded = EntitySerializer::BuildSceneDocument(*editing, unsafe_capture, &capture_error);
        Require(!unsafe_capture_succeeded &&
                    capture_error.find("AudioSourceComponent") != String::npos &&
                    capture_error.find(manual_root_guid.ToString()) != String::npos,
                "streaming Play capture rejects an unsafe runtime-only component by stable type name and entity GUID: " + capture_error);
        editing->GetRegister().RemoveComponent<ECS::AudioSourceComponent>(editing_manual_root);
        Require(!editing->GetRegister().HasComponent<ECS::AudioSourceComponent>(editing_manual_root),
                "remove temporary unsupported AudioSourceComponent after rejection");
        editing->MarkEdited();

        auto new_current_mesh = MakeRef<Render::Mesh>("New Registry Mesh Version");
        Require(AssetSystemTestAccess::Registry(assets).Publish(old_mesh_handle, new_current_mesh, {}),
                "publish a newer Registry version while the editing Scene retains the exact old Mesh Ref");
        Require(old_mesh_handle.Resolve() == new_current_mesh && weak_old_mesh.lock() == old_mesh,
                "editing consumer owns the old concrete Mesh version after current publication advances");
        manager.EnterPlayMode();
        scene = manager.ActiveScene();
        const auto *runtime_tag = scene->GetRegister().GetComponent<ECS::TagComponent>(scene->FindEntity(always_guid));
        Require(scene->EntityNum() == 1u && runtime_tag != nullptr && runtime_tag->_name == "Unsaved Always Edit" &&
                    scene->FindEntity(manual_root_guid) == ECS::kInvalidEntity,
                "streaming Play captures unsaved editor values without cloning unloaded entities into ECS");
        const auto *runtime_always_component = scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(scene->FindEntity(always_guid));
        Require(runtime_always_component != nullptr && runtime_always_component->_p_mesh == anonymous_mesh &&
                    runtime_always_component->_p_mats.size() == 1u && runtime_always_component->_p_mats[0] != anonymous_material,
                "AlwaysLoaded Play restoration keeps its anonymous CPU Mesh and creates an independent Material instance");
        const auto manual_request = manager.Streaming()->RequestLoad(manual_root_guid);
        Require(manual_request && manager.WaitForStreamingReady(10.0f, &error), "Play restores the Manual group from editing source: " + error);
        const auto *runtime_manual_component = scene->GetRegister().GetComponent<ECS::StaticMeshComponent>(scene->FindEntity(manual_root_guid));
        Require(runtime_manual_component != nullptr && runtime_manual_component->_p_mesh == old_mesh &&
                    runtime_manual_component->_p_mesh != old_mesh_handle.Resolve() && runtime_manual_component->_p_mats.size() == 1u &&
                    runtime_manual_component->_p_mats[0] != source_material,
                "Manual Play group copies its exact old Mesh Ref and creates independent source Material instances");

        Require(editing->RenameEntity(editing_always, "Changed After Play Snapshot"), "advance source edit revision after Play startup snapshot");
        const auto stale_request = manager.Streaming()->RequestLoad(distance_guid);
        error.clear();
        Require(stale_request && !manager.WaitForStreamingReady(10.0f, &error) &&
                    error.find("editing source changed") != String::npos &&
                    manager.Streaming()->Query(distance_guid)._state == EEntityStreamingState::kFailed,
                "a late streaming group is rejected after its editing source revision changes");
        manager.ExitPlayMode();

        Vector<Guid> budget_group_roots;
        const Guid shared_mesh_guid = Guid::Generate();
        const Guid shared_material_guid = Guid::Generate();
        auto shared_mesh = MakeRef<Render::Mesh>("Shared Streaming Mesh");
        auto shared_material = MakeRef<Render::Material>(nullptr, "Shared Streaming Material");
        Weak<Render::Mesh> weak_mesh = shared_mesh;
        Weak<Render::Material> weak_material = shared_material;
        const auto mesh_handle = RegisterResidentRuntimeAsset(assets, "project://Meshes/SharedStreamingMesh.alasset",
                                                               shared_mesh_guid, Render::Mesh::StaticType(), shared_mesh);
        const auto material_handle = RegisterResidentRuntimeAsset(assets, "project://Materials/SharedStreamingMaterial.alasset",
                                                                   shared_material_guid, Render::Material::StaticType(), shared_material);
        auto budget_document = MakeBudgetFixture(budget_group_roots, shared_mesh_guid, shared_material_guid);
        const String budget_uri = "project://Scenes/StreamingBudget.almap";
        WriteSceneFixture(assets, budget_uri, budget_document);
        Require(manager.OpenPlayerScene(budget_uri, &error), "Player opens multi-group ECS budget fixture: " + error);
        scene = manager.ActiveScene();
        Require(scene != nullptr && scene->EntityNum() == 0u, "budget fixture starts with all 2048 manual entities unloaded");
        const u64 budget_revision = scene->StructureRevision();
        Vector<StreamingRequest> budget_requests;
        budget_requests.reserve(budget_group_roots.size());
        for (const auto &group_root : budget_group_roots)
            budget_requests.emplace_back(manager.Streaming()->RequestLoad(group_root));
        Require(manager.WaitForStreamingReady(30.0f, &error), "64 groups integrate under per-frame entity budgets: " + error);
        const auto loaded_stats = manager.Streaming()->GetStats();
        Require(scene->EntityNum() == 2048u && scene->StructureRevision() == budget_revision + 64u &&
                    loaded_stats._last_created_entities <= 32u,
                "real ECS integration loads 2048 entities in 64 separately budgeted mutation batches");
        for (const auto &group_root : budget_group_roots)
            Require(manager.Streaming()->Query(group_root)._state == EEntityStreamingState::kLoaded,
                    "all bounded groups eventually reach loaded state");
        shared_mesh.reset();
        shared_material.reset();
        manager.Streaming()->ReleaseRequest(budget_requests[0u]);
        Require(manager.WaitForStreamingReady(30.0f, &error), "64 groups unload under per-frame destruction budget: " + error);
        Require(mesh_handle.Resolve() != nullptr && material_handle.Resolve() != nullptr &&
                    assets.GetAssetRegistry().QueryResidency(mesh_handle)._pin_count > 0u &&
                    assets.GetAssetRegistry().QueryResidency(material_handle)._pin_count > 0u,
                "unloading one consumer group preserves shared Mesh and Material versions for its second consumer");
        manager.Streaming()->ReleaseRequest(budget_requests[1u]);
        Require(manager.WaitForStreamingReady(30.0f, &error), "second shared-resource consumer group unloads: " + error);
        Require(assets.GetAssetRegistry().QueryResidency(mesh_handle)._pin_count == 0u &&
                    assets.GetAssetRegistry().QueryResidency(material_handle)._pin_count == 0u,
                "all component and Scene owner-group pins release after the actual entities are destroyed");
        assets.EvictUnused();
        Require(!mesh_handle.Resolve() && !material_handle.Resolve() && weak_mesh.expired() && weak_material.expired(),
                "trim evicts shared payloads only after every Scene consumer and concrete snapshot is gone");
        for (u32 index = 2u; index < budget_requests.size(); ++index)
            manager.Streaming()->ReleaseRequest(budget_requests[index]);
        Require(manager.WaitForStreamingReady(30.0f, &error), "remaining 62 groups unload under per-frame destruction budget: " + error);
        const auto unloaded_stats = manager.Streaming()->GetStats();
        Require(scene->EntityNum() == 0u && scene->StructureRevision() >= budget_revision + 97u &&
                    scene->StructureRevision() <= budget_revision + 128u && unloaded_stats._last_destroyed_entities <= 64u,
                "actual ECS destruction releases all 2048 entities in 32 to 64 budgeted mutation batches");
        manager.ExitPlayMode();
        SceneShutdownContext shutdown_context;
        manager.ShutdownScenes(shutdown_context);
        std::ofstream report(root / "scene_mgr_result.json", std::ios::binary);
        report << "{\"player_open_direct\":true,\"manual_group_entities\":40,\"meshless_scene_mgr_group_policy\":\"Manual\","
                  "\"editor_unsaved_play_capture\":true,\"bounded_ecs_entities\":2048,"
                  "\"scope\":\"CPU-only SceneMgr integration\"}";
        Require(report.good(), "persist SceneMgr streaming integration oracle");
    }

}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const auto root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    Enum::InitTypeInfo();
    Core::ThreadPool::Init(4u, "SceneStreamingSmokeBackground");
    int result = 0;
    try
    {
        CheckGroupIndexAndPolicy();
        AssetSystem resources;
        const auto config = MakeCpuConfig(root);
        Require(resources.Initialize(config) == 0, "CPU-only asset system initializes for streaming coordinator tests");
        CheckRequestAndDistanceState(resources);
        CheckSceneMgrStreaming(resources, root);
        resources.BeginShutdown();
        resources.Drain();
        resources.ReleaseRuntimeResources();
        std::ofstream report(root / "result.json", std::ios::binary);
        report << "{\"milestone\":\"M7\",\"passed\":true,\"checks\":" << s_checks
               << ",\"scope\":\"CPU-only document grouping, safety policy, bounds validation, manual request tokens, cancellation, "
                  "distance hysteresis and retry\"}";
        Require(report.good(), "persist independent M7 document oracle");
        std::cout << "SceneStreamingSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "SceneStreamingSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        result = 1;
    }
    Core::ThreadPool::Shutdown();
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return result;
}
