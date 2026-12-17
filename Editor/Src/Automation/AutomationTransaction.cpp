#include "Automation/AutomationTransaction.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Guid.h"
#include "Assets/AssetEditor.h"
#include "Assets/AssetRegistry.h"
#include "Objects/Object.h"

#include "Assets/AssetDatabase.h"
#include "Framework/Common/AssetSystem.h"
#include "Automation/AutomationSceneCommands.h"
#include "Automation/AutomationPhysicsService.h"
#include "Scene/Scene.h"

#include <format>
#include <algorithm>

namespace Ailu
{
    namespace Editor
    {
        AutomationTargetRef ParseTarget(const AutomationObject &object)
        {
            AutomationTargetRef target;
            const String kind = object.contains("kind") ? object.at("kind").AsString() : String{"component"};
            if (kind == "entity")
                target._kind = EAutomationTargetKind::kEntity;
            else if (kind == "asset")
                target._kind = EAutomationTargetKind::kAsset;
            else if (kind == "object")
                target._kind = EAutomationTargetKind::kObject;
            else
                target._kind = EAutomationTargetKind::kComponent;
            target._scene_guid = Guid(object.contains("scene_guid") ? object.at("scene_guid").AsString() : String{});
            target._entity_guid = Guid(object.contains("entity_guid") ? object.at("entity_guid").AsString() : String{});
            target._asset_guid = Guid(object.contains("asset_guid") ? object.at("asset_guid").AsString() : String{});
            target._component_type = object.contains("component_type") ? object.at("component_type").AsString() : String{};
            target._object_type = object.contains("object_type") ? object.at("object_type").AsString() : String{};
            return target;
        }

        AutomationValue ResolveTransactionValue(const AutomationValue &value, const HashMap<String, AutomationValue> &temp_results)
        {
            if (value.IsString())
            {
                const String &text = value.AsString();
                if (text.size() > 1 && text[0] == '$')
                {
                    const auto it = temp_results.find(text.substr(1));
                    if (it != temp_results.end())
                        return it->second;
                }
                return value;
            }
            if (value.IsArray())
            {
                AutomationArray array;
                for (const AutomationValue &item : value.AsArray())
                    array.emplace_back(ResolveTransactionValue(item, temp_results));
                return AutomationValue(std::move(array));
            }
            if (value.IsObject())
            {
                AutomationObject object;
                for (const auto &[key, item] : value.AsObject())
                    object.emplace(key, ResolveTransactionValue(item, temp_results));
                return AutomationValue(std::move(object));
            }
            return value;
        }

        AutomationObject ResolveTransactionTempRefs(const AutomationObject &arguments, const HashMap<String, AutomationValue> &temp_results)
        {
            AutomationObject result;
            for (const auto &[key, value] : arguments)
                result.emplace(key, ResolveTransactionValue(value, temp_results));
            return result;
        }

        bool ParseSceneGuard(const AutomationObject &arguments, AutomationTransaction &out, String &error)
        {
            if (const auto guid_it = arguments.find("expected_scene_guid"); guid_it != arguments.end())
            {
                if (!guid_it->second.IsString() || !Guid(guid_it->second.AsString()).IsValid())
                {
                    error = "expected_scene_guid must be a nonempty string";
                    return false;
                }
                out._has_expected_scene_guid = true;
                out._expected_scene_guid = Guid(guid_it->second.AsString());
            }
            if (const auto revision_it = arguments.find("expected_scene_revision"); revision_it != arguments.end())
            {
                if (!revision_it->second.IsInt() || revision_it->second.AsInt() < 0)
                {
                    error = "expected_scene_revision must be a nonnegative integer";
                    return false;
                }
                out._has_expected_scene_revision = true;
                out._expected_scene_revision = revision_it->second.AsUInt();
            }
            return true;
        }

        EditorCommandResult CheckSceneGuard(const AutomationTransaction &transaction, const SceneManagement::Scene *scene)
        {
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            if (transaction._has_expected_scene_guid && !(transaction._expected_scene_guid == scene->AssetGuid()))
            {
                EditorCommandResult result{false, AutomationErrors::kSceneRevisionConflict, "active scene identity changed since the request was prepared"};
                result._details.emplace("expected_scene_guid", AutomationValue(transaction._expected_scene_guid.ToString()));
                result._details.emplace("actual_scene_guid", AutomationValue(scene->AssetGuid().ToString()));
                return result;
            }
            if (transaction._has_expected_scene_revision && transaction._expected_scene_revision != scene->EditRevision())
            {
                EditorCommandResult result{false, AutomationErrors::kSceneRevisionConflict, "scene edit revision changed since the request was prepared"};
                result._details.emplace("expected_scene_revision", AutomationValue(transaction._expected_scene_revision));
                result._details.emplace("actual_scene_revision", AutomationValue(scene->EditRevision()));
                return result;
            }
            return {true, "", ""};
        }

