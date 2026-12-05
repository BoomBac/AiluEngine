#pragma once
#ifndef __AUTOMATION_SCENE_COMMANDS_H__
#define __AUTOMATION_SCENE_COMMANDS_H__

#include "Automation/AutomationCommand.h"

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
            CreateEntityCommand(Guid scene_guid, String name);

            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            EditorCommandResult Rollback(EditorCommandContext &context) override;
            StringView Name() const override { return "CreateEntity"; }
            bool GetTempResult(AutomationValue &out) const override;

        private:
            Guid _scene_guid;
            String _name;
            Guid _created_entity_guid;
            ECS::Entity _created_entity = ECS::kInvalidEntity;
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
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
