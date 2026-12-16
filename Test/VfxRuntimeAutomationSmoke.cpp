#include "Input/InputActionAsset.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetRegistry.h"
#include "Assets/ScriptAsset.h"
#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationAssetService.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationVfxService.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Undo.h"
#include "Objects/Type.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/VfxComponents.h"
#include "Scene/Scene.h"
#include "Vfx/VfxAsset.h"
#include "Vfx/VfxSystem.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::Editor;
namespace fs = std::filesystem;

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    void Require(bool condition, const char *message)
    {
        if (!condition) throw std::runtime_error(message);
    }

    AutomationResult Invoke(EditorAutomationService &service, StringView method, AutomationObject arguments, const AutomationPermissionSet &policy)
    {
        AutomationRequest request;
        request._method = method;
        request._arguments = std::move(arguments);
        EditorAutomationContext context;
        context._request = &request._context;
        context._policy = &policy;
        context._registry = &service.Registry();
        return service.Registry().Invoke(method, context, request._arguments);
    }

    AutomationValue ParseJson(StringView json)
    {
        AutomationValue value;
        Require(AutomationJson::Read(json, value), "test JSON did not parse");
        return value;
    }

    AutomationObject RuntimeTarget(const Guid &scene_guid, const Guid &entity_guid)
    {
        return {{"scene_guid", AutomationValue(scene_guid.ToString())}, {"entity_guid", AutomationValue(entity_guid.ToString())}};
    }

    AutomationResult Control(EditorAutomationService &service, const Guid &scene_guid, const Guid &entity_guid, const char *action,
                             const AutomationPermissionSet &policy)
    {
        AutomationObject arguments = RuntimeTarget(scene_guid, entity_guid);
        arguments.emplace("action", AutomationValue(action));
        return Invoke(service, "vfx.control", std::move(arguments), policy);
    }

    AutomationResult SetSpeed(EditorAutomationService &service, const Guid &scene_guid, const Guid &entity_guid, f32 speed,
                              const AutomationPermissionSet &policy)
    {
        AutomationObject arguments = RuntimeTarget(scene_guid, entity_guid);
        arguments.emplace("action", AutomationValue("set_speed"));
        arguments.emplace("playback_speed", AutomationValue(speed));
        return Invoke(service, "vfx.control", std::move(arguments), policy);
    }

    void RequireFailure(const AutomationResult &result, const char *code, const char *message)
    {
        Require(!result._success && result._error._code == code, message);
    }
}// namespace

