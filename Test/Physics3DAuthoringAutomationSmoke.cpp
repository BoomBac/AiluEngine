#include "Automation/AutomationAdapter.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationPhysicsService.h"
#include "Automation/AutomationTransaction.h"
#include "Automation/AutomationWriteService.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/ResourceMgr.h"
#include "Framework/Common/TimeMgr.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    using namespace Ailu;
    using namespace Ailu::ECS;
    using namespace Ailu::Editor;
    using namespace Ailu::SceneManagement;
    u32 s_checks = 0;

    void Check(bool condition, const char *message)
    {
        ++s_checks;
        if (!condition)
            throw std::runtime_error(message);
    }

    void Run()
    {
        ResourceMgr resources;
        SceneMgr scenes;
        auto scene = MakeRef<Scene>("PhysicsAuthoringAutomation", false);
        scene->SetAssetGuid(Guid::Generate());
        scenes.OpenTemporaryScene(scene);
        auto &r = scene->GetRegister();
        RegisterDefaultComponentDescriptors();
        AutomationAdapterRegistry::Get().Initialize();
        ComponentEditorRegistry::Get().Register<CCollider>("Collider 3D");
        ComponentEditorRegistry::Get().Register<CRigidBody>("Rigid Body 3D");
        EditorAutomationRegistry registry;
        AutomationWriteService::Register(registry);
        AutomationPhysicsService::Register(registry);
        Check(registry.Find("physics.fit_collider") && registry.Find("physics.fit_collider")->_name == "physics.fit_collider",
              "Physics method introspection name missing");
        const auto all = AutomationPermissionSet::All();
        const auto read_only = AutomationPermissionSet::ReadOnly();
        EditorAutomationContext context;
        context._registry = &registry;
        context._policy = &all;
        const auto invoke = [&](StringView method, const AutomationObject &arguments) { return registry.Invoke(method, context, arguments); };
        Check(ComponentDescriptorRegistry::Get().Find("Ailu.ECS.RigidBody2DComponent") != nullptr, "Lost 2D descriptor");
        const Entity entity = scene->AddObject("OffsetMesh", Guid::Generate(), false);
        auto mesh = MakeRef<Mesh>("CpuLocalBounds");
        const std::array<AABB, 1> bounds{AABB(Vector3f(-3, -1, 2), Vector3f(1, 5, 4))};
        mesh->SetBounds(bounds);
        r.AddComponent<StaticMeshComponent>(entity)._p_mesh = mesh;
        r.GetComponent<TransformComponent>(entity)->SetLocalScale(Vector3f(2, 3, 4));
        const String guid = scene->GetEntityGuid(entity).ToString();
        AutomationObject arguments{{"entity_guids", AutomationValue(AutomationArray{AutomationValue(guid)})},
                                   {"shape", AutomationValue("box")},
                                   {"motion", AutomationValue("dynamic")}};
        const auto revision = scene->EditRevision();
        const auto undo_count = EditorCommandManager::Get().UndoCount();
        for (const char *shape: {"box", "sphere", "capsule"})
        {
            arguments["shape"] = AutomationValue(shape);
            const auto preview = invoke("physics.fit_collider", arguments);
            Check(preview._success && preview._data.AsObject().at("valid").AsBool(), "Fit preview failed");
            Check(scene->EditRevision() == revision && EditorCommandManager::Get().UndoCount() == undo_count && !r.HasComponent<CCollider>(entity),
                  "Preview mutated Scene or Undo");
        }
        arguments["shape"] = AutomationValue("box");
        arguments["scene_guid"] = AutomationValue(scene->AssetGuid().ToString());
        arguments["expected_scene_revision"] = AutomationValue(revision);
        context._policy = &read_only;
        Check(!invoke("physics.apply_collider_fit", arguments)._success, "Read-only caller could apply fit");
        context._policy = &all;
        const auto applied = invoke("physics.apply_collider_fit", arguments);
        Check(applied._success && r.HasComponent<CCollider>(entity) && r.HasComponent<CRigidBody>(entity), "Fit apply failed");
        Check(r.GetComponent<CCollider>(entity)->_center == Vector3f(-1, 2, 3), "Fit wrote scaled center");
        Check(r.GetComponent<CCollider>(entity)->_param == Vector3f(2, 3, 1), "Fit wrote scaled dimensions");
        Check(!invoke("physics.apply_collider_fit", arguments)._success, "Stale scene revision accepted");
        Check(EditorCommandManager::Get().Undo()._success && !r.HasComponent<CCollider>(entity) && !r.HasComponent<CRigidBody>(entity), "Fit Undo failed");
        Check(EditorCommandManager::Get().Redo()._success && r.HasComponent<CCollider>(entity), "Fit Redo failed");
        arguments["expected_scene_revision"] = AutomationValue(scene->EditRevision());
        const auto before_noop = scene->EditRevision();
        const auto before_noop_undo = EditorCommandManager::Get().UndoCount();
        Check(invoke("physics.apply_collider_fit", arguments)._success, "Repeat fit failed");
        Check(scene->EditRevision() == before_noop && EditorCommandManager::Get().UndoCount() == before_noop_undo, "Repeat fit changed Scene or history");
        arguments["overwrite"] = AutomationValue(true);
        Check(invoke("physics.apply_collider_fit", arguments)._success && scene->EditRevision() == before_noop, "Equal overwrite was not idempotent");
        arguments["scene_guid"] = AutomationValue(Guid::Generate().ToString());
        Check(!invoke("physics.apply_collider_fit", arguments)._success, "Wrong scene identity accepted");
        arguments["scene_guid"] = AutomationValue(scene->AssetGuid().ToString());
        arguments["padding"] = AutomationValue(std::numeric_limits<double>::quiet_NaN());
        Check(!invoke("physics.fit_collider", arguments)._success, "NaN padding accepted");
        arguments.erase("padding");
        arguments["unknown"] = AutomationValue(true);
        Check(!invoke("physics.fit_collider", arguments)._success, "Unknown field accepted");
        arguments.erase("unknown");
        arguments["entity_guids"] = AutomationValue(AutomationArray{AutomationValue(guid), AutomationValue(guid)});
        Check(!invoke("physics.fit_collider", arguments)._success, "Duplicate selectors accepted");
        const Entity missing_mesh = scene->AddObject("NoMesh", Guid::Generate(), false);
        arguments["entity_guids"] = AutomationValue(AutomationArray{AutomationValue(scene->GetEntityGuid(missing_mesh).ToString()), AutomationValue(guid)});
        arguments["expected_scene_revision"] = AutomationValue(scene->EditRevision());
        const auto invalid_revision = scene->EditRevision();
        const auto invalid = invoke("physics.fit_collider", arguments);
        Check(invalid._success && !invalid._data.AsObject().at("valid").AsBool() &&
                      invalid._data.AsObject().at("transaction").AsObject().at("operations").AsArray().empty(),
              "Invalid batch exposed a partial transaction");
        Check(!invoke("physics.apply_collider_fit", arguments)._success && scene->EditRevision() == invalid_revision &&
                      !r.HasComponent<CCollider>(missing_mesh),
              "Invalid batch left partial changes");
        const auto inspect = invoke("physics.inspect", {{"entity_guids", AutomationValue(AutomationArray{AutomationValue(guid)})}});
        Check(inspect._success && inspect._data.AsObject().at("bodies").AsArray()[0].AsObject().at("configured").AsBool() &&
                      !inspect._data.AsObject().at("bodies").AsArray()[0].AsObject().at("body_created").AsBool(),
              "Unsynchronized body availability is wrong");
        auto *rigid = r.GetComponent<CRigidBody>(entity);
        const float mass = rigid->_mass;
        Check(!WriteComponentField(rigid, "Ailu.ECS.CRigidBody", "_mass", AutomationValue("1")) && rigid->_mass == mass, "Scalar writer coerced a string");
        Check(!WriteComponentField(rigid, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(-1.0f)) && rigid->_mass == mass, "Invalid scalar changed component");
        // Required shared glue oracle: direct writes reject an invalid final state, transactions validate only after all scalar writes.
        AutomationObject target{{"kind", AutomationValue("component")},
                                {"entity_guid", AutomationValue(guid)},
                                {"component_type", AutomationValue("Ailu.ECS.CRigidBody")}};
        Check(!invoke("scene.set_property",
                      {{"target", AutomationValue(target)}, {"property_path", AutomationValue("_mass")}, {"value", AutomationValue(0.0f)}})
                              ._success &&
                      rigid->_mass == mass,
              "Shared final-state validation/rollback missing");
        AutomationArray operations;
        for (const auto &[path, value]:
             {std::pair<String, AutomationValue>{"_mass", AutomationValue(0.0f)}, std::pair<String, AutomationValue>{"_motion", AutomationValue("kStatic")}})
        {
            operations.emplace_back(AutomationValue(AutomationObject{
                    {"operation", AutomationValue("scene.set_property")},
                    {"arguments",
                     AutomationValue(AutomationObject{{"target", AutomationValue(target)}, {"property_path", AutomationValue(path)}, {"value", value}})}}));
        }
        Check(invoke("editor.apply_transaction",
                     {{"expected_scene_revision", AutomationValue(scene->EditRevision())}, {"operations", AutomationValue(operations)}})
                      ._success,
              "Transient invalid mass/motion was validated before final transaction state");
        Check(rigid->_mass == 0 && rigid->_motion == EPhysics3DMotion::kStatic, "Final transaction fields wrong");
        EditorCommandManager::Get().Clear();
        scenes.CloseTemporaryScene();
    }
}// namespace

int main()
{
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int exit_code = 0;
    try
    {
        Run();
        std::cout << "PASS Physics3DAuthoringAutomationSmoke checks=" << s_checks << '\n';
    }
    catch (const std::exception &error)
    {
        std::cerr << "FAIL Physics3DAuthoringAutomationSmoke checks=" << s_checks << " message=" << error.what() << '\n';
        EditorCommandManager::Get().Clear();
        exit_code = 1;
    }
    TimeMgr::Shutdown();
    Allocator::Shutdown();
    LogMgr::Shutdown();
    return exit_code;
}
