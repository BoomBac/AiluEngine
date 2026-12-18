//
// Created by 22292 on 2024/7/13.
//

#ifndef AILU_UNDO_H
#define AILU_UNDO_H

#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/Types.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Containers/List.h"
#include "Framework/Core/Containers/Vector.h"
#include "Framework/Core/Delegate.h"
#include "Framework/Math/Transform.h"
#include "Scene/FoliageAuthoring.h"
#include <memory>
#include <stack>
#include <utility>
#include <vector>

namespace Ailu
{
    struct AssetEditSession;
    namespace ECS { struct TransformComponent; }
    namespace SceneManagement
    {
        class Scene;
        class ISceneCommand;
    }

    namespace Editor
    {
        class ICommand
        {
        public:
            virtual ~ICommand() {}
            virtual void Execute() = 0;
            virtual void Undo() = 0;
            virtual const String &ToString() const = 0;
        };

        // Commands retain independent working state; current payloads are replaced only by owner publication.
        class AssetEditCommand : public ICommand
        {
        public:
            explicit AssetEditCommand(Ref<AssetEditSession> session) : _session(std::move(session)) {}
            void Execute() final;
            void Undo() final;
            Ref<AssetEditSession> GetEditSession() const { return _session; }
            u64 BeforeRevision() const { return _before_revision; }
            u64 AfterRevision() const { return _after_revision; }
        protected:
            virtual bool ApplyEdit(bool is_redo) = 0;
            virtual bool UndoEdit() = 0;
            bool PublishWorking();
            Ref<AssetEditSession> _session;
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
                : AssetEditCommand(std::move(session)), _before(std::move(before)), _after(std::move(after)), _name(std::move(name)) {}
            const String &ToString() const final { return _name; }
        protected:
            bool ApplyEdit(bool is_redo) override { return !is_redo || ApplyAssetObjectSnapshot(_session, _after); }
            bool UndoEdit() override { return ApplyAssetObjectSnapshot(_session, _before); }
        private:
            String _before;
            String _after;
            String _name;
        };
#define DECLARE_COMMAND(name)                                             \
public:                                                                   \
    [[nodiscard]] const String &ToString() const final { return s_name; } \
                                                                          \
private:                                                                  \
    inline static String s_name = #name;

        class TransformCommand : public ICommand
        {
            DECLARE_COMMAND(Transform)
        public:
            TransformCommand(Vector<String> &&obj_names, Vector<ECS::TransformComponent *> &&comps, Vector<Transform> &&old_transforms);
            TransformCommand(const String &obj_name, ECS::TransformComponent *comp, const Transform &old_transf);

            void Execute() override;

            void Undo() override;

        private:
            std::vector<String> _obj_names;
            std::vector<ECS::TransformComponent *> _comps;
            std::vector<Transform> _old_transforms;
            std::vector<Transform> _new_transforms;
        };


        class SceneQueuedCommand : public ICommand
        {
        public:
            SceneQueuedCommand(SceneManagement::Scene *scene, Scope<SceneManagement::ISceneCommand> command);
            ~SceneQueuedCommand() override;
            SceneQueuedCommand(SceneQueuedCommand &&other) noexcept;
            SceneQueuedCommand &operator=(SceneQueuedCommand &&other) noexcept;

            void Execute() override;

            void Undo() override;

            [[nodiscard]] const String &ToString() const override;

        private:
            SceneManagement::Scene *_scene = nullptr;
            Scope<SceneManagement::ISceneCommand> _command;
        };

        // Foliage brush stroke: stores only touched chunk slices before/after the stroke.
        class FoliageStrokeCommand final : public ICommand
        {
        public:
            FoliageStrokeCommand(SceneManagement::Scene *scene, ECS::Entity entity, Guid entity_guid,
                                 Vector<FoliageChunkSnapshot> before, Vector<FoliageChunkSnapshot> after,
                                 u64 before_revision, u64 after_revision);
            void Execute() override;
            void Undo() override;
            const String &ToString() const override;
            u64 BeforeRevision() const { return _before_revision; }
            u64 AfterRevision() const { return _after_revision; }
            const Vector<FoliageChunkSnapshot> &BeforeSnapshots() const { return _before; }
            const Vector<FoliageChunkSnapshot> &AfterSnapshots() const { return _after; }

        private:
            bool Apply(bool undo);

            SceneManagement::Scene *_scene = nullptr;
            ECS::Entity _entity = ECS::kInvalidEntity;
            Guid _entity_guid = Guid::EmptyGuid();
            Vector<FoliageChunkSnapshot> _before;
            Vector<FoliageChunkSnapshot> _after;
            u64 _before_revision = 0u;
            u64 _after_revision = 0u;
        };

        class Undo
        {
        };
        class CommandManager
        {
        public:
            Delegate<>::EventView BeforeHistoryChange() { return _before_history_change.GetEventView(); }
            void ExecuteCommand(std::unique_ptr<ICommand> command);

            void Undo();

            void Redo();
            const List<ICommand *> &UndoViews() const { return _undo_views; }
        private:
            Delegate<> _before_history_change;
            std::stack<std::unique_ptr<ICommand>> m_UndoStack;
            std::stack<std::unique_ptr<ICommand>> m_RedoStack;
            List<ICommand *> _undo_views;
        };
        extern CommandManager *g_pCommandMgr;
    }// namespace Editor

}// namespace Ailu


#endif//AILU_UNDO_H