        bool ParseTransaction(const AutomationObject &arguments, AutomationTransaction &out, String &error)
        {
            const auto operations_it = arguments.find("operations");
            if (operations_it == arguments.end() || !operations_it->second.IsArray() || operations_it->second.AsArray().empty())
            {
                error = "operations array is required";
                return false;
            }
            if (!ParseSceneGuard(arguments, out, error))
                return false;
            for (const AutomationValue &entry : operations_it->second.AsArray())
            {
                if (!entry.IsObject())
                {
                    error = "each operation must be an object";
                    return false;
                }
                const AutomationObject &operation = entry.AsObject();
                const auto name_it = operation.find("operation");
                if (name_it == operation.end())
                {
                    error = "operation name is required";
                    return false;
                }
                AutomationTransactionOperation op;
                op._operation = name_it->second.AsString();
                if (const auto tid_it = operation.find("temporary_id"); tid_it != operation.end())
                    op._temporary_id = tid_it->second.AsString();
                if (const auto args_it = operation.find("arguments"); args_it != operation.end() && args_it->second.IsObject())
                    op._arguments = args_it->second.AsObject();
                out._operations.emplace_back(std::move(op));
            }
            return true;
        }

        // -----------------------------------------------------------------------
        // Default operation builders (operation name -> IEditorCommand factory)
        // -----------------------------------------------------------------------
        HashMap<String, TransactionOperationBuilder> BuildDefaultTransactionBuilders()
        {
            using namespace SceneManagement;
            const auto active_scene_guid = []() -> Guid
            {
                const Scene *scene = SceneMgr::Get().ActiveScene();
                return scene != nullptr ? scene->AssetGuid() : Guid{};
            };

            HashMap<String, TransactionOperationBuilder> builders;
            builders.emplace("scene.set_physics3d_collision_config", [](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                return MakeScope<SetPhysics3DCollisionConfigCommand>(args);
            });
            builders.emplace("scene.create_entity", [active_scene_guid](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                return MakeScope<CreateEntityCommand>(active_scene_guid(),
                                                      args.contains("name") ? args.at("name").AsString() : String{},
                                                      Guid(args.contains("requested_guid") ? args.at("requested_guid").AsString() : String{}),
                                                      args.contains("undo_requires_empty") && args.at("undo_requires_empty").AsBool());
            });
            builders.emplace("scene.instantiate_prefab", [active_scene_guid](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                Vector<Guid> identities;
                if (const auto it = args.find("requested_guids"); it != args.end() && it->second.IsArray())
                {
                    for (const auto &value : it->second.AsArray())
                        identities.emplace_back(value.AsString());
                }
                return MakeScope<InstantiatePrefabCommand>(active_scene_guid(),
                    Guid(args.contains("prefab_guid") ? args.at("prefab_guid").AsString() : String{}), std::move(identities),
                    args.contains("expected_prefab_revision") ? args.at("expected_prefab_revision").AsUInt() : 0u);
            });
            builders.emplace("scene.reparent_entity", [active_scene_guid](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                return MakeScope<ReparentEntityCommand>(active_scene_guid(),
                                                        Guid(args.contains("entity_guid") ? args.at("entity_guid").AsString() : String{}),
                                                        Guid(args.contains("new_parent_guid") ? args.at("new_parent_guid").AsString() : String{}));
            });
            builders.emplace("scene.add_component", [active_scene_guid](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                return MakeScope<AddComponentCommand>(active_scene_guid(),
                                                      Guid(args.contains("entity_guid") ? args.at("entity_guid").AsString() : String{}),
                                                      args.contains("component_type") ? args.at("component_type").AsString() : String{});
            });
            builders.emplace("scene.remove_component", [active_scene_guid](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                return MakeScope<RemoveComponentCommand>(active_scene_guid(),
                                                         Guid(args.contains("entity_guid") ? args.at("entity_guid").AsString() : String{}),
                                                         args.contains("component_type") ? args.at("component_type").AsString() : String{});
            });
            builders.emplace("scene.set_property", [](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                const auto target_it = args.find("target");
                const auto path_it = args.find("property_path");
                const auto value_it = args.find("value");
                if (target_it == args.end() || !target_it->second.IsObject() || path_it == args.end() || value_it == args.end())
                    return nullptr;
                return MakeScope<SetPropertyCommand>(ParseTarget(target_it->second.AsObject()),
                                                     path_it->second.AsString(),
                                                     value_it->second);
            });
            builders.emplace("scene.rename_entity", [](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                const auto guid_it = args.find("entity_guid");
                const auto name_it = args.find("new_name");
                if (guid_it == args.end() || name_it == args.end())
                    return nullptr;
                AutomationTargetRef target;
                target._kind = EAutomationTargetKind::kComponent;
                target._entity_guid = Guid(guid_it->second.AsString());
                target._component_type = "Ailu.ECS.TagComponent";
                return MakeScope<SetPropertyCommand>(target, "_name", name_it->second);
            });
            builders.emplace("asset.set_property", [](const AutomationObject &args) -> Scope<IEditorCommand>
            {
                const auto guid_it = args.find("asset_guid");
                const auto path_it = args.find("property_path");
                const auto value_it = args.find("value");
                if (guid_it == args.end() || path_it == args.end() || value_it == args.end())
                    return nullptr;
                AutomationTargetRef target;
                target._kind = EAutomationTargetKind::kAsset;
                target._asset_guid = Guid(guid_it->second.AsString());
                return MakeScope<SetPropertyCommand>(target, path_it->second.AsString(), value_it->second);
            });
            return builders;
        }

