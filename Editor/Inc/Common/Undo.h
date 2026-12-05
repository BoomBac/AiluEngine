//
// Created by 22292 on 2024/7/13.
//

#ifndef AILU_UNDO_H
#define AILU_UNDO_H

#include "Framework/Common/Log.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/ResourceMgr.h"
#include "Objects/JsonArchive.h"
#include "Scene/Component.h"
#include "Scene/Scene.h"
#include "Scene/SceneCommand.h"
#include "Framework/Core/Delegate.h"
#include <stack>

namespace Ailu
{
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
            void Execute() final
            {
                if (!_session || !_session->_working)
                {
                    return;
                }
                const u64 before = ResourceMgr::Get().Authoring().EditState(_session->_guid)._revision;
                if (!ApplyEdit(_has_executed) || !PublishWorking())
                {
                    return;
                }
                if (!_has_executed)
                {
                    _before_revision = before;
                    _after_revision = _session->_edit_revision;
                    _has_executed = true;
                }
                else
                {
                    ResourceMgr::Get().Authoring().RestoreRevision(_session->_guid, _after_revision);
                    _session->_edit_revision = _after_revision;
                }
            }
            void Undo() final
            {
                if (_session && _has_executed && UndoEdit() && PublishWorking())
                {
                    ResourceMgr::Get().Authoring().RestoreRevision(_session->_guid, _before_revision);
                    _session->_edit_revision = _before_revision;
                }
            }
            Ref<AssetEditSession> GetEditSession() const { return _session; }
            u64 BeforeRevision() const { return _before_revision; }
            u64 AfterRevision() const { return _after_revision; }
        protected:
            virtual bool ApplyEdit(bool is_redo) = 0;
            virtual bool UndoEdit() = 0;
            bool PublishWorking()
            {
                String error;
                if (!ResourceMgr::Get().Authoring().PublishEdit(*_session, error))
                {
                    LOG_ERROR("Asset undo publication failed: {}", error);
                    return false;
                }
                return true;
            }
            Ref<AssetEditSession> _session;
            u64 _before_revision = 0u;
            u64 _after_revision = 0u;
            bool _has_executed = false;
        };

        inline String CaptureAssetObject(const Ref<AssetEditSession> &session)
        {
            if (!session || !session->_working)
            {
                return {};
            }
            Object *object = session->_working.get();
            JsonArchive archive;
            for (const Type *type = object->GetType(); type != nullptr && type != Object::StaticType(); type = type->BaseType())
            {
                for (const PropertyInfo &property : type->GetProperties())
                {
                    property.Serialize(object, archive);
                }
            }
            return archive.SaveToString();
        }

        inline bool ApplyAssetObjectSnapshot(const Ref<AssetEditSession> &session, const String &snapshot)
        {
            if (!session || !session->_working || snapshot.empty())
            {
                return false;
            }
            JsonArchive archive;
            if (!archive.LoadFromString(snapshot))
            {
                return false;
            }
            Object *object = session->_working.get();
            for (const Type *type = object->GetType(); type != nullptr && type != Object::StaticType(); type = type->BaseType())
            {
                for (const PropertyInfo &property : type->GetProperties())
                {
                    property.Deserialize(object, archive);
                }
            }
            return true;
        }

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
            TransformCommand(Vector<String> &&obj_names, Vector<ECS::TransformComponent *> &&comps, Vector<Transform> &&old_transforms)
                : _obj_names(obj_names), _comps(comps), _old_transforms(old_transforms)
            {
                for (auto *comp: _comps)
                {
                    _new_transforms.push_back(comp->_local_transform);
                }
            }
            TransformCommand(const String &obj_name,ECS::TransformComponent *comp, const Transform &old_transf)
            {
                _obj_names.emplace_back(obj_name);
                _comps.emplace_back(comp);
                _old_transforms.emplace_back(old_transf);
                _new_transforms.emplace_back(comp->_local_transform);
            }

            void Execute() override
            {
                for (size_t i = 0; i < _comps.size(); ++i)
                {
                    if (_comps[i]->SetLocalTransform(_new_transforms[i]))
                        _comps[i]->ResetRenderInterpolation();
                    LOG_INFO("Exe or redo {} on obj {}", s_name, _obj_names[i]);
                }
            }

            void Undo() override
            {
                for (size_t i = 0; i < _comps.size(); ++i)
                {
                    if (_comps[i]->SetLocalTransform(_old_transforms[i]))
                        _comps[i]->ResetRenderInterpolation();
                    LOG_INFO("Undo {} on obj {}", s_name, _obj_names[i]);
                }
            }

        private:
            std::vector<String> _obj_names;
            std::vector<ECS::TransformComponent *> _comps;
            std::vector<Transform> _old_transforms;
            std::vector<Transform> _new_transforms;
        };


        class SceneQueuedCommand : public ICommand
        {
        public:
            SceneQueuedCommand(SceneManagement::Scene *scene, Scope<SceneManagement::ISceneCommand> command)
                : _scene(scene), _command(std::move(command))
            {
            }

            void Execute() override
            {
                if (_scene != nullptr && _command != nullptr)
                    _scene->EnqueueSceneCommand(_command.get(), false);
            }

            void Undo() override
            {
                if (_scene != nullptr && _command != nullptr)
                    _scene->EnqueueSceneCommand(_command.get(), true);
            }

            [[nodiscard]] const String &ToString() const override
            {
                if (_command != nullptr)
                    return _command->ToString();
                static String empty = "SceneCommand";
                return empty;
            }

        private:
            SceneManagement::Scene *_scene = nullptr;
            Scope<SceneManagement::ISceneCommand> _command;
        };

        class Undo
        {
        };
        class CommandManager
        {
        public:
            Delegate<>::EventView BeforeHistoryChange() { return _before_history_change.GetEventView(); }
            void ExecuteCommand(std::unique_ptr<ICommand> command)
            {
                command->Execute();
                _undo_views.push_back(command.get());
                m_UndoStack.push(std::move(command));
                // Clear the redo stack
                while (!m_RedoStack.empty())
                    m_RedoStack.pop();
            }

            void Undo()
            {
                _before_history_change.Invoke();
                if (!m_UndoStack.empty())
                {
                    auto command = std::move(m_UndoStack.top());
                    m_UndoStack.pop();
                    _undo_views.pop_front();
                    command->Undo();
                    m_RedoStack.push(std::move(command));
                }
            }

            void Redo()
            {
                _before_history_change.Invoke();
                if (!m_RedoStack.empty())
                {
                    auto command = std::move(m_RedoStack.top());
                    m_RedoStack.pop();
                    command->Execute();
                    _undo_views.push_back(command.get());
                    m_UndoStack.push(std::move(command));
                }
            }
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
