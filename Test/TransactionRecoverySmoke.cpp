#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetDatabase.h"
#include "Assets/AssetEditor.h"
#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationContentService.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationPhysicsService.h"
#include "Automation/AutomationService.h"
#include "Automation/AutomationTransaction.h"
#include "Common/Undo.h"
#include "Objects/Type.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/JobSystem.h"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Framework/Common/ThreadPool.h"
#include "Framework/Script/ScriptSystem.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Scene.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/LightComponents.h"
#include "Scene/Components/Physics3DComponents.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <utility>

using namespace Ailu;
using namespace Ailu::Editor;
namespace fs = std::filesystem;

namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}

namespace
{
    u32 s_checks = 0;
    u32 s_failures = 0;

    void Require(bool condition, const char *message)
    {
        if (!condition)
        {
            throw std::runtime_error(message);
        }
    }

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
        {
            ++s_failures;
            std::cerr << "FAIL: " << message << '\n';
        }
    }

    String ReadBytes(const fs::path &path)
    {
        std::ifstream input(path, std::ios::binary);
        Require(input.good(), "cannot read actual saved Scene");
        return String(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
    }

    Vector<String> EntityGuids(const SceneManagement::Scene &scene)
    {
        Vector<String> guids;
        for (const auto &identity : scene.GetRegister().View<ECS::PersistentIdComponent>())
        {
            guids.emplace_back(identity._guid.ToString());
        }
        std::sort(guids.begin(), guids.end());
        return guids;
    }

    ECS::Entity FindNamedEntity(const SceneManagement::Scene &scene, StringView name)
    {
        for (const auto entity : scene.EntityView())
        {
            const auto *tag = scene.GetRegister().GetComponent<ECS::TagComponent>(entity);
            if (tag != nullptr && tag->_name == name)
            {
                return entity;
            }
        }
        return ECS::kInvalidEntity;
    }
    AutomationObject LightTarget(const Guid &scene_guid, const String &entity_guid)
    {
        return {{"kind", AutomationValue("component")}, {"scene_guid", AutomationValue(scene_guid.ToString())},
                {"entity_guid", AutomationValue(entity_guid)}, {"component_type", AutomationValue("Ailu.ECS.LightComponent")}};
    }

    AutomationTransaction MakeFailure(const Guid &scene_guid)
    {
        AutomationTransaction transaction;
        transaction._operations.push_back({"scene.create_entity", "created", {{"name", AutomationValue("RollbackNewLight")}}});
        transaction._operations.push_back({"scene.add_component", {}, {{"entity_guid", AutomationValue("$created")},
                                                                       {"component_type", AutomationValue("Ailu.ECS.LightComponent")}}});
        for (f32 intensity : {2.0f, -1.0f})
        {
            transaction._operations.push_back({"scene.set_property", {}, {{"target", AutomationValue(LightTarget(scene_guid, "$created"))},
                                                                           {"property_path", AutomationValue("_light._intensity")},
                                                                           {"value", AutomationValue(intensity)}}});
        }
        return transaction;
    }

    AutomationResult InvokeRecipe(EditorAutomationService &service, u64 revision, bool create_script = false)
    {
        AutomationValue recipe;
        Require(AutomationJson::Read(R"json({"id":"recovery-negative","version":1,"entities":[{"id":"actor","name":"RecipeInvalidLight",
            "components":{"Ailu.ECS.LightComponent":{"_light._intensity":-1}}}]})json", recipe), "invalid fixture JSON");
        if (create_script)
        {
            auto recipe_object = recipe.AsObject();
            recipe_object["scripts"] = AutomationValue(AutomationArray{AutomationValue(AutomationObject{
                {"id", AutomationValue("transient")}, {"path", AutomationValue("project://Scripts/RecoveryTransient.alasset")},
                {"source", AutomationValue("return {}")}})});
            recipe = AutomationValue(std::move(recipe_object));
        }
        AutomationRequest request;
        request._method = "game.recipe.apply";
        request._arguments = {{"recipe", recipe}, {"expected_scene_revision", AutomationValue(revision)}};
        const auto policy = AutomationPermissionSet::All();
        EditorAutomationContext context;
        context._request = &request._context;
        context._policy = &policy;
        context._registry = &service.Registry();
        return service.Registry().Invoke(request._method, context, request._arguments);
    }

    struct UndoProbe
    {
        bool _fail = false;
        u32 _undo_calls = 0;
        bool _applied = false;
        SceneManagement::Scene *_save_during_undo = nullptr;
    };

    class ProbeCommand final : public IEditorCommand
    {
    public:
        explicit ProbeCommand(UndoProbe &probe) : _probe(probe) {}
        EditorCommandResult Validate(EditorCommandContext &) override { return {true, {}, {}}; }
        EditorCommandResult Execute(EditorCommandContext &context) override
        {
            _probe._applied = true;
            context._scene->MarkEdited();
            return {true, {}, {}};
        }
        EditorCommandResult Undo(EditorCommandContext &context) override
        {
            ++_probe._undo_calls;
            if (_probe._fail)
            {
                return {false, "fixture_undo_failure", "controlled partial recovery"};
            }
            _probe._applied = false;
            context._scene->MarkEdited();
            if (_probe._save_during_undo != nullptr)
            {
                if (!SceneManagement::SceneMgr::Get().SaveScene(*_probe._save_during_undo))
                    return {false, "fixture_save_failure", "actual Scene save during Undo failed"};
            }
            return {true, {}, {}};
        }
        StringView Name() const override { return "Probe"; }
    private:
        UndoProbe &_probe;
    };

    class FailureCommand final : public IEditorCommand
    {
    public:
        EditorCommandResult Validate(EditorCommandContext &) override { return {true, {}, {}}; }
        EditorCommandResult Execute(EditorCommandContext &) override
        {
            return {false, "fixture_original_failure", "original cause", {{"sentinel", AutomationValue(7)}}};
        }
        EditorCommandResult Undo(EditorCommandContext &) override { return {true, {}, {}}; }
        StringView Name() const override { return "Failure"; }
    };
}