        // -----------------------------------------------------------------------
        // TransactionCommand
        // -----------------------------------------------------------------------
        TransactionCommand::TransactionCommand(AutomationTransaction transaction, HashMap<String, TransactionOperationBuilder> builders)
            : _transaction(std::move(transaction)), _builders(std::move(builders))
        {
            _has_prefab_operations = std::any_of(_transaction._operations.begin(), _transaction._operations.end(),
                [](const auto &operation) { return operation._operation == "scene.instantiate_prefab"; });
        }

        Scope<IEditorCommand> TransactionCommand::Build(const AutomationTransactionOperation &operation, const AutomationObject &resolved_arguments)
        {
            const auto it = _builders.find(operation._operation);
            return it != _builders.end() ? it->second(resolved_arguments) : nullptr;
        }

        bool TransactionCommand::IsStructural(StringView operation_name)
        {
            return operation_name == "scene.instantiate_prefab" || operation_name == "scene.create_entity" || operation_name == "scene.reparent_entity" ||
                   operation_name == "scene.add_component" || operation_name == "scene.remove_component";
        }

        EditorCommandResult TransactionCommand::CheckPrefabOwner(EditorCommandContext &context)
        {
            if (!_has_prefab_operations)
                return {true, "", ""};
            auto &scene_manager = SceneManagement::SceneMgr::Get();
            if (scene_manager.IsPlaying() || scene_manager.IsSimulating())
                return {false, AutomationErrors::kEditorInPlayMode, "Prefab transaction history requires Edit mode"};
            auto *scene = context._scene ? context._scene : scene_manager.ActiveScene();
            const auto lifetime = scene ? scene->LifetimeReference().lock() : nullptr;
            if (!scene || scene_manager.ActiveScene() != scene || !lifetime || lifetime->_scene != scene)
                return {false, AutomationErrors::kSceneNotFound, "Prefab transaction requires its live active Scene owner"};
            if (_prefab_owner_bound)
            {
                if (scene->AssetGuid() != _prefab_scene_guid || _prefab_scene_lifetime.lock() != lifetime)
                    return {false, AutomationErrors::kSceneNotFound, "Prefab transaction cannot move to another Scene lifetime or same-GUID clone"};
            }
            else
            {
                _prefab_scene_guid = scene->AssetGuid();
                _prefab_scene_lifetime = lifetime;
                _prefab_owner_bound = true;
            }
            return {true, "", ""};
        }

