#include "Automation/AutomationWriteService.h"

#include "Automation/AutomationCommand.h"
#include "Automation/AutomationSceneCommands.h"
#include "Automation/AutomationTransaction.h"
#include "Automation/AutomationReadModel.h"
#include "Assets/PrefabAsset.h"
#include "Framework/Common/ResourceMgr.h"
#include "Scene/Scene.h"

#include <format>
#include <cctype>
#include <cmath>

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            using namespace SceneManagement;

            Guid ActiveSceneGuid()
            {
                const Scene *scene = SceneMgr::Get().ActiveScene();
                return scene != nullptr ? scene->AssetGuid() : Guid{};
            }
        }// namespace

        void AutomationWriteService::Register(EditorAutomationRegistry &registry)
        {
            {
                AutomationMethodDesc desc;
                desc._name = "scene.set_property";
                desc._description = "Write a component/entity property through an undoable command.";
                desc._permission = EAutomationPermission::kSafeWrite;
                AutomationParamDesc &target = desc._input_schema.AddParam(
                    "target", "Target reference: {kind, scene_guid, entity_guid, component_type}.", EAutomationValueType::kObject, true);
                target.AddField("kind", "component (default), entity, asset, object or project.", EAutomationValueType::kString);
                target.AddField("scene_guid", "Scene asset guid.", EAutomationValueType::kGuid);
                target.AddField("entity_guid", "Persistent entity guid.", EAutomationValueType::kGuid);
                target.AddField("asset_guid", "Persistent asset guid.", EAutomationValueType::kGuid);
                target.AddField("component_type", "Stable component type name.", EAutomationValueType::kString);
                target.AddField("object_type", "Stable object type name.", EAutomationValueType::kString);
                desc._input_schema.AddParam("property_path", "Stable property path (e.g. _local_transform._position).", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("value", "New JSON value, validated by the target property writer.", EAutomationValueType::kAny, true);
                desc._input_schema.AddParam("expected_scene_revision", "Optional scene edit revision for conflict detection.", EAutomationValueType::kInteger);
                registry.Register("scene.set_property", std::move(desc), HandleSetProperty);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "asset.set_property";
                desc._description = "Write a reflected asset property through an undoable command.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("asset_guid", "Persistent guid of the asset.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("property_path", "Reflected property name.", EAutomationValueType::kString, true);
                desc._input_schema.AddParam("value", "New property value.", EAutomationValueType::kObject, true);
                registry.Register("asset.set_property", std::move(desc), HandleAssetSetProperty);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.rename_entity";
                desc._description = "Rename an entity by guid (undoable).";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("new_name", "New entity name.", EAutomationValueType::kString, true);
                registry.Register("scene.rename_entity", std::move(desc), HandleRenameEntity);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.add_component";
                desc._description = "Add a component by stable type name (undoable).";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("component_type", "Stable component type name.", EAutomationValueType::kString, true);
                registry.Register("scene.add_component", std::move(desc), HandleAddComponent);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.remove_component";
                desc._description = "Remove a component by stable type name (undoable).";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("component_type", "Stable component type name.", EAutomationValueType::kString, true);
                registry.Register("scene.remove_component", std::move(desc), HandleRemoveComponent);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.create_entity";
                desc._description = "Create an empty entity in the active scene (undoable). Returns its guid.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("name", "Entity name.", EAutomationValueType::kString);
                desc._output_schema.AddParam("entity_guid", "Persistent GUID of the actual created entity.", EAutomationValueType::kGuid, true);
                desc._output_schema.AddParam("scene_guid", "Owning active scene GUID.", EAutomationValueType::kGuid, true);
                registry.Register("scene.create_entity", std::move(desc), HandleCreateEntity);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.instantiate_prefab";
                desc._description = "Instantiate an existing Prefab under the Scene root as one undoable transaction; returns actual root GUID. "
                    "Optional position/rotation/scale are world transforms and require a translation-only Scene root; omitted fields retain authored values. "
                    "Supports ordinary static or dynamic Prefabs. Does not save the Scene.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._run_mode = EAutomationRunMode::kEdit;
                desc._strict_input = true;
                desc._input_schema.AddParam("scene_guid", "Required active persistent Scene GUID.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("prefab_guid", "Required existing PrefabAssetDocument GUID.", EAutomationValueType::kGuid, true);
                auto &revision = desc._input_schema.AddParam("expected_scene_revision", "Required current Scene integer edit revision.",
                    EAutomationValueType::kInteger, true);
                revision.SetRange(0, 9007199254740991.0);
                for (const auto *name : {"position", "rotation", "scale"})
                {
                    auto &field = desc._input_schema.AddParam(name, "Optional world XYZ meters, XYZW unit quaternion, or positive XYZ scale.",
                        EAutomationValueType::kFloat, false, true);
                    field._min_items = field._max_items = StringView(name) == "rotation" ? 4u : 3u;
                    field.SetRange(StringView(name) == "scale" ? 0.001 : -1e7, StringView(name) == "scale" ? 1000.0 : 1e7);
                }
                for (const auto *name : {"entity_guid", "scene_guid", "prefab_guid"})
                    desc._output_schema.AddParam(name, "Actual persistent identity.", EAutomationValueType::kGuid, true);
                desc._output_schema.AddParam("scene_revision", "Current Scene integer edit revision.", EAutomationValueType::kInteger, true);
                registry.Register("scene.instantiate_prefab", std::move(desc), [](EditorAutomationContext &, const AutomationObject &arguments)
                {
                    auto *resources = ResourceMgr::TryGet();
                    if (!resources || !resources->Database().IsOwnerThread())
                        return AutomationResult::Fail("unsupported_mode", "Prefab creation requires the existing main asset owner thread");
                    auto *scene = SceneMgr::Get().ActiveScene();
                    const auto valid_guid = [](const Guid &guid)
                    {
                        const auto &text = guid.ToString();
                        if (text.size() != 36u)
                            return false;
                        for (size_t index = 0u; index < text.size(); ++index)
                        {
                            const bool separator = index == 8u || index == 13u || index == 18u || index == 23u;
                            if ((separator && text[index] != '-') || (!separator && !std::isxdigit(static_cast<unsigned char>(text[index]))))
                                return false;
                        }
                        return true;
                    };
                    const Guid scene_guid(ReadStringMember(arguments, "scene_guid")), prefab_guid(ReadStringMember(arguments, "prefab_guid"));
                    if (!scene || !valid_guid(scene_guid) || scene->AssetGuid() != scene_guid)
                        return AutomationResult::Fail(AutomationErrors::kSceneNotFound, "scene_guid must select the active Scene");
                    if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
                        return AutomationResult::Fail(AutomationErrors::kEditorInPlayMode, "Prefab authoring requires Edit mode");
                    const auto revision = arguments.at("expected_scene_revision").AsUInt();
                    if (revision != scene->EditRevision())
                        return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict, "Scene edit revision changed before Prefab creation");
                    const auto record = resources->Database().Find(prefab_guid);
                    if (!valid_guid(prefab_guid) || !record || record->_type != PrefabAssetDocument::StaticType())
                        return AutomationResult::Fail(AutomationErrors::kAssetReferenceMissing, "Prefab GUID metadata is missing or wrong type");
                    const auto prefab = resources->LoadSnapshot<PrefabAssetDocument>(prefab_guid);
                    if (!prefab || prefab->_entities.empty() || prefab->_entities.size() > 1024u)
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Prefab must load successfully and contain 1..1024 entities");
                    const auto source_revision = resources->GetAssetHandle<PrefabAssetDocument>(prefab_guid).GetRevision();
                    AutomationArray identities;
                    Guid root_guid;
                    for (const auto &row : prefab->_entities)
                    {
                        const auto guid = Guid::Generate();
                        identities.emplace_back(guid.ToString());
                        if (row._guid == prefab->_root)
                            root_guid = guid;
                    }
                    if (root_guid.IsEmpty())
                        return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "Prefab has no valid root identity");
                    Vector3f parent_translation = Vector3f::kZero;
                    const bool has_world_transform = arguments.contains("position") || arguments.contains("rotation") || arguments.contains("scale");
                    if (has_world_transform)
                    {
                        const auto *root = scene->GetRegister().GetComponent<ECS::TransformComponent>(scene->SceneRoot());
                        if (root)
                        {
                            const auto &local = root->_local_transform;
                            const auto &rotation = local._rotation;
                            if (local._scale != Vector3f::kOne || !std::isfinite(rotation.x) || !std::isfinite(rotation.y) ||
                                !std::isfinite(rotation.z) || !std::isfinite(rotation.w) || std::abs(rotation.x) > 1e-6f ||
                                std::abs(rotation.y) > 1e-6f || std::abs(rotation.z) > 1e-6f || std::abs(std::abs(rotation.w) - 1.0f) > 1e-6f)
                                return AutomationResult::Fail("invalid_transform", "World placement requires identity Scene-root rotation/scale");
                            parent_translation = local._position;
                            if (!std::isfinite(parent_translation.x) || !std::isfinite(parent_translation.y) || !std::isfinite(parent_translation.z))
                                return AutomationResult::Fail("invalid_transform", "Scene-root translation must be finite");
                        }
                    }
                    if (const auto it = arguments.find("rotation"); it != arguments.end())
                    {
                        const auto &values = it->second.AsArray();
                        f64 norm = 0.0;
                        for (const auto &value : values)
                            norm += value.AsFloat() * value.AsFloat();
                        if (!std::isfinite(norm) || std::abs(norm - 1.0) > 1e-4)
                            return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "rotation must be a finite XYZW unit quaternion");
                    }
                    AutomationTransaction transaction;
                    transaction._has_expected_scene_revision = true;
                    transaction._expected_scene_revision = revision;
                    AutomationTransactionOperation instantiate;
                    instantiate._operation = "scene.instantiate_prefab";
                    instantiate._arguments = {{"prefab_guid", AutomationValue(prefab_guid.ToString())},
                        {"expected_prefab_revision", AutomationValue(source_revision)}, {"requested_guids", AutomationValue(std::move(identities))}};
                    transaction._operations.emplace_back(std::move(instantiate));
                    for (const auto *name : {"position", "rotation", "scale"})
                    {
                        const auto it = arguments.find(name);
                        if (it == arguments.end())
                            continue;
                        auto value = it->second;
                        if (StringView(name) == "position")
                            value = ToAutomationValue(ToVector3f(value) - parent_translation);
                        AutomationTransactionOperation property;
                        property._operation = "scene.set_property";
                        property._arguments = {{"target", AutomationValue(AutomationObject{{"entity_guid", AutomationValue(root_guid.ToString())},
                            {"component_type", AutomationValue("Ailu.ECS.TransformComponent")}})},
                            {"property_path", AutomationValue(String("_local_transform._") + name)}, {"value", std::move(value)}};
                        transaction._operations.emplace_back(std::move(property));
                    }
                    if (SceneMgr::Get().ActiveScene() != scene || scene->EditRevision() != revision ||
                        resources->GetAssetHandle<PrefabAssetDocument>(prefab_guid).GetRevision() != source_revision)
                        return AutomationResult::Fail(AutomationErrors::kRecipeConflict, "Scene or Prefab source changed before commit");
                    const auto applied = ExecuteManaged(MakeScope<TransactionCommand>(std::move(transaction), BuildDefaultTransactionBuilders()));
                    if (!applied._success)
                        return applied;
                    return AutomationResult::Ok(AutomationValue(AutomationObject{{"entity_guid", AutomationValue(root_guid.ToString())},
                        {"scene_guid", AutomationValue(scene_guid.ToString())}, {"prefab_guid", AutomationValue(prefab_guid.ToString())},
                        {"scene_revision", AutomationValue(scene->EditRevision())}}));
                });
            }
            {
                AutomationMethodDesc desc;
                desc._name = "scene.reparent_entity";
                desc._description = "Reparent an entity under another (undoable).";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("entity_guid", "Persistent guid of the entity.", EAutomationValueType::kGuid, true);
                desc._input_schema.AddParam("new_parent_guid", "Persistent guid of the new parent; omit to detach to root.", EAutomationValueType::kGuid);
                registry.Register("scene.reparent_entity", std::move(desc), HandleReparentEntity);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "editor.undo";
                desc._description = "Undo the last automation command.";
                desc._permission = EAutomationPermission::kSafeWrite;
                registry.Register("editor.undo", std::move(desc), HandleUndo);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "editor.redo";
                desc._description = "Redo the last undone automation command.";
                desc._permission = EAutomationPermission::kSafeWrite;
                registry.Register("editor.redo", std::move(desc), HandleRedo);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "editor.preview_transaction";
                desc._description = "Validate a transaction and return an operation summary without applying it.";
                desc._permission = EAutomationPermission::kReadOnly;
                desc._input_schema.AddParam("expected_scene_revision", "Optional scene edit revision for conflict detection.", EAutomationValueType::kInteger);
                AutomationParamDesc &operations = desc._input_schema.AddParam(
                    "operations", "Array of {operation, temporary_id, arguments}.", EAutomationValueType::kObject, true, true);
                operations.AddField("operation", "Transaction operation name.", EAutomationValueType::kString, true);
                operations.AddField("temporary_id", "Identifier referenced later as $id.", EAutomationValueType::kString);
                operations.AddField("arguments", "Operation-specific arguments.", EAutomationValueType::kObject);
                registry.Register("editor.preview_transaction", std::move(desc), HandlePreviewTransaction);
            }
            {
                AutomationMethodDesc desc;
                desc._name = "editor.apply_transaction";
                desc._description = "Apply a transaction atomically as a single undo unit.";
                desc._permission = EAutomationPermission::kSafeWrite;
                desc._input_schema.AddParam("expected_scene_revision", "Optional scene edit revision for conflict detection.", EAutomationValueType::kInteger);
                AutomationParamDesc &operations = desc._input_schema.AddParam(
                    "operations", "Array of {operation, temporary_id, arguments}.", EAutomationValueType::kObject, true, true);
                operations.AddField("operation", "Transaction operation name.", EAutomationValueType::kString, true);
                operations.AddField("temporary_id", "Identifier referenced later as $id.", EAutomationValueType::kString);
                operations.AddField("arguments", "Operation-specific arguments.", EAutomationValueType::kObject);
                registry.Register("editor.apply_transaction", std::move(desc), HandleApplyTransaction);
            }
        }

        AutomationResult AutomationWriteService::HandleSetProperty(EditorAutomationContext &, const AutomationObject &arguments)
        {
            Scene *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");

            const auto target_it = arguments.find("target");
            if (target_it == arguments.end() || !target_it->second.IsObject())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "target is required");
            const AutomationTargetRef target = ParseTarget(target_it->second.AsObject());
            if (target._entity_guid.IsEmpty() || target._component_type.empty())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "target needs entity_guid and component_type");

            const auto path_it = arguments.find("property_path");
            const auto value_it = arguments.find("value");
            if (path_it == arguments.end() || value_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "property_path and value are required");

            if (const auto revision_it = arguments.find("expected_scene_revision"); revision_it != arguments.end())
            {
                if (revision_it->second.AsUInt() != scene->EditRevision())
                    return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict,
                                                  "scene edit revision changed since the request was prepared");
            }

            return ExecuteManaged(MakeScope<SetPropertyCommand>(target, path_it->second.AsString(), value_it->second));
        }

        AutomationResult AutomationWriteService::HandleAssetSetProperty(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("asset_guid");
            const auto path_it = arguments.find("property_path");
            const auto value_it = arguments.find("value");
            if (guid_it == arguments.end() || path_it == arguments.end() || value_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "asset_guid, property_path and value are required");

            AutomationTargetRef target;
            target._kind = EAutomationTargetKind::kAsset;
            target._asset_guid = Guid(guid_it->second.AsString());
            if (target._asset_guid.IsEmpty() || !target._asset_guid.IsValid())
                return AutomationResult::Fail(AutomationErrors::kInvalidGuid, "asset_guid is invalid");

            return ExecuteManaged(MakeScope<SetPropertyCommand>(target, path_it->second.AsString(), value_it->second));
        }

        AutomationResult AutomationWriteService::HandleRenameEntity(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            const auto name_it = arguments.find("new_name");
            if (guid_it == arguments.end() || name_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid and new_name are required");

            AutomationTargetRef target;
            target._kind = EAutomationTargetKind::kComponent;
            target._entity_guid = Guid(guid_it->second.AsString());
            target._component_type = "Ailu.ECS.TagComponent";
            return ExecuteManaged(MakeScope<SetPropertyCommand>(target, "_name", name_it->second));
        }

        AutomationResult AutomationWriteService::HandleAddComponent(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            const auto type_it = arguments.find("component_type");
            if (guid_it == arguments.end() || type_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid and component_type are required");

            const Guid scene_guid = SceneMgr::Get().ActiveScene() != nullptr ? SceneMgr::Get().ActiveScene()->AssetGuid() : Guid{};
            return ExecuteManaged(MakeScope<AddComponentCommand>(scene_guid, Guid(guid_it->second.AsString()), type_it->second.AsString()));
        }

        AutomationResult AutomationWriteService::HandleRemoveComponent(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            const auto type_it = arguments.find("component_type");
            if (guid_it == arguments.end() || type_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid and component_type are required");

            const Guid scene_guid = SceneMgr::Get().ActiveScene() != nullptr ? SceneMgr::Get().ActiveScene()->AssetGuid() : Guid{};
            return ExecuteManaged(MakeScope<RemoveComponentCommand>(scene_guid, Guid(guid_it->second.AsString()), type_it->second.AsString()));
        }

        AutomationResult AutomationWriteService::HandleUndo(EditorAutomationContext &, const AutomationObject &)
        {
            return CommandResultToAutomation(EditorCommandManager::Get().Undo());
        }

        AutomationResult AutomationWriteService::HandleRedo(EditorAutomationContext &, const AutomationObject &)
        {
            return CommandResultToAutomation(EditorCommandManager::Get().Redo());
        }

        AutomationResult AutomationWriteService::HandleCreateEntity(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const Guid scene_guid = ActiveSceneGuid();
            const String name = ReadStringMember(arguments, "name");
            auto result = ExecuteManaged(MakeScope<CreateEntityCommand>(scene_guid, name));
            if (result._success)
                result._data = AutomationValue(AutomationObject{{"entity_guid", result._data}, {"scene_guid", AutomationValue(scene_guid.ToString())}});
            return result;
        }

        AutomationResult AutomationWriteService::HandleReparentEntity(EditorAutomationContext &, const AutomationObject &arguments)
        {
            const auto guid_it = arguments.find("entity_guid");
            if (guid_it == arguments.end())
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, "entity_guid is required");
            const String parent_string = ReadStringMember(arguments, "new_parent_guid");
            return ExecuteManaged(MakeScope<ReparentEntityCommand>(ActiveSceneGuid(), Guid(guid_it->second.AsString()), Guid(parent_string)));
        }

        AutomationResult AutomationWriteService::HandlePreviewTransaction(EditorAutomationContext &, const AutomationObject &arguments)
        {
            AutomationTransaction transaction;
            String error;
            if (!ParseTransaction(arguments, transaction, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);

            const HashMap<String, TransactionOperationBuilder> builders = BuildDefaultTransactionBuilders();
            Scene *scene = SceneMgr::Get().ActiveScene();
            if (scene == nullptr)
                return AutomationResult::Fail(AutomationErrors::kSceneNotOpen, "no scene is open");
            if (transaction._has_expected_scene_revision && transaction._expected_scene_revision != scene->EditRevision())
                return AutomationResult::Fail(AutomationErrors::kSceneRevisionConflict,
                                              "scene edit revision changed since the request was prepared");

            AutomationArray summary;
            HashMap<String, String> declared_temp_ids;
            for (const AutomationTransactionOperation &operation : transaction._operations)
            {
                AutomationObject entry;
                entry.emplace("operation", AutomationValue(operation._operation));
                if (!operation._temporary_id.empty())
                    entry.emplace("temporary_id", AutomationValue(operation._temporary_id));
                if (!builders.contains(operation._operation))
                    return AutomationResult::Fail(AutomationErrors::kActionNotFound,
                                                  std::format("unknown transaction operation '{}'", operation._operation));
                entry.emplace("valid", AutomationValue(true));
                if (!operation._temporary_id.empty())
                    declared_temp_ids.emplace(operation._temporary_id, operation._operation);
                summary.emplace_back(AutomationValue(std::move(entry)));
            }

            AutomationObject result;
            result.emplace("scene_guid", AutomationValue(scene->AssetGuid().ToString()));
            result.emplace("scene_edit_revision", AutomationValue(scene->EditRevision()));
            result.emplace("operations", AutomationValue(std::move(summary)));
            result.emplace("apply_required", AutomationValue(true));
            return AutomationResult::Ok(AutomationValue(std::move(result)));
        }

        AutomationResult AutomationWriteService::HandleApplyTransaction(EditorAutomationContext &, const AutomationObject &arguments)
        {
            AutomationTransaction transaction;
            String error;
            if (!ParseTransaction(arguments, transaction, error))
                return AutomationResult::Fail(AutomationErrors::kInvalidArgument, error);

            return ExecuteManaged(MakeScope<TransactionCommand>(std::move(transaction), BuildDefaultTransactionBuilders()));
        }
    }// namespace Editor
}// namespace Ailu
