#pragma once
#ifndef __AUTOMATION_SCENE_COMMANDS_H__
#define __AUTOMATION_SCENE_COMMANDS_H__

#include "Automation/AutomationCommand.h"
#include "Physics/3D/Physics3DCharacterTypes.h"
#include "Scene/Components/CoreComponents.h"
#include "Framework/Math/Transform.h"
#include "Framework/Math/Guid.h"
#include "Scene/Components/MeshComponents.h"
#include "Scene/Components/Physics3DComponents.h"
#include <span>

#include <optional>

namespace Ailu
{
    namespace Editor
    {
        // Scene-authored layer names/matrix: one value, one Undo unit, original Scene lifetime.
        class SetPhysics3DCollisionConfigCommand final : public IEditorCommand
        {
        public:
            explicit SetPhysics3DCollisionConfigCommand(AutomationObject arguments) : _arguments(std::move(arguments)) {}
            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            StringView Name() const override { return "SetPhysics3DCollisionConfig"; }

        private:
            AutomationObject _arguments;
            Physics3DCollisionConfig _proposed;
            std::optional<Physics3DCollisionConfig> _before;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
        };

        // Add a component to an entity by stable type name; undo removes it.
        class AddComponentCommand final : public IEditorCommand
        {
        public:
            AddComponentCommand(Guid scene_guid, Guid entity_guid, String component_type);

            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            StringView Name() const override { return "AddComponent"; }

        private:
            Guid _scene_guid;
            Guid _entity_guid;
            String _component_type;
        };

        // Remove a component; the 3D physics path retains its complete value and enabled state for undo.
        class RemoveComponentCommand final : public IEditorCommand
        {
        public:
            RemoveComponentCommand(Guid scene_guid, Guid entity_guid, String component_type);

            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            StringView Name() const override { return "RemoveComponent"; }

        private:
            Guid _scene_guid;
            Guid _entity_guid;
            String _component_type;
            std::optional<ECS::CRigidBody> _rigid_body;
            std::optional<ECS::CCollider> _collider;
            std::optional<ECS::StaticMeshComponent> _static_mesh;
            std::optional<ECS::CSkeletonMesh> _skeleton_mesh;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _mesh_scene_lifetime;
            ECS::Entity _mesh_entity = ECS::kInvalidEntity;
            std::optional<ECS::CCharacterController3D> _character;
            bool _enabled = true;
        };

        // Create an empty entity; undo removes it. Reports its guid as a temp result.
        class CreateEntityCommand final : public IEditorCommand
        {
        public:
            CreateEntityCommand(Guid scene_guid, String name, Guid requested_guid = Guid::EmptyGuid(), bool undo_requires_empty = false);

            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            EditorCommandResult Rollback(EditorCommandContext &context) override;
            StringView Name() const override { return "CreateEntity"; }
            bool GetTempResult(AutomationValue &out) const override;

        private:
            friend class TransactionCommand;
            void SealUndoOwnership(EditorCommandContext &context);
            EditorCommandResult ValidateUndoOwnership(EditorCommandContext &context, std::span<const ECS::Entity> owned_children = {}) const;
            Guid _scene_guid;
            String _name;
            Guid _created_entity_guid;
            Guid _requested_guid;
            bool _undo_requires_empty = false;
            ECS::Entity _created_entity = ECS::kInvalidEntity;
            ECS::Entity _undo_parent = ECS::kInvalidEntity;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _owner_lifetime;
        };

        // Existing PrefabSystem instantiation as a normal managed command; retained row identities survive transaction Redo.
        class InstantiatePrefabCommand final : public IEditorCommand
        {
        public:
            InstantiatePrefabCommand(Guid scene_guid, Guid prefab_guid, Vector<Guid> requested_guids, u64 expected_prefab_revision = 0u);
            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            EditorCommandResult Rollback(EditorCommandContext &context) override;
            StringView Name() const override { return "InstantiatePrefab"; }
            bool GetTempResult(AutomationValue &out) const override;
        private:
            friend class TransactionCommand;
            void SealUndoOwnership(EditorCommandContext &context);
            EditorCommandResult ValidateUndoOwnership(EditorCommandContext &context, bool check_root_parent = true) const;
            Guid _scene_guid;
            Guid _prefab_guid;
            Vector<Guid> _requested_guids;
            Guid _root_guid = Guid::EmptyGuid();
            u64 _expected_prefab_revision = 0u; // Internal Registry token retained by the transaction for exact Redo source identity.
            Vector<ECS::Entity> _created_entities;
            Vector<ECS::Entity> _undo_parents;
            Vector<Guid> _prefab_entity_ids;
            bool _owner_bound = false;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _owner_lifetime;
        };

        // Reparent an entity; undo restores the previous parent.
        class ReparentEntityCommand final : public IEditorCommand
        {
        public:
            ReparentEntityCommand(Guid scene_guid, Guid entity_guid, Guid new_parent_guid);

            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            StringView Name() const override { return "ReparentEntity"; }

        private:
            friend class TransactionCommand;
            Guid _scene_guid;
            Guid _entity_guid;
            Guid _new_parent_guid;
            ECS::CHierarchy _old_hierarchy;
            std::optional<Transform> _old_local_transform;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
            bool _has_old_state = false;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_SCENE_COMMANDS_H__
