#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Scene/SceneStreamingTypes.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetEditor.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationSceneStreamingService.h"
#include "Automation/AutomationRegistry.h"
#include "Common/SceneStreamingAuthoring.h"
#include "Common/Undo.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Common/TimeMgr.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/SceneStreamingSystem.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <thread>

using namespace Ailu;
using namespace Ailu::Editor;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;

namespace
{
    u32 s_checks = 0u;

    void Require(bool condition, const String &message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    AutomationResult Invoke(EditorAutomationRegistry &registry, const String &method, AutomationObject arguments,
                            const String &caller = "streaming-test-client")
    {
        AutomationRequest request;
        request._method = method;
        request._arguments = std::move(arguments);
        request._context._caller = caller;
        EditorAutomationContext context;
        context._request = &request._context;
        const AutomationPermissionSet policy = AutomationPermissionSet::All();
        context._policy = &policy;
        context._registry = &registry;
        return registry.Invoke(method, context, request._arguments);
    }

    void Write(const Path &path, const String &text)
    {
        fs::create_directories(path.parent_path());
        std::ofstream output(path, std::ios::binary);
        output.write(text.data(), static_cast<std::streamsize>(text.size()));
        Require(output.good(), "write isolated streaming automation fixture");
    }

    void WriteSceneFixture(AssetSystem &assets, const String &uri, SceneAssetDocument &document)
    {
        JsonArchive archive;
        document.Serialize(archive);
        const Path path = AssetSystem::GetResSysPath(uri);
        Write(path, archive.SaveToString());
        const auto registration = assets.Authoring().RegisterDocument(uri, SceneAssetDocument::StaticType());
        Require(registration._success && registration._guid == Guid(document._header._guid),
                "register isolated streaming Scene metadata");
    }

    SceneAssetDocument MakeScene(StringView name, const Guid &manual_root, const Guid &child, const Guid &distance_root,
                                 bool manual_policy = false)
    {
        SceneAssetDocument document;
        document._header._guid = Guid::Generate().ToString();
        document._header._asset_type = AssetTypeName(SceneAssetDocument::StaticType());
        document._header._asset_name = String(name);
        document._scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        document._streaming_enabled = true;
        SceneEntityDocument manual;
        manual._entity_guid = manual_root;
        manual._has_transform_component = true;
        manual._has_hierarchy_component = true;
        manual._tag_component._name = "Manual Group";
        manual._hierarchy_component._sibling_index = 0u;
        if (manual_policy)
            manual._streaming_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        SceneEntityDocument member;
        member._entity_guid = child;
        member._has_transform_component = true;
        member._has_hierarchy_component = true;
        member._tag_component._name = "Manual Member";
        member._hierarchy_component._parent_guid = manual_root;
        member._hierarchy_component._sibling_index = 0u;
        SceneEntityDocument distance;
        distance._entity_guid = distance_root;
        distance._has_transform_component = true;
        distance._has_hierarchy_component = true;
        distance._tag_component._name = "Distance Group";
        distance._hierarchy_component._sibling_index = 1u;
        document._entities = {manual, member, distance};
        return document;
    }

    AutomationObject AuthoringArgs(const Scene &scene)
    {
        return {{"scene_guid", AutomationValue(scene.AssetGuid().ToString())},
                {"expected_scene_revision", AutomationValue(static_cast<i64>(scene.EditRevision()))}};
    }

    AutomationObject RuntimeArgs(ObjectId scene_id)
    {
        return {{"scene_instance_id", AutomationValue(scene_id)}};
    }

    String RequestId(const AutomationResult &result)
    {
        return result._data.AsObject().at("request_id").AsString();
    }

    void CheckNativeStreamingUndo(Scene &scene, const Guid &manual_root, const Guid &distance_root)
    {
        String error;
        SceneStreamingAuthoredState before;
        Require(SceneStreamingAuthoring::CaptureState(scene, before, &error),
                "capture streaming settings before native Undo/Redo: " + error);
        const auto override_matches = [](const auto &expected, const auto &actual, const Guid &root_guid)
        {
            const auto before_it = expected.find(root_guid);
            const auto after_it = actual.find(root_guid);
            if (before_it == expected.end() || after_it == actual.end())
                return before_it == expected.end() && after_it == actual.end();
            return before_it->second._policy == after_it->second._policy &&
                   before_it->second._world_bounds_min == after_it->second._world_bounds_min &&
                   before_it->second._world_bounds_max == after_it->second._world_bounds_max &&
                   before_it->second._bounds_valid == after_it->second._bounds_valid &&
                   before_it->second._load_distance == after_it->second._load_distance &&
                   before_it->second._unload_distance == after_it->second._unload_distance &&
                   before_it->second._use_scene_distances == after_it->second._use_scene_distances;
        };
        const auto group_membership_matches = [](const auto &expected, const auto &actual)
        {
            if (expected.size() != actual.size())
                return false;
            return std::all_of(expected.begin(), expected.end(), [&](const auto &expected_group)
            {
                const auto actual_group = std::find_if(actual.begin(), actual.end(), [&](const auto &candidate)
                { return candidate._guid == expected_group._guid; });
                return actual_group != actual.end() && actual_group->_root_guids == expected_group._root_guids;
            });
        };
        auto state_a = before;
        state_a._budget._default_policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        for (auto &existing_group : state_a._groups)
            std::erase_if(existing_group._root_guids, [&](const Guid &root_guid)
            { return root_guid == manual_root || root_guid == distance_root; });
        std::erase_if(state_a._groups, [](const auto &existing_group) { return existing_group._root_guids.empty(); });
        SceneStreamingConfigurationGroup group;
        group._guid = Guid::Generate();
        group._name = "Native Shared Group";
        group._settings._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
        group._root_guids = {manual_root, distance_root};
        state_a._groups.push_back(group);

        auto state_b = state_a;
        EntityStreamingSettings override_settings;
        override_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kAlwaysLoaded);
        state_b._root_overrides.insert_or_assign(manual_root, override_settings);

        auto &native_commands = EditorCommandManager::Get();
        native_commands.Clear();
        try
        {
            auto command_a = SceneStreamingAuthoring::MakeNativeStateCommand(scene, before, state_a, &error);
            Require(command_a != nullptr, "create shared native command A: " + error);
            Require(native_commands.ExecuteCommand(std::move(command_a))._success, "execute shared native command A");
            auto command_b = SceneStreamingAuthoring::MakeNativeStateCommand(scene, state_a, state_b, &error);
            Require(command_b != nullptr, "create shared native command B: " + error);
            Require(native_commands.ExecuteCommand(std::move(command_b))._success, "execute shared native command B");

            native_commands.Undo();
            native_commands.Undo();
            SceneStreamingAuthoredState restored_before;
            Require(SceneStreamingAuthoring::CaptureState(scene, restored_before, &error) &&
                        group_membership_matches(before._groups, restored_before._groups) &&
                        restored_before._budget._default_policy == before._budget._default_policy &&
                        override_matches(before._root_overrides, restored_before._root_overrides, manual_root),
                    "two native Undo operations restore original defaults, groups and root overrides");

            native_commands.Redo();
            native_commands.Redo();
            SceneStreamingAuthoredState restored_after;
            Require(SceneStreamingAuthoring::CaptureState(scene, restored_after, &error) &&
                        restored_after._groups.size() == state_a._groups.size() &&
                        std::any_of(restored_after._groups.begin(), restored_after._groups.end(), [&](const auto &candidate)
                        { return candidate._guid == group._guid && candidate._root_guids.size() == 2u; }) &&
                        restored_after._budget._default_policy == static_cast<u8>(EEntityStreamingPolicy::kManual) &&
                        restored_after._root_overrides.at(manual_root).Policy() == EEntityStreamingPolicy::kAlwaysLoaded,
                    "two native Redo operations restore group and root exception in transaction order");

            native_commands.Undo();
            native_commands.Undo();
            SceneStreamingAuthoredState restored_fixture;
            Require(SceneStreamingAuthoring::CaptureState(scene, restored_fixture, &error) &&
                        group_membership_matches(before._groups, restored_fixture._groups) &&
                        override_matches(before._root_overrides, restored_fixture._root_overrides, manual_root),
                    "native history fixture returns the Scene to its baseline before Player startup");
        }
        catch (...)
        {
            native_commands.Clear();
            throw;
        }
        native_commands.Clear();
    }

