#include "Automation/AutomationCommand.h"

#include "Assets/AssetEditor.h"
#include "Framework/Common/AssetSystem.h"
#include "Render/Mesh.h"
#include "Scene/Components/MeshComponents.h"
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainEditSession.h"

namespace Ailu
{
    namespace Editor
    {
        // -----------------------------------------------------------------------
        // Target resolution
        // -----------------------------------------------------------------------
        ResolvedAutomationTarget ResolveTarget(EditorCommandContext &context, const AutomationTargetRef &target)
        {
            ResolvedAutomationTarget resolved;
            SceneManagement::Scene *scene = context._scene != nullptr ? context._scene : SceneManagement::SceneMgr::Get().ActiveScene();
            resolved._scene = scene;
            if (scene == nullptr)
                return resolved;

            switch (target._kind)
            {
                case EAutomationTargetKind::kEntity:
                {
                    if (target._entity_guid.IsValid())
                    {
                        const ECS::Entity entity = scene->FindEntity(target._entity_guid);
                        if (entity != ECS::kInvalidEntity)
                            resolved._entity = entity;
                    }
                    break;
                }
                case EAutomationTargetKind::kComponent:
                {
                    const ECS::Entity entity = scene->FindEntity(target._entity_guid);
                    if (entity == ECS::kInvalidEntity)
                        break;
                    resolved._entity = entity;
                    auto &reg = scene->GetRegister();
                    for (ECS::ComponentTypeId cid : reg.GetEntityComponentTypes(entity))
                    {
                        if (ComponentStableTypeName(cid) == target._component_type)
                        {
                            resolved._instance = reg.GetComponentInstance(entity, cid);
                            resolved._stable_type = target._component_type;
                            break;
                        }
                    }
                    break;
                }
                case EAutomationTargetKind::kAsset:
                {
                    resolved._asset_session = AssetSystem::Get().Authoring().BeginEdit(target._asset_guid);
                    if (resolved._asset_session)
                    {
                        const auto object = resolved._asset_session->_working;
                        resolved._instance = object.get();
                        resolved._stable_type = object ? NormalizeTypeName(object->GetType()->FullName()) : String{};
                    }
                    break;
                }
                default:
                    break;
            }
            return resolved;
        }

        // -----------------------------------------------------------------------
        // EditorCommandManager
        // -----------------------------------------------------------------------
        EditorCommandManager &EditorCommandManager::Get()
        {
            static EditorCommandManager s_instance;
            return s_instance;
        }

        void EditorCommandManager::Clear()
        {
            _undo_stack.clear();
            _redo_stack.clear();
            ClearSharedTerrainHistory();
        }

        EditorCommandContext EditorCommandManager::MakeContext() const
        {
            EditorCommandContext context;
            context._scene = SceneManagement::SceneMgr::Get().ActiveScene();
            return context;
        }

        EditorCommandResult EditorCommandManager::ExecuteCommand(Scope<IEditorCommand> command, AutomationValue *out_temp_result)
        {
            if (command == nullptr)
                return {false, AutomationErrors::kInternalError, "null command"};

            EditorCommandContext context = MakeContext();
            EditorCommandResult result = command->Validate(context);
            if (!result._success)
                return result;

            size_t evict_count = 0u;
            const u64 command_cost = command->AllowUndo() ? command->HistoryCostBytes() : 0u;
            if (command_cost > kTerrainHistoryBudgetBytes)
                return {false, "terrain_history_budget", "Command exceeds the shared Editor history budget"};
            if (command_cost != 0u)
            {
                u64 retained_bytes = 0u;
                for (const auto &retained : _undo_stack)
                    retained_bytes += retained->HistoryCostBytes();
                while (retained_bytes > kTerrainHistoryBudgetBytes - command_cost && evict_count < _undo_stack.size())
                {
                    retained_bytes -= _undo_stack[evict_count]->HistoryCostBytes();
                    ++evict_count;
                }
                if (retained_bytes > kTerrainHistoryBudgetBytes - command_cost)
                    return {false, "terrain_history_budget", "Command cannot fit within the shared Editor history budget"};
            }
            result = command->Execute(context);
            if (!result._success)
            {
                const auto restored = result._details.find("state_restored");
                if (restored != result._details.end() && !restored->second.AsBool(true))
                {
                    if (command->AllowUndo())
                        _undo_stack.push_back(std::move(command));
                    _redo_stack.clear();
                }
                return result;
            }

            // Extract while the manager still owns the command, before either Undo retention or immediate destruction.
            if (out_temp_result)
                command->GetTempResult(*out_temp_result);
            AutomationPropertyChangedEvent event;
            if (command->GetPropertyChange(event))
                _on_property_changed.Invoke(event);

            if (command->AllowUndo())
            {
                _redo_stack.clear();
                if (evict_count != 0u)
                    _undo_stack.erase(_undo_stack.begin(), _undo_stack.begin() + static_cast<std::ptrdiff_t>(evict_count));
                _undo_stack.push_back(std::move(command));
                if (evict_count != 0u)
                    result._message = std::format("{}; {} older undo command(s) were removed to fit the shared history budget",
                        result._message, evict_count);
            }
            return result;
        }