int main(int argc, char **argv)
{
    bool allocator_started = false, log_started = false, time_started = false, jobs_started = false, resources_started = false;
    bool scene_manager_started = false;
    Ref<SceneManagement::Scene> test_scene;
    int result_code = 0;
    String failure_message;
    auto cleanup = [&]()
    {
        EditorCommandManager::Get().Clear();
        if (scene_manager_started)
        {
            SceneManagement::SceneMgr::Get().CloseTemporaryScene();
            test_scene.reset();
            SceneManagement::SceneMgr::Shutdown();
            scene_manager_started = false;
        }
        if (resources_started)
        {
            AssetSystem::Get().BeginShutdown();
            AssetSystem::Get().Drain();
            AssetSystem::Get().ReleaseRuntimeResources();
            AssetSystem::Shutdown();
            resources_started = false;
        }
        if (jobs_started)
        {
            JobSystem::Shutdown();
            jobs_started = false;
        }
        if (time_started)
        {
            TimeMgr::Get().Finalize();
            TimeMgr::Shutdown();
            time_started = false;
        }
        if (allocator_started)
        {
            Allocator::Shutdown();
            allocator_started = false;
        }
        if (log_started)
        {
            LogMgr::Shutdown();
            log_started = false;
        }
    };
    try
    {
        if (argc != 2) throw std::runtime_error("usage: VfxRuntimeAutomationSmoke <isolated-project-root>");
        const fs::path root = fs::absolute(argv[1]);
        const fs::path engine_root = root / "Engine";
        const fs::path project_root = root / "project";
        const fs::path asset_root = project_root / "Assets";
        const fs::path library_root = project_root / "Library";
        fs::create_directories(engine_root);
        fs::create_directories(asset_root);
        fs::create_directories(library_root);
        std::ofstream(engine_root / "assetdb.alasset") << "{\"assets\":[]}";

        Allocator::Init();
        allocator_started = true;
        LogMgr::Init();
        log_started = true;
        TimeMgr::Init();
        Enum::InitTypeInfo();
        JobSystem::Init(2u);
        jobs_started = true;
        Require(TimeMgr::Get().Initialize() == 0, "TimeMgr initialization failed");
        time_started = true;
        AssetSystem::Init();
        resources_started = true;
        AssetSystemInitConfig resource_config;
        resource_config._engine_root = engine_root;
        resource_config._project_root = project_root;
        resource_config._project_asset_root = asset_root;
        resource_config._project_library_root = library_root;
        resource_config._project_database_path = library_root / "AssetDatabase.json";
        resource_config._cache_root = library_root;
        resource_config._mount_project = true;
        resource_config._mount_editor = false;
        resource_config._cpu_only = true;
        resource_config._validate_builtin_roots = true;
        Require(AssetSystem::Get().Initialize(resource_config) == 0, "CPU-only AssetSystem initialization failed");
        AutomationAdapterRegistry::Get().Initialize();
        ComponentEditorRegistry::Get().Register<ECS::VfxComponent>("VFX", "Rendering", 237);
        EditorAutomationService automation;
        automation.Initialize();
        AutomationContentService::Register(automation.Registry());
        AutomationAssetService::Register(automation.Registry());
        AutomationWriteService::Register(automation.Registry());
        AutomationVfxService::Register(automation.Registry());
        const AutomationPermissionSet all = AutomationPermissionSet::All();
        const AutomationPermissionSet read_only = AutomationPermissionSet::ReadOnly();
        Require(Invoke(automation, "automation.list_methods", {}, read_only)._success, "real Automation Registry discovery failed");
        Require(automation.Registry().Contains("vfx.control") && automation.Registry().Contains("vfx.inspect_runtime"),
                "VFX runtime methods were not registered");
        RequireFailure(Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(Guid::Generate(), Guid::Generate()), read_only), "scene_not_open",
                       "runtime inspection accepted a request before Scene services were initialized");
        SceneManagement::SceneMgr::Init();
        scene_manager_started = true;
        RequireFailure(Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(Guid::Generate(), Guid::Generate()), read_only), "scene_not_open",
                       "runtime inspection accepted a request when no Scene is active");

        const String document = R"json({
            "seed": 41,
            "emitters": [
                {
                    "name": "Fountain", "backend": "cpu", "space": "local", "capacity": 32, "duration": 3, "loop": true,
                    "emission": {"rate": 30, "bursts": []},
                    "initialize": {"shape": {"type": "point"}, "lifetime": 2, "speed": 1, "size": [0.2, 0.2]},
                    "renderers": [{"type": "billboard", "blend": "alpha"}]
                },
                {
                    "name": "Burst", "backend": "cpu", "space": "world", "capacity": 16, "duration": 1,
                    "emission": {"rate": 0, "bursts": [{"time": 0, "count": 4}]},
                    "initialize": {"shape": {"type": "sphere", "radius": 0.2, "distribution": "volume"},
                                   "lifetime": 1, "speed": 2, "size": [0.1, 0.1]},
                    "renderers": [{"type": "billboard", "blend": "additive"}]
                }
            ]
        })json";
        AutomationResult asset_created = Invoke(
                automation, "asset.create",
                {{"kind", AutomationValue("vfx")}, {"asset_path", AutomationValue("project://Vfx/RuntimeSmoke.alasset")}, {"vfx", ParseJson(document)}}, all);
        Require(asset_created._success, "asset.create did not create the runtime VFX asset through Registry");
        const Guid asset_guid(asset_created._data.AsObject().at("asset_guid").AsString());
        Require(AssetSystem::Get().Database().Find(asset_guid) && AssetSystem::Get().GetHandle<VfxAsset>(asset_guid).ResolveMutableSnapshot(), "created VFX asset is not registered");
        const u64 asset_revision = AssetSystem::Get().Authoring().EditState(asset_guid)._revision;
        const auto asset_handle = AssetSystem::Get().GetHandle<VfxAsset>(asset_guid);
        const u64 asset_snapshot_revision = asset_handle.GetRevision();

        test_scene = MakeRef<SceneManagement::Scene>("VfxRuntimeAutomationSmoke", false);
        auto &scene = *test_scene;
        const Guid scene_guid = Guid::Generate();
        scene.SetAssetGuid(scene_guid);
        SceneManagement::SceneMgr::Get().OpenTemporaryScene(test_scene);
        const Guid entity_guid = Guid::Generate();
        const ECS::Entity entity = scene.AddObject("VfxRuntimeTarget", entity_guid);
        Require(entity != ECS::kInvalidEntity && scene.GetEntityGuid(entity) == entity_guid, "stable test entity creation failed");

        AutomationResult readonly_control = Control(automation, scene_guid, entity_guid, "play", read_only);
        RequireFailure(readonly_control, AutomationErrors::kPermissionDenied, "read-only policy allowed vfx.control");
        AutomationResult add_component = Invoke(
                automation, "scene.add_component",
                {{"entity_guid", AutomationValue(entity_guid.ToString())}, {"component_type", AutomationValue(ECS::VfxComponent::StaticTypeName().data())}},
                all);
        Require(add_component._success && scene.GetRegister().HasComponent<ECS::VfxComponent>(entity),
                "scene.add_component did not add VfxComponent through the existing component registry");
        AutomationObject target{{"kind", AutomationValue("component")},
                                {"scene_guid", AutomationValue(scene_guid.ToString())},
                                {"entity_guid", AutomationValue(entity_guid.ToString())},
                                {"component_type", AutomationValue(ECS::VfxComponent::StaticTypeName().data())}};
        AutomationResult configure = Invoke(automation, "scene.set_property",
                                            {{"target", AutomationValue(std::move(target))},
                                             {"property_path", AutomationValue("_asset_guid")},
                                             {"value", AutomationValue(asset_guid.ToString())}},
                                            all);
        if (!configure._success)
            throw std::runtime_error("scene.set_property rejected the VFX asset property: " + configure._error._code + ": " + configure._error._message);
        Require(scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_asset_guid == asset_guid,
                "scene.set_property succeeded but did not configure the VFX asset through the existing typed descriptor adapter");
        auto set_vfx_property = [&](StringView property_path, AutomationValue value)
        {
            AutomationObject property_target{{"kind", AutomationValue("component")},
                                             {"scene_guid", AutomationValue(scene_guid.ToString())},
                                             {"entity_guid", AutomationValue(entity_guid.ToString())},
                                             {"component_type", AutomationValue(ECS::VfxComponent::StaticTypeName().data())}};
            return Invoke(
                    automation, "scene.set_property",
                    {{"target", AutomationValue(std::move(property_target))}, {"property_path", AutomationValue(String(property_path))}, {"value", std::move(value)}},
                    all);
        };
        AutomationResult visible_off = set_vfx_property("_visible", AutomationValue(false));
        Require(visible_off._success && !scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_visible,
                "scene.set_property did not write a boolean VFX component field");
        AutomationResult speed_half = set_vfx_property("_playback_speed", AutomationValue(0.5f));
        Require(speed_half._success && scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_playback_speed == 0.5f,
                "scene.set_property did not write a numeric VFX component field");
        AutomationResult visible_restore = set_vfx_property("_visible", AutomationValue(true));
        AutomationResult speed_restore = set_vfx_property("_playback_speed", AutomationValue(1.0f));
        Require(visible_restore._success && speed_restore._success && scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_visible &&
                        scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_playback_speed == 1.0f,
                "scene.set_property did not restore persistent VFX component defaults through undoable commands");
        const u64 typed_property_scene_revision = scene.EditRevision();
        const size_t typed_property_command_count = EditorCommandManager::Get().UndoCount();
        RequireFailure(set_vfx_property("_visible", AutomationValue("false")), AutomationErrors::kCommandFailed,
                       "VFX boolean writer accepted a string or failed before typed validation");
        Require(scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_visible && scene.EditRevision() == typed_property_scene_revision &&
                        EditorCommandManager::Get().UndoCount() == typed_property_command_count,
                "rejected VFX boolean write partially changed component, scene revision, or undo history");
        RequireFailure(set_vfx_property("_playback_speed", AutomationValue("0.5")), AutomationErrors::kCommandFailed,
                       "VFX numeric writer accepted a string or failed before typed validation");
        Require(scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_playback_speed == 1.0f && scene.EditRevision() == typed_property_scene_revision &&
                        EditorCommandManager::Get().UndoCount() == typed_property_command_count,
                "rejected VFX numeric write partially changed component, scene revision, or undo history");
        const Guid no_component_guid = Guid::Generate();
        scene.AddObject("NoVfxComponent", no_component_guid);
        const auto wrong_type_asset = AssetSystem::Get().Authoring().Create("project://Vfx/WrongType.alasset", MakeRef<InputActionAsset>("WrongType"));
        Require(wrong_type_asset._success, "could not register wrong-type component asset fixture");
        u64 configured_scene_revision = scene.EditRevision();
        const u64 configured_asset_revision = AssetSystem::Get().Authoring().EditState(asset_guid)._revision;
        const u64 configured_asset_snapshot = asset_handle.GetRevision();
        const size_t component_command_count = EditorCommandManager::Get().UndoCount();
        AutomationObject malformed_asset_target{{"kind", AutomationValue("component")},
                                                {"scene_guid", AutomationValue(scene_guid.ToString())},
                                                {"entity_guid", AutomationValue(entity_guid.ToString())},
                                                {"component_type", AutomationValue(ECS::VfxComponent::StaticTypeName().data())}};
        AutomationResult malformed_asset_set = Invoke(automation, "scene.set_property",
                                                      {{"target", AutomationValue(std::move(malformed_asset_target))},
                                                       {"property_path", AutomationValue("_asset_guid")},
                                                       {"value", AutomationValue("not-a-guid")}},
                                                      all);
        Require(!malformed_asset_set._success && scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_asset_guid == asset_guid &&
                        scene.EditRevision() == configured_scene_revision && EditorCommandManager::Get().UndoCount() == component_command_count,
                "component asset writer accepted malformed GUID text or mutated state on rejection");
        AutomationObject missing_asset_target{{"kind", AutomationValue("component")},
                                              {"scene_guid", AutomationValue(scene_guid.ToString())},
                                              {"entity_guid", AutomationValue(entity_guid.ToString())},
                                              {"component_type", AutomationValue(ECS::VfxComponent::StaticTypeName().data())}};
        AutomationResult missing_asset_set = Invoke(automation, "scene.set_property",
                                                    {{"target", AutomationValue(std::move(missing_asset_target))},
                                                     {"property_path", AutomationValue("_asset_guid")},
                                                     {"value", AutomationValue(Guid::Generate().ToString())}},
                                                    all);
        Require(!missing_asset_set._success && scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_asset_guid == asset_guid &&
                        scene.EditRevision() == configured_scene_revision && EditorCommandManager::Get().UndoCount() == component_command_count,
                "component asset writer accepted an unresolved VFX GUID or mutated state on rejection");
        AutomationObject wrong_type_target{{"kind", AutomationValue("component")},
                                           {"scene_guid", AutomationValue(scene_guid.ToString())},
                                           {"entity_guid", AutomationValue(entity_guid.ToString())},
                                           {"component_type", AutomationValue(ECS::VfxComponent::StaticTypeName().data())}};
        AutomationResult wrong_type_set = Invoke(automation, "scene.set_property",
                                                 {{"target", AutomationValue(std::move(wrong_type_target))},
                                                  {"property_path", AutomationValue("_asset_guid")},
                                                  {"value", AutomationValue(wrong_type_asset._guid.ToString())}},
                                                 all);
        Require(!wrong_type_set._success && scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_asset_guid == asset_guid &&
                        scene.EditRevision() == configured_scene_revision && EditorCommandManager::Get().UndoCount() == component_command_count,
                "component asset writer accepted a registered non-VFX asset or changed state on rejection");

        AutomationObject malformed_guid = RuntimeTarget(scene_guid, entity_guid);
        malformed_guid["entity_guid"] = AutomationValue("not-a-guid");
        RequireFailure(Invoke(automation, "vfx.inspect_runtime", std::move(malformed_guid), read_only), "invalid_guid",
                       "runtime inspection accepted malformed GUID text");
        AutomationObject empty_guid = RuntimeTarget(Guid::EmptyGuid(), entity_guid);
        RequireFailure(Invoke(automation, "vfx.inspect_runtime", std::move(empty_guid), read_only), "invalid_guid",
                       "runtime inspection accepted an empty Scene GUID");
        AutomationResult wrong_scene = Control(automation, Guid::Generate(), entity_guid, "play", all);
        RequireFailure(wrong_scene, "scene_not_active", "vfx.control accepted a non-active Scene GUID");
        AutomationResult stale_entity = Control(automation, scene_guid, Guid::Generate(), "play", all);
        RequireFailure(stale_entity, "entity_not_found", "vfx.control accepted a stale entity GUID");
        AutomationResult no_component = Control(automation, scene_guid, no_component_guid, "play", all);
        RequireFailure(no_component, "vfx_component_missing", "vfx.control accepted an entity without VfxComponent");
        AutomationObject wrong_component = RuntimeTarget(scene_guid, entity_guid);
        wrong_component.emplace("action", AutomationValue("pause"));
        wrong_component.emplace("unexpected", AutomationValue(true));
        RequireFailure(Invoke(automation, "vfx.control", std::move(wrong_component), all), AutomationErrors::kInvalidArgument,
                       "vfx.control accepted an unknown top-level field");
        AutomationObject bad_speed = RuntimeTarget(scene_guid, entity_guid);
        bad_speed.emplace("action", AutomationValue("set_speed"));
        bad_speed.emplace("playback_speed", AutomationValue(-1.0f));
        RequireFailure(Invoke(automation, "vfx.control", std::move(bad_speed), all), AutomationErrors::kInvalidArgument,
                       "negative playback speed was accepted");
        AutomationObject excessive_speed = RuntimeTarget(scene_guid, entity_guid);
        excessive_speed.emplace("action", AutomationValue("set_speed"));
        excessive_speed.emplace("playback_speed", AutomationValue(65.0f));
        RequireFailure(Invoke(automation, "vfx.control", std::move(excessive_speed), all), AutomationErrors::kInvalidArgument,
                       "playback speed above the component schema limit was accepted");

        scene.GetRegister().SetComponentEnabled<ECS::VfxComponent>(entity, false);
        RequireFailure(Control(automation, scene_guid, entity_guid, "play", all), "vfx_component_disabled", "vfx.control accepted a disabled VfxComponent");
        const u64 disabled_component_scene_revision = scene.EditRevision();
        const u64 disabled_component_asset_revision = AssetSystem::Get().Authoring().EditState(asset_guid)._revision;
        const u64 disabled_component_snapshot_revision = asset_handle.GetRevision();
        const size_t disabled_component_undo_count = EditorCommandManager::Get().UndoCount();
        RequireFailure(SetSpeed(automation, scene_guid, entity_guid, 2.0f, all), "vfx_component_disabled", "set_speed accepted a disabled VfxComponent");
        AutomationResult disabled_component_inspect = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(disabled_component_inspect._success && !disabled_component_inspect._data.AsObject().at("available").AsBool() &&
                        disabled_component_inspect._data.AsObject().at("playback_speed").AsFloat() == 1.0,
                "disabled-component set_speed created or changed a runtime entry");
        Require(scene.EditRevision() == disabled_component_scene_revision && AssetSystem::Get().Authoring().EditState(asset_guid)._revision == disabled_component_asset_revision &&
                        asset_handle.GetRevision() == disabled_component_snapshot_revision &&
                        EditorCommandManager::Get().UndoCount() == disabled_component_undo_count,
                "rejected disabled-component set_speed changed authoring state");
        scene.GetRegister().SetComponentEnabled<ECS::VfxComponent>(entity, true);
        RequireFailure(Control(automation, scene_guid, entity_guid, "pause", all), "invalid_playback_transition",
                       "pause was accepted before an effect had started");

        Require(scene.SetEntityEnabled(entity, false), "could not disable VFX target entity fixture");
        const u64 disabled_entity_scene_revision = scene.EditRevision();
        const u64 disabled_entity_asset_revision = AssetSystem::Get().Authoring().EditState(asset_guid)._revision;
        const u64 disabled_entity_snapshot_revision = asset_handle.GetRevision();
        const size_t disabled_entity_undo_count = EditorCommandManager::Get().UndoCount();
        RequireFailure(SetSpeed(automation, scene_guid, entity_guid, 3.0f, all), "vfx_entity_disabled", "set_speed accepted a disabled entity");
        AutomationResult disabled_entity_inspect = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(disabled_entity_inspect._success && !disabled_entity_inspect._data.AsObject().at("available").AsBool() &&
                        disabled_entity_inspect._data.AsObject().at("playback_speed").AsFloat() == 1.0,
                "disabled-entity set_speed created or changed a runtime entry");
        Require(scene.EditRevision() == disabled_entity_scene_revision && AssetSystem::Get().Authoring().EditState(asset_guid)._revision == disabled_entity_asset_revision &&
                        asset_handle.GetRevision() == disabled_entity_snapshot_revision &&
                        EditorCommandManager::Get().UndoCount() == disabled_entity_undo_count,
                "rejected disabled-entity set_speed changed authoring state");
        Require(scene.SetEntityEnabled(entity, true), "could not restore VFX target entity fixture");

        scene.GetRegister().SetComponentEnabled<ECS::TransformComponent>(entity, false);
        const u64 disabled_transform_scene_revision = scene.EditRevision();
        const u64 disabled_transform_asset_revision = AssetSystem::Get().Authoring().EditState(asset_guid)._revision;
        const u64 disabled_transform_snapshot_revision = asset_handle.GetRevision();
        const size_t disabled_transform_undo_count = EditorCommandManager::Get().UndoCount();
        RequireFailure(SetSpeed(automation, scene_guid, entity_guid, 4.0f, all), "vfx_transform_missing",
                       "set_speed accepted an entity with disabled TransformComponent");
        AutomationResult disabled_transform_inspect = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(disabled_transform_inspect._success && !disabled_transform_inspect._data.AsObject().at("available").AsBool() &&
                        disabled_transform_inspect._data.AsObject().at("playback_speed").AsFloat() == 1.0,
                "disabled-transform set_speed created or changed a runtime entry");
        Require(scene.EditRevision() == disabled_transform_scene_revision && AssetSystem::Get().Authoring().EditState(asset_guid)._revision == disabled_transform_asset_revision &&
                        asset_handle.GetRevision() == disabled_transform_snapshot_revision &&
                        EditorCommandManager::Get().UndoCount() == disabled_transform_undo_count,
                "rejected disabled-transform set_speed changed authoring state");
        scene.GetRegister().SetComponentEnabled<ECS::TransformComponent>(entity, true);

        scene.GetRegister().RemoveComponent<ECS::TransformComponent>(entity);
        const u64 missing_transform_scene_revision = scene.EditRevision();
        const u64 missing_transform_asset_revision = AssetSystem::Get().Authoring().EditState(asset_guid)._revision;
        const u64 missing_transform_snapshot_revision = asset_handle.GetRevision();
        const size_t missing_transform_undo_count = EditorCommandManager::Get().UndoCount();
        RequireFailure(SetSpeed(automation, scene_guid, entity_guid, 5.0f, all), "vfx_transform_missing",
                       "set_speed accepted an entity missing TransformComponent");
        AutomationResult missing_transform_inspect = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(missing_transform_inspect._success && !missing_transform_inspect._data.AsObject().at("available").AsBool() &&
                        missing_transform_inspect._data.AsObject().at("playback_speed").AsFloat() == 1.0,
                "missing-transform set_speed created or changed a runtime entry");
        Require(scene.EditRevision() == missing_transform_scene_revision && AssetSystem::Get().Authoring().EditState(asset_guid)._revision == missing_transform_asset_revision &&
                        asset_handle.GetRevision() == missing_transform_snapshot_revision &&
                        EditorCommandManager::Get().UndoCount() == missing_transform_undo_count,
                "rejected missing-transform set_speed changed authoring state");
        scene.GetRegister().AddComponent<ECS::TransformComponent>(entity);
        configured_scene_revision = scene.EditRevision();

        AutomationResult before_play = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(before_play._success && !before_play._data.AsObject().at("available").AsBool(),
                "runtime inspection must distinguish an authored component from an allocated playback instance");
        SceneManagement::SceneMgr::Get().LateUpdate(1.0f / 60.0f, 0.0f);
        AutomationResult edit_mode_idle = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(edit_mode_idle._success && !edit_mode_idle._data.AsObject().at("available").AsBool(),
                "play_on_awake must not implicitly start a regular edit-mode Scene effect");
        AutomationResult started = Control(automation, scene_guid, entity_guid, "play", all);
        Require(started._success && started._data.AsObject().at("runtime").AsObject().at("available").AsBool(),
                "vfx.control play failed to start a registered effect");
        AutomationResult started_inspect = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(started_inspect._success, "read-only vfx.inspect_runtime failed");
        const AutomationObject started_runtime = started_inspect._data.AsObject();
        const auto &emitter_stats = started_runtime.at("emitters").AsArray();
        Require(emitter_stats.size() == 2u && emitter_stats[0].AsObject().contains("alive") && emitter_stats[1].AsObject().contains("allocated_bytes"),
                "vfx.inspect_runtime did not report per-emitter CPU statistics");
        Require(started_runtime.at("asset_guid").AsString() == asset_guid.ToString() &&
                        started_runtime.at("asset_revision").AsUInt() == configured_asset_revision &&
                        started_runtime.at("snapshot_revision").AsUInt() == configured_asset_snapshot,
                "runtime inspection did not identify the asset revision and snapshot it uses");

        const u64 tick_before_scene_update = started_runtime.at("tick").AsUInt();
        SceneManagement::SceneMgr::Get().LateUpdate(1.0f / 60.0f, 0.0f);
        AutomationObject inspect_args = RuntimeTarget(scene_guid, entity_guid);
        AutomationResult advanced = Invoke(automation, "vfx.inspect_runtime", inspect_args, read_only);
        Require(advanced._success && advanced._data.AsObject().at("tick").AsUInt() == tick_before_scene_update + 1u,
                "one Scene late-update must advance CPU VFX exactly one simulation tick");
        const u64 playing_tick = advanced._data.AsObject().at("tick").AsUInt();
        Require(Control(automation, scene_guid, entity_guid, "pause", all)._success, "pause control failed");
        SceneManagement::SceneMgr::Get().LateUpdate(1.0f / 60.0f, 0.0f);
        AutomationResult paused = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(paused._success && paused._data.AsObject().at("state").AsString() == "paused" && paused._data.AsObject().at("tick").AsUInt() == playing_tick,
                "paused playback advanced time or failed to report its state");
        Require(Control(automation, scene_guid, entity_guid, "resume", all)._success, "resume control failed");
        AutomationObject missing_speed = RuntimeTarget(scene_guid, entity_guid);
        missing_speed.emplace("action", AutomationValue("set_speed"));
        RequireFailure(Invoke(automation, "vfx.control", std::move(missing_speed), all), AutomationErrors::kInvalidArgument,
                       "set_speed without a playback_speed argument was accepted");
        AutomationObject zero_speed = RuntimeTarget(scene_guid, entity_guid);
        zero_speed.emplace("action", AutomationValue("set_speed"));
        zero_speed.emplace("playback_speed", AutomationValue(0.0f));
        Require(Invoke(automation, "vfx.control", std::move(zero_speed), all)._success, "zero playback speed should freeze without changing state");
        SceneManagement::SceneMgr::Get().LateUpdate(1.0f / 60.0f, 0.0f);
        AutomationResult frozen = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(frozen._success && frozen._data.AsObject().at("state").AsString() == "playing" &&
                        frozen._data.AsObject().at("playback_speed").AsFloat() == 0.0 && frozen._data.AsObject().at("tick").AsUInt() == playing_tick,
                "zero playback speed changed state or advanced the simulation tick");
        AutomationObject normal_speed = RuntimeTarget(scene_guid, entity_guid);
        normal_speed.emplace("action", AutomationValue("set_speed"));
        normal_speed.emplace("playback_speed", AutomationValue(1.0f));
        Require(Invoke(automation, "vfx.control", std::move(normal_speed), all)._success, "positive playback speed was rejected");
        Require(scene.GetRegister().GetComponent<ECS::VfxComponent>(entity)->_playback_speed == 1.0f,
                "ephemeral speed control overwrote persistent component playback configuration");
        Require(Control(automation, scene_guid, entity_guid, "restart", all)._success, "restart control failed");
        Require(Control(automation, scene_guid, entity_guid, "stop", all)._success, "stop-emitting control failed");
        Require(Control(automation, scene_guid, entity_guid, "stop_clear", all)._success, "stop-clear control failed");
        AutomationResult stopped = Invoke(automation, "vfx.inspect_runtime", RuntimeTarget(scene_guid, entity_guid), read_only);
        Require(stopped._success && stopped._data.AsObject().at("state").AsString() == "stopped" && stopped._data.AsObject().at("alive").AsUInt() == 0u,
                "stop_clear did not return the runtime to an empty stopped state");
        Require(scene.EditRevision() == configured_scene_revision && AssetSystem::Get().Authoring().EditState(asset_guid)._revision == configured_asset_revision &&
                        asset_handle.GetRevision() == configured_asset_snapshot,
                "ephemeral VFX control changed Scene or Asset authoring revisions");

        AutomationObject bad_inspect = RuntimeTarget(scene_guid, entity_guid);
        bad_inspect.emplace("include_particles", AutomationValue(true));
        RequireFailure(Invoke(automation, "vfx.inspect_runtime", std::move(bad_inspect), read_only), AutomationErrors::kInvalidArgument,
                       "vfx.inspect_runtime accepted an unknown field outside the M3 sampling scope");
        const fs::path report_path = root / "VfxRuntimeAutomationSmoke-report.json";
        std::ofstream(report_path, std::ios::binary) << AutomationJson::Write(
                AutomationValue(AutomationObject{{"scene_guid", AutomationValue(scene_guid.ToString())},
                                                 {"entity_guid", AutomationValue(entity_guid.ToString())},
                                                 {"final_runtime", stopped._data}}));
        Require(fs::exists(report_path), "runtime automation report was not written");
        std::cout << "VfxRuntimeAutomationSmoke PASS\n";
    }
    catch (const std::exception &exception)
    {
        failure_message = exception.what();
        result_code = 1;
    }
    cleanup();
    if (result_code != 0) std::cerr << "VfxRuntimeAutomationSmoke FAIL: " << failure_message << '\n';
    return result_code;
}