    void CheckBatchPolicyPatchPreservesRootExceptions(Scene &scene, const Guid &manual_root, const Guid &distance_root)
    {
        SceneStreamingAuthoredState original;
        String error;
        Require(SceneStreamingAuthoring::CaptureState(scene, original, &error),
                "capture active Edit Scene before the isolated field-patch regression: " + error);
        auto dormant = original;
        dormant._enabled = false;
        Require(SceneStreamingAuthoring::ApplyState(scene, dormant, &error),
                "disable streaming for the isolated dormant field-patch regression: " + error);
        EntityStreamingSettings manual_settings;
        manual_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kAlwaysLoaded);
        manual_settings._use_scene_distances = false;
        manual_settings._load_distance = 21.0f;
        manual_settings._unload_distance = 39.0f;
        EntityStreamingSettings distance_settings = manual_settings;
        distance_settings._load_distance = 52.0f;
        distance_settings._unload_distance = 83.0f;
        distance_settings._use_scene_distances = true;
        Require(!scene.StreamingEnabled() && scene.SetEntityStreamingSettings(manual_root, manual_settings) &&
                    scene.SetEntityStreamingSettings(distance_root, distance_settings),
                "disabled authoring Scene accepts distinct dormant root settings");
        SceneStreamingAuthoredState baseline;
        Require(SceneStreamingAuthoring::CaptureState(scene, baseline, &error),
                "capture separate root distance exceptions before a policy-only batch: " + error);