        static EditorCommandResult DescribeOperationFailure(EditorCommandResult result, const AutomationTransactionOperation &operation,
                                                             size_t index, StringView stage)
        {
            result._details.emplace("failed_operation_index", AutomationValue(static_cast<u64>(index)));
            result._details.emplace("operation", AutomationValue(operation._operation));
            result._details.emplace("failed_stage", AutomationValue(String(stage)));
            if (!operation._temporary_id.empty())
                result._details.emplace("temporary_id", AutomationValue(operation._temporary_id));
            if (const auto path = operation._arguments.find("property_path"); path != operation._arguments.end() && path->second.IsString())
                result._details.emplace("property_path", path->second);
            return result;
        }

        EditorCommandResult TransactionCommand::Validate(EditorCommandContext &context)
        {
            const auto owner = CheckPrefabOwner(context);
            if (!owner._success)
                return owner;
            SceneManagement::Scene *scene = context._scene != nullptr ? context._scene : SceneManagement::SceneMgr::Get().ActiveScene();
            const auto guard = CheckSceneGuard(_transaction, scene);
            if (!guard._success)
                return guard;
            for (size_t index = 0u; index < _transaction._operations.size(); ++index)
            {
                const auto &operation = _transaction._operations[index];
                if (!_builders.contains(operation._operation))
                    return DescribeOperationFailure({false, AutomationErrors::kActionNotFound,
                            std::format("unknown transaction operation '{}'", operation._operation)}, operation, index, "validate");
            }
            return {true, "", ""};
        }

        EditorCommandResult TransactionCommand::CheckScene(EditorCommandContext &context) const
        {
            const auto lifetime = _scene_lifetime.lock();
            const auto *scene = context._scene != nullptr ? context._scene : SceneManagement::SceneMgr::Get().ActiveScene();
            if (lifetime == nullptr || lifetime->_scene != _scene || scene != _scene || scene->AssetGuid() != _scene_guid)
                return {false, AutomationErrors::kSceneRevisionConflict, "the original transaction Scene instance is no longer active"};
            return {true, "", ""};
        }

        EditorCommandResult TransactionCommand::UndoPending(EditorCommandContext &context, EditorCommandResult result, bool rollback)
        {
            AutomationArray failures;
            AutomationArray completed;
            for (size_t index = _executed.size(); index > 0; --index)
            {
                const size_t operation_index = index - 1;
                if (!_pending_undo[operation_index])
                    continue;
                bool deleting_owned_prefab = false;
                if (!rollback && _has_prefab_operations)
                {
                    if (const auto *reparent = dynamic_cast<const ReparentEntityCommand *>(_executed[operation_index].get()))
                    {
                        for (size_t owned_index = 0u; owned_index < _executed.size(); ++owned_index)
                        {
                            const auto *prefab = dynamic_cast<const InstantiatePrefabCommand *>(_executed[owned_index].get());
                            if (_pending_undo[owned_index] && prefab && prefab->_root_guid == reparent->_entity_guid)
                            {
                                deleting_owned_prefab = true;
                                break;
                            }
                        }
                    }
                }
                // Full transaction ownership was checked before normal Undo. A newly created Prefab root is deleted in place by its pending creation Undo;
                // restoring its temporary old sibling position would conflict with other owned roots awaiting the same deferred deletion safe point.
                // Ordinary surviving entities and failed Execute rollback retain exact Reparent Undo semantics.
                const auto undone = deleting_owned_prefab ? EditorCommandResult{true, "", ""}
                    : !failures.empty() && _transaction._operations[operation_index]._operation == "scene.create_entity"
                        ? EditorCommandResult{false, AutomationErrors::kCommandFailed, "creation rollback waits for later child recovery"}
                        : (rollback ? _executed[operation_index]->Rollback(context) : _executed[operation_index]->Undo(context));
                if (undone._success)
                {
                    _pending_undo[operation_index] = false;
                    completed.emplace_back(static_cast<u64>(operation_index));
                }
                else
                {
                    if (result._success)
                        result = undone;
                    failures.emplace_back(AutomationObject{{"operation_index", AutomationValue(static_cast<u64>(operation_index))},
                                                           {"operation", AutomationValue(_transaction._operations[operation_index]._operation)},
                                                           {"code", AutomationValue(undone._error_code)},
                                                           {"message", AutomationValue(undone._message)},
                                                           {"details", AutomationValue(undone._details)}});
                }
            }
            result._details["state_restored"] = AutomationValue(failures.empty());
            result._details["rollback_failures"] = AutomationValue(std::move(failures));
            result._details["undone_operation_indices"] = AutomationValue(std::move(completed));
            return result;
        }

