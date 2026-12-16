#include <algorithm>
#include "Automation/AutomationAdapter.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Matrix.hpp"
#include "Framework/Math/Quaternion.h"
#include "Framework/Math/Geometry.h"
#include "Framework/Math/Guid.h"
#include "Automation/AutomationCommand.h"
#include "Automation/AutomationJson.h"
#include "Automation/AutomationPhysicsService.h"
#include "Automation/AutomationTransaction.h"
#include "Automation/AutomationWriteService.h"
#include "Common/Undo.h"
#include "Framework/Common/Allocator.hpp"
#include "Framework/Common/Log.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/TimeMgr.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Physics/2D/Physics2DComponents.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Physics/3D/Physics3DAuthoring.h"
#include "Physics/3D/Physics3DSystem.h"
#include "Render/Mesh.h"
#include "Scene/Scene.h"
#include <array>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>

namespace Ailu::Editor
{
    // Standalone Inspector linkage; fixture mutations use the real EditorCommandManager.
    CommandManager *g_pCommandMgr = nullptr;
}// namespace Ailu::Editor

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

    AutomationObject PropertyArguments(Scene &scene, Entity entity, const char *type, const char *path, AutomationValue value)
    {
        AutomationObject target{{"kind", AutomationValue("component")},
                                {"scene_guid", AutomationValue(scene.AssetGuid().ToString())},
                                {"entity_guid", AutomationValue(scene.GetEntityGuid(entity).ToString())},
                                {"component_type", AutomationValue(type)}};
        return {{"target", AutomationValue(std::move(target))}, {"property_path", AutomationValue(path)}, {"value", std::move(value)}};
    }

    AutomationValue Operation(const char *method, AutomationObject arguments)
    { return AutomationValue(AutomationObject{{"operation", AutomationValue(method)}, {"arguments", AutomationValue(std::move(arguments))}}); }

    AutomationResult Apply(Scene &scene, EditorAutomationRegistry &registry, EditorAutomationContext &context, AutomationArray operations)
    {
        return registry.Invoke("editor.apply_transaction", context,
                               {{"expected_scene_revision", AutomationValue(scene.EditRevision())}, {"operations", AutomationValue(std::move(operations))}});
    }

    void CheckDiagnostics(const AutomationResult &result, const Guid &entity_guid)
    {
        Check(!result._success && result._error._code == AutomationErrors::kInvalidArgument, "Final-state validation did not retain its original cause");
        const auto found = result._error._details.find("diagnostics");
        Check(found != result._error._details.end() && found->second.IsArray() && !found->second.AsArray().empty(),
              "CommandResultToAutomation dropped structured physics diagnostics");
        const auto &diagnostic = found->second.AsArray().front().AsObject();
        Check(diagnostic.at("target").AsString() == entity_guid.ToString() && !diagnostic.at("code").AsString().empty() &&
                      !diagnostic.at("property_path").AsString().empty() && !diagnostic.at("suggestion").AsString().empty(),
              "Final-state diagnostic lost identity, field, code or suggestion");
    }

    void CheckRollbackFailure(const AutomationResult &result, u64 operation_index, const char *code)
    {
        const auto &details = result._error._details;
        Check(!result._success && details.contains("state_restored") && details.at("state_restored").IsBool() && !details.at("state_restored").AsBool(),
              "Incomplete restoration was not reported honestly");
        Check(details.contains("rollback_failures") && details.at("rollback_failures").IsArray(), "Missing structured rollback_failures array");
        bool found = false;
        for (const auto &value: details.at("rollback_failures").AsArray())
        {
            const auto &failure = value.AsObject();
            if (failure.at("operation_index").AsUInt() == operation_index)
            {
                Check(failure.at("operation_index").IsInt() && !failure.at("operation").AsString().empty() && !failure.at("code").AsString().empty() &&
                              !failure.at("message").AsString().empty() && failure.at("details").IsObject(),
                      "Rollback failure item is missing its operation/error/details fields");
                if (code)
                    Check(failure.at("code").AsString() == code, "Rollback failure attributed the wrong cause to an operation");
                found = true;
            }
        }
        Check(found, "Failed Undo operation index was not retained");
    }

    void CheckUndoneIndices(const AutomationResult &result, std::initializer_list<u64> expected)
    {
        const auto found = result._error._details.find("undone_operation_indices");
        Check(found != result._error._details.end() && found->second.IsArray(), "Missing current-attempt completed Undo indices");
        const auto &actual = found->second.AsArray();
        Check(actual.size() == expected.size(), "Undo completion list included skipped/failed operations or omitted completed ones");
        size_t index = 0;
        for (u64 value: expected)
        {
            Check(actual[index].IsInt() && actual[index].AsUInt() == value, "Completed Undo operation order/index is incorrect");
            ++index;
        }
    }

    void SeedRedo(Scene &scene)
    {
        auto &manager = EditorCommandManager::Get();
        manager.Clear();
        const Entity sentinel = scene.AddObject("ExistingRedo", Guid::Generate(), false);
        scene.GetRegister().AddComponent<CRigidBody>(sentinel);
        const auto arguments = PropertyArguments(scene, sentinel, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(4.0f));
        Check(ExecuteManaged(MakeScope<SetPropertyCommand>(ParseTarget(arguments.at("target").AsObject()), "_mass", AutomationValue(4.0f)))._success &&
                      manager.Undo()._success && manager.UndoCount() == 0 && manager.RedoCount() == 1,
              "Redo-history fixture setup failed");
    }

    bool SameRigid(const CRigidBody &first, const CRigidBody &second)
    {
        return first._mass == second._mass && first._motion == second._motion && first._gravity_scale == second._gravity_scale &&
               first._allow_sleeping == second._allow_sleeping && first._continuous == second._continuous && first._velocity == second._velocity &&
               first._angular_velocity == second._angular_velocity && first._force == second._force && first._torque == second._torque &&
               first._inertia == second._inertia;
    }

    bool SameCollider(const CCollider &first, const CCollider &second)
    {
        return first._type == second._type && first._center == second._center && first._param == second._param && first._is_trigger == second._is_trigger &&
               first._friction == second._friction && first._restitution == second._restitution && first._layer == second._layer && first._mask == second._mask;
    }

    void RemoveUndo(Scene &scene, EditorAutomationRegistry &registry, EditorAutomationContext &context)
    {
        auto &r = scene.GetRegister();
        auto &manager = EditorCommandManager::Get();
        for (const char *type: {"Ailu.ECS.CRigidBody", "Ailu.ECS.CCollider"})
        {
            for (bool enabled: {true, false})
            {
                manager.Clear();
                const Entity entity = scene.AddObject("RemovalSnapshot", Guid::Generate(), false);
                CRigidBody rigid;
                rigid._mass = 3.25f;
                rigid._motion = enabled ? EPhysics3DMotion::kDynamic : EPhysics3DMotion::kKinematic;
                rigid._gravity_scale = 0.35f;
                rigid._allow_sleeping = false;
                rigid._continuous = enabled;
                rigid._velocity = Vector3f(1, 2, 3);
                rigid._angular_velocity = Vector3f(-1, 0.5f, 2);
                rigid._force = Vector3f(4, -2, 1);
                rigid._torque = Vector3f(3, 0.25f, -4);
                rigid._inertia = 7.5f;
                CCollider collider;
                collider._type = EColliderType::kCapsule;
                collider._param = Vector3f(0.7f, 2.4f, 2);
                collider._center = Vector3f(0.3f, -0.2f, 0.8f);
                collider._is_trigger = !enabled;
                collider._friction = 0.83f;
                collider._restitution = 0.42f;
                collider._layer = 11;
                collider._mask = 0x51a05u;
                r.AddComponent<CRigidBody>(entity) = rigid;
                r.AddComponent<CCollider>(entity) = collider;
                const bool remove_rigid = StringView(type) == "Ailu.ECS.CRigidBody";
                if (remove_rigid)
                    r.SetComponentEnabled<CRigidBody>(entity, enabled);
                else
                    r.SetComponentEnabled<CCollider>(entity, enabled);
                const auto check_restored = [&]
                {
                    const auto *actual_rigid = r.GetComponent<CRigidBody>(entity);
                    const auto *actual_collider = r.GetComponent<CCollider>(entity);
                    Check(actual_rigid && actual_collider && SameRigid(*actual_rigid, rigid) && SameCollider(*actual_collider, collider),
                          "3D removal restored defaults or lost prior value data");
                    Check(r.IsComponentEnabled<CRigidBody>(entity) == (remove_rigid ? enabled : true) &&
                                  r.IsComponentEnabled<CCollider>(entity) == (remove_rigid ? true : enabled),
                          "3D removal lost original enabled state");
                };
                AutomationObject arguments{{"entity_guid", AutomationValue(scene.GetEntityGuid(entity).ToString())}, {"component_type", AutomationValue(type)}};
                const auto before = scene.EditRevision();
                Check(registry.Invoke("scene.remove_component", context, arguments)._success, "Nondefault/disabled removal failed");
                Check(remove_rigid ? !r.HasComponent<CRigidBody>(entity) : !r.HasComponent<CCollider>(entity), "Remove kept its target component");
                Check(scene.EditRevision() == before + 1 && manager.UndoCount() == 1, "Remove changed revision/history incorrectly");
                Check(manager.Undo()._success, "3D remove Undo failed");
                check_restored();
                Check(manager.Redo()._success && manager.Undo()._success, "3D removal Redo/Undo cycle failed");
                check_restored();
                const auto rollback_revision = scene.EditRevision();
                const auto rollback_history = manager.UndoCount(), rollback_redo = manager.RedoCount();
                AutomationArray operations{Operation("scene.remove_component", arguments)};
                operations.push_back(remove_rigid ? Operation("scene.set_property", PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_param",
                                                                                                      ToAutomationValue(Vector3f(-1, 2, 2))))
                                                  : Operation("scene.set_property",
                                                              PropertyArguments(scene, entity, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(0.0f))));
                const auto rejected = Apply(scene, registry, context, std::move(operations));
                CheckDiagnostics(rejected, scene.GetEntityGuid(entity));
                check_restored();
                Check(scene.EditRevision() == rollback_revision && manager.UndoCount() == rollback_history && manager.RedoCount() == rollback_redo,
                      "3D removal rollback did not restore revision/history");
            }
        }
        manager.Clear();
        std::cout << "PASS group=remove_nondefault_disabled_undo_redo_rollback\n";
    }

    void MalformedOldValue(Scene &scene, EditorAutomationRegistry &registry, EditorAutomationContext &context)
    {
        auto &r = scene.GetRegister();
        auto &manager = EditorCommandManager::Get();
        SeedRedo(scene);
        const Entity entity = scene.AddObject("MalformedOldMass", Guid::Generate(), false);
        r.AddComponent<CRigidBody>(entity)._mass = -1;// Historical fixture; never sent as a legal authoring write.
        const CCollider original;
        r.AddComponent<CCollider>(entity) = original;
        const auto before = scene.EditRevision();
        const auto undo_count = manager.UndoCount();
        const auto rejected = Apply(scene, registry, context,
                                    {Operation("scene.set_property", PropertyArguments(scene, entity, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(1.0f))),
                                     Operation("scene.set_property",
                                               PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_param", ToAutomationValue(Vector3f(-1, 0.5f, 0.5f))))});
        CheckDiagnostics(rejected, scene.GetEntityGuid(entity));
        Check(SameCollider(*r.GetComponent<CCollider>(entity), original), "Rollback stopped before restoring another applicable child");
        Check(r.GetComponent<CRigidBody>(entity)->_mass == 1 && scene.EditRevision() > before, "Partial rollback disguised its mutation/revision");
        CheckRollbackFailure(rejected, 0, nullptr);
        CheckUndoneIndices(rejected, {1});
        Check(manager.UndoCount() == undo_count + 1 && manager.RedoCount() == 0, "Failed Execute did not retain recovery-only history and clear old Redo");
        const auto retry_revision = scene.EditRevision();
        const auto retry = CommandResultToAutomation(manager.Undo());
        CheckRollbackFailure(retry, 0, nullptr);
        CheckUndoneIndices(retry, {});
        Check(r.GetComponent<CRigidBody>(entity)->_mass == 1 && scene.EditRevision() == retry_revision && manager.UndoCount() == undo_count + 1 &&
                      manager.RedoCount() == 0,
              "Unrecoverable strict-writer retry changed data/revision or lost recovery-only history");
        Check(!WriteComponentField(r.GetComponent<CRigidBody>(entity), "Ailu.ECS.CRigidBody", "_mass", AutomationValue(-1.0f)),
              "History restoration weakened strict public authoring validation");
        manager.Clear();// Historical invalid values require external resolution; do not expose failed transactions as Redo.
        std::cout << "PASS group=malformed_old_value_honest_partial_recovery_history\n";
    }

    struct UndoProbe
    {
        bool _fail_next = false;
        u32 _undo_calls = 0;
        u32 _execute_calls = 0;
    };

    // Fault injection is confined to this fixture; all writes/actual Undo still use the production SetPropertyCommand.
    class UndoProbeCommand final : public IEditorCommand
    {
    public:
        UndoProbeCommand(Scope<IEditorCommand> command, std::shared_ptr<UndoProbe> probe) : _command(std::move(command)), _probe(std::move(probe)) {}
        EditorCommandResult Validate(EditorCommandContext &context) override { return _command->Validate(context); }
        EditorCommandResult Execute(EditorCommandContext &context) override
        {
            ++_probe->_execute_calls;
            return _command->Execute(context);
        }
        EditorCommandResult Undo(EditorCommandContext &context) override
        {
            ++_probe->_undo_calls;
            if (_probe->_fail_next)
            {
                _probe->_fail_next = false;
                return {false, "physics_test_undo_failure", "Injected one-shot Undo rejection"};
            }
            return _command->Undo(context);
        }
        StringView Name() const override { return "test.undo_probe"; }
        bool GetPropertyChange(AutomationPropertyChangedEvent &out) const override { return _command->GetPropertyChange(out); }

    private:
        Scope<IEditorCommand> _command;
        std::shared_ptr<UndoProbe> _probe;
    };

    void AddProbe(HashMap<String, TransactionOperationBuilder> &builders, const char *operation, std::shared_ptr<UndoProbe> probe)
    {
        builders.emplace(operation,
                         [probe](const AutomationObject &arguments) -> Scope<IEditorCommand>
                         {
                             return MakeScope<UndoProbeCommand>(MakeScope<SetPropertyCommand>(ParseTarget(arguments.at("target").AsObject()),
                                                                                              arguments.at("property_path").AsString(), arguments.at("value")),
                                                                probe);
                         });
    }

    AutomationResult ExecuteProbeTransaction(Scene &scene, AutomationArray operations, HashMap<String, TransactionOperationBuilder> builders)
    {
        AutomationTransaction transaction;
        String error;
        Check(ParseTransaction({{"expected_scene_revision", AutomationValue(scene.EditRevision())}, {"operations", AutomationValue(std::move(operations))}},
                               transaction, error),
              "Probe transaction failed to parse");
        return ExecuteManaged(MakeScope<TransactionCommand>(std::move(transaction), std::move(builders)));
    }

    void RollbackAndRetry(Scene &scene)
    {
        auto &r = scene.GetRegister();
        auto &manager = EditorCommandManager::Get();
        SeedRedo(scene);
        const Entity entity = scene.AddObject("UndoProbe", Guid::Generate(), false);
        r.AddComponent<CRigidBody>(entity)._mass = 2;
        const CCollider original;
        r.AddComponent<CCollider>(entity) = original;
        auto fail = std::make_shared<UndoProbe>();
        fail->_fail_next = true;
        auto builders = BuildDefaultTransactionBuilders();
        AddProbe(builders, "test.undo_probe", fail);
        const auto before = scene.EditRevision();
        const auto rejected =
                ExecuteProbeTransaction(scene,
                                        {Operation("test.undo_probe", PropertyArguments(scene, entity, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(3.0f))),
                                         Operation("scene.set_property", PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_param",
                                                                                           ToAutomationValue(Vector3f(-1, 0.5f, 0.5f))))},
                                        std::move(builders));
        CheckDiagnostics(rejected, scene.GetEntityGuid(entity));
        CheckRollbackFailure(rejected, 0, "physics_test_undo_failure");
        CheckUndoneIndices(rejected, {1});
        Check(fail->_undo_calls == 1 && r.GetComponent<CRigidBody>(entity)->_mass == 3 && SameCollider(*r.GetComponent<CCollider>(entity), original),
              "Rollback did not attempt all reverse children or lied about a failed child's state");
        Check(scene.EditRevision() > before && manager.UndoCount() == 1 && manager.RedoCount() == 0,
              "Failed Execute did not retain recovery-only history and invalidate stale Redo");
        const auto failed_revision = scene.EditRevision();
        Check(manager.Undo()._success && fail->_undo_calls == 2 && r.GetComponent<CRigidBody>(entity)->_mass == 2 && scene.EditRevision() > failed_revision,
              "Recovery-only Undo retry did not finish restoring the failed Execute");
        Check(manager.UndoCount() == 0 && manager.RedoCount() == 0 && !manager.Redo()._success, "Recovered failed transaction was incorrectly exposed as Redo");
        auto first = std::make_shared<UndoProbe>(), middle = std::make_shared<UndoProbe>(), last = std::make_shared<UndoProbe>();
        middle->_fail_next = true;
        builders = BuildDefaultTransactionBuilders();
        AddProbe(builders, "test.undo_probe_first", first);
        AddProbe(builders, "test.undo_probe", middle);
        AddProbe(builders, "test.undo_probe_last", last);
        Check(ExecuteProbeTransaction(
                      scene,
                      {Operation("test.undo_probe_first", PropertyArguments(scene, entity, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(3.0f))),
                       Operation("test.undo_probe", PropertyArguments(scene, entity, "Ailu.ECS.CRigidBody", "_gravity_scale", AutomationValue(0.5f))),
                       Operation("test.undo_probe_last", PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_friction", AutomationValue(0.75f)))},
                      std::move(builders))
                      ._success,
              "Valid three-child probe transaction failed");
        const auto undo_revision = scene.EditRevision();
        const auto partial = CommandResultToAutomation(manager.Undo());
        CheckRollbackFailure(partial, 1, "physics_test_undo_failure");
        CheckUndoneIndices(partial, {2, 0});
        Check(first->_undo_calls == 1 && middle->_undo_calls == 1 && last->_undo_calls == 1 && r.GetComponent<CRigidBody>(entity)->_mass == 2 &&
                      r.GetComponent<CRigidBody>(entity)->_gravity_scale == 0.5f && r.GetComponent<CCollider>(entity)->_friction == original._friction,
              "Partial Undo stopped at a failed child instead of trying all reverse children");
        Check(scene.EditRevision() > undo_revision && manager.UndoCount() == 1 && manager.RedoCount() == 0,
              "Partial Undo lost its retry/history or hid completed child mutations");
        const auto partial_revision = scene.EditRevision();
        Check(manager.Undo()._success, "Partial Undo retry failed");
        Check(first->_undo_calls == 1 && middle->_undo_calls == 2 && last->_undo_calls == 1 && r.GetComponent<CRigidBody>(entity)->_mass == 2 &&
                      r.GetComponent<CRigidBody>(entity)->_gravity_scale == 1,
              "Retry repeated an already-undone child or restored the wrong values");
        Check(scene.EditRevision() > partial_revision && manager.UndoCount() == 0 && manager.RedoCount() == 1,
              "Successful retry did not advance history/revision");
        Check(manager.Redo()._success && first->_execute_calls == 2 && middle->_execute_calls == 2 && last->_execute_calls == 2,
              "Redo after partial Undo retry skipped/repeated an operation");
        Check(r.GetComponent<CRigidBody>(entity)->_mass == 3 && r.GetComponent<CRigidBody>(entity)->_gravity_scale == 0.5f &&
                      r.GetComponent<CCollider>(entity)->_friction == 0.75f && manager.UndoCount() == 1 && manager.RedoCount() == 0,
              "Redo after retry produced the wrong data/history");
        Check(manager.Undo()._success && first->_undo_calls == 2 && middle->_undo_calls == 3 && last->_undo_calls == 2,
              "New full Undo retained stale partial-completion flags");
        manager.Clear();
        std::cout << "PASS group=rollback_failure_details_partial_undo_retry_redo\n";
    }

    void SceneIdentityUndo(SceneMgr &scenes, const Ref<Scene> &original, EditorAutomationRegistry &registry, EditorAutomationContext &context)
    {
        auto &manager = EditorCommandManager::Get();
        manager.Clear();
        const Entity entity = original->AddObject("SceneIdentity", Guid::Generate(), false);
        original->GetRegister().AddComponent<CRigidBody>(entity);
        Check(registry.Invoke("scene.set_property", context, PropertyArguments(*original, entity, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(2.0f)))
                      ._success,
              "Scene identity history setup failed");
        auto replacement = MakeRef<Scene>("SameGuidDifferentInstance", false);
        replacement->SetAssetGuid(original->AssetGuid());
        const Entity replacement_entity = replacement->AddObject("SameGuidEntity", original->GetEntityGuid(entity), false);
        replacement->GetRegister().AddComponent<CRigidBody>(replacement_entity)._mass = 99;
        scenes.OpenTemporaryScene(replacement);
        const auto replacement_revision = replacement->EditRevision();
        Check(!manager.Undo()._success && replacement->GetRegister().GetComponent<CRigidBody>(replacement_entity)->_mass == 99 &&
                      replacement->EditRevision() == replacement_revision && original->GetRegister().GetComponent<CRigidBody>(entity)->_mass == 2,
              "Transaction Undo crossed Scene instance identity despite matching Scene/entity GUIDs");
        Check(manager.UndoCount() == 1 && manager.RedoCount() == 0, "Rejected cross-Scene Undo lost retry/history");
        scenes.OpenTemporaryScene(original);
        Check(manager.Undo()._success && original->GetRegister().GetComponent<CRigidBody>(entity)->_mass == 1,
              "Undo did not recover after restoring original Scene instance");
        manager.Clear();
        auto transient = MakeRef<Scene>("ExpiredUndoOwner", false);
        transient->SetAssetGuid(Guid::Generate());
        const Guid transient_entity_guid = Guid::Generate();
        const Entity transient_entity = transient->AddObject("Transient", transient_entity_guid, false);
        transient->GetRegister().AddComponent<CRigidBody>(transient_entity);
        scenes.OpenTemporaryScene(transient);
        Check(registry.Invoke("scene.set_property", context,
                              PropertyArguments(*transient, transient_entity, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(2.0f)))
                      ._success,
              "Expired Scene history setup failed");
        auto successor = MakeRef<Scene>("ExpiredOwnerSameGuids", false);
        successor->SetAssetGuid(transient->AssetGuid());
        const Entity successor_entity = successor->AddObject("Successor", transient_entity_guid, false);
        successor->GetRegister().AddComponent<CRigidBody>(successor_entity)._mass = 77;
        std::weak_ptr<Scene> expired = transient;
        scenes.OpenTemporaryScene(successor);
        transient.reset();
        Check(expired.expired(), "Undo history retained its Scene owner instead of weak lifetime");
        const auto successor_revision = successor->EditRevision();
        Check(!manager.Undo()._success && successor->GetRegister().GetComponent<CRigidBody>(successor_entity)->_mass == 77 &&
                      successor->EditRevision() == successor_revision && manager.UndoCount() == 1 && manager.RedoCount() == 0,
              "Expired Scene Undo mutated the replacement instance or discarded failure history");
        manager.Clear();
        scenes.OpenTemporaryScene(original);
        std::cout << "PASS group=scene_instance_guid_and_weak_lifetime_undo\n";
    }

    void FinalStateCases(Scene &scene, EditorAutomationRegistry &registry, EditorAutomationContext &context)
    {
        auto &r = scene.GetRegister();
        auto &manager = EditorCommandManager::Get();
        manager.Clear();
        const Entity entity = scene.AddObject("FinalShape", Guid::Generate(), false);
        r.AddComponent<CRigidBody>(entity)._mass = 2;
        r.AddComponent<CCollider>(entity);
        Physics3DBodyDesc description;
        Physics3DConfigurationDiagnostic diagnostic;
        Check(Apply(scene, registry, context,
                    {Operation("scene.set_property",
                               PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_param", ToAutomationValue(Vector3f(0.7f, 1.5f, 0)))),
                     Operation("scene.set_property", PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_type", AutomationValue("kCapsule")))})
                      ._success,
              "Box-to-Capsule transaction validated transient Box dimensions");
        Check(bool(Physics3DAuthoring::Describe(r, entity, scene.SceneRoot(), description, diagnostic)) && description._shape == EPhysics3DShape::kCapsule &&
                      description._capsule_axis == EPhysics3DAxis::kX && description._cylinder_half_height == 0.75f,
              "Final Capsule native configuration differs from authored intent");
        Check(Apply(scene, registry, context,
                    {Operation("scene.set_property",
                               PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_param", ToAutomationValue(Vector3f(0.3f, 0.4f, 0.5f)))),
                     Operation("scene.set_property", PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_type", AutomationValue("kBox")))})
                      ._success,
              "Capsule-to-Box transaction validated a transient fractional axis");
        Check(bool(Physics3DAuthoring::Describe(r, entity, scene.SceneRoot(), description, diagnostic)) && description._shape == EPhysics3DShape::kBox &&
                      description._half_extents == Vector3f(0.3f, 0.4f, 0.5f),
              "Final Box native configuration differs from authored intent");
        const CCollider box = *r.GetComponent<CCollider>(entity);
        const auto revision = scene.EditRevision();
        const auto history = manager.UndoCount();
        const auto invalid_shape =
                registry.Invoke("scene.set_property", context, PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_type", AutomationValue("kCapsule")));
        CheckDiagnostics(invalid_shape, scene.GetEntityGuid(entity));
        Check(SameCollider(*r.GetComponent<CCollider>(entity), box) && scene.EditRevision() == revision && manager.UndoCount() == history,
              "Invalid final shape leaked a partial property/history/revision change");
        const auto invalid_ccd =
                Apply(scene, registry, context,
                      {Operation("scene.set_property", PropertyArguments(scene, entity, "Ailu.ECS.CRigidBody", "_continuous", AutomationValue(true))),
                       Operation("scene.set_property", PropertyArguments(scene, entity, "Ailu.ECS.CCollider", "_is_trigger", AutomationValue(true)))});
        CheckDiagnostics(invalid_ccd, scene.GetEntityGuid(entity));
        Check(!r.GetComponent<CRigidBody>(entity)->_continuous && !r.GetComponent<CCollider>(entity)->_is_trigger && scene.EditRevision() == revision &&
                      manager.UndoCount() == history,
              "Invalid CCD/trigger transaction did not roll back");
        const auto invalid_scale = registry.Invoke(
                "scene.set_property", context,
                PropertyArguments(scene, entity, "Ailu.ECS.TransformComponent", "_local_transform._scale", ToAutomationValue(Vector3f(-1, 1, 1))));
        CheckDiagnostics(invalid_scale, scene.GetEntityGuid(entity));
        Check(r.GetComponent<TransformComponent>(entity)->GetLocalScale() == Vector3f(1) && scene.EditRevision() == revision,
              "Invalid scale did not restore Transform/revision");
        const Entity parent = scene.AddObject("InvalidParent", Guid::Generate(), false);
        const auto parent_revision = scene.EditRevision();
        const auto parent_before = r.GetComponent<CHierarchy>(entity)->_parent;
        const auto invalid_parent = registry.Invoke("scene.reparent_entity", context,
                                                    {{"entity_guid", AutomationValue(scene.GetEntityGuid(entity).ToString())},
                                                     {"new_parent_guid", AutomationValue(scene.GetEntityGuid(parent).ToString())}});
        CheckDiagnostics(invalid_parent, scene.GetEntityGuid(entity));
        Check(r.GetComponent<CHierarchy>(entity)->_parent == parent_before && scene.EditRevision() == parent_revision,
              "Invalid parent did not restore hierarchy/revision");
        const Entity child = scene.AddObject("RootChild", Guid::Generate(), true);
        r.AddComponent<CCollider>(child);
        const auto root_revision = scene.EditRevision();
        auto *root_transform = r.GetComponent<TransformComponent>(scene.SceneRoot());
        const auto root_scale = root_transform->GetLocalScale();
        // SceneRoot deliberately has no persistent GUID. Do not invent a public writable identity for this internal root fixture.
        root_transform->SetLocalScale(Vector3f(2, 1, 1));
        const auto invalid_root = AutomationPhysicsService::ValidateEntity(scene, scene.SceneRoot());
        root_transform->SetLocalScale(root_scale);
        CheckDiagnostics(invalid_root, scene.GetEntityGuid(child));
        Check(scene.EditRevision() == root_revision && AutomationPhysicsService::ValidateEntity(scene, scene.SceneRoot())._success,
              "Root/descendant validation mutated revision or failed after explicit fixture repair");
        manager.Clear();
        std::cout << "PASS group=real_final_shape_ccd_scale_parent_root\n";
    }

    Vector<Entity> ChildOrder(Scene &scene, Entity parent)
    {
        auto &r = scene.GetRegister();
        const auto *links = r.GetComponent<CHierarchy>(parent);
        Check(links != nullptr, "Hierarchy-order fixture parent is missing");
        Vector<Entity> children;
        Entity previous = kInvalidEntity;
        Entity current = links->_first_child;
        while (current != kInvalidEntity)
        {
            Check(children.size() < r.EntityView<CHierarchy>().size(), "Hierarchy child chain contains a cycle");
            const auto *child = r.GetComponent<CHierarchy>(current);
            Check(r.IsAlive(current) && child && child->_parent == parent && child->_prev_sibling == previous,
                  "Hierarchy child order contains a dead entity or inconsistent parent/previous link");
            children.push_back(current);
            previous = current;
            current = child->_next_sibling;
        }
        Check(previous == links->_last_child && children.size() == links->_children_num, "Hierarchy last-child/count does not match child order");
        return children;
    }

    struct SavedHierarchy
    {
        CHierarchy _links;
        Vector3f _position;
        Quaternion _rotation;
        Vector3f _scale;
    };

    SavedHierarchy CaptureHierarchy(Scene &scene, Entity entity)
    {
        const auto *links = scene.GetRegister().GetComponent<CHierarchy>(entity);
        const auto *transform = scene.GetRegister().GetComponent<TransformComponent>(entity);
        Check(links && transform, "Missing hierarchy/Transform snapshot fixture");
        return {*links, transform->GetLocalPosition(), transform->GetLocalRotation(), transform->GetLocalScale()};
    }

    bool SameHierarchy(Scene &scene, Entity entity, const SavedHierarchy &saved)
    {
        const auto *links = scene.GetRegister().GetComponent<CHierarchy>(entity);
        const auto *transform = scene.GetRegister().GetComponent<TransformComponent>(entity);
        if (!links || !transform)
            return false;
        const auto rotation = transform->GetLocalRotation();
        return links->_parent == saved._links._parent && links->_prev_sibling == saved._links._prev_sibling &&
               links->_next_sibling == saved._links._next_sibling && links->_first_child == saved._links._first_child &&
               links->_last_child == saved._links._last_child && links->_children_num == saved._links._children_num &&
               links->_enabled == saved._links._enabled && links->_enabled_in_hierarchy == saved._links._enabled_in_hierarchy &&
               links->_inv_matrix_attach == saved._links._inv_matrix_attach && transform->GetLocalPosition() == saved._position &&
               transform->GetLocalScale() == saved._scale && rotation.x == saved._rotation.x && rotation.y == saved._rotation.y &&
               rotation.z == saved._rotation.z && rotation.w == saved._rotation.w;
    }

    void SeedHierarchyTransform(Scene &scene, Entity entity)
    {
        auto *transform = scene.GetRegister().GetComponent<TransformComponent>(entity);
        transform->SetLocalPosition(Vector3f(1.25f, -2.5f, 3.75f));
        transform->SetLocalRotation(Quaternion::AngleAxis(37, Vector3f::kUp));
        transform->SetLocalScale(Vector3f(2, 0.75f, 1.5f));
        // Public hierarchy data has no attachment-cache setter. Use a finite affine inverse-translation sentinel in this CPU fixture only.
        auto &attachment = scene.GetRegister().GetComponent<CHierarchy>(entity)->_inv_matrix_attach;
        attachment = Matrix4x4f::Identity();
        attachment[3][0] = 0.25f;
        attachment[3][1] = -0.5f;
        attachment[3][2] = 0.75f;
    }

    void HierarchyRollback(Scene &scene, EditorAutomationRegistry &registry, EditorAutomationContext &context)
    {
        auto &r = scene.GetRegister();
        auto &manager = EditorCommandManager::Get();
        for (bool rooted: {false, true})
        {
            manager.Clear();
            const Entity left = scene.AddObject("RollbackLeftSibling", Guid::Generate(), true);
            const Entity entity = scene.AddObject("RollbackNondefaultTransform", Guid::Generate(), rooted);
            const Entity right = scene.AddObject("RollbackRightSibling", Guid::Generate(), true);
            const Entity own_child = scene.AddObject("RetainedChild", Guid::Generate(), false);
            Check(scene.Reparent(own_child, entity, false), "Child-subtree setup failed");
            SeedHierarchyTransform(scene, entity);
            r.AddComponent<CCollider>(entity)._param = Vector3f(0.25f, 0.5f, 0.75f);
            const Entity invalid_parent = scene.AddObject("UnsupportedTransformedParent", Guid::Generate(), false);
            auto *parent_transform = r.GetComponent<TransformComponent>(invalid_parent);
            parent_transform->SetLocalPosition(Vector3f(-5, 3, 7));
            parent_transform->SetLocalRotation(Quaternion::AngleAxis(25, Vector3f::kUp));
            parent_transform->SetLocalScale(Vector3f(1.4f, 0.8f, 2));
            scene.FixedUpdate(1.0f / 60.0f);// CPU Scene has no Physics3D/2D System; only normal transform/deletion boundaries are needed.
            const SavedHierarchy original = CaptureHierarchy(scene, entity);
            if (rooted)
                Check(original._links._prev_sibling == left && original._links._next_sibling == right, "Rooted sibling-slot fixture is not in the middle");
            else
                Check(original._links._parent == kInvalidEntity, "Unparented fixture was silently rooted");
            const auto root_order = ChildOrder(scene, scene.SceneRoot());
            const auto subtree_order = ChildOrder(scene, entity);
            const auto new_parent_order = ChildOrder(scene, invalid_parent);
            const auto revision = scene.EditRevision();
            const auto undo_count = manager.UndoCount(), redo_count = manager.RedoCount();
            const auto rejected = registry.Invoke("scene.reparent_entity", context,
                                                  {{"entity_guid", AutomationValue(scene.GetEntityGuid(entity).ToString())},
                                                   {"new_parent_guid", AutomationValue(scene.GetEntityGuid(invalid_parent).ToString())}});
            CheckDiagnostics(rejected, scene.GetEntityGuid(entity));
            Check(SameHierarchy(scene, entity, original), "Invalid-parent rollback lost unparented/sibling state, local transform or attachment matrix");
            Check(ChildOrder(scene, scene.SceneRoot()) == root_order && ChildOrder(scene, entity) == subtree_order &&
                          ChildOrder(scene, invalid_parent) == new_parent_order,
                  "Invalid-parent rollback reordered siblings/subtree or left a foreign parent link");
            Check(scene.EditRevision() == revision && manager.UndoCount() == undo_count && manager.RedoCount() == redo_count,
                  "Exact hierarchy rollback did not restore revision/history");
        }
        manager.Clear();
        std::cout << "PASS group=hierarchy_nondefault_unparented_sibling_slot_rollback\n";
    }

    void MissingHierarchyAnchors(Scene &scene, EditorAutomationRegistry &registry, EditorAutomationContext &context)
    {
        auto &r = scene.GetRegister();
        auto &manager = EditorCommandManager::Get();
        for (int missing = 0; missing < 3; ++missing)
        {
            manager.Clear();
            const Entity old_parent = scene.AddObject("OldParent", Guid::Generate(), false);
            const Entity left = scene.AddObject("OldPreviousSibling", Guid::Generate(), false);
            const Entity entity = scene.AddObject("MissingHierarchyAnchorTarget", Guid::Generate(), false);
            const Entity right = scene.AddObject("OldNextSibling", Guid::Generate(), false);
            Check(scene.Reparent(left, old_parent, false) && scene.Reparent(entity, old_parent, false) && scene.Reparent(right, old_parent, false),
                  "Missing-anchor sibling fixture setup failed");
            SeedHierarchyTransform(scene, entity);
            const Entity new_parent = scene.AddObject("CurrentParent", Guid::Generate(), false);
            r.GetComponent<TransformComponent>(new_parent)->SetLocalPosition(Vector3f(6, -3, 2));
            scene.FixedUpdate(1.0f / 60.0f);
            Check(registry.Invoke("scene.reparent_entity", context,
                                  {{"entity_guid", AutomationValue(scene.GetEntityGuid(entity).ToString())},
                                   {"new_parent_guid", AutomationValue(scene.GetEntityGuid(new_parent).ToString())}})
                          ._success,
                  "Ordinary non-physics reparent setup failed");
            Check(manager.UndoCount() == 1 && r.GetComponent<CHierarchy>(entity)->_parent == new_parent, "Reparent fixture history/current parent is wrong");
            const Entity anchor = missing == 0 ? old_parent : missing == 1 ? left : right;
            const Guid removed_guid = scene.GetEntityGuid(anchor);
            scene.RemoveObject(anchor);
            scene.FixedUpdate(1.0f / 60.0f);// Real Scene-owned safe point, not direct Register destruction or forged identity.
            Check(!r.IsAlive(anchor) && scene.FindEntity(removed_guid) == kInvalidEntity && r.IsAlive(entity),
                  "Anchor deletion did not retire its real Scene identity");
            scene.AddObject("DifferentIdentityReplacement", Guid::Generate(), false);
            const auto current = CaptureHierarchy(scene, entity);
            const auto current_order = ChildOrder(scene, new_parent);
            const auto root_order = ChildOrder(scene, scene.SceneRoot());
            const auto old_order = missing == 0 ? Vector<Entity>{} : ChildOrder(scene, old_parent);
            const auto revision = scene.EditRevision();
            const auto failed = CommandResultToAutomation(manager.Undo());
            CheckRollbackFailure(failed, 0, nullptr);
            CheckUndoneIndices(failed, {});
            Check(SameHierarchy(scene, entity, current) && ChildOrder(scene, new_parent) == current_order &&
                          ChildOrder(scene, scene.SceneRoot()) == root_order && (missing == 0 || ChildOrder(scene, old_parent) == old_order),
                  "Missing parent/sibling Undo changed valid structure before detecting its lost restoration anchor");
            Check(scene.EditRevision() == revision && manager.UndoCount() == 1 && manager.RedoCount() == 0,
                  "Missing restoration anchor was hidden by old revision or discarded retry/history");
            const auto retry = CommandResultToAutomation(manager.Undo());
            CheckRollbackFailure(retry, 0, nullptr);
            CheckUndoneIndices(retry, {});
            Check(SameHierarchy(scene, entity, current) && scene.EditRevision() == revision && manager.UndoCount() == 1 && manager.RedoCount() == 0,
                  "Repeated missing-anchor Undo guessed a new slot or mutated revision/history");
        }
        manager.Clear();
        std::cout << "PASS group=missing_parent_previous_next_anchor_honest_failure\n";
    }

    void EventsAnd2D(Scene &scene, EditorAutomationRegistry &registry, EditorAutomationContext &context)
    {
        auto &r = scene.GetRegister();
        auto &manager = EditorCommandManager::Get();
        manager.Clear();
        const Entity entity = scene.AddObject("PropertyEvent", Guid::Generate(), false);
        r.AddComponent<CRigidBody>(entity);
        auto events = std::make_shared<Vector<AutomationPropertyChangedEvent>>();
        auto view = manager.OnPropertyChanged().GetEventView();
        const auto handle = view.Subscribe([events](const AutomationPropertyChangedEvent &event) { events->push_back(event); });
        struct Unsubscribe
        {
            decltype(view) &_view;
            decltype(handle) _handle;
            ~Unsubscribe() { _view.Unsubscribe(_handle); }
        } unsubscribe{view, handle};
        const auto property = PropertyArguments(scene, entity, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(2.0f));
        Check(registry.Invoke("scene.set_property", context, property)._success && events->size() == 1,
              "Direct physics write lost/duplicated its property event");
        Check(events->back()._entity_guid == scene.GetEntityGuid(entity) && events->back()._property_path == "_mass" &&
                      events->back()._old_value.AsFloat() == 1 && events->back()._new_value.AsFloat() == 2,
              "Direct physics event has wrong identity/old/new values");
        Check(manager.Undo()._success && events->size() == 2 && events->back()._old_value.AsFloat() == 2 && events->back()._new_value.AsFloat() == 1,
              "Physics Undo event count/direction changed");
        Check(manager.Redo()._success && events->size() == 3, "Physics Redo event count changed");
        const auto rejected_revision = scene.EditRevision();
        const auto rejected_history = manager.UndoCount();
        const auto rejected =
                registry.Invoke("scene.set_property", context, PropertyArguments(scene, entity, "Ailu.ECS.CRigidBody", "_mass", AutomationValue(0.0f)));
        CheckDiagnostics(rejected, scene.GetEntityGuid(entity));
        Check(events->size() == 3 && r.GetComponent<CRigidBody>(entity)->_mass == 2 && scene.EditRevision() == rejected_revision &&
                      manager.UndoCount() == rejected_history,
              "Rejected direct write published a false event or changed values/revision/history");
        const Entity body2d = scene.AddObject("Unchanged2DAuthoring", Guid::Generate(), false);
        r.AddComponent<RigidBody2DComponent>(body2d);
        r.AddComponent<Collider2DComponent>(body2d)._shapes.emplace_back();
        Check(registry.Invoke("scene.set_property", context,
                              PropertyArguments(scene, body2d, "Ailu.ECS.RigidBody2DComponent", "_gravity_scale", AutomationValue(2.5f)))
                              ._success &&
                      r.GetComponent<RigidBody2DComponent>(body2d)->_gravity_scale == 2.5f && events->size() == 4,
              "Existing 2D property authoring/event regressed");
        Check(manager.Undo()._success && r.GetComponent<RigidBody2DComponent>(body2d)->_gravity_scale == 1 && events->size() == 5,
              "Existing 2D property Undo regressed");
        const auto revision = scene.EditRevision();
        const auto history = manager.UndoCount();
        const auto conflict = registry.Invoke(
                "scene.add_component", context,
                {{"entity_guid", AutomationValue(scene.GetEntityGuid(body2d).ToString())}, {"component_type", AutomationValue("Ailu.ECS.CCollider")}});
        CheckDiagnostics(conflict, scene.GetEntityGuid(body2d));
        Check(!r.HasComponent<CCollider>(body2d) && scene.EditRevision() == revision && manager.UndoCount() == history && events->size() == 5,
              "2D/3D conflict left a partial component or history/revision change");
        manager.Clear();
        std::cout << "PASS group=property_events_and_2d_compatibility\n";
    }

    void RunStaticBatch()
    {
        AssetSystem resources;
        SceneMgr scenes;
        Physics3DRuntime runtime;
        Check(bool(runtime.Initialize()), "Static batch runtime initialization failed");
        auto scene = MakeRef<Scene>("StaticBatchAuthoring", false);
        scene->SetAssetGuid(Guid::Generate());
        scenes.OpenTemporaryScene(scene);
        auto &r = scene->GetRegister();
        auto *physics = scene->EnablePhysics3D(runtime);
        RegisterDefaultComponentDescriptors();
        AutomationAdapterRegistry::Get().Initialize();
        ComponentEditorRegistry::Get().Register<CCollider>("Collider 3D");
        EditorAutomationRegistry registry;
        AutomationWriteService::Register(registry);
        AutomationPhysicsService::Register(registry);
        const auto all = AutomationPermissionSet::All();
        EditorAutomationContext context;
        context._registry = &registry;
        context._policy = &all;
        auto mesh = MakeRef<Ailu::Render::Mesh>("StaticBatchCpuBounds");
        const std::array<AABB, 1> bounds{AABB(Vector3f(-3, -1, 2), Vector3f(1, 5, 4))};
        mesh->SetBounds(bounds);
        std::array<Entity, 2> entities;
        AutomationArray guids;
        for (u32 index = 0; index < entities.size(); ++index)
        {
            entities[index] = scene->AddObject("StaticFitTarget", Guid::Generate(), false);
            r.AddComponent<StaticMeshComponent>(entities[index])._p_mesh = mesh;
            r.GetComponent<TransformComponent>(entities[index])->SetLocalScale(Vector3f(static_cast<float>(index + 1u), 1, 2));
            guids.emplace_back(AutomationValue(scene->GetEntityGuid(entities[index]).ToString()));
        }
        auto &manager = EditorCommandManager::Get();
        manager.Clear();
        const auto revision = scene->EditRevision();
        AutomationObject arguments{{"entity_guids", AutomationValue(guids)}, {"shape", AutomationValue("box")}, {"motion", AutomationValue("static")}};
        const auto preview = registry.Invoke("physics.fit_collider", context, arguments);
        Check(preview._success && preview._data.AsObject().at("valid").AsBool() &&
              preview._data.AsObject().at("proposals").AsArray().size() == entities.size(), "Positive static batch preview failed");
        Check(scene->EditRevision() == revision && manager.UndoCount() == 0 && runtime.GetWorldCount() == 0, "Static batch preview mutated state");
        arguments["scene_guid"] = AutomationValue(scene->AssetGuid().ToString());
        arguments["expected_scene_revision"] = AutomationValue(revision);
        Check(registry.Invoke("physics.apply_collider_fit", context, arguments)._success && manager.UndoCount() == 1,
              "Static batch apply was not one real transaction");
        for (Entity entity: entities)
        {
            const auto *collider = r.GetComponent<CCollider>(entity);
            Check(collider && collider->_center == Vector3f(-1, 2, 3) && collider->_param == Vector3f(2, 3, 1) &&
                  !r.HasComponent<CRigidBody>(entity), "Static batch scaled authored values or invented Rigidbody");
        }
        Check(manager.Undo()._success, "Static batch Undo failed");
        for (Entity entity: entities)
        {
            Check(!r.HasComponent<CCollider>(entity), "Static batch Undo left a partial collider");
        }
        Check(manager.Redo()._success, "Static batch Redo failed");
        for (Entity entity: entities)
        {
            Check(r.HasComponent<CCollider>(entity) && !r.HasComponent<CRigidBody>(entity), "Static batch Redo left a partial result");
        }
        Check(runtime.GetWorldCount() == 0 && physics->GetBodyCount() == 0, "Static authoring batch implicitly synchronized or allocated a World");
        manager.Clear();
        scenes.CloseTemporaryScene();
        std::cout << "PASS group=two_entity_static_box_batch_preview_apply_single_history_undo_redo\n";
    }

    void RunReviewFixes()
    {
        AssetSystem resources;
        SceneMgr scenes;
        Physics3DRuntime runtime;
        Check(bool(runtime.Initialize()), "Review physics runtime initialization failed");
        auto scene = MakeRef<Scene>("PhysicsAuthoringReviewFixes", false);
        scene->SetAssetGuid(Guid::Generate());
        scenes.OpenTemporaryScene(scene);
        auto &r = scene->GetRegister();
        const auto capacity = Physics3DWorldDesc{}._max_bodies;
        Vector<Entity> entities;
        const auto add = [&]()
        {
            const auto entity = scene->AddObject("CapacityBody", Guid::Generate(), false);
            r.AddComponent<CCollider>(entity);
            r.GetComponent<TransformComponent>(entity)->SetLocalPosition(Vector3f(static_cast<float>(entities.size()) * 2.0f, 0, 0));
            entities.push_back(entity);
            return entity;
        };
        for (u32 index = 0; index <= capacity; ++index)
        {
            add();
        }
        EditorAutomationRegistry registry;
        AutomationPhysicsService::Register(registry);
        const auto all = AutomationPermissionSet::All();
        EditorAutomationContext context;
        context._registry = &registry;
        context._policy = &all;
        const auto inspect = [&](Entity entity)
        {
            const auto result = registry.Invoke("physics.inspect", context,
                {{"entity_guids", AutomationValue(AutomationArray{AutomationValue(scene->GetEntityGuid(entity).ToString())})}});
            Check(result._success, "Review inspect invocation failed");
            return result._data.AsObject().at("bodies").AsArray().front().AsObject();
        };
        const auto unready = [&](Entity entity)
        {
            const auto body = inspect(entity);
            Check(body.at("configured").AsBool() && !body.at("body_created").AsBool() &&
                  body.at("availability").AsString() == "not_ready" && body.at("diagnostics").AsArray().empty(),
                  "Unattempted/currently changed valid configuration was mislabeled as creation failure");
        };
        unready(entities.front());
        Check(runtime.GetWorldCount() == 0, "Read-only pre-sync inspect created a World");
        auto *physics = scene->EnablePhysics3D(runtime);
        physics->Synchronize(r);
        Check(physics->GetBodyCount() == capacity, "Real default native body capacity was not reached");
        const auto missing = std::find_if(entities.begin(), entities.end(), [&](Entity entity) { return !physics->HasBody(entity); });
        Check(missing != entities.end(), "Native capacity case did not leave a failed creation");
        Entity failed = *missing;
        const auto check_failure = [&](Entity entity)
        {
            Physics3DResult native;
            Check(physics->ReadCreationFailure(r, entity, native) && native._error == EPhysics3DError::kCapacity && !native._message.empty(),
                  "Native typed capacity observation missing");
            const auto count = physics->GetBodyCount();
            const auto body = inspect(entity);
            Check(body.at("configured").AsBool() && !body.at("body_created").AsBool() && body.at("applied").IsNull() &&
                  body.at("availability").AsString() == "creation_failed", "Actual creation failure reported as unsynchronized");
            const auto &diagnostic = body.at("diagnostics").AsArray().front().AsObject();
            Check(diagnostic.at("code").AsString() == "body_creation_failed" && diagnostic.at("physics_error").AsString() == "capacity" &&
                  diagnostic.at("target").AsString() == scene->GetEntityGuid(entity).ToString() &&
                  !diagnostic.at("property_path").AsString().empty() && !diagnostic.at("suggestion").AsString().empty(),
                  "Creation failure lost typed native class/identity/field/suggestion");
            Check(physics->GetBodyCount() == count && physics->GetStepCount() == 0, "Failure inspection implicitly synchronized or stepped");
        };
        check_failure(failed);
        Physics3DResult untouched{EPhysics3DError::kBusy, "unchanged"};
        Register unrelated;
        Check(!physics->ReadCreationFailure(unrelated, failed, untouched) && untouched._message == "unchanged",
              "Creation observation accepted another Register or changed miss output");
        auto clone = physics->Clone();
        Check(!static_cast<Physics3DSystem *>(clone.get())->ReadCreationFailure(r, failed, untouched), "Clone retained a creation failure");
        r.GetComponent<CCollider>(failed)->_center.x = .25f;
        Check(!physics->ReadCreationFailure(r, failed, untouched), "Changed authored configuration exposed stale capacity error");
        unready(failed);
        physics->Synchronize(r);
        check_failure(failed);
        auto &moving = r.AddComponent<CRigidBody>(failed);
        moving._motion = EPhysics3DMotion::kDynamic;
        moving._velocity = Vector3f(1, 0, 0);
        unready(failed);
        physics->Synchronize(r);
        check_failure(failed);
        moving._velocity = Vector3f(2, 0, 0);
        Check(!physics->ReadCreationFailure(r, failed, untouched), "Changed initial velocity exposed an old pipeline failure");
        unready(failed);
        physics->Synchronize(r);
        check_failure(failed);
        r.SetComponentEnabled<CCollider>(failed, false);
        Check(!physics->ReadCreationFailure(r, failed, untouched), "Disabled component exposed a stale creation failure");
        physics->Synchronize(r);
        r.SetComponentEnabled<CCollider>(failed, true);
        unready(failed);
        physics->Synchronize(r);
        check_failure(failed);
        r.GetComponent<TransformComponent>(failed)->SetLocalScale(Vector3f(0));
        Check(!physics->ReadCreationFailure(r, failed, untouched), "Invalid current transform exposed stale creation failure");
        physics->Synchronize(r);
        r.GetComponent<TransformComponent>(failed)->SetLocalScale(Vector3f(1));
        unready(failed);
        physics->Synchronize(r);
        check_failure(failed);
        scene->RemoveObject(failed);
        Check(!physics->ReadCreationFailure(r, failed, untouched), "Pending deletion exposed a stale creation failure");
        scene->FixedUpdate(1.0f / 60.0f);
        Check(!r.IsAlive(failed) && !physics->ReadCreationFailure(r, failed, untouched), "Destroyed entity retained its creation failure");
        Entity replacement = kInvalidEntity;
        for (u32 attempt = 0; attempt < capacity * 2u; ++attempt)
        {
            const Entity candidate = scene->AddObject("ReuseCandidate", Guid::Generate(), false);
            if (EntityIndex(candidate) == EntityIndex(failed))
            {
                replacement = candidate;
                break;
            }
        }
        Check(replacement != kInvalidEntity, "Review fixture could not reach the recycled Entity slot");
        r.AddComponent<CCollider>(replacement);
        r.GetComponent<TransformComponent>(replacement)->SetLocalPosition(Vector3f(static_cast<float>(capacity) * 4.0f, 0, 0));
        entities.push_back(replacement);
        Check(EntityIndex(replacement) == EntityIndex(failed) && EntityGeneration(replacement) != EntityGeneration(failed),
              "Review fixture did not exercise actual generation reuse");
        Check(!physics->ReadCreationFailure(r, replacement, untouched), "Reused Entity index inherited another generation's failure");
        unready(replacement);
        physics->Synchronize(r);
        check_failure(replacement);
        physics->Stop(r);
        Check(!physics->ReadCreationFailure(r, replacement, untouched), "Stop retained a failed creation observation");
        unready(replacement);
        physics->Synchronize(r);
        check_failure(replacement);
        const auto released = std::find_if(entities.begin(), entities.end(), [&](Entity entity) { return r.IsAlive(entity) && physics->HasBody(entity); });
        Check(released != entities.end(), "No real capacity slot to release");
        r.SetComponentEnabled<CCollider>(*released, false);
        physics->Synchronize(r);
        Check(physics->HasBody(replacement) && !physics->ReadCreationFailure(r, replacement, untouched),
              "Successful repair retained old creation failure");
        const auto repaired = inspect(replacement);
        Check(repaired.at("availability").AsString() == "available" && repaired.at("diagnostics").AsArray().empty(),
              "Public success still reports old native failure");
        physics->Clear(r);
        Check(!physics->ReadCreationFailure(r, replacement, untouched) && runtime.GetWorldCount() == 0,
              "Clear retained creation observation or native World");
        unready(replacement);
        std::cout << "PASS group=typed_creation_capacity_current_configuration_identity_and_repair\n";

        const Entity mesh_entity = scene->AddObject("AxisBounds", Guid::Generate(), false);
        auto mesh = MakeRef<Ailu::Render::Mesh>("AxisCpuBounds");
        const std::array<AABB, 1> bounds{AABB(Vector3f(-1), Vector3f(1))};
        mesh->SetBounds(bounds);
        r.AddComponent<StaticMeshComponent>(mesh_entity)._p_mesh = mesh;
        const String prefix = "{\"entity_guids\":[\"" + scene->GetEntityGuid(mesh_entity).ToString() +
                              "\"],\"shape\":\"capsule\",\"motion\":\"static\",\"axis\":";
        AutomationValue maximum, longest;
        Check(AutomationJson::Read(prefix + "18446744073709551615}", maximum) &&
              maximum.AsObject().at("axis").AsUInt() == std::numeric_limits<u64>::max(), "Raw JSON u64-max axis was not preserved");
        Check(AutomationJson::Read(prefix + "-1}", longest), "Raw JSON signed longest axis did not parse");
        const auto revision = scene->EditRevision();
        Check(!registry.Invoke("physics.fit_collider", context, maximum.AsObject())._success, "u64-max axis wrapped into longest-axis intent");
        const auto valid = registry.Invoke("physics.fit_collider", context, longest.AsObject());
        Check(valid._success && valid._data.AsObject().at("valid").AsBool(), "Legitimate signed -1 axis was rejected");
        Check(scene->EditRevision() == revision && !r.HasComponent<CCollider>(mesh_entity) && runtime.GetWorldCount() == 0,
              "Axis rejection/preview mutated Scene or allocated native World");
        std::cout << "PASS group=axis_raw_json_u64_max_rejected_signed_longest_accepted\n";
        scenes.CloseTemporaryScene();
    }

    void Run()
    {
        AssetSystem resources;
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
        auto mesh = MakeRef<Ailu::Render::Mesh>("CpuLocalBounds");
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
        RemoveUndo(*scene, registry, context);
        MalformedOldValue(*scene, registry, context);
        RollbackAndRetry(*scene);
        FinalStateCases(*scene, registry, context);
        HierarchyRollback(*scene, registry, context);
        MissingHierarchyAnchors(*scene, registry, context);
        EventsAnd2D(*scene, registry, context);
        SceneIdentityUndo(scenes, scene, registry, context);
        EditorCommandManager::Get().Clear();
        scenes.CloseTemporaryScene();
    }
}// namespace

int main(int argc, char **argv)
{
    const bool review_only = argc == 2 && String(argv[1]) == "review-fixes";
    const bool static_batch = argc == 2 && String(argv[1]) == "static-batch";
    if (argc > 1 && !review_only && !static_batch)
    {
        std::cerr << "Usage: Physics3DAuthoringAutomationSmoke [review-fixes|static-batch]\n";
        return 2;
    }
    Allocator::Init();
    LogMgr::Init();
    TimeMgr::Init();
    TimeMgr::Get().Initialize();
    int exit_code = 0;
    try
    {
        if (static_batch)
        {
            RunStaticBatch();
        }
        else if (review_only)
        {
            RunReviewFixes();
        }
        else
        {
            Run();
        }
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
