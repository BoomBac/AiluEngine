#include "Automation/AutomationSceneCommands.h"

#include "Automation/AutomationReadModel.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Physics/3D/Physics3DWorld.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            using namespace SceneManagement;

            // Resolve the editor descriptor for a stable component type name.
            const ComponentEditorInfo *FindComponentInfo(StringView component_type)
            {
                for (const ComponentEditorInfo &info : ComponentEditorRegistry::Get().Components())
                {
                    if (ComponentStableTypeName(info._component_type) == component_type)
                        return &info;
                }
                return nullptr;
            }

            Scene *ResolveScene(EditorCommandContext &context)
            {
                return context._scene != nullptr ? context._scene : SceneMgr::Get().ActiveScene();
            }
        }// namespace

        EditorCommandResult SetPhysics3DCollisionConfigCommand::Validate(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (!scene)
            {
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            }
            if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
            {
                return {false, AutomationErrors::kGameplayBusy, "Scene collision configuration requires Edit mode"};
            }
            if (_before)
            {
                const auto lifetime = _scene_lifetime.lock();
                if (!lifetime || lifetime->_scene != scene)
                {
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original Scene instance is no longer active"};
                }
            }
            for (const auto &[key, value] : _arguments)
            {
                if (key != "scene_guid" && key != "names" && key != "masks")
                {
                    return {false, AutomationErrors::kInvalidArgument, "unknown Scene collision configuration field"};
                }
            }
            const auto guid = _arguments.find("scene_guid"), names = _arguments.find("names"), masks = _arguments.find("masks");
            if (guid == _arguments.end() || !guid->second.IsString() || Guid(guid->second.AsString()).IsEmpty())
            {
                return {false, AutomationErrors::kInvalidArgument, "scene_guid must be a valid nonempty GUID"};
            }
            if (Guid(guid->second.AsString()) != scene->AssetGuid())
            {
                return {false, AutomationErrors::kSceneRevisionConflict, "Scene identity changed"};
            }
            if (names == _arguments.end() || !names->second.IsArray() || names->second.AsArray().size() != 32u ||
                masks == _arguments.end() || !masks->second.IsArray() || masks->second.AsArray().size() != 32u)
            {
                return {false, AutomationErrors::kInvalidArgument, "names and masks require exactly32 entries"};
            }
            for (u32 index = 0u; index < 32u; ++index)
            {
                const auto &name = names->second.AsArray()[index], &mask = masks->second.AsArray()[index];
                if (!name.IsString() || !mask.IsInt() || mask.AsUInt(UINT64_MAX) > UINT32_MAX)
                {
                    return {false, AutomationErrors::kInvalidArgument, "names must be strings and masks exactu32 integers"};
                }
                _proposed._names[index] = name.AsString();
                _proposed._masks[index] = static_cast<u32>(mask.AsUInt());
            }
            const auto result = Physics3DWorld::ValidateCollisionConfig(_proposed);
            return result ? EditorCommandResult{true, "", ""} : EditorCommandResult{false, AutomationErrors::kInvalidArgument, result._message};
        }

        EditorCommandResult SetPhysics3DCollisionConfigCommand::Execute(EditorCommandContext &context)
        {
            const auto validation = Validate(context);
            if (!validation._success)
            {
                return validation;
            }
            Scene *scene = ResolveScene(context);
            try
            {
                auto before = scene->GetPhysics3DCollisionConfig();
                const auto lifetime = scene->LifetimeReference();
                String error;
                if (!scene->SetPhysics3DCollisionConfig(_proposed, error))
                {
                    return {false, AutomationErrors::kInvalidArgument, error};
                }
                // Move only after the setter succeeds; all allocating snapshot work precedes mutation.
                _before = std::move(before);
                _scene_lifetime = lifetime;
                return {true, "", ""};
            }
            catch (const std::bad_alloc &)
            {
                return {false, AutomationErrors::kCommandFailed, "Scene collision configuration allocation failed"};
            }
        }

        EditorCommandResult SetPhysics3DCollisionConfigCommand::Undo(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            const auto lifetime = _scene_lifetime.lock();
            if (!_before || !scene || !lifetime || lifetime->_scene != scene)
            {
                return {false, AutomationErrors::kSceneRevisionConflict, "the original Scene instance is no longer active"};
            }
            if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
            {
                return {false, AutomationErrors::kGameplayBusy, "Scene collision configuration Undo requires Edit mode"};
            }
            String error;
            if (!scene->SetPhysics3DCollisionConfig(*_before, error))
            {
                return {false, AutomationErrors::kCommandFailed, error};
            }
            return {true, "", ""};
        }

        AddComponentCommand::AddComponentCommand(Guid scene_guid, Guid entity_guid, String component_type)
            : _scene_guid(std::move(scene_guid)),
              _entity_guid(std::move(entity_guid)),
              _component_type(std::move(component_type))
        {
        }

        EditorCommandResult AddComponentCommand::Validate(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            if (scene->FindEntity(_entity_guid) == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};
            if (FindComponentInfo(_component_type) == nullptr)
                return {false, AutomationErrors::kComponentNotFound, "component type is not supported"};
            return {true, "", ""};
        }

        EditorCommandResult AddComponentCommand::Execute(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            const ECS::Entity entity = scene->FindEntity(_entity_guid);
            if (entity == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};
            const ComponentEditorInfo *info = FindComponentInfo(_component_type);
            if (info == nullptr)
                return {false, AutomationErrors::kComponentNotFound, "component type is not supported"};
            if (info->_has_component(scene->GetRegister(), entity))
                return {false, AutomationErrors::kCommandFailed, "entity already has the component"};
            info->_add_component(scene->GetRegister(), entity);
            scene->MarkStructureChanged();
            return {true, "", ""};
        }

        EditorCommandResult AddComponentCommand::Undo(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            const ECS::Entity entity = scene->FindEntity(_entity_guid);
            if (entity == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};
            const ComponentEditorInfo *info = FindComponentInfo(_component_type);
            if (info == nullptr)
                return {false, AutomationErrors::kComponentNotFound, "component type is not supported"};
            info->_remove_component(scene->GetRegister(), entity);
            scene->MarkStructureChanged();
            return {true, "", ""};
        }

        RemoveComponentCommand::RemoveComponentCommand(Guid scene_guid, Guid entity_guid, String component_type)
            : _scene_guid(std::move(scene_guid)),
              _entity_guid(std::move(entity_guid)),
              _component_type(std::move(component_type))
        {
        }

        EditorCommandResult RemoveComponentCommand::Validate(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            if (scene->FindEntity(_entity_guid) == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};
            if (FindComponentInfo(_component_type) == nullptr)
                return {false, AutomationErrors::kComponentNotFound, "component type is not supported"};
            return {true, "", ""};
        }

        EditorCommandResult RemoveComponentCommand::Execute(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            const ECS::Entity entity = scene->FindEntity(_entity_guid);
            if (entity == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};
            const ComponentEditorInfo *info = FindComponentInfo(_component_type);
            if (info == nullptr)
                return {false, AutomationErrors::kComponentNotFound, "component type is not supported"};
            auto &registry = scene->GetRegister();
            if (!info->_has_component(registry, entity))
                return {false, AutomationErrors::kCommandFailed, "entity does not have the component"};
            if (_component_type == ECS::CSkeletonMesh::StaticTypeName())
            {
                const auto lifetime = _mesh_scene_lifetime.lock();
                if (_skeleton_mesh && (!lifetime || lifetime->_scene != scene || entity != _mesh_entity))
                {
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original skeletal Mesh entity was replaced"};
                }
                if (scene->AssetGuid() != _scene_guid || scene->IsEntityPendingDelete(entity))
                {
                    return {false, AutomationErrors::kTargetNotFound, "skeletal Mesh target is pending deletion"};
                }
                // Copy all owning fields before removal; no native binding or asset reload is performed by Undo.
                _skeleton_mesh = *registry.GetComponent<ECS::CSkeletonMesh>(entity);
                _mesh_scene_lifetime = scene->LifetimeReference();
                _mesh_entity = entity;
            }
            // Physics snapshots contain configuration only; native bodies belong to Physics3DSystem.
            if (_component_type == ECS::CRigidBody::StaticTypeName())
                _rigid_body = *registry.GetComponent<ECS::CRigidBody>(entity);
            else if (_component_type == ECS::CCollider::StaticTypeName())
                _collider = *registry.GetComponent<ECS::CCollider>(entity);
            else if (_component_type == ECS::CCharacterController3D::StaticTypeName())
                _character = *registry.GetComponent<ECS::CCharacterController3D>(entity);
            _enabled = info->_is_enabled ? info->_is_enabled(registry, entity) : true;
            info->_remove_component(registry, entity);
            scene->MarkStructureChanged();
            return {true, "", ""};
        }

        EditorCommandResult RemoveComponentCommand::Undo(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            const ECS::Entity entity = scene->FindEntity(_entity_guid);
            if (entity == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};
            const ComponentEditorInfo *info = FindComponentInfo(_component_type);
            if (info == nullptr)
                return {false, AutomationErrors::kComponentNotFound, "component type is not supported"};
            auto &registry = scene->GetRegister();
            if (info->_has_component(registry, entity))
                return {false, AutomationErrors::kCommandFailed, "component was already restored or replaced"};
            std::optional<ECS::CSkeletonMesh> restored_mesh;
            if (_skeleton_mesh)
            {
                const auto lifetime = _mesh_scene_lifetime.lock();
                if (!lifetime || lifetime->_scene != scene || scene->AssetGuid() != _scene_guid || entity != _mesh_entity ||
                    scene->IsEntityPendingDelete(entity))
                {
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original skeletal Mesh entity no longer exists"};
                }
                restored_mesh = *_skeleton_mesh;
            }
            info->_add_component(registry, entity);
            if (restored_mesh)
            {
                *registry.GetComponent<ECS::CSkeletonMesh>(entity) = std::move(*restored_mesh);
            }
            else if (_rigid_body)
                *registry.GetComponent<ECS::CRigidBody>(entity) = *_rigid_body;
            else if (_collider)
                *registry.GetComponent<ECS::CCollider>(entity) = *_collider;
            else if (_character)
                *registry.GetComponent<ECS::CCharacterController3D>(entity) = *_character;
            if (info->_set_enabled)
                info->_set_enabled(registry, entity, _enabled);
            scene->MarkStructureChanged();
            return {true, "", ""};
        }

        CreateEntityCommand::CreateEntityCommand(Guid scene_guid, String name)
            : _scene_guid(std::move(scene_guid)), _name(std::move(name))
        {
        }

        EditorCommandResult CreateEntityCommand::Validate(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            return {true, "", ""};
        }

        EditorCommandResult CreateEntityCommand::Execute(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            const ECS::Entity entity = scene->AddObject(_name);
            if (entity == ECS::kInvalidEntity)
                return {false, AutomationErrors::kCommandFailed, "failed to create entity"};
            _created_entity_guid = scene->GetEntityGuid(entity);
            _created_entity = entity;
            _scene_lifetime = scene->LifetimeReference();
            return {true, "", ""};
        }

        EditorCommandResult CreateEntityCommand::Undo(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            const auto lifetime = _scene_lifetime.lock();
            if (scene == nullptr || lifetime == nullptr || lifetime->_scene != scene || scene->AssetGuid() != _scene_guid ||
                scene->FindEntity(_created_entity_guid) != _created_entity)
            {
                return {false, AutomationErrors::kSceneRevisionConflict, "the created entity no longer belongs to the original Scene instance"};
            }
            scene->RemoveObject(_created_entity);
            return {true, "", ""};
        }

        EditorCommandResult CreateEntityCommand::Rollback(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            const auto lifetime = _scene_lifetime.lock();
            if (scene == nullptr || lifetime == nullptr || lifetime->_scene != scene || scene->AssetGuid() != _scene_guid ||
                scene->FindEntity(_created_entity_guid) != _created_entity)
            {
                return {false, AutomationErrors::kSceneRevisionConflict, "the newly created entity no longer belongs to the original Scene"};
            }
            if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating() || !scene->DiscardUnpublishedEntity(_created_entity))
            {
                return {false, AutomationErrors::kCommandFailed, "new entity still has children, components or pending deletion; rollback is incomplete"};
            }
            return {true, {}, {}};
        }

        bool CreateEntityCommand::GetTempResult(AutomationValue &out) const
        {
            if (!_created_entity_guid.IsValid())
                return false;
            out = AutomationValue(_created_entity_guid.ToString());
            return true;
        }

        ReparentEntityCommand::ReparentEntityCommand(Guid scene_guid, Guid entity_guid, Guid new_parent_guid)
            : _scene_guid(std::move(scene_guid)),
              _entity_guid(std::move(entity_guid)),
              _new_parent_guid(std::move(new_parent_guid))
        {
        }

        EditorCommandResult ReparentEntityCommand::Validate(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            if (scene->FindEntity(_entity_guid) == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};
            return {true, "", ""};
        }

        EditorCommandResult ReparentEntityCommand::Execute(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            const ECS::Entity entity = scene->FindEntity(_entity_guid);
            if (entity == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};

            if (_has_old_state)
            {
                const auto lifetime = _scene_lifetime.lock();
                if (lifetime == nullptr || lifetime->_scene != scene || scene->AssetGuid() != _scene_guid)
                    return {false, AutomationErrors::kSceneRevisionConflict, "the original reparent Scene no longer exists"};
            }
            const ECS::CHierarchy *hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(entity);
            if (hierarchy == nullptr)
                return {false, AutomationErrors::kComponentNotFound, "entity hierarchy is missing"};
            _old_hierarchy = *hierarchy;
            _old_local_transform.reset();
            if (const auto *transform = scene->GetRegister().GetComponent<ECS::TransformComponent>(entity))
                _old_local_transform = transform->_local_transform;
            _scene_lifetime = scene->LifetimeReference();
            _scene_guid = scene->AssetGuid();

            const ECS::Entity new_parent = _new_parent_guid.IsValid() ? scene->FindEntity(_new_parent_guid) : ECS::kInvalidEntity;
            if (_new_parent_guid.IsValid() && new_parent == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "new parent not found"};
            if (!scene->Reparent(entity, new_parent, true))
                return {false, AutomationErrors::kCommandFailed, "failed to reparent entity"};
            _has_old_state = true;
            return {true, "", ""};
        }

        EditorCommandResult ReparentEntityCommand::Undo(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr)
                return {false, AutomationErrors::kSceneNotOpen, "no scene is open"};
            const ECS::Entity entity = scene->FindEntity(_entity_guid);
            if (entity == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "entity not found"};
            const auto lifetime = _scene_lifetime.lock();
            if (!_has_old_state || lifetime == nullptr || lifetime->_scene != scene || scene->AssetGuid() != _scene_guid)
                return {false, AutomationErrors::kSceneRevisionConflict, "the original reparent Scene no longer exists"};
            if (!scene->RestoreHierarchy(entity, _old_hierarchy, _old_local_transform ? &*_old_local_transform : nullptr))
                return {false, AutomationErrors::kCommandFailed, "could not restore the original parent, sibling position and local transform"};
            return {true, "", ""};
        }
    }// namespace Editor
}// namespace Ailu