        SceneStreamingPolicyPatch manual_patch;
        manual_patch._policy = EEntityStreamingPolicy::kManual;
        Require(SceneStreamingAuthoring::ApplyPolicyPatch(scene, {manual_root, distance_root}, manual_patch, &error),
                "policy-only batch applies to both roots: " + error);
        const auto &settings = scene.StreamingSettings();
        Require(settings.at(manual_root).Policy() == EEntityStreamingPolicy::kManual &&
                    settings.at(manual_root)._load_distance == 21.0f && settings.at(manual_root)._unload_distance == 39.0f &&
                    !settings.at(manual_root)._use_scene_distances &&
                    settings.at(distance_root).Policy() == EEntityStreamingPolicy::kManual &&
                    settings.at(distance_root)._load_distance == 52.0f && settings.at(distance_root)._unload_distance == 83.0f &&
                    settings.at(distance_root)._use_scene_distances,
                "policy-only batch preserves each root's distinct radii and Scene-distance flag");

        SceneStreamingPolicyPatch invalid_patch;
        invalid_patch._policy = EEntityStreamingPolicy::kDistance;
        invalid_patch._load_distance = std::numeric_limits<f32>::quiet_NaN();
        const u64 before_invalid = scene.EditRevision();
        Require(!SceneStreamingAuthoring::ApplyPolicyPatch(scene, {manual_root, distance_root}, invalid_patch, &error) &&
                    scene.EditRevision() == before_invalid &&
                    scene.StreamingSettings().at(manual_root).Policy() == EEntityStreamingPolicy::kManual &&
                    scene.StreamingSettings().at(distance_root).Policy() == EEntityStreamingPolicy::kManual,
                "invalid multi-root patch leaves authored settings and edit revision unchanged");

