//
// Created by 22292 on 2024/7/13.
//

#ifndef AILU_UNDO_H
#define AILU_UNDO_H

#include "Automation/AutomationCommand.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Types.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Transform.h"
#include "Scene/EntityTypes.h"
#include "Scene/FoliageAuthoring.h"
#include "Scene/SceneLifetimeReference.h"
#include <memory>
#include <utility>

namespace Ailu
{
    struct AssetEditSession;
    namespace SceneManagement
    {
        class Scene;
        class ISceneCommand;
    }

    namespace Editor
    {
        // Delete a batch of scene subtrees as a single reversible edit.
        bool DeleteEntitiesWithUndo(SceneManagement::Scene &scene, const Vector<ECS::Entity> &entities);

        // Commands retain independent working state; current payloads are replaced only by owner publication.
        class AssetEditCommand : public IEditorCommand
        {
        public:
            explicit AssetEditCommand(Ref<AssetEditSession> session, String name = "Asset Edit");
            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            StringView Name() const override { return StringView(_name); }
            Ref<AssetEditSession> GetEditSession() const { return _session; }
            u64 BeforeRevision() const { return _before_revision; }
            u64 AfterRevision() const { return _after_revision; }
        protected:
            virtual bool ApplyEdit(bool is_redo) = 0;
            virtual bool UndoEdit() = 0;
            bool PublishWorking(String *error = nullptr);
            Ref<AssetEditSession> _session;
            String _name;
            u64 _before_revision = 0u;
            u64 _after_revision = 0u;
            bool _has_executed = false;
        };

        String CaptureAssetObject(const Ref<AssetEditSession> &session);

        bool ApplyAssetObjectSnapshot(const Ref<AssetEditSession> &session, const String &snapshot);

        class AssetSnapshotCommand final : public AssetEditCommand
        {
        public:
            AssetSnapshotCommand(Ref<AssetEditSession> session, String before, String after, String name = "Asset Edit")
                : AssetEditCommand(std::move(session), std::move(name)), _before(std::move(before)), _after(std::move(after)) {}
        protected:
            bool ApplyEdit(bool is_redo) override { return !is_redo || ApplyAssetObjectSnapshot(_session, _after); }
            bool UndoEdit() override { return ApplyAssetObjectSnapshot(_session, _before); }
        private:
            String _before;
            String _after;
        };

        // Own stable scene/entity identities and transform snapshots, never pointers into ECS storage.
        class TransformCommand final : public IEditorCommand
        {
        public:
            TransformCommand(SceneManagement::Scene &scene, ECS::Entity entity, const Transform &old_transform);
            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            StringView Name() const override { return "TransformGizmo"; }

        private:
            EditorCommandResult Apply(const Transform &transform);
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
            Guid _entity_guid = Guid::EmptyGuid();
            Transform _old_transform;
            Transform _new_transform;
        };

        class SceneQueuedCommand final : public IEditorCommand
        {
        public:
            SceneQueuedCommand(SceneManagement::Scene &scene, Scope<SceneManagement::ISceneCommand> command);
            ~SceneQueuedCommand() override;
            SceneQueuedCommand(SceneQueuedCommand &&other) noexcept;
            SceneQueuedCommand &operator=(SceneQueuedCommand &&other) noexcept;

            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            StringView Name() const override;

        private:
            EditorCommandResult Apply(bool undo);
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
            Scope<SceneManagement::ISceneCommand> _command;
        };

        // Foliage brush stroke: stores only touched chunk slices before/after the stroke.
        class FoliageStrokeCommand final : public IEditorCommand
        {
        public:
            FoliageStrokeCommand(SceneManagement::Scene &scene, ECS::Entity entity, Guid entity_guid,
                                 Vector<FoliageChunkSnapshot> before, Vector<FoliageChunkSnapshot> after,
                                 u64 before_revision, u64 after_revision);
            EditorCommandResult Validate(EditorCommandContext &context) override;
            EditorCommandResult Execute(EditorCommandContext &context) override;
            EditorCommandResult Undo(EditorCommandContext &context) override;
            EditorCommandResult Execute();
            EditorCommandResult Undo();
            StringView Name() const override { return "FoliageStroke"; }
            u64 BeforeRevision() const { return _before_revision; }
            u64 AfterRevision() const { return _after_revision; }
            const Vector<FoliageChunkSnapshot> &BeforeSnapshots() const { return _before; }
            const Vector<FoliageChunkSnapshot> &AfterSnapshots() const { return _after; }

        private:
            EditorCommandResult Apply(bool undo);
            std::weak_ptr<SceneManagement::SceneLifetimeReference> _scene_lifetime;
            ECS::Entity _entity = ECS::kInvalidEntity;
            Guid _entity_guid = Guid::EmptyGuid();
            Vector<FoliageChunkSnapshot> _before;
            Vector<FoliageChunkSnapshot> _after;
            u64 _before_revision = 0u;
            u64 _after_revision = 0u;
        };
    }// namespace Editor
}// namespace Ailu


#endif//AILU_UNDO_H