        EditorCommandResult EditorCommandManager::Undo()
        {
            if (_undo_stack.empty())
                return {false, AutomationErrors::kCommandFailed, "nothing to undo"};
            auto command = std::move(_undo_stack.back());
            _undo_stack.pop_back();

            EditorCommandContext context = MakeContext();
            EditorCommandResult result = command->Undo(context);
            if (!result._success)
            {
                _undo_stack.push_back(std::move(command));
                return result;
            }

            AutomationPropertyChangedEvent event;
            if (command->GetPropertyChange(event))
                _on_property_changed.Invoke(event);

            if (command->AllowRedo())
                _redo_stack.push_back(std::move(command));
            return result;
        }

        EditorCommandResult EditorCommandManager::Redo()
        {
            if (_redo_stack.empty())
                return {false, AutomationErrors::kCommandFailed, "nothing to redo"};
            auto command = std::move(_redo_stack.back());
            _redo_stack.pop_back();

            EditorCommandContext context = MakeContext();
            EditorCommandResult result = command->Execute(context);
            if (!result._success)
            {
                const auto restored = result._details.find("state_restored");
                if (restored != result._details.end() && !restored->second.AsBool(true))
                {
                    _undo_stack.push_back(std::move(command));
                    _redo_stack.clear();
                }
                else
                    _redo_stack.push_back(std::move(command));
                return result;
            }

            AutomationPropertyChangedEvent event;
            if (command->GetPropertyChange(event))
                _on_property_changed.Invoke(event);

            _undo_stack.push_back(std::move(command));
            return result;
        }

        // -----------------------------------------------------------------------
        // SetPropertyCommand
        // -----------------------------------------------------------------------
        SetPropertyCommand::SetPropertyCommand(AutomationTargetRef target, String property_path, AutomationValue new_value,
                                               AutomationValue old_value, bool has_old_value)
            : _target(std::move(target)),
              _property_path(std::move(property_path)),
              _new_value(std::move(new_value)),
              _old_value(std::move(old_value)),
              _has_old_value(has_old_value)
        {
        }