        EditorCommandResult TransactionCommand::Execute(EditorCommandContext &context)
        {
            const auto owner = CheckPrefabOwner(context);
            if (!owner._success)
                return owner;
            // Persisted Prefab tokens must fail before even a preceding group-marker creation, including on Redo.
            // Other operation semantics and the existing rollback path remain unchanged; commands still recheck at execution.
            for (size_t index = 0u; index < _transaction._operations.size(); ++index)
            {
                const auto &operation = _transaction._operations[index];
                const auto token = operation._arguments.find("expected_prefab_revision");
                if (operation._operation != "scene.instantiate_prefab" || token == operation._arguments.end() || !token->second.AsUInt())
                    continue;
                const auto guid = operation._arguments.find("prefab_guid");
                const auto *resources = AssetSystem::TryGet();
                if (!resources || guid == operation._arguments.end() ||
                    resources->GetAssetRegistry().FindHandle(Guid(guid->second.AsString())).GetRevision() != token->second.AsUInt())
                    return DescribeOperationFailure({false, AutomationErrors::kRecipeConflict,
                        std::format("Prefab source revision conflict before transaction operation {} (scene.instantiate_prefab)", index)},
                        operation, index, "prefab_preflight");
            }
            if (_scene != nullptr)
            {
                const auto identity = CheckScene(context);
                if (!identity._success)
                    return identity;
            }
            for (bool pending : _pending_undo)
            {
                if (pending)
                    return {false, AutomationErrors::kCommandFailed, "transaction still has pending undo operations",
                            {{"state_restored", AutomationValue(false)}}};
            }
            SceneManagement::Scene *scene = context._scene != nullptr ? context._scene : SceneManagement::SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            _scene = scene;
            _scene_lifetime = scene->LifetimeReference();
            _scene_guid = scene->AssetGuid();
            const u64 start_edit = scene->EditRevision();
            auto *const start_resources = AssetSystem::TryGet();
            const auto start_asset = start_resources != nullptr ? start_resources->Database().Find(scene->AssetGuid()) : std::optional<AssetRecord>{};
            const auto start_asset_state = start_asset ? start_resources->Authoring().EditState(start_asset->_guid) : AssetEditState{};
            const auto start_handle = start_asset ? start_resources->GetHandle<Object>(start_asset->_guid) : AssetHandle<Object>{};
            const auto start_snapshot = start_handle.Resolve();
            const auto start_snapshot_revision = start_handle.GetRevision();
            const bool start_unsaved_edits = scene->HasUnsavedEdits();
            const auto rollback = [&](EditorCommandResult cause)
            {
                auto result = UndoPending(context, std::move(cause), true);
                if (result._details.at("state_restored").AsBool())
                {
                    auto *const resources = AssetSystem::TryGet();
                    const auto asset = resources != nullptr ? resources->Database().Find(scene->AssetGuid()) : std::optional<AssetRecord>{};
                    const auto handle = asset ? resources->GetHandle<Object>(asset->_guid) : AssetHandle<Object>{};
                    const bool same_asset = start_asset.has_value() == asset.has_value() && (!asset ||
                        (asset->_guid == start_asset->_guid && asset->_uri == start_asset->_uri && asset->_type == start_asset->_type &&
                         asset->_domain == start_asset->_domain && start_handle.IsValid() && handle._index == start_handle._index &&
                         handle._slot_generation == start_handle._slot_generation && handle.GetRevision() == start_snapshot_revision &&
                         handle.Resolve() == start_snapshot && resources->Authoring().EditState(asset->_guid)._saved_revision == start_asset_state._saved_revision));
                    if (resources != start_resources || scene->AssetGuid() != _scene_guid || !same_asset)
                    {
                        result._details["state_restored"] = AutomationValue(false);
                        result._details["revision_restore_failed"] = AutomationValue("Scene asset identity, published version or saved revision changed during rollback");
                    }
                    else
                    {
                        if (asset)
                            resources->Authoring().RestoreRevision(asset->_guid, start_asset_state._revision);
                        scene->RestoreEditRevision(start_edit, start_unsaved_edits);
                    }
                }
                else if (scene->EditRevision() == start_edit)
                {
                    scene->MarkEdited();
                }
                return result;
            };

            _execution_succeeded = false;
            _temp_results.clear();
            _executed.clear();
            _pending_undo.clear();
            for (size_t index = 0u; index < _transaction._operations.size(); ++index)
            {
                const auto &operation = _transaction._operations[index];
                const AutomationObject resolved = ResolveTransactionTempRefs(operation._arguments, _temp_results);
                Scope<IEditorCommand> command = Build(operation, resolved);
                if (command == nullptr)
                    return rollback(DescribeOperationFailure({false, AutomationErrors::kActionNotFound,
                        std::format("unknown transaction operation '{}'", operation._operation)}, operation, index, "build"));
                EditorCommandResult result = command->Validate(context);
                if (!result._success)
                    return rollback(DescribeOperationFailure(std::move(result), operation, index, "validate"));
                result = command->Execute(context);
                if (!result._success)
                    return rollback(DescribeOperationFailure(std::move(result), operation, index, "execute"));
                if (!operation._temporary_id.empty())
                {
                    AutomationValue temporary;
                    if (command->GetTempResult(temporary))
                        _temp_results.emplace(operation._temporary_id, std::move(temporary));
                }
                _executed.emplace_back(std::move(command));
                _pending_undo.push_back(true);
            }

            const auto validation = AutomationPhysicsService::ValidateTransaction(*scene, _transaction, _temp_results);
            if (!validation._success)
                return rollback({false, validation._error._code, validation._error._message, validation._error._details});
            if (_has_prefab_operations)
            {
                // Seal the final parent state after the transaction's normal property/reparent operations have completed.
                // These helpers only record already-created full runtime handles; they do not perform Scene mutation.
                for (const auto &command : _executed)
                {
                    if (auto *prefab = dynamic_cast<InstantiatePrefabCommand *>(command.get()))
                        prefab->SealUndoOwnership(context);
                    else if (auto *created = dynamic_cast<CreateEntityCommand *>(command.get()))
                        created->SealUndoOwnership(context);
                }
            }

            // The whole transaction counts as a single edit revision.
            if (scene->EditRevision() != start_edit)
            {
                scene->SetEditRevision(start_edit + 1u);
            }
            _execution_succeeded = true;
            return {true, "", ""};
        }

