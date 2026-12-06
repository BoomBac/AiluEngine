#include "Automation/AutomationSceneCommands.h"

#include "Automation/AutomationReadModel.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"
#include "Scene/PrefabSystem.h"
#include "Assets/PrefabAsset.h"
#include "Framework/Common/ResourceMgr.h"
#include <set>
#include <cctype>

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

            bool IsCanonicalGuid(const Guid &guid)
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
            }

            Scene *ResolveScene(EditorCommandContext &context)
            {
                return context._scene != nullptr ? context._scene : SceneMgr::Get().ActiveScene();
            }
        }// namespace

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
            if (!info->_has_component(scene->GetRegister(), entity))
                return {false, AutomationErrors::kCommandFailed, "entity does not have the component"};
            info->_remove_component(scene->GetRegister(), entity);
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
            info->_add_component(scene->GetRegister(), entity);
            scene->MarkStructureChanged();
            return {true, "", ""};
        }

        CreateEntityCommand::CreateEntityCommand(Guid scene_guid, String name, Guid requested_guid, bool undo_requires_empty)
            : _scene_guid(std::move(scene_guid)), _name(std::move(name)), _requested_guid(std::move(requested_guid)),
              _undo_requires_empty(undo_requires_empty)
        {
        }

        EditorCommandResult CreateEntityCommand::Validate(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr || (!_scene_guid.IsEmpty() && scene->AssetGuid() != _scene_guid))
                return {false, AutomationErrors::kSceneNotOpen, "create command scene is no longer active"};
            if (!_requested_guid.IsEmpty() && (!IsCanonicalGuid(_requested_guid) || scene->HasEntityGuid(_requested_guid)))
                return {false, AutomationErrors::kRecipeConflict, "requested entity GUID is invalid or already exists; no identity repair allowed"};
            return {true, "", ""};
        }

        EditorCommandResult CreateEntityCommand::Execute(EditorCommandContext &context)
        {
            const auto validated = Validate(context);
            if (!validated._success)
                return validated;
            Scene *scene = ResolveScene(context);
            const ECS::Entity entity = _requested_guid.IsEmpty() ? scene->AddObject(_name) : scene->AddObject(_name, _requested_guid);
            if (entity == ECS::kInvalidEntity)
                return {false, AutomationErrors::kCommandFailed, "failed to create entity"};
            _created_entity_guid = scene->GetEntityGuid(entity);
            _created_entity = entity;
            _owner_lifetime = scene->LifetimeReference();
            SealUndoOwnership(context);
            return {true, "", ""};
        }

        void CreateEntityCommand::SealUndoOwnership(EditorCommandContext &context)
        {
            const Scene *scene = ResolveScene(context);
            const auto *hierarchy = scene ? scene->GetRegister().GetComponent<ECS::CHierarchy>(_created_entity) : nullptr;
            _undo_parent = hierarchy ? hierarchy->_parent : ECS::kInvalidEntity;
        }

        EditorCommandResult CreateEntityCommand::ValidateUndoOwnership(EditorCommandContext &context,
                                                                        std::span<const ECS::Entity> owned_children) const
        {
            if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
                return {false, AutomationErrors::kEditorInPlayMode, "created entity history requires Edit mode"};
            Scene *scene = ResolveScene(context);
            const auto lifetime = _owner_lifetime.lock();
            if (!scene || !lifetime || lifetime->_scene != scene || scene->LifetimeReference().lock() != lifetime ||
                (!_scene_guid.IsEmpty() && scene->AssetGuid() != _scene_guid))
                return {false, AutomationErrors::kSceneNotFound, "created entity Undo requires its original Scene lifetime"};
            if (scene->FindEntity(_created_entity_guid) != _created_entity || !scene->IsValidEntity(_created_entity) ||
                scene->IsEntityPendingDelete(_created_entity))
                return {false, AutomationErrors::kRecipeConflict, "created entity runtime generation changed before Undo"};
            const auto *hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(_created_entity);
            if (!hierarchy || hierarchy->_parent != _undo_parent)
                return {false, AutomationErrors::kRecipeConflict, "created group parent changed before Undo"};
            if (_undo_requires_empty)
            {
                for (const auto candidate : scene->EntityView())
                {
                    if (candidate == _created_entity || !scene->IsDescendantOf(candidate, _created_entity) || scene->IsEntityPendingDelete(candidate))
                        continue;
                    if (std::find(owned_children.begin(), owned_children.end(), candidate) == owned_children.end())
                        return {false, AutomationErrors::kRecipeConflict, "created group has non-owned live children; Undo refuses deletion"};
                }
            }
            return {true, "", ""};
        }

        EditorCommandResult CreateEntityCommand::Undo(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (scene == nullptr || (!_scene_guid.IsEmpty() && scene->AssetGuid() != _scene_guid))
                return {false, AutomationErrors::kSceneNotOpen, "create Undo scene is no longer active"};
            if (!_requested_guid.IsEmpty() || _undo_requires_empty)
            {
                const auto ownership = ValidateUndoOwnership(context);
                if (!ownership._success)
                    return ownership;
            }
            if (_created_entity_guid.IsValid())
            {
                const ECS::Entity entity = scene->FindEntity(_created_entity_guid);
                if (entity != ECS::kInvalidEntity)
                    scene->RemoveObject(entity);
            }
            return {true, "", ""};
        }

        bool CreateEntityCommand::GetTempResult(AutomationValue &out) const
        {
            if (!_created_entity_guid.IsValid())
                return false;
            out = AutomationValue(_created_entity_guid.ToString());
            return true;
        }

        InstantiatePrefabCommand::InstantiatePrefabCommand(Guid scene_guid, Guid prefab_guid, Vector<Guid> requested_guids, u64 expected_prefab_revision)
            : _scene_guid(std::move(scene_guid)), _prefab_guid(std::move(prefab_guid)), _requested_guids(std::move(requested_guids)),
              _expected_prefab_revision(expected_prefab_revision)
        {
        }

        EditorCommandResult InstantiatePrefabCommand::Validate(EditorCommandContext &context)
        {
            Scene *scene = ResolveScene(context);
            if (!scene || (!_scene_guid.IsEmpty() && scene->AssetGuid() != _scene_guid))
                return {false, AutomationErrors::kSceneNotFound, "Prefab command scene identity changed"};
            if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
                return {false, AutomationErrors::kEditorInPlayMode, "Prefab history requires Edit mode"};
            const auto lifetime = scene->LifetimeReference().lock();
            if (!lifetime || (_owner_bound && (_owner_lifetime.lock() != lifetime || lifetime->_scene != scene)))
                return {false, AutomationErrors::kSceneNotFound, "Prefab command requires its original Scene lifetime"};
            if (!_owner_bound)
            {
                _owner_lifetime = lifetime;
                _owner_bound = true;
            }
            const auto record = ResourceMgr::Get().Database().Find(_prefab_guid);
            if (!record || record->_type != PrefabAssetDocument::StaticType())
                return {false, AutomationErrors::kAssetReferenceMissing, "Prefab asset metadata is missing or wrong type"};
            if (_expected_prefab_revision && ResourceMgr::Get().GetAssetHandle<PrefabAssetDocument>(_prefab_guid).GetRevision() != _expected_prefab_revision)
                return {false, AutomationErrors::kRecipeConflict, "Prefab source revision changed since this transaction was prepared"};
            const auto prefab = ResourceMgr::Get().LoadSnapshot<PrefabAssetDocument>(_prefab_guid);
            if (!prefab || _requested_guids.size() != prefab->_entities.size() || _requested_guids.empty())
                return {false, AutomationErrors::kAssetReferenceMissing, "Prefab or complete requested identity map is missing"};
            std::set<Guid> identities;
            for (const auto &guid : _requested_guids)
            {
                if (!IsCanonicalGuid(guid) || scene->HasEntityGuid(guid) || !identities.insert(guid).second)
                    return {false, AutomationErrors::kRecipeConflict, "Prefab requested entity identity is invalid, duplicated or still exists"};
            }
            return {true, "", ""};
        }

        EditorCommandResult InstantiatePrefabCommand::Execute(EditorCommandContext &context)
        {
            const auto validated = Validate(context);
            if (!validated._success)
                return validated;
            Scene *scene = ResolveScene(context);
            const auto prefab = ResourceMgr::Get().LoadSnapshot<PrefabAssetDocument>(_prefab_guid);
            if (_expected_prefab_revision && ResourceMgr::Get().GetAssetHandle<PrefabAssetDocument>(_prefab_guid).GetRevision() != _expected_prefab_revision)
                return {false, AutomationErrors::kRecipeConflict, "Prefab source revision changed before command execution"};
            // Newly created documents can be published before their persisted header identity is reflected in the runtime snapshot.
            // The checked Registry handle is authoritative; adapt a private document rather than mutating or forcibly reloading the snapshot.
            PrefabAssetDocument document(*prefab);
            document._header._guid = _prefab_guid.ToString();
            const auto result = PrefabSystem::Instantiate(*scene, document, _requested_guids);
            if (result._root == ECS::kInvalidEntity)
                return {false, AutomationErrors::kCommandFailed, "Prefab instantiation failed before commit; inspect original resource diagnostics"};
            _root_guid = scene->GetEntityGuid(result._root);
            _owner_lifetime = scene->LifetimeReference();
            _created_entities.clear();
            _prefab_entity_ids.clear();
            for (size_t index = 0u; index < _requested_guids.size(); ++index)
            {
                _created_entities.push_back(scene->FindEntity(_requested_guids[index]));
                _prefab_entity_ids.push_back(prefab->_entities[index]._guid);
            }
            SealUndoOwnership(context);
            return {true, "", ""};
        }

        void InstantiatePrefabCommand::SealUndoOwnership(EditorCommandContext &context)
        {
            const Scene *scene = ResolveScene(context);
            _undo_parents.clear();
            for (const auto entity : _created_entities)
            {
                const auto *hierarchy = scene ? scene->GetRegister().GetComponent<ECS::CHierarchy>(entity) : nullptr;
                _undo_parents.push_back(hierarchy ? hierarchy->_parent : ECS::kInvalidEntity);
            }
        }

        EditorCommandResult InstantiatePrefabCommand::ValidateUndoOwnership(EditorCommandContext &context, bool check_root_parent) const
        {
            if (SceneMgr::Get().IsPlaying() || SceneMgr::Get().IsSimulating())
                return {false, AutomationErrors::kEditorInPlayMode, "Prefab history requires Edit mode"};
            Scene *scene = ResolveScene(context);
            const auto lifetime = _owner_lifetime.lock();
            if (!scene || !lifetime || lifetime->_scene != scene || scene->LifetimeReference().lock() != lifetime ||
                (!_scene_guid.IsEmpty() && scene->AssetGuid() != _scene_guid))
                return {false, AutomationErrors::kSceneNotFound, "Prefab Undo requires its original Scene lifetime"};
            if (_created_entities.size() != _requested_guids.size() || _undo_parents.size() != _created_entities.size() ||
                _prefab_entity_ids.size() != _created_entities.size())
                return {false, AutomationErrors::kRecipeConflict, "Prefab Undo ownership receipt is incomplete"};
            const auto root = scene->FindEntity(_root_guid);
            if (root == ECS::kInvalidEntity)
                return {false, AutomationErrors::kRecipeConflict, "Prefab Undo root identity changed"};
            const auto instance = std::find_if(scene->PrefabInstances().begin(), scene->PrefabInstances().end(),
                [&](const auto &value) { return value._root_entity == _root_guid && value._prefab_asset == _prefab_guid; });
            if (instance == scene->PrefabInstances().end())
                return {false, AutomationErrors::kRecipeConflict, "Prefab Undo owner metadata changed"};
            const std::set<ECS::Entity> owned(_created_entities.begin(), _created_entities.end());
            for (size_t index = 0u; index < _created_entities.size(); ++index)
            {
                const auto entity = scene->FindEntity(_requested_guids[index]);
                if (entity != _created_entities[index] || !scene->IsValidEntity(entity) || scene->IsEntityPendingDelete(entity) ||
                    (entity != root && !scene->IsDescendantOf(entity, root)))
                    return {false, AutomationErrors::kRecipeConflict, "Prefab Undo runtime generation or membership changed"};
                const auto *tag = scene->GetRegister().GetComponent<ECS::TagComponent>(entity);
                const auto *hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(entity);
                if (!tag || tag->_prefab_entity != _prefab_entity_ids[index] || !hierarchy ||
                    ((check_root_parent || entity != root) && hierarchy->_parent != _undo_parents[index]))
                    return {false, AutomationErrors::kRecipeConflict, "Prefab Undo local identity or parent changed"};
            }
            for (const auto entity : scene->EntityView())
            {
                if ((entity == root || scene->IsDescendantOf(entity, root)) && !owned.contains(entity))
                    return {false, AutomationErrors::kRecipeConflict, "Prefab Undo has additional non-owned descendants; refusing deletion"};
            }
            return {true, "", ""};
        }

        EditorCommandResult InstantiatePrefabCommand::Undo(EditorCommandContext &context)
        {
            // Transaction preflight checks the sealed final root parent before any property/reparent Undo.
            // The normal reverse command order then deliberately restores that root's previous parent before deleting the owned subtree.
            const auto ownership = ValidateUndoOwnership(context, false);
            if (!ownership._success)
                return ownership;
            Scene *scene = ResolveScene(context);
            scene->RemoveObject(scene->FindEntity(_root_guid));
            auto &instances = scene->MutablePrefabInstances();
            std::erase_if(instances, [&](const auto &instance) { return instance._root_entity == _root_guid; });
            return {true, "", ""};
        }

        bool InstantiatePrefabCommand::GetTempResult(AutomationValue &out) const
        {
            if (_root_guid.IsEmpty())
                return false;
            out = AutomationValue(_root_guid.ToString());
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

            const ECS::CHierarchy *hierarchy = scene->GetRegister().GetComponent<ECS::CHierarchy>(entity);
            const ECS::Entity old_parent = hierarchy != nullptr ? hierarchy->_parent : ECS::kInvalidEntity;
            _has_old_parent = old_parent != ECS::kInvalidEntity && !scene->IsSceneRoot(old_parent);
            if (_has_old_parent)
                _old_parent_guid = scene->GetEntityGuid(old_parent);

            const ECS::Entity new_parent = _new_parent_guid.IsValid() ? scene->FindEntity(_new_parent_guid) : ECS::kInvalidEntity;
            if (_new_parent_guid.IsValid() && new_parent == ECS::kInvalidEntity)
                return {false, AutomationErrors::kEntityNotFound, "new parent not found"};
            if (!scene->Reparent(entity, new_parent, true))
                return {false, AutomationErrors::kCommandFailed, "failed to reparent entity"};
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
            const ECS::Entity old_parent = _has_old_parent ? scene->FindEntity(_old_parent_guid) : ECS::kInvalidEntity;
            scene->Reparent(entity, old_parent, true);
            return {true, "", ""};
        }
    }// namespace Editor
}// namespace Ailu