        EditorCommandResult SetPropertyCommand::Validate(EditorCommandContext &context)
        {
            const ResolvedAutomationTarget resolved = ResolveTarget(context, _target);
            if (resolved._scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            if (resolved._instance == nullptr)
            {
                if (_target._kind == EAutomationTargetKind::kEntity)
                    return {false, AutomationErrors::kEntityNotFound, "entity not found"};
                if (_target._kind == EAutomationTargetKind::kComponent)
                    return {false, AutomationErrors::kComponentNotFound, "component not found"};
                return {false, AutomationErrors::kTargetNotFound, "target not found"};
            }
            if (AutomationAdapterRegistry::Get().Resolve(resolved._stable_type) == nullptr)
                return {false, AutomationErrors::kInvalidType, "no adapter for target type"};
            return {true, "", ""};
        }

        EditorCommandResult SetPropertyCommand::Execute(EditorCommandContext &context)
        {
            ResolvedAutomationTarget resolved = ResolveTarget(context, _target);
            if (resolved._instance == nullptr)
                return {false, AutomationErrors::kTargetNotFound, "target not found"};
            if (resolved._scene != nullptr && !_target._scene_guid.IsValid())
                _target._scene_guid = resolved._scene->AssetGuid();

            if (_target._kind == EAutomationTargetKind::kComponent && resolved._stable_type == ECS::StaticMeshComponent::StaticTypeName() &&
                (_property_path == "_mesh_guid" || _property_path == "_material_guids"))
            {
                const auto lifetime = _mesh_scene_lifetime.lock();
                if ((_static_mesh_before && (!lifetime || lifetime->_scene != resolved._scene || resolved._entity != _mesh_entity)) ||
                    !resolved._scene || resolved._scene->AssetGuid() != _target._scene_guid ||
                    resolved._scene->IsEntityPendingDelete(resolved._entity))
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original static Mesh target is unavailable"};
                if (!_static_mesh_before)
                {
                    _static_mesh_before = *static_cast<const ECS::StaticMeshComponent *>(resolved._instance);
                    _mesh_scene_lifetime = resolved._scene->LifetimeReference();
                    _mesh_entity = resolved._entity;
                }
            }

            if (_target._kind == EAutomationTargetKind::kComponent && resolved._stable_type == ECS::CSkeletonMesh::StaticTypeName() &&
                (_property_path == "_mesh_guid" || _property_path == "_material_guids"))
            {
                const auto lifetime = _mesh_scene_lifetime.lock();
                if ((_mesh_before || _materials_before) &&
                    (!lifetime || lifetime->_scene != resolved._scene || resolved._entity != _mesh_entity))
                {
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original skeletal Mesh target was replaced"};
                }
                if (!resolved._scene || resolved._scene->AssetGuid() != _target._scene_guid ||
                    resolved._scene->IsEntityPendingDelete(resolved._entity))
                {
                    return {false, AutomationErrors::kTargetNotFound, "skeletal Mesh target is unavailable"};
                }
                if (!_mesh_before && !_materials_before)
                {
                    const auto &mesh = *static_cast<const ECS::CSkeletonMesh *>(resolved._instance);
                    if (_property_path == "_mesh_guid")
                        _mesh_before.emplace(mesh._p_mesh, mesh._mesh_guid);
                    else
                        _materials_before.emplace(mesh._p_mats, mesh._material_guids);
                    _mesh_scene_lifetime = resolved._scene->LifetimeReference();
                    _mesh_entity = resolved._entity;
                }
            }
            if (!_has_old_value)
            {
                if (const IAutomationTypeAdapter *adapter = AutomationAdapterRegistry::Get().Resolve(resolved._stable_type))
                {
                    const AutomationResult read = adapter->ReadProperty(resolved._stable_type, resolved._instance, _property_path);
                    if (read._success)
                    {
                        _old_value = read._data;
                        _has_old_value = true;
                    }
                }
            }
            _last_was_undo = false;
            return Apply(context, _new_value);
        }

        EditorCommandResult SetPropertyCommand::Undo(EditorCommandContext &context)
        {
            if (!_has_old_value)
                return {false, AutomationErrors::kCommandFailed, "no old value recorded for undo"};
            if (_static_mesh_before)
            {
                const auto resolved = ResolveTarget(context, _target);
                const auto lifetime = _mesh_scene_lifetime.lock();
                if (!resolved._scene || !lifetime || lifetime->_scene != resolved._scene ||
                    resolved._scene->AssetGuid() != _target._scene_guid || resolved._entity != _mesh_entity ||
                    !resolved._instance || resolved._stable_type != ECS::StaticMeshComponent::StaticTypeName() ||
                    resolved._scene->IsEntityPendingDelete(resolved._entity))
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original static Mesh target no longer exists"};
                auto &mesh = *static_cast<ECS::StaticMeshComponent *>(resolved._instance);
                // Restore only fields owned by the edited property, retaining unrelated motion settings.
                auto materials = _static_mesh_before->_p_mats;
                auto material_guids = _static_mesh_before->_material_guids;
                if (_property_path == "_mesh_guid")
                {
                    auto bounds = _static_mesh_before->_transformed_aabbs;
                    mesh._p_mesh = _static_mesh_before->_p_mesh;
                    mesh._mesh_guid = _static_mesh_before->_mesh_guid;
                    mesh._transformed_aabbs = std::move(bounds);
                    mesh._cached_bounds_mesh = _static_mesh_before->_cached_bounds_mesh;
                }
                mesh._p_mats = std::move(materials);
                mesh._material_guids = std::move(material_guids);
                resolved._scene->MarkEdited();
                _last_was_undo = true;
                return {true, "", ""};
            }
            if (_mesh_before || _materials_before)
            {
                const auto resolved = ResolveTarget(context, _target);
                const auto lifetime = _mesh_scene_lifetime.lock();
                if (!resolved._scene || !lifetime || lifetime->_scene != resolved._scene || resolved._scene->AssetGuid() != _target._scene_guid ||
                    resolved._entity != _mesh_entity ||
                    !resolved._instance || resolved._stable_type != ECS::CSkeletonMesh::StaticTypeName() ||
                    resolved._scene->IsEntityPendingDelete(resolved._entity))
                {
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original skeletal Mesh target no longer exists"};
                }
                auto &mesh = *static_cast<ECS::CSkeletonMesh *>(resolved._instance);
                if (_mesh_before)
                {
                    mesh._p_mesh = _mesh_before->first;
                    mesh._mesh_guid = _mesh_before->second;
                }
                else
                {
                    auto materials = _materials_before->first;
                    auto material_guids = _materials_before->second;
                    mesh._p_mats = std::move(materials);
                    mesh._material_guids = std::move(material_guids);
                }
                resolved._scene->MarkEdited();
                _last_was_undo = true;
                return {true, "", ""};
            }
            _last_was_undo = true;
            return Apply(context, _old_value);
        }

        EditorCommandResult SetPropertyCommand::Apply(EditorCommandContext &context, const AutomationValue &value)
        {
            const ResolvedAutomationTarget resolved = ResolveTarget(context, _target);
            if (resolved._instance == nullptr)
                return {false, AutomationErrors::kTargetNotFound, "target not found"};
            const IAutomationTypeAdapter *adapter = AutomationAdapterRegistry::Get().Resolve(resolved._stable_type);
            if (adapter == nullptr)
                return {false, AutomationErrors::kInvalidType, "no adapter for target type"};
            if (_static_mesh_before && resolved._stable_type == ECS::StaticMeshComponent::StaticTypeName())
            {
                const auto lifetime = _mesh_scene_lifetime.lock();
                if (!lifetime || lifetime->_scene != resolved._scene || resolved._entity != _mesh_entity ||
                    SceneManagement::SceneMgr::Get().ActiveScene() != lifetime->_scene ||
                    lifetime->_scene->AssetGuid() != _target._scene_guid || lifetime->_scene->IsEntityPendingDelete(_mesh_entity))
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original static Mesh target is unavailable"};
                const u64 revision = lifetime->_scene->EditRevision();
                const auto structure_revision = lifetime->_scene->StructureRevision();
                // Loading may publish synchronously and invoke Editor listeners. Never pass an ECS pointer across that boundary.
                auto candidate = *static_cast<const ECS::StaticMeshComponent *>(resolved._instance);
                const AutomationResult write = adapter->WriteProperty(resolved._stable_type, &candidate, _property_path, value);
                if (!write._success)
                    return {false, write._error._code, write._error._message, write._error._details};
                if (lifetime->_scene == nullptr || SceneManagement::SceneMgr::Get().ActiveScene() != lifetime->_scene ||
                    lifetime->_scene->AssetGuid() != _target._scene_guid || lifetime->_scene->EditRevision() != revision ||
                    lifetime->_scene->StructureRevision() != structure_revision || lifetime->_scene->IsEntityPendingDelete(_mesh_entity))
                    return {false, AutomationErrors::kSceneRevisionConflict, "Scene changed during static Mesh loading"};
                const auto current = ResolveTarget(context, _target);
                if (!current._instance || current._scene != lifetime->_scene || current._entity != _mesh_entity ||
                    current._instance != resolved._instance || current._stable_type != ECS::StaticMeshComponent::StaticTypeName())
                    return {false, AutomationErrors::kSceneRevisionConflict, "static Mesh target changed during loading"};
                auto &mesh = *static_cast<ECS::StaticMeshComponent *>(current._instance);
                if (_property_path == "_mesh_guid")
                {
                    mesh._p_mesh = std::move(candidate._p_mesh);
                    mesh._mesh_guid = std::move(candidate._mesh_guid);
                    mesh._transformed_aabbs = std::move(candidate._transformed_aabbs);
                    mesh._cached_bounds_mesh = candidate._cached_bounds_mesh;
                }
                mesh._p_mats = std::move(candidate._p_mats);
                mesh._material_guids = std::move(candidate._material_guids);
                current._scene->MarkEdited();
                return {true, "", ""};
            }
            const AutomationResult write = adapter->WriteProperty(resolved._stable_type, resolved._instance, _property_path, value);
            if (!write._success)
                return {false, write._error._code, write._error._message, write._error._details};
            if (resolved._asset_session)
            {
                String error;
                if (!AssetSystem::Get().Authoring().PublishEdit(*resolved._asset_session, error))
                    return {false, "asset_revision_conflict", error};
            }
            else if (resolved._scene != nullptr)
                resolved._scene->MarkEdited();
            return {true, "", ""};
        }

        bool SetPropertyCommand::GetPropertyChange(AutomationPropertyChangedEvent &out) const
        {
            if (!_has_old_value)
                return false;
            out._scene_guid = _target._scene_guid;
            out._entity_guid = _target._entity_guid;
            out._asset_guid = _target._asset_guid;
            out._target_type = _target._component_type.empty() ? _target._object_type : _target._component_type;
            out._property_path = _property_path;
            if (_last_was_undo)
            {
                out._old_value = _new_value;
                out._new_value = _old_value;
            }
            else
            {
                out._old_value = _old_value;
                out._new_value = _new_value;
            }
            return true;
        }
        AutomationResult CommandResultToAutomation(const EditorCommandResult &result)
        {
            if (result._success)
                return AutomationResult::Ok(AutomationValue{});
            const String code = result._error_code.empty() ? AutomationErrors::kCommandFailed : result._error_code;
            auto error = AutomationError::Make(code, result._message);
            error._details = result._details;
            return AutomationResult::Fail(std::move(error));
        }

        AutomationResult ExecuteManaged(Scope<IEditorCommand> command)
        {
            AutomationValue temp_result;
            auto result = CommandResultToAutomation(EditorCommandManager::Get().ExecuteCommand(std::move(command), &temp_result));
            if (result._success && !temp_result.IsNull())
                result._data = std::move(temp_result);
            return result;
        }
    }// namespace Editor
}// namespace Ailu