int main(int argc, char **argv)
{
    bool allocator_started = false, log_started = false, time_started = false, jobs_started = false, workers_started = false, scenes_started = false;
    Ref<SceneManagement::Scene> scene;
    auto cleanup = [&]()
    {
        EditorCommandManager::Get().Clear();
        if (scenes_started)
        {
            SceneManagement::SceneShutdownContext shutdown;
            shutdown._scripts = ScriptSystem::TryGet();
            SceneManagement::SceneMgr::Get().ShutdownScenes(shutdown);
            scene.reset();
            SceneManagement::SceneMgr::Shutdown();
        }
        if (ScriptSystem::TryGet() != nullptr)
        {
            ScriptSystem::Get().Finalize();
            ScriptSystem::Shutdown();
        }
        if (AssetSystem::TryGet() != nullptr)
        {
            AssetSystem::Get().BeginShutdown();
            AssetSystem::Get().Drain();
            AssetSystem::Get().ReleaseRuntimeResources();
            AssetSystem::Shutdown();
        }
        if (workers_started)
        {
            Core::ThreadPool::Shutdown();
        }
        if (jobs_started)
        {
            JobSystem::Shutdown();
        }
        if (time_started)
        {
            TimeMgr::Get().Finalize();
            TimeMgr::Shutdown();
        }
        if (allocator_started)
        {
            Allocator::Shutdown();
        }
        if (log_started)
        {
            LogMgr::Shutdown();
        }
    };
    try
    {
        Require(argc == 2, "usage: TransactionRecoverySmoke <fresh-isolated-output>");
        const fs::path root = fs::absolute(argv[1]);
        Require(!fs::exists(root), "output must be fresh; preserve old test evidence");
        fs::create_directories(root / "Engine");
        fs::create_directories(root / "project/Assets/Scenes");
        fs::create_directories(root / "project/Library");
        std::ofstream(root / "Engine/assetdb.alasset") << "{\"assets\":[]}";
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
        Core::ThreadPool::Init(4u, "TransactionRecoveryBackground");
        workers_started = true;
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
        config._validate_builtin_roots = true;
        Require(AssetSystem::Get().Initialize(config) == 0, "CPU ResourceMgr initialization failed");
        ScriptSystem::Init();
        SceneManagement::SceneMgr::Init();
        scenes_started = true;
        RegisterDefaultComponentDescriptors();
        AutomationAdapterRegistry::Get().Initialize();
        ComponentEditorRegistry::Get().Register<ECS::LightComponent>("Light", "Rendering", 0);
        EditorAutomationService automation;
        automation.Initialize();
        AutomationContentService::Register(automation.Registry());
        AutomationPhysicsService::Register(automation.Registry());
        ComponentEditorRegistry::Get().Register<ECS::CRigidBody>("Rigid Body 3D");
        ComponentEditorRegistry::Get().Register<ECS::CCollider>("Collider 3D");
        auto &resources = AssetSystem::Get();
        auto &scene_manager = SceneManagement::SceneMgr::Get();
        auto scene_document = MakeRef<SceneAssetDocument>();
        scene_document->_scene_format_version = SceneAssetDocument::kCurrentSceneFormatVersion;
        const auto created_asset = resources.Authoring().CreateAndSave("project://Scenes/Recovery.almap", scene_document);
        Require(created_asset._success, "Scene document registration failed");
        const Guid asset_guid = created_asset._guid;
        const auto asset_state = [&]() { return resources.Authoring().EditState(asset_guid); };
        scene = scene_manager.OpenScene("project://Scenes/Recovery.almap");
        Require(scene && scene->AssetGuid() == asset_guid, "normal Scene manager opens its explicit editing instance");
        const auto survivor = scene->AddObject("Survivor");
        auto &light = scene->GetRegister().AddComponent<ECS::LightComponent>(survivor);
        light._light._intensity = 7.0f;
        scene->MarkStructureChanged();
        Require(scene_manager.SaveScene(*scene), "actual Scene save failed");
        const fs::path scene_path = root / "project/Assets/Scenes/Recovery.almap";
        const auto disk_before = ReadBytes(scene_path);
        auto &manager = EditorCommandManager::Get();

        for (bool initially_dirty : {false, true})
        {
            if (initially_dirty)
            {
                scene->MarkEdited();
            }
            const auto edit_before = scene->EditRevision();
            const auto revision_before = asset_state()._revision;
            const auto saved_before = asset_state()._saved_revision;
            const auto guids_before = EntityGuids(*scene);
            const auto hierarchy_before = *scene->GetRegister().GetComponent<ECS::CHierarchy>(survivor);
            const auto structure_before = scene->StructureRevision();
            const auto result = manager.ExecuteCommand(MakeScope<TransactionCommand>(MakeFailure(scene->AssetGuid()), BuildDefaultTransactionBuilders()));
            Check(!result._success && result._error_code == AutomationErrors::kCommandFailed, "real Light writer rejects negative intensity");
            Check(result._details.contains("state_restored") && result._details.at("state_restored").AsBool(), "full failure reports restored");
            Check(EntityGuids(*scene) == guids_before && scene->ValidateEntityGuidIndex(), "failed created entity is gone immediately with valid GUID index");
            Check(scene->EditRevision() == edit_before, "immediate edit revision restored");
            Check(asset_state()._revision == revision_before, "linked asset revision restored");
            Check(asset_state()._saved_revision == saved_before && asset_state().IsDirty() == initially_dirty, "saved revision and prior dirty state preserved");
            scene->PrepareForRender();
            Check(EntityGuids(*scene) == guids_before && scene->EditRevision() == edit_before, "deletion boundary leaves restored Scene unchanged");
            Check(asset_state()._revision == revision_before && asset_state().IsDirty() == initially_dirty, "deletion boundary does not dirty restored asset");
            Check(scene->StructureRevision() >= structure_before, "structure invalidation epoch remains monotonic");
            const auto &hierarchy_after = *scene->GetRegister().GetComponent<ECS::CHierarchy>(survivor);
            Check(hierarchy_after._parent == hierarchy_before._parent && hierarchy_after._next_sibling == hierarchy_before._next_sibling &&
                          hierarchy_after._prev_sibling == hierarchy_before._prev_sibling && hierarchy_after._first_child == hierarchy_before._first_child,
                  "surviving hierarchy links unchanged");
            Check(scene->GetRegister().GetComponent<ECS::LightComponent>(survivor)->_light._intensity == 7.0f, "prior real component value unchanged");
            Check(ReadBytes(scene_path) == disk_before, "failed transaction leaves saved bytes unchanged");
            Check(!manager.CanUndo() && !manager.CanRedo(), "fully rolled-back failure creates no history entry");
        }

        const auto pending = scene->AddObject("UnrelatedPendingDelete");
        scene->RemoveObject(pending);
        const auto pending_edit = scene->EditRevision();
        const auto pending_asset_revision = asset_state()._revision;
        const auto pending_failure = manager.ExecuteCommand(MakeScope<TransactionCommand>(MakeFailure(scene->AssetGuid()), BuildDefaultTransactionBuilders()));
        Check(!pending_failure._success, "negative transaction still fails with unrelated pending work");
        Check(scene->IsValidEntity(pending) && scene->IsEntityPendingDelete(pending), "rollback does not flush unrelated pending deletion");
        Check(scene->EditRevision() == pending_edit && asset_state()._revision == pending_asset_revision, "rollback preserves unrelated pending baseline");
        scene->PrepareForRender();
        Check(!scene->IsValidEntity(pending) && scene->EditRevision() > pending_edit, "unrelated deletion later executes and advances edit revision");
        Check(asset_state()._revision > pending_asset_revision, "unrelated later deletion advances asset revision");

        const auto recipe_edit = scene->EditRevision();
        const auto recipe_revision = asset_state()._revision;
        const auto recipe_guids = EntityGuids(*scene);
        const auto recipe_result = InvokeRecipe(automation, recipe_edit);
        Check(!recipe_result._success && recipe_result._error._code == AutomationErrors::kCommandFailed, "public Recipe reaches actual invalid Light writer");
        const auto &details = recipe_result._error._details;
        Check(details.contains("state_restored") && details.at("state_restored").AsBool(), "Recipe forwards transaction state_restored");
        Check(details.contains("undone_operation_indices") && !details.at("undone_operation_indices").AsArray().empty(),
              "Recipe forwards child recovery indices");
        Check(details.contains("rollback_failures") && details.at("rollback_failures").AsArray().empty(), "Recipe preserves transaction rollback collection");
        Check(details.contains("asset_rollback_failures") && details.at("asset_rollback_failures").AsArray().empty(),
              "Recipe reports asset rollback separately");
        scene->PrepareForRender();
        Check(EntityGuids(*scene) == recipe_guids && scene->EditRevision() == recipe_edit,
              "Recipe preserves entities and edit revision across deletion boundary");
        Check(asset_state()._revision == recipe_revision, "Recipe preserves linked asset revision");
        Check(ReadBytes(scene_path) == disk_before, "Recipe preserves actual saved Scene bytes");

        // This registered Scene is still in the normal pending-save queue. Recipe rollback must not save it.
        scene->GetRegister().GetComponent<ECS::LightComponent>(survivor)->_light._intensity = 9.0f;
        scene->MarkEdited();
        const auto dirty_recipe_revision = asset_state()._revision;
        const auto dirty_recipe_saved = asset_state()._saved_revision;
        const auto dirty_recipe_edit = scene->EditRevision();
        const auto dirty_recipe = InvokeRecipe(automation, dirty_recipe_edit, true);
        Check(!dirty_recipe._success && dirty_recipe._error._code == AutomationErrors::kCommandFailed,
              "Recipe creates its asset before reaching the actual failing writer");
        Check(dirty_recipe._error._details.contains("state_restored") && dirty_recipe._error._details.at("state_restored").AsBool(),
              "created-asset Recipe rollback reports complete restoration");
        Check(!fs::exists(root / "project/Assets/Scripts/RecoveryTransient.alasset") &&
                      !fs::exists(root / "project/Assets/Scripts/RecoveryTransient.lua") &&
                      !resources.Database().Find("project://Scripts/RecoveryTransient.alasset"),
              "Recipe removes only its newly created script document, source and registry entry");
        Check(ReadBytes(scene_path) == disk_before && asset_state().IsDirty() && asset_state()._saved_revision == dirty_recipe_saved,
              "Recipe asset rollback does not save or clean the unrelated pending Scene");
        scene->PrepareForRender();
        Check(asset_state()._revision == dirty_recipe_revision && scene->EditRevision() == dirty_recipe_edit &&
                      scene->GetRegister().GetComponent<ECS::LightComponent>(survivor)->_light._intensity == 9.0f,
              "created-asset failure preserves prior dirty content and revisions across deletion boundary");
        Require(scene_manager.SaveAllScenes() && resources.Authoring().SaveAllUnsaved(), "explicit pending-save boundary failed");
        Check(!asset_state().IsDirty() && ReadBytes(scene_path) != disk_before,
              "unrelated pending save remains queued until its explicit save boundary");
        scene->GetRegister().GetComponent<ECS::LightComponent>(survivor)->_light._intensity = 7.0f;
        scene->MarkEdited();
        Require(scene_manager.SaveScene(*scene), "failed to restore the fixture baseline");
        Check(ReadBytes(scene_path) == disk_before, "explicit fixture save restores initial disk baseline");

        const auto physics_guids = EntityGuids(*scene);
        const auto physics_edit = scene->EditRevision();
        const auto physics_revision = asset_state()._revision;
        const auto physics_dirty = asset_state().IsDirty();
        AutomationTransaction physics;
        physics._operations.push_back({"scene.create_entity", "body", {{"name", AutomationValue("InvalidCCDTrigger")}}});
        for (const char *component : {"Ailu.ECS.CRigidBody", "Ailu.ECS.CCollider"})
        {
            physics._operations.push_back({"scene.add_component", {}, {{"entity_guid", AutomationValue("$body")},
                                                                        {"component_type", AutomationValue(component)}}});
        }
        for (const auto &[component, property] : {std::pair{"Ailu.ECS.CCollider", "_is_trigger"},
                                                   std::pair{"Ailu.ECS.CRigidBody", "_continuous"}})
        {
            AutomationObject target{{"kind", AutomationValue("component")}, {"scene_guid", AutomationValue(scene->AssetGuid().ToString())},
                                    {"entity_guid", AutomationValue("$body")}, {"component_type", AutomationValue(component)}};
            physics._operations.push_back({"scene.set_property", {}, {{"target", AutomationValue(std::move(target))},
                                                                       {"property_path", AutomationValue(property)}, {"value", AutomationValue(true)}}});
        }
        const auto physics_result = manager.ExecuteCommand(MakeScope<TransactionCommand>(std::move(physics), BuildDefaultTransactionBuilders()));
        Check(!physics_result._success && physics_result._error_code == AutomationErrors::kInvalidArgument &&
                      physics_result._message.find("CCD") != String::npos,
              "real Physics final-state validation rejects legal scalar writes forming a CCD trigger");
        const auto &physics_details = physics_result._details;
        Check(physics_details.contains("state_restored") && physics_details.at("state_restored").AsBool(),
              "Physics final-state failure reports complete rollback");
        Check(physics_details.contains("undone_operation_indices") && physics_details.at("undone_operation_indices").AsArray().size() == 5,
              "Physics failure occurs after all five real operations execute");
        const bool has_physics_diagnostics = physics_details.contains("diagnostics") && physics_details.at("diagnostics").IsArray() &&
                                             !physics_details.at("diagnostics").AsArray().empty();
        Check(has_physics_diagnostics, "original structured Physics diagnostics survive rollback");
        if (has_physics_diagnostics)
        {
            const auto &diagnostic = physics_details.at("diagnostics").AsArray().front().AsObject();
            const Guid failed_guid(diagnostic.at("target").AsString());
            Check(failed_guid.IsValid() && scene->FindEntity(failed_guid) == ECS::kInvalidEntity,
                  "Physics diagnostic retains failed entity GUID after entity rollback");
            Check(!diagnostic.at("code").AsString().empty() && !diagnostic.at("property_path").AsString().empty() &&
                          !diagnostic.at("suggestion").AsString().empty(), "Physics diagnostic retains code, field and suggestion");
        }
        Check(EntityGuids(*scene) == physics_guids && scene->ValidateEntityGuidIndex(), "Physics rollback preserves full persistent entity set");
        Check(scene->EditRevision() == physics_edit && asset_state()._revision == physics_revision && asset_state().IsDirty() == physics_dirty,
              "Physics rollback restores exact edit and asset state immediately");
        scene->PrepareForRender();
        Check(EntityGuids(*scene) == physics_guids && scene->EditRevision() == physics_edit,
              "Physics rollback remains restored across the real deletion boundary");
        Check(asset_state()._revision == physics_revision && asset_state().IsDirty() == physics_dirty,
              "Physics rollback does not re-dirty its linked asset after deletion boundary");
        Check(ReadBytes(scene_path) == disk_before && !manager.CanUndo() && !manager.CanRedo(),
              "Physics rejected transaction preserves saved bytes and adds no history");
        AutomationTransaction ordinary;
        ordinary._operations = {{"scene.create_entity", {}, {{"name", AutomationValue("OrdinaryUndoEntity")}}}};
        Require(manager.ExecuteCommand(MakeScope<TransactionCommand>(std::move(ordinary), BuildDefaultTransactionBuilders()))._success,
                "ordinary create transaction failed");
        const auto ordinary_entity = FindNamedEntity(*scene, "OrdinaryUndoEntity");
        Require(ordinary_entity != ECS::kInvalidEntity, "ordinary create did not produce its real entity");
        Check(manager.Undo()._success, "ordinary successful transaction supports history Undo");
        Check(scene->IsValidEntity(ordinary_entity) && scene->IsEntityPendingDelete(ordinary_entity),
              "ordinary Undo still queues deletion instead of synchronous discard");
        scene->PrepareForRender();
        Check(!scene->IsValidEntity(ordinary_entity), "ordinary Undo deletion completes at the existing boundary");
        Check(manager.CanRedo(), "ordinary successful transaction remains redoable");
        manager.Clear();
        UndoProbe first{true}, second;
        auto builders = BuildDefaultTransactionBuilders();
        builders.emplace("fixture.first", [&first](const AutomationObject &) -> Scope<IEditorCommand> { return MakeScope<ProbeCommand>(first); });
        builders.emplace("fixture.second", [&second](const AutomationObject &) -> Scope<IEditorCommand> { return MakeScope<ProbeCommand>(second); });
        builders.emplace("fixture.fail", [](const AutomationObject &) -> Scope<IEditorCommand> { return MakeScope<FailureCommand>(); });
        AutomationTransaction partial;
        partial._operations = {{"scene.create_entity", {}, {{"name", AutomationValue("PartialRecoveryEntity")}}},
                               {"fixture.first", {}, {}}, {"fixture.second", {}, {}}, {"fixture.fail", {}, {}}};
        const auto partial_edit = scene->EditRevision();
        const auto partial_result = manager.ExecuteCommand(MakeScope<TransactionCommand>(std::move(partial), std::move(builders)));
        Check(!partial_result._success && partial_result._error_code == "fixture_original_failure", "partial failure retains original cause");
        Check(!partial_result._details.at("state_restored").AsBool() && partial_result._details.at("sentinel").AsInt() == 7,
              "partial recovery is honest and preserves original details");
        Check(partial_result._details.at("rollback_failures").AsArray().size() == 2 && first._applied && !second._applied,
              "partial undo reports child failure and blocked create recovery");
        Check(scene->EditRevision() > partial_edit && manager.CanUndo(), "partial mutation revision retained with recovery history");
        const auto partial_entity = FindNamedEntity(*scene, "PartialRecoveryEntity");
        Check(partial_entity != ECS::kInvalidEntity && !scene->IsEntityPendingDelete(partial_entity),
              "failed child recovery preserves its newly created target");
        Check(!manager.Undo()._success, "repeated history recovery still fails while child is blocked");
        Check(scene->IsValidEntity(partial_entity) && !scene->IsEntityPendingDelete(partial_entity),
              "failed history retry also preserves created target without queueing deletion");
        Check(first._undo_calls == 2 && second._undo_calls == 1, "failed retry skips already restored operations");
        first._fail = false;
        Check(manager.Undo()._success && !first._applied, "pending recovery succeeds on final retry");
        Check(first._undo_calls == 3 && second._undo_calls == 1, "successful retry also skips already restored operations");
        Check(scene->IsValidEntity(partial_entity) && scene->IsEntityPendingDelete(partial_entity),
              "successful history recovery uses ordinary deferred entity deletion");
        scene->PrepareForRender();
        Check(!scene->IsValidEntity(partial_entity), "recovered creation is deleted at the existing boundary");
        Check(!manager.CanRedo() && !manager.CanUndo(), "failed transaction never becomes redoable");

        UndoProbe replacement_probe{true};
        auto replacement_builders = BuildDefaultTransactionBuilders();
        replacement_builders.emplace("fixture.blocked", [&replacement_probe](const AutomationObject &) -> Scope<IEditorCommand>
        {
            return MakeScope<ProbeCommand>(replacement_probe);
        });
        replacement_builders.emplace("fixture.fail", [](const AutomationObject &) -> Scope<IEditorCommand> { return MakeScope<FailureCommand>(); });
        AutomationTransaction replacement_transaction;
        replacement_transaction._operations = {{"scene.create_entity", {}, {{"name", AutomationValue("ReplacedRecoveryEntity")}}},
                                                {"fixture.blocked", {}, {}}, {"fixture.fail", {}, {}}};
        const auto replacement_failure = manager.ExecuteCommand(
            MakeScope<TransactionCommand>(std::move(replacement_transaction), std::move(replacement_builders)));
        Require(!replacement_failure._success && manager.CanUndo(), "replacement fixture did not retain failed history");
        const auto old_entity = FindNamedEntity(*scene, "ReplacedRecoveryEntity");
        const auto reused_guid = scene->GetEntityGuid(old_entity);
        scene->RemoveObject(old_entity);
        scene->PrepareForRender();
        const auto replacement = scene->AddObject("ReplacementMustSurvive", reused_guid);
        Require(replacement != ECS::kInvalidEntity && replacement != old_entity, "replacement fixture needs a distinct entity generation");
        replacement_probe._fail = false;
        const auto replacement_retry = manager.Undo();
        Check(!replacement_retry._success && !replacement_retry._details.at("state_restored").AsBool(),
              "recovery rejects a same-GUID entity with a different full runtime identity");
        Check(replacement_retry._details.at("rollback_failures").AsArray().front().AsObject().at("operation_index").AsInt() == 0,
              "replacement conflict identifies the creation operation");
        Check(!scene->IsEntityPendingDelete(replacement) && !replacement_probe._applied,
              "successful pending child recovery never schedules the replacement entity for deletion");
        const auto replacement_edit = scene->EditRevision();
        const auto replacement_revision = asset_state()._revision;
        const auto repeated_replacement_retry = manager.Undo();
        Check(!repeated_replacement_retry._success && repeated_replacement_retry._details.at("undone_operation_indices").AsArray().empty() &&
                      replacement_probe._undo_calls == 2, "replacement retry skips already recovered children");
        scene->PrepareForRender();
        Check(scene->FindEntity(reused_guid) == replacement && scene->EditRevision() == replacement_edit &&
                      asset_state()._revision == replacement_revision, "replacement survives the real deletion boundary with unchanged retry revisions");
        Check(manager.CanUndo() && !manager.CanRedo(), "replacement identity conflict remains failed recovery history without Redo");
        manager.Clear();

        UndoProbe saved_revision_probe;
        saved_revision_probe._save_during_undo = scene.get();
        auto changed_asset_builders = BuildDefaultTransactionBuilders();
        changed_asset_builders.emplace("fixture.save", [&saved_revision_probe](const AutomationObject &) -> Scope<IEditorCommand>
        {
            return MakeScope<ProbeCommand>(saved_revision_probe);
        });
        changed_asset_builders.emplace("fixture.fail", [](const AutomationObject &) -> Scope<IEditorCommand> { return MakeScope<FailureCommand>(); });
        AutomationTransaction changed_asset;
        changed_asset._operations = {{"fixture.save", {}, {}}, {"fixture.fail", {}, {}}};
        const auto changed_asset_result = manager.ExecuteCommand(MakeScope<TransactionCommand>(std::move(changed_asset), std::move(changed_asset_builders)));
        Check(!changed_asset_result._success && !changed_asset_result._details.at("state_restored").AsBool() &&
                      changed_asset_result._details.contains("revision_restore_failed"), "changed asset save state cannot be silently rewound");
        const auto revision_after_conflict = asset_state()._revision;
        const auto saved_after_conflict = asset_state()._saved_revision;
        const auto no_work_retry = manager.Undo();
        Check(!no_work_retry._success && !no_work_retry._details.at("state_restored").AsBool(),
              "empty recovery retry cannot falsely claim a changed asset was restored");
        Check(asset_state()._revision == revision_after_conflict && asset_state()._saved_revision == saved_after_conflict && !manager.CanRedo(),
              "failed empty retry preserves actual asset state and never exposes Redo");
        manager.Clear();

        std::ofstream(root / "report.json") << "{\"checks\":" << s_checks << ",\"failures\":" << s_failures << "}\n";
        cleanup();
        std::cout << "TransactionRecoverySmoke " << (s_failures == 0 ? "PASS" : "FAIL") << ": " << s_checks << " checks, " << s_failures << " failures\n";
        return s_failures == 0 ? 0 : 1;
    }
    catch (const std::exception &exception)
    {
        std::cerr << "TransactionRecoverySmoke FAIL: " << exception.what() << '\n';
        cleanup();
        return 1;
    }
}