        SceneStreamingPolicyPatch inherit_patch;
        inherit_patch._policy = EEntityStreamingPolicy::kInherit;
        Require(SceneStreamingAuthoring::ApplyPolicyPatch(scene, {manual_root, distance_root}, inherit_patch, &error) &&
                    !scene.StreamingSettings().contains(manual_root) && !scene.StreamingSettings().contains(distance_root),
                "Inherit reset clears both explicit policy and custom-distance exceptions");
        Require(SceneStreamingAuthoring::ApplyState(scene, baseline, &error) &&
                    scene.StreamingSettings().at(manual_root)._load_distance == 21.0f &&
                    scene.StreamingSettings().at(manual_root)._unload_distance == 39.0f &&
                    !scene.StreamingSettings().at(manual_root)._use_scene_distances &&
                    scene.StreamingSettings().at(distance_root)._load_distance == 52.0f &&
                    scene.StreamingSettings().at(distance_root)._unload_distance == 83.0f &&
                    scene.StreamingSettings().at(distance_root)._use_scene_distances,
                "shared authoring snapshot restores the original per-root policy and distance markers");
        Require(SceneStreamingAuthoring::ApplyState(scene, original, &error),
                "restore the active Edit Scene after the isolated field-patch regression: " + error);
    }

    void Run(const Path &root)
    {
        Allocator::Init();
        LogMgr::Init();
        TimeMgr::Init();
        TimeMgr::Get().Initialize();
        Enum::InitTypeInfo();
        Core::ThreadPool::Init(4u, "SceneStreamingAutomationSmoke");
        try
        {
        {
        AssetSystem resources;
        SceneMgr manager;
        EditorAutomationRegistry registry;
        try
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
            Write(config._engine_root / "assetdb.alasset", "{\"assets\":[]}");
            Require(resources.Initialize(config) == 0, "CPU-only AssetSystem initializes");

            const Guid manual_root = Guid::Generate();
            const Guid manual_member = Guid::Generate();
            const Guid distance_root = Guid::Generate();
            auto document = MakeScene("Streaming Automation Authoring", manual_root, manual_member, distance_root);
            const String uri = "project://Scenes/StreamingAutomationAuthoring.almap";
            WriteSceneFixture(resources, uri, document);
            const Guid next_manual_root = Guid::Generate();
            const Guid next_manual_member = Guid::Generate();
            const Guid next_distance_root = Guid::Generate();
            auto next_document = MakeScene("Streaming Automation Second Scene", next_manual_root, next_manual_member, next_distance_root, true);
            const String next_uri = "project://Scenes/StreamingAutomationSecond.almap";
            WriteSceneFixture(resources, next_uri, next_document);

            AutomationSceneStreamingService::Register(registry);
            auto scene = manager.OpenScene(uri);
            Require(scene && scene->EntityNum() == 3u, "open the full authoring Scene fixture");
            CheckBatchPolicyPatchPreservesRootExceptions(*scene, manual_root, distance_root);
            EditorCommandManager::Get().Clear();

            Vector<Guid> normalized_roots;
            String authoring_error;
            Require(SceneStreamingAuthoring::ResolveSelectionRoots(*scene,
                        {manual_member, manual_root, manual_member}, normalized_roots, &authoring_error) &&
                        normalized_roots.size() == 1u && normalized_roots.front() == manual_root,
                    "bulk selection normalizes child/root duplicates to one atomic root");
            Require(!SceneStreamingAuthoring::ResolveSelectionRoots(*scene, {}, normalized_roots, &authoring_error),
                    "empty selection cannot accidentally target the entire Scene for mutation");
            Vector<SceneStreamingRootView> read_all_roots;
            Require(SceneStreamingAuthoring::DescribeRoots(*scene, {}, read_all_roots, &authoring_error) &&
                        read_all_roots.size() == 2u,
                    "empty read-only selection explicitly describes every atomic root");
            SceneStreamingAuthoredState before_invalid_batch;
            Require(SceneStreamingAuthoring::CaptureState(*scene, before_invalid_batch, &authoring_error),
                    "capture authoring state before malformed batch validation");
            auto invalid_child_state = before_invalid_batch;
            EntityStreamingSettings child_override;
            child_override._policy = static_cast<u8>(EEntityStreamingPolicy::kManual);
            invalid_child_state._root_overrides.emplace(manual_member, child_override);
            const u64 revision_before_invalid_batch = scene->EditRevision();
            Require(!SceneStreamingAuthoring::ApplyState(*scene, invalid_child_state, &authoring_error) &&
                        scene->EditRevision() == revision_before_invalid_batch &&
                        !scene->StreamingSettings().contains(manual_member),
                    "a malformed child override batch is rejected without partial state, dirty revision, or undo pollution");
            auto dormant_distance = before_invalid_batch;
            dormant_distance._enabled = false;
            EntityStreamingSettings dormant_settings;
            dormant_settings._policy = static_cast<u8>(EEntityStreamingPolicy::kDistance);
            dormant_distance._root_overrides.emplace(distance_root, dormant_settings);
            Require(SceneStreamingAuthoring::ApplyState(*scene, dormant_distance, &authoring_error) &&
                        !scene->StreamingEnabled() &&
                        scene->StreamingSettings().at(distance_root).Policy() == EEntityStreamingPolicy::kDistance &&
                        !scene->StreamingSettings().at(distance_root)._bounds_valid,
                    "disabled eager Scenes retain explicit Distance metadata without requiring streamed bounds");
            auto unsafe_enable = dormant_distance;
            unsafe_enable._enabled = true;
            const u64 dormant_revision = scene->EditRevision();
            Require(!SceneStreamingAuthoring::ApplyState(*scene, unsafe_enable, &authoring_error) &&
                        !scene->StreamingEnabled() && scene->EditRevision() == dormant_revision &&
                        scene->StreamingSettings().at(distance_root).Policy() == EEntityStreamingPolicy::kDistance,
                    "reenabling invalid explicit streaming settings fails without partially changing the dormant Scene");
            Require(SceneStreamingAuthoring::ApplyState(*scene, before_invalid_batch, &authoring_error),
                    "restore the isolated authoring Scene state after the dormant metadata regression");

            AutomationObject configure{{"scope", AutomationValue("authoring")}, {"enabled", AutomationValue(false)},
                                       {"default_policy", AutomationValue("manual")},
                                       {"max_concurrent_groups", AutomationValue(4)},
                                       {"default_load_distance", AutomationValue(48.0)},
                                       {"default_unload_distance", AutomationValue(72.0)}};
            for (const auto &[key, value] : AuthoringArgs(*scene))
                configure.insert_or_assign(key, value);
            auto configured = Invoke(registry, "scene.streaming.configure", configure);
            Require(configured._success && !scene->StreamingEnabled() && scene->GetStreamingBudget()._max_concurrent_groups == 4u &&
                        scene->GetStreamingBudget()._default_load_distance == 48.0f &&
                        scene->GetStreamingBudget()._default_policy == static_cast<u8>(EEntityStreamingPolicy::kManual),
                    "authoring configure persists the default policy and budget while streaming remains disabled");

            AutomationObject policy = AuthoringArgs(*scene);
            policy.emplace("entity_guid", AutomationValue(manual_root.ToString()));
            policy.emplace("policy", AutomationValue("manual"));
            const auto set_policy = Invoke(registry, "scene.streaming.set_policy", policy);
            Require(set_policy._success && scene->StreamingSettings().at(manual_root).Policy() == EEntityStreamingPolicy::kManual,
                    "Automation assigns policy to a group root");
            const auto disabled_validation = Invoke(registry, "scene.streaming.validate", {{"scene_guid", AutomationValue(scene->AssetGuid().ToString())}});
            Require(disabled_validation._success && disabled_validation._data.AsObject().at("valid").AsBool() &&
                        scene->StreamingSettings().at(manual_root).Policy() == EEntityStreamingPolicy::kManual,
                    "eager validation accepts dormant policies while preserving them for later enablement");
            const auto child_policy = Invoke(registry, "scene.streaming.set_policy", [&]
                    {
                        AutomationObject invalid = AuthoringArgs(*scene);
                        invalid.emplace("entity_guid", AutomationValue(manual_member.ToString()));
                        invalid.emplace("policy", AutomationValue("always_loaded"));
                        return invalid;
                    }());
            Require(child_policy._success && scene->StreamingSettings().at(manual_root).Policy() == EEntityStreamingPolicy::kAlwaysLoaded,
                    "policy authoring normalizes a descendant selection to its top-level root");
            auto &commands = EditorCommandManager::Get();
            Require(commands.Undo()._success && scene->StreamingSettings().at(manual_root).Policy() == EEntityStreamingPolicy::kManual &&
                        commands.Redo()._success && scene->StreamingSettings().at(manual_root).Policy() == EEntityStreamingPolicy::kAlwaysLoaded,
                    "group policy command supports Undo and Redo");

            auto empty_batch = AuthoringArgs(*scene);
            empty_batch.emplace("entity_guids", AutomationValue(AutomationArray{}));
            empty_batch.emplace("policy", AutomationValue("manual"));
            const u64 before_empty_batch = scene->EditRevision();
            Require(!Invoke(registry, "scene.streaming.set_policy", empty_batch)._success && scene->EditRevision() == before_empty_batch,
                    "empty batch policy cannot target the whole Scene");
            auto duplicate_batch = AuthoringArgs(*scene);
            duplicate_batch.emplace("entity_guids", AutomationValue(AutomationArray{
                AutomationValue(manual_root.ToString()), AutomationValue(manual_member.ToString()),
                AutomationValue(manual_root.ToString())}));
            duplicate_batch.emplace("policy", AutomationValue("always_loaded"));
            const auto batch_result = Invoke(registry, "scene.streaming.set_policy", duplicate_batch);
            Require(batch_result._success && batch_result._data.AsObject().at("root_count").AsUInt() == 1u &&
                        scene->StreamingSettings().at(manual_root).Policy() == EEntityStreamingPolicy::kAlwaysLoaded,
                    "batch policy deduplicates selected descendants to one atomic root");
            auto reset_batch = AuthoringArgs(*scene);
            reset_batch.emplace("entity_guids", AutomationValue(AutomationArray{AutomationValue(manual_member.ToString())}));
            reset_batch.emplace("policy", AutomationValue("inherit"));
            const auto reset_result = Invoke(registry, "scene.streaming.set_policy", reset_batch);
            Vector<SceneStreamingRootView> inherited_roots;
            Require(reset_result._success && !scene->StreamingSettings().contains(manual_root) &&
                        SceneStreamingAuthoring::DescribeRoots(*scene, {manual_root}, inherited_roots, &authoring_error) &&
                        inherited_roots.size() == 1u && inherited_roots.front()._effective_policy == EEntityStreamingPolicy::kManual &&
                        inherited_roots.front()._policy_source == EStreamingPolicySource::kScene,
                    "Inherit clears the explicit exception and resolves through the Scene default");
            auto groups_args = AuthoringArgs(*scene);
            groups_args.emplace("action", AutomationValue("create"));
            groups_args.emplace("name", AutomationValue("North District"));
            groups_args.emplace("policy", AutomationValue("inherit"));
            groups_args.emplace("entity_guids", AutomationValue(AutomationArray{
                AutomationValue(manual_root.ToString()), AutomationValue(manual_member.ToString()),
                AutomationValue(distance_root.ToString())}));
            const auto created_group = Invoke(registry, "scene.streaming.groups", groups_args);
            Require(created_group._success && created_group._data.AsObject().at("groups").AsArray().size() == 1u &&
                        created_group._data.AsObject().at("groups").AsArray().front().AsObject().at("root_guids").AsArray().size() == 2u &&
                        created_group._data.AsObject().at("affected_roots").AsArray().size() == 2u,
                    "named policy group normalizes descendants into separate root members");
            const String configuration_group_guid = created_group._data.AsObject().at("groups").AsArray().front().AsObject().at("group_guid").AsString();
            AutomationObject list_groups{{"scene_guid", AutomationValue(scene->AssetGuid().ToString())}, {"action", AutomationValue("list")}};
            const u64 before_group_list = scene->EditRevision();
            const auto listed_groups = Invoke(registry, "scene.streaming.groups", list_groups);
            SceneStreamingAuthoredState after_group_list;
            Require(listed_groups._success && listed_groups._data.AsObject().at("changed").AsBool() == false &&
                        scene->EditRevision() == before_group_list &&
                        SceneStreamingAuthoring::CaptureState(*scene, after_group_list, &authoring_error) &&
                        after_group_list._groups.size() == 1u &&
                        listed_groups._data.AsObject().at("groups").AsArray().front().AsObject().at("policy").AsString() == "inherit",
                    "group list is read-only and reports inherited group policy without a revision token");
            Require(commands.Undo()._success && scene->StreamingGroups().empty() && commands.Redo()._success &&
                        scene->StreamingGroups().size() == 1u && scene->StreamingGroups().front()._guid == Guid(configuration_group_guid),
                    "read-only group listing adds no Undo record and leaves group creation as the prior edit");
            groups_args = AuthoringArgs(*scene);
            groups_args.emplace("action", AutomationValue("update"));
            groups_args.emplace("group_guid", AutomationValue(configuration_group_guid));
            groups_args.emplace("policy", AutomationValue("manual"));
            const auto updated_group = Invoke(registry, "scene.streaming.groups", groups_args);
            Require(updated_group._success &&
                        updated_group._data.AsObject().at("groups").AsArray().front().AsObject().at("policy").AsString() == "manual",
                    "group update changes the shared policy while retaining its membership");
            groups_args = AuthoringArgs(*scene);
            groups_args.emplace("action", AutomationValue("unassign"));
            groups_args.emplace("group_guid", AutomationValue(configuration_group_guid));
            groups_args.emplace("entity_guids", AutomationValue(AutomationArray{AutomationValue(distance_root.ToString())}));
            const auto unassigned_group = Invoke(registry, "scene.streaming.groups", groups_args);
            Require(unassigned_group._success && scene->StreamingGroups().front()._root_guids.size() == 1u &&
                        unassigned_group._data.AsObject().at("affected_roots").AsArray().front().AsObject().at("policy_source").AsString() == "scene",
                    "unassigning a root reveals the Scene policy and preserves other group members");

            configure = {{"scope", AutomationValue("authoring")}, {"enabled", AutomationValue(true)}};
            for (const auto &[key, value] : AuthoringArgs(*scene))
                configure.insert_or_assign(key, value);
            configured = Invoke(registry, "scene.streaming.configure", configure);
            Require(configured._success && scene->StreamingEnabled(), "authoring configure enables streaming after dormant policies are authored");
            auto enabled_validation = Invoke(registry, "scene.streaming.validate", {{"scene_guid", AutomationValue(scene->AssetGuid().ToString())}});
            Require(enabled_validation._success && enabled_validation._data.AsObject().at("valid").AsBool(),
                    "shared CPU-only authoring validator accepts the enabled manual group");

            EditorCommandManager::Get().Clear();
            String error;
            Require(manager.SaveScene(*scene, &error), "save complete authored Scene configuration: " + error);
            SceneShutdownContext shutdown_context;
            manager.ShutdownScenes(shutdown_context);
            scene = manager.OpenScene(uri);
            Require(scene && scene->StreamingEnabled() && scene->GetStreamingBudget()._max_concurrent_groups == 4u &&
                        scene->GetStreamingBudget()._default_policy == static_cast<u8>(EEntityStreamingPolicy::kManual) &&
                        !scene->StreamingSettings().contains(manual_root) && scene->StreamingGroups().size() == 1u &&
                        scene->StreamingGroups().front()._root_guids.size() == 1u,
                    "Scene save and reopen preserve the default policy, inheritance and group membership");
            EditorCommandManager::Get().Clear();

            const ECS::Entity distance_entity = scene->FindEntity(distance_root);
            auto mesh = MakeRef<Render::Mesh>("Automation Bounds Mesh");
            const std::array<AABB, 1u> mesh_bounds{AABB(Vector3f(-1.0f), Vector3f(1.0f))};
            mesh->SetBounds(std::span<const AABB>(mesh_bounds.data(), mesh_bounds.size()));
            auto &mesh_component = scene->GetRegister().AddComponent<ECS::StaticMeshComponent>(distance_entity);
            mesh_component._mesh_guid = Guid::Generate();
            mesh_component._p_mesh = mesh;
            scene->MarkEdited();
            policy = AuthoringArgs(*scene);
            policy.emplace("entity_guid", AutomationValue(distance_root.ToString()));
            policy.emplace("policy", AutomationValue("distance"));
            policy.emplace("use_scene_distances", AutomationValue(true));
            const auto set_distance = Invoke(registry, "scene.streaming.set_policy", policy);
            Require(set_distance._success, "distance policy can inherit the configured Scene radii");
            AutomationObject rebuild = AuthoringArgs(*scene);
            rebuild.emplace("entity_guid", AutomationValue(distance_root.ToString()));
            const auto rebuilt = Invoke(registry, "scene.streaming.rebuild_bounds", rebuild);
            Require(rebuilt._success && scene->StreamingSettings().at(distance_root)._bounds_valid,
                    "bounds rebuild uses captured Mesh geometry and records baked group bounds");
            enabled_validation = Invoke(registry, "scene.streaming.validate", {{"scene_guid", AutomationValue(scene->AssetGuid().ToString())}});
            Require(enabled_validation._success && enabled_validation._data.AsObject().at("valid").AsBool(),
                    "enabled Scene validates after real Mesh bounds are baked");
            CheckNativeStreamingUndo(*scene, manual_root, distance_root);
            error.clear();
            Require(manager.OpenPlayerScene(uri, &error), "Play opens the saved streaming Scene: " + error);
            Scene *runtime_scene = manager.ActiveScene();
            const ObjectId runtime_id = runtime_scene->ID();
            Require(runtime_scene != nullptr && runtime_scene->IsStreamingRuntime(), "Play creates a distinct streaming runtime instance");
            auto invalid_runtime = Invoke(registry, "scene.streaming.stats", RuntimeArgs(runtime_id + 1u));
            Require(!invalid_runtime._success && invalid_runtime._error._code == "invalid_scene_instance",
                    "runtime commands reject an unrelated Scene instance ID");

            const auto load_args = [&](const String &session)
            {
                AutomationObject args = RuntimeArgs(runtime_id);
                args.emplace("entity_guid", AutomationValue(manual_member.ToString()));
                args.emplace("session_id", AutomationValue(session));
                return args;
            };
            auto request_a = Invoke(registry, "scene.streaming.request_load", load_args("session-a"), "caller-a");
            auto request_b = Invoke(registry, "scene.streaming.request_load", load_args("session-b"), "caller-b");
            Require(request_a._success && request_b._success, "two caller sessions own independent requests for one group");
            const String request_a_id = RequestId(request_a);
            const String request_b_id = RequestId(request_b);
            auto group_query = RuntimeArgs(runtime_id);
            group_query.emplace("entity_guid", AutomationValue(manual_root.ToString()));
            auto query = Invoke(registry, "scene.streaming.query", group_query);
            Require(query._success && query._data.AsObject().at("manual_request_count").AsUInt() == 2u,
                    "runtime query reports both independent session demands");
            auto early = Invoke(registry, "scene.streaming.await_ready",
                                {{"request_id", AutomationValue(request_a_id)}, {"session_id", AutomationValue("session-a")}}, "caller-a");
            Require(early._success && early._data.AsObject().at("ready").AsBool() == false &&
                        early._data.AsObject().at("state").AsString() != "ready",
                    "await_ready does not report a prepared-but-not-integrated group as Loaded");
            auto cross_session = Invoke(registry, "scene.streaming.request_unload",
                                        {{"request_id", AutomationValue(request_a_id)}, {"session_id", AutomationValue("session-a")}}, "caller-b");
            Require(!cross_session._success, "one caller cannot release another caller's request token");

            auto timed_request = Invoke(registry, "scene.streaming.request_load", load_args("timeout-session"));
            Require(timed_request._success, "timeout fixture owns a fresh Manual group request");
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
            const auto timed_out = Invoke(registry, "scene.streaming.await_ready",
                                          {{"request_id", AutomationValue(RequestId(timed_request))},
                                           {"session_id", AutomationValue("timeout-session")}, {"timeout_ms", AutomationValue(1)}});
            Require(timed_out._success && timed_out._data.AsObject().at("state").AsString() == "timeout" &&
                        manager.Streaming()->Query(manual_root)._manual_request_count == 2u,
                    "expired request releases only its own demand while both other sessions retain their queued demand");

            for (u32 iteration = 0u; iteration < 8u && runtime_scene->FindEntity(manual_root) == ECS::kInvalidEntity; ++iteration)
            {
                resources.Tick(0.0f);
                manager.TickStreaming(0.0f);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            Require(runtime_scene->FindEntity(manual_root) != ECS::kInvalidEntity,
                    "owner ticks integrate the requested group into ECS");
            auto ready = Invoke(registry, "scene.streaming.await_ready",
                                {{"request_id", AutomationValue(request_a_id)}, {"session_id", AutomationValue("session-a")}}, "caller-a");
            Require(ready._success && ready._data.AsObject().at("state").AsString() == "ready" &&
                        ready._data.AsObject().at("ready").AsBool(),
                    "await_ready reports ready only after Scene group integration reaches Loaded");
            auto unload_a = Invoke(registry, "scene.streaming.request_unload",
                                   {{"request_id", AutomationValue(request_a_id)}, {"session_id", AutomationValue("session-a")}}, "caller-a");
            Require(unload_a._success && unload_a._data.AsObject().at("remaining_manual_request_count").AsUInt() == 1u &&
                        runtime_scene->FindEntity(manual_root) != ECS::kInvalidEntity,
                    "releasing one session demand preserves the second session's loaded group");
            auto ready_b = Invoke(registry, "scene.streaming.await_ready",
                                  {{"request_id", AutomationValue(request_b_id)}, {"session_id", AutomationValue("session-b")}}, "caller-b");
            Require(ready_b._success && ready_b._data.AsObject().at("ready").AsBool(),
                    "the second session retains its request after the first session releases");

            auto source_args = RuntimeArgs(runtime_id);
            source_args.emplace("session_id", AutomationValue("source-session"));
            source_args.emplace("position", AutomationValue(AutomationArray{AutomationValue(12.0), AutomationValue(3.0), AutomationValue(-5.0)}));
            const auto source = Invoke(registry, "scene.streaming.set_source", source_args, "source-owner");
            Require(source._success && source._data.AsObject().at("override").AsBool() &&
                        manager.Streaming()->SourcePosition().x == 12.0f,
                    "source override records its caller and session owner");
            auto foreign_clear = RuntimeArgs(runtime_id);
            foreign_clear.emplace("session_id", AutomationValue("source-session"));
            foreign_clear.emplace("clear", AutomationValue(true));
            const auto denied_clear = Invoke(registry, "scene.streaming.set_source", foreign_clear, "another-owner");
            Require(!denied_clear._success && denied_clear._error._code == "streaming_source_not_owned",
                    "only the owning caller session can clear its source override");
            const auto release_source_session = Invoke(registry, "scene.streaming.request_unload",
                                                       {{"session_id", AutomationValue("source-session")}}, "source-owner");
            Require(release_source_session._success && !manager.Streaming()->HasSourceOverride(),
                    "releasing a source-owning session restores the scheduler source");

            Require(Invoke(registry, "scene.streaming.request_unload", {{"session_id", AutomationValue("session-b")}}, "caller-b")._success,
                    "session release removes all request tokens belonging to that caller session");
            Require(manager.WaitForStreamingReady(10.0f, &error) && runtime_scene->FindEntity(manual_root) == ECS::kInvalidEntity &&
                        manager.Streaming()->GetStats()._active_requests == 0u,
                    "all session demands drain through actual ECS deletion");

            const auto stale_request = Invoke(registry, "scene.streaming.request_load", load_args("switch-session"));
            Require(stale_request._success, "scene-switch fixture creates a request owned by the old runtime Scene");
            manager.ExitPlayMode();
            error.clear();
            Require(manager.OpenPlayerScene(next_uri, &error), "switch to a second streaming Scene instance: " + error);
            const auto stale_poll = Invoke(registry, "scene.streaming.await_ready",
                                           {{"request_id", AutomationValue(RequestId(stale_request))},
                                            {"session_id", AutomationValue("switch-session")}});
            Require(!stale_poll._success && stale_poll._error._code == "invalid_scene_instance" &&
                        manager.Streaming()->GetStats()._active_requests == 0u,
                    "scene switch rejects and retires a request bound to the prior runtime identity");
            const auto final_stats = Invoke(registry, "scene.streaming.stats", {});
            Require(final_stats._success && final_stats._data.AsObject().at("scene_asset_guid").AsString() == next_document._header._guid,
                    "read-only stats discover the current runtime Scene after a switch");

            AutomationSceneStreamingService::Shutdown();
            EditorCommandManager::Get().Clear();
            manager.ExitPlayMode();
            manager.ShutdownScenes(shutdown_context);
            resources.BeginShutdown();
            resources.Drain();
            resources.ReleaseRuntimeResources();
            std::ofstream report(root / "result.json", std::ios::binary);
            report << "{\"passed\":true,\"checks\":" << s_checks
                   << ",\"scope\":\"CPU native streaming authoring and caller/session runtime automation\"}";
            Require(report.good(), "persist isolated streaming automation smoke result");
        }
        catch (...)
        {
            AutomationSceneStreamingService::Shutdown();
            EditorCommandManager::Get().Clear();
            SceneShutdownContext shutdown_context;
            manager.ShutdownScenes(shutdown_context);
            resources.BeginShutdown();
            resources.Drain();
            resources.ReleaseRuntimeResources();
            throw;
        }
        }
        }
        catch (...)
        {
            Core::ThreadPool::Shutdown();
            TimeMgr::Shutdown();
            Allocator::Shutdown();
            LogMgr::Shutdown();
            throw;
        }
        Core::ThreadPool::Shutdown();
        TimeMgr::Shutdown();
        Allocator::Shutdown();
        LogMgr::Shutdown();
    }
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    const Path root = fs::absolute(argv[1]).lexically_normal();
    if (!root.generic_wstring().starts_with(L"F:/AiluEngine/TestArtifacts/") || fs::exists(root))
        return 2;
    fs::create_directories(root);
    fs::current_path(root);
    try
    {
        Run(root);
        std::cout << "SceneStreamingAutomationSmoke PASS checks=" << s_checks << '\n';
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "SceneStreamingAutomationSmoke FAIL checks=" << s_checks << ": " << error.what() << '\n';
        return 1;
    }
}