        EditorCommandResult TransactionCommand::Undo(EditorCommandContext &context)
        {
            const auto owner = CheckPrefabOwner(context);
            if (!owner._success)
                return owner;
            if (_has_prefab_operations)
            {
                Vector<ECS::Entity> owned_entities;
                for (const auto &command : _executed)
                {
                    if (const auto *prefab = dynamic_cast<const InstantiatePrefabCommand *>(command.get()))
                        owned_entities.insert(owned_entities.end(), prefab->_created_entities.begin(), prefab->_created_entities.end());
                    else if (const auto *created = dynamic_cast<const CreateEntityCommand *>(command.get()))
                        owned_entities.push_back(created->_created_entity);
                }
                // Refuse foreign children, changed generations and ownership before any property, reparent or sibling-root Undo.
                for (const auto &command : _executed)
                {
                    EditorCommandResult ownership{true, "", ""};
                    if (const auto *prefab = dynamic_cast<const InstantiatePrefabCommand *>(command.get()))
                        ownership = prefab->ValidateUndoOwnership(context);
                    else if (const auto *created = dynamic_cast<const CreateEntityCommand *>(command.get()))
                        ownership = created->ValidateUndoOwnership(context, owned_entities);
                    if (!ownership._success)
                        return ownership;
                }
            }
            const auto identity = CheckScene(context);
            if (!identity._success)
                return identity;
            bool has_pending = false;
            for (bool pending : _pending_undo)
            {
                has_pending = has_pending || pending;
            }
            if (!_execution_succeeded && !has_pending)
            {
                return {false, AutomationErrors::kCommandFailed, "failed transaction has no recoverable operations",
                        {{"state_restored", AutomationValue(false)}}};
            }
            const u64 start_edit = _scene->EditRevision();
            auto result = UndoPending(context, {true, "", ""});
            if (result._success)
            {
                if (_scene->EditRevision() != start_edit)
                {
                    _scene->SetEditRevision(start_edit + 1u);
                }
            }
            else if (_scene->EditRevision() == start_edit && !result._details.at("undone_operation_indices").AsArray().empty())
                _scene->MarkEdited();
            return result;
        }
    }// namespace Editor
}// namespace Ailu
