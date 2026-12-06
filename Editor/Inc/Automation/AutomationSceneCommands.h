#pragma once
#ifndef __AUTOMATION_SCENE_COMMANDS_H__
#define __AUTOMATION_SCENE_COMMANDS_H__

#include "Automation/AutomationCommand.h"
#include <span>

namespace Ailu
{
    namespace Editor
    {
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

        // Remove a component from an entity by stable type name; undo re-adds it.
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
        };

        // Create an empty entity; undo removes it. Reports its guid as a temp result.
        class CreateEntityCommand final : public IEditorCommand
        {
        public:
            CreateEntityCommand(Guid scene_guid, String name, Guid requested_guid = Guid::EmptyGuid(), bool undo_requires_empty = false);

            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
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
            Guid _scene_guid;
            Guid _entity_guid;
            Guid _new_parent_guid;
            Guid _old_parent_guid;
            bool _has_old_parent = false;
        };
    }// namespace Editor
}// namespace Ailu

#endif// !__AUTOMATION_SCENE_COMMANDS_H__
