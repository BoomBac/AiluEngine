#include "Objects/JsonArchive.h"
#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Assets/Documents/SceneDocuments.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Guid.h"
#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationPhysicsService.h"
#include "Automation/AutomationReadModel.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Undo.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentInspectorFields.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Physics/3D/Physics3D.h"
#include "Physics/3D/Physics3DAuthoring.h"
#include "Scene/EntitySerializer.h"
#include "Scene/PrefabSystem.h"
#include "Scene/Scene.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Ailu;
using namespace Ailu::ECS;
using namespace Ailu::Editor;
using namespace Ailu::SceneManagement;
namespace fs = std::filesystem;
namespace Ailu::Editor
{
    CommandManager *g_pCommandMgr = nullptr;
}
namespace
{
    u32 s_checks = 0;
    constexpr float kStep = 1.0f / 60;
    void Check(bool value, const char *message)
    {
        ++s_checks;
        if (!value)
        {
            throw std::runtime_error(message);
        }
    }
    void Require(const Physics3DResult &result, const char *message) { Check(bool(result), message); }
    template<typename T>
    String Json(T &value)
    {
        JsonArchive archive;
        SerializerWrapper<T>::Serialize(&value, archive);
        return archive.SaveToString();
    }
    template<typename T>
    T Read(const String &text)
    {
        JsonArchive archive;
        Check(archive.LoadFromString(text), "Fixture JSON parses");
        T value;
        SerializerWrapper<T>::Deserialize(&value, archive);
        return value;
    }
    AutomationObject Selection(Scene &scene, Entity entity)
    {
        return {{"entity_guids", AutomationValue(AutomationArray{AutomationValue(scene.GetEntityGuid(entity).ToString())})}};
    }
    bool Predicate(Scene &scene, Entity entity, const char *field, AutomationValue expected, float tolerance = -1)
    {
        AutomationObject arguments{{"kind", AutomationValue("character_state")},
                                   {"entity_guid", AutomationValue(scene.GetEntityGuid(entity).ToString())},
                                   {"field", AutomationValue(field)},
                                   {"expected", std::move(expected)}};
        if (tolerance > 0)
        {
            arguments.emplace("tolerance", AutomationValue(tolerance));
        }
        const auto result = AutomationPhysicsService::Assert(&scene, arguments);
        return result._success && result._data.AsObject().at("passed").AsBool();
    }
    void Documents()
    {
        CCharacterController3D character;
        SceneCharacterController3DComponentDocument document;
        document.CaptureFrom(character);
        auto roundtrip = Read<SceneCharacterController3DComponentDocument>(Json(document));
        CCharacterController3D restored;
        Require(roundtrip.ApplyTo(restored), "Character schema1 roundtrip");
        Check(restored._radius == character._radius && restored._gravity == 9.81f && restored._center == character._center,
              "Flat config units/defaults roundtrip");
        roundtrip._character_schema_version = 2;
        restored._radius = 0.7f;
        Check(!roundtrip.ApplyTo(restored) && restored._radius == 0.7f, "Unknown character schema rejects before target mutation");
        SceneEntityDocument entity;
        entity._has_character_controller_3d_component = true;
        entity._character_controller_3d_component.CaptureFrom(character);
        entity._has_transform_component = true;
        Check(ValidateScenePhysics3DDocument(entity), "Default whole-entity character config");
        entity._transform_component._rotation = Quaternion(0, 0, 0, std::sqrt(1.0f + 5e-5f));
        Check(!ValidateScenePhysics3DDocument(entity), "Doc rejects normalization in old1e-5..1e-4 gap exactly as runtime");
        entity._transform_component._rotation = Quaternion();
        Check(!ValidateScenePhysics3DDocument(entity, false), "Parent context rejects before any entity publication");
        entity._disabled_components.push_back("CCharacterController3D");
        Check(ValidateScenePhysics3DDocument(entity, false), "Disabled character metadata does not claim pose ownership or constrain parent");
        entity._disabled_components.clear();
        entity._has_collider_component = true;
        CCollider collider;
        entity._collider_component.CaptureFrom(collider);
        Check(!ValidateScenePhysics3DDocument(entity), "Character with enabled static Collider is a pose owner conflict");
        Check(ValidateScenePhysics3DDocument(entity, false, false), "Inherited disabled context permits legal inactive ownership metadata and parent");
        entity._disabled_components.push_back("CCollider");
        Check(ValidateScenePhysics3DDocument(entity), "Disabled ordinary Collider metadata is allowed");
        ScenePhysics3DCollisionDocument layers;
        Physics3DCollisionConfig output;
        Require(layers.ApplyTo(output), "Default32 Scene layer value");
        auto parsed = Read<ScenePhysics3DCollisionDocument>(Json(layers));
        Require(parsed.ApplyTo(output), "Strict32 named matrix roundtrip");
        layers._masks.pop_back();
        bool rejected = false;
        try
        {
            (void) Read<ScenePhysics3DCollisionDocument>(Json(layers));
        }
        catch (const std::exception &)
        {
            rejected = true;
        }
        Check(rejected, "Malformed31-entry matrix is rejected during deserialize");
        layers = ScenePhysics3DCollisionDocument{};
        layers._masks[0] &= ~2u;
        Check(!layers.ApplyTo(output), "Asymmetric saved matrix is not silently symmetrized");
        layers = ScenePhysics3DCollisionDocument{};
        layers._names[1] = layers._names[0];
        Check(!layers.ApplyTo(output), "Duplicate saved layer names rejected");
        layers = ScenePhysics3DCollisionDocument{};
        layers._schema_version = 2;
        Check(!layers.ApplyTo(output), "Unknown layer schema rejected");
        auto legacy = Read<SceneAssetDocument>(R"({"_header":{},"_scene_format_version":4,"_entities":[]})");
        Require(legacy._physics3d_collision.ApplyTo(output), "Old Scene missing new optional config keeps defaults");
        Check(output._masks[0] == ~0u && output._names[31] == "Layer31", "Old Scene defaults preserve all32 layers");
        std::cout << "PASS strict_documents_parent_and_ownership\n";
    }
    void RuntimeAndAuthoring(Physics3DRuntime &runtime, const Ref<Scene> &scene)
    {
        auto &r = scene->GetRegister();
        const auto ground = scene->AddObject("Ground", Guid::Generate(), false);
        r.GetComponent<TransformComponent>(ground)->SetLocalPosition({0, -0.5f, 0});
        r.AddComponent<CCollider>(ground)._param = {20, 0.5f, 20};
        const auto actor = scene->AddObject("Character", Guid::Generate(), false);
        r.AddComponent<CCharacterController3D>(actor)._layer = 1;
        auto *physics = scene->EnablePhysics3D(runtime);
        scene->SetPhysics3DSimulating(true);
        for (u32 step = 0; step < 60; ++step)
        {
            Require(physics->SetCharacterIntent(r, actor, {{2, 0, 0}, false}), "Queue one movement intent");
            scene->FixedUpdate(kStep);
        }
        Physics3DCharacterSnapshot state;
        Require(physics->ReadCharacterSnapshot(r, actor, state), "Runtime character state");
        Check(state._updates == 60 && std::abs(state._description._pose._position.x - 2) < 0.06f, "Exactly60 native updates, no duplicate integration");
        Check(Predicate(*scene, actor, "grounded", AutomationValue(true)), "Typed grounded assertion");
        const auto before = state._description._pose._position.x;
        scene->FixedUpdate(kStep);
        Require(physics->ReadCharacterSnapshot(r, actor, state), "Released movement state");
        Check(std::abs(state._description._pose._position.x - before) < 0.01f, "No input stops at next actual fixed step");
        const auto bounds = AutomationPhysicsService::Snapshot(scene.get(), {{"max_items", AutomationValue(1u)}});
        Check(bounds._success && bounds._data.AsObject().at("truncated").AsBool() &&
                      bounds._data.AsObject().at("bodies").AsArray().size() + bounds._data.AsObject().at("characters").AsArray().size() == 1,
              "One total domain budget preserves prior body ordering and reports omitted character");
        const auto position = Vector3f(10, 0.2f, 0);
        r.GetComponent<TransformComponent>(actor)->SetLocalPosition(position);
        physics->Synchronize(r);
        Check(Predicate(*scene, actor, "position", ToAutomationValue(position), 0.0001f),
              "Numeric actual native pose remains provable after explicit teleport sync");
        Check(!Predicate(*scene, actor, "grounded", AutomationValue(false)), "Contact loss after teleport cannot prove grounded absence");
        scene->FixedUpdate(kStep);
        r.GetComponent<TransformComponent>(actor)->SetLocalPosition({10, 5, 0});
        physics->Synchronize(r);
        Check(!Predicate(*scene, actor, "grounded", AutomationValue(false)), "Teleport still invalidates support proof before a real update");
        scene->FixedUpdate(kStep);
        Require(physics->ReadCharacterSnapshot(r, actor, state), "Read actual unsupported airborne character after real update");
        Check(state._contacts_available && !state._contacts_truncated && state._ground_state == EPhysics3DGroundState::kInAir &&
                      state._support_entity == kInvalidEntity,
              "World-to-System retains complete airborne proof with no support identity");
        Check(Predicate(*scene, actor, "grounded", AutomationValue(false)) && Predicate(*scene, actor, "support_entity_guid", AutomationValue(String{})),
              "Automation proves actual airborne and empty support only with complete native evidence");
        Check(!Predicate(*scene, actor, "grounded", AutomationValue(true)), "Complete airborne evidence still rejects false grounded expectation");
        r.SetComponentEnabled<CCharacterController3D>(actor, false);
        physics->Synchronize(r);
        Check(!physics->HasCharacter(actor) && physics->GetCharacterCount() == 0, "Disabled character releases native state");
        r.AddComponent<CCollider>(actor);
        Check(AutomationPhysicsService::ValidateEntity(*scene, actor)._success, "Disabled character permits ordinary body metadata");
        r.SetComponentEnabled<CCharacterController3D>(actor, true);
        Check(!AutomationPhysicsService::ValidateEntity(*scene, actor)._success, "Re-enable checks whole final owner configuration");
        r.SetComponentEnabled<CCollider>(actor, false);
        Check(AutomationPhysicsService::ValidateEntity(*scene, actor)._success, "Disabled ordinary metadata coexists with active character");
        physics->Synchronize(r);
        Check(physics->HasCharacter(actor) && !physics->HasBody(actor), "Only the character owns pose after repair");
        r.GetComponent<CCharacterController3D>(actor)->_radius = 0.4f;
        physics->Synchronize(r);
        Require(physics->ReadCharacterSnapshot(r, actor, state), "Configuration rebuild");
        Check(state._description._radius == 0.4f && state._updates == 0, "Config rebuild starts fresh native transient state");
        auto copy = physics->Clone();
        Check(static_cast<Physics3DSystem *>(copy.get())->GetCharacterCount() == 0, "System Clone carries no native character handle");
        auto prefab = PrefabSystem::CreatePrefabDocument(*scene, actor);
        Check(bool(prefab), "Prefab document captures supported character root");
        const auto clone = PrefabSystem::Instantiate(*scene, *prefab)._root;
        Check(scene->IsValidEntity(clone) && r.HasComponent<CCharacterController3D>(clone) && !r.IsComponentEnabled<CCollider>(clone) &&
                      r.GetComponent<CCharacterController3D>(clone)->_radius == 0.4f,
              "Prefab clone preserves character config and disabled ordinary metadata");
        auto parent_document = EntitySerializer::BuildEntityDocument(*scene, clone);
        Check(parent_document._has_character_controller_3d_component && ValidateScenePhysics3DDocument(parent_document),
              "Serializer captures optional character state");
        scene->SetPhysics3DSimulating(false);
        physics->Stop(r);
        Check(physics->GetCharacterCount() == 0, "Stop releases all virtuals before Scene retirement");
        std::cout << "PASS runtime_controls_rebuild_disabled_prefab_stop\n";
    }
    String PrefabOverrides(Scene &scene, Entity root)
    {
        const auto guid = scene.GetEntityGuid(root);
        for (const auto &instance: scene.MutablePrefabInstances())
        {
            if (instance._root_entity == guid)
            {
                auto copy = instance;
                return Json(copy);
            }
        }
        throw std::runtime_error("Prefab instance metadata not found");
    }
    void PrefabFinalOwnership(Scene &scene)
    {
        auto &r = scene.GetRegister();
        const auto prototype = scene.AddObject("OwnerPrototype", Guid::Generate(), false);
        r.AddComponent<CCharacterController3D>(prototype);
        r.AddComponent<CCollider>(prototype);
        r.SetComponentEnabled<CCharacterController3D>(prototype, false);
        auto prefab = PrefabSystem::CreatePrefabDocument(scene, prototype);
        Check(bool(prefab), "Legal inactive-character/active-body template creates");
        const auto target = PrefabSystem::Instantiate(scene, *prefab)._root;
        const auto edited_source = PrefabSystem::Instantiate(scene, *prefab)._root;
        Check(scene.IsValidEntity(target) && scene.IsValidEntity(edited_source), "Two normal instances share stable prefab-local identities");
        Check(PrefabSystem::RecordPropertyOverride(scene, target, CCollider::StaticTypeName(), "_enabled"), "Target retains legal enabled body override");
        r.SetComponentEnabled<CCollider>(edited_source, false);
        r.SetComponentEnabled<CCharacterController3D>(edited_source, true);
        Check(PrefabSystem::UpdatePrefabDocument(scene, edited_source, *prefab), "Updated template character-active/body-disabled is independently valid");
        auto before = EntitySerializer::BuildEntityDocument(scene, target);
        const auto before_json = Json(before);
        const auto before_overrides = PrefabOverrides(scene, target);
        const auto before_revision = scene.EditRevision();
        Check(!PrefabSystem::Refresh(scene, target, *prefab), "Refresh refuses final character/body owner conflict after applying retained instance override");
        auto after = EntitySerializer::BuildEntityDocument(scene, target);
        Check(Json(after) == before_json && PrefabOverrides(scene, target) == before_overrides && scene.EditRevision() == before_revision,
              "Rejected Refresh preserves entity values, enabled state, overrides and edit revision");
        Check(PrefabSystem::RecordPropertyOverride(scene, target, CCharacterController3D::StaticTypeName(), "_enabled"),
              "Character disabled override is explicit before enabled revert");
        const auto revert_overrides = PrefabOverrides(scene, target);
        const auto revert_revision = scene.EditRevision();
        Check(!PrefabSystem::RevertProperty(scene, target, *prefab, CCharacterController3D::StaticTypeName(), "_enabled"),
              "Enabled revert refuses conflict with retained active ordinary body");
        Check(!r.IsComponentEnabled<CCharacterController3D>(target) && r.IsComponentEnabled<CCollider>(target) &&
                      PrefabOverrides(scene, target) == revert_overrides && scene.EditRevision() == revert_revision,
              "Rejected enabled revert preserves both overrides and real component ownership");
        std::cout << "PASS prefab_refresh_and_revert_project_final_override_state\n";
    }
    void LayerTransactions(Scene &scene)
    {
        auto &r = scene.GetRegister();
        auto *physics = r.GetSystem<Physics3DSystem>();
        physics->Synchronize(r);
        RegisterDefaultComponentDescriptors();
        AutomationAdapterRegistry::Get().Initialize();
        ComponentEditorRegistry::Get().Register<CCollider>("Collider3D");
        ComponentEditorRegistry::Get().Register<CRigidBody>("RigidBody3D");
        ComponentEditorRegistry::Get().Register<CCharacterController3D>("Character Controller3D");
        EditorAutomationRegistry registry;
        AutomationWriteService::Register(registry);
        AutomationPhysicsService::Register(registry);
        const auto all = AutomationPermissionSet::All();
        EditorAutomationContext context;
        context._registry = &registry;
        context._policy = &all;
        const auto invoke = [&](StringView name, const AutomationObject &arguments) { return registry.Invoke(name, context, arguments); };
        Check(ComponentDescriptorRegistry::Get().Find("Ailu.ECS.CCharacterController3D") != nullptr, "Character component discoverable via real descriptors");
        const auto original = scene.GetPhysics3DCollisionConfig();
        AutomationArray names, masks;
        for (u32 index = 0; index < 32; ++index)
        {
            names.emplace_back(original._names[index]);
            masks.emplace_back(original._masks[index]);
        }
        names[1] = AutomationValue("Player");
        masks[0] = AutomationValue(original._masks[0] & ~2u);
        masks[1] = AutomationValue(original._masks[1] & ~1u);
        AutomationObject arguments{{"scene_guid", AutomationValue(scene.AssetGuid().ToString())},
                                   {"expected_scene_revision", AutomationValue(scene.EditRevision())},
                                   {"names", AutomationValue(names)},
                                   {"masks", AutomationValue(masks)}};
        const auto revision = scene.EditRevision();
        const auto history = EditorCommandManager::Get().UndoCount();
        const auto preview = invoke("physics.preview_layers", arguments);
        Check(preview._success && scene.EditRevision() == revision && EditorCommandManager::Get().UndoCount() == history, "Layer preview is read-only");
        Check(invoke("physics.apply_layers", arguments)._success && scene.EditRevision() == revision + 1 &&
                      EditorCommandManager::Get().UndoCount() == history + 1,
              "One real layer edit, revision and Undo command");
        arguments["expected_scene_revision"] = AutomationValue(scene.EditRevision());
        const auto noop_revision = scene.EditRevision();
        Check(invoke("physics.apply_layers", arguments)._success && scene.EditRevision() == noop_revision &&
                      EditorCommandManager::Get().UndoCount() == history + 1,
              "Identical layer apply is a no-op");
        physics->Synchronize(r);
        std::array<uint32_t, 32> applied_masks;
        Require(physics->ReadLayerCollisionMasks(applied_masks), "Safe-sync applies accepted authored matrix");
        Check((applied_masks[0] & 2u) == 0 && (applied_masks[1] & 1u) == 0, "Authored matrix reaches the actual native World once at safe sync");
        Check(EditorCommandManager::Get().Undo()._success && scene.GetPhysics3DCollisionConfig()._names == original._names,
              "Layer Undo restores named authored value");
        Check(EditorCommandManager::Get().Redo()._success && scene.GetPhysics3DCollisionConfig()._names[1] == "Player", "Layer Redo reapplies authored config");
        Check(EditorCommandManager::Get().Undo()._success, "Restore original layer authoring before rollback oracle");
        physics->Synchronize(r);
        Require(physics->SetLayerCollision(3, 4, false), "Independent runtime Lua-equivalent override");
        std::array<uint32_t, 32> runtime_masks;
        Require(physics->ReadLayerCollisionMasks(runtime_masks), "Runtime override snapshot");
        const auto failed_revision = scene.EditRevision();
        const auto failed_history = EditorCommandManager::Get().UndoCount();
        Entity actor = kInvalidEntity;
        for (const auto entity: scene.EntityView())
        {
            if (r.IsComponentEnabled<CCharacterController3D>(entity))
            {
                actor = entity;
                break;
            }
        }
        Check(actor != kInvalidEntity, "Rollback oracle has real enabled character");
        AutomationArray operations;
        operations.emplace_back(AutomationObject{{"operation", AutomationValue("scene.set_physics3d_collision_config")},
                                                 {"arguments", AutomationValue(AutomationObject{{"scene_guid", AutomationValue(scene.AssetGuid().ToString())},
                                                                                                {"names", AutomationValue(names)},
                                                                                                {"masks", AutomationValue(masks)}})}});
        operations.emplace_back(
                AutomationObject{{"operation", AutomationValue("scene.add_component")},
                                 {"arguments", AutomationValue(AutomationObject{{"entity_guid", AutomationValue(scene.GetEntityGuid(actor).ToString())},
                                                                                {"component_type", AutomationValue("Ailu.ECS.CRigidBody")}})}});
        const auto failed = invoke("editor.apply_transaction",
                                   {{"expected_scene_revision", AutomationValue(failed_revision)}, {"operations", AutomationValue(std::move(operations))}});
        Check(!failed._success && scene.EditRevision() == failed_revision && EditorCommandManager::Get().UndoCount() == failed_history &&
                      !r.HasComponent<CRigidBody>(actor) && scene.GetPhysics3DCollisionConfig()._names == original._names,
              "Failed final ownership validation restores Scene, component, authored value and history");
        physics->Synchronize(r);
        std::array<uint32_t, 32> after;
        Require(physics->ReadLayerCollisionMasks(after), "Runtime masks after failed transaction safe sync");
        Check(after == runtime_masks, "A-to-B-to-rollback-A before sync preserves independent Lua runtime override");
        Check(!physics->SetAuthoredCollisionConfig(Physics3DCollisionConfig{._names = original._names,
                                                                            ._masks =
                                                                                    []
                                                                            {
                                                                                std::array<uint32_t, 32> value{};
                                                                                value.fill(~0u);
                                                                                value[0] &= ~2u;
                                                                                return value;
                                                                            }()}),
              "Malformed asymmetric authored value rejected");
        EditorCommandManager::Get().Clear();
        std::cout << "PASS layer_preview_noop_undo_redo_atomic_failed_restore_and_runtime_override\n";
    }
}// namespace
int main(int argc, char **argv)
{
    if (argc != 2 || !fs::path(argv[1]).is_absolute() || fs::exists(argv[1]))
    {
        std::cerr << "Usage: PhysicsCharacterAutomationSmoke <fresh-absolute-output>\n";
        return 2;
    }
    fs::create_directories(argv[1]);
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int code = 0;
    try
    {
        AssetSystem resources;
        Physics3DRuntime runtime;
        Require(runtime.Initialize(), "Runtime initialize");
        SceneMgr scenes;
        auto scene = MakeRef<Scene>("CharacterAuthoring", false);
        scene->SetAssetGuid(Guid::Generate());
        scenes.OpenTemporaryScene(scene);
        Documents();
        RuntimeAndAuthoring(runtime, scene);
        PrefabFinalOwnership(*scene);
        LayerTransactions(*scene);
        scenes.CloseTemporaryScene();
        scene.reset();
        Check(runtime.GetWorldCount() == 0, "Scene close releases character World");
        std::ofstream(fs::path(argv[1]) / "report.json") << "{\"checks\":" << s_checks << ",\"failures\":0}\n";
        std::cout << "PhysicsCharacterAutomationSmoke PASS checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "PhysicsCharacterAutomationSmoke FAIL checks=" << s_checks << " message=" << error.what() << '\n';
        EditorCommandManager::Get().Clear();
        code = 1;
    }
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return code;
}
