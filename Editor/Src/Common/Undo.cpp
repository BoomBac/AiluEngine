#include "Common/Undo.h"
#include "Assets/AssetEditor.h"
#include "Framework/Common/AssetSystem.h"
#include "Framework/Common/Log.h"
#include "Objects/JsonArchive.h"
#include "Objects/Type.h"
#include "Scene/Components/CoreComponents.h"
#include "Scene/Components/FoliageComponents.h"
#include "Scene/Scene.h"
#include "Scene/SceneCommand.h"

namespace Ailu::Editor
{
    void AssetEditCommand::Execute()
    {
        if (!_session || !_session->_working)
        {
            return;
        }
        const u64 before = AssetSystem::Get().Authoring().EditState(_session->_guid)._revision;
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
            AssetSystem::Get().Authoring().RestoreRevision(_session->_guid, _after_revision);
            _session->_edit_revision = _after_revision;
        }
    }

    void AssetEditCommand::Undo()
    {
        if (_session && _has_executed && UndoEdit() && PublishWorking())
        {
            AssetSystem::Get().Authoring().RestoreRevision(_session->_guid, _before_revision);
            _session->_edit_revision = _before_revision;
        }
    }

    bool AssetEditCommand::PublishWorking()
    {
        String error;
        if (!AssetSystem::Get().Authoring().PublishEdit(*_session, error))
        {
            LOG_ERROR("Asset undo publication failed: {}", error);
            return false;
        }
        return true;
    }

    String CaptureAssetObject(const Ref<AssetEditSession> &session)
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

    bool ApplyAssetObjectSnapshot(const Ref<AssetEditSession> &session, const String &snapshot)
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

    TransformCommand::TransformCommand(Vector<String> &&obj_names, Vector<ECS::TransformComponent *> &&comps, Vector<Transform> &&old_transforms)
        : _obj_names(obj_names), _comps(comps), _old_transforms(old_transforms)
    {
        for (auto *comp : _comps)
        {
            _new_transforms.push_back(comp->_local_transform);
        }
    }

    TransformCommand::TransformCommand(const String &obj_name, ECS::TransformComponent *comp, const Transform &old_transf)
    {
        _obj_names.emplace_back(obj_name);
        _comps.emplace_back(comp);
        _old_transforms.emplace_back(old_transf);
        _new_transforms.emplace_back(comp->_local_transform);
    }

    void TransformCommand::Execute()
    {
        for (size_t i = 0; i < _comps.size(); ++i)
        {
            if (_comps[i]->SetLocalTransform(_new_transforms[i]))
                _comps[i]->ResetRenderInterpolation();
            LOG_INFO("Exe or redo {} on obj {}", s_name, _obj_names[i]);
        }
    }

    void TransformCommand::Undo()
    {
        for (size_t i = 0; i < _comps.size(); ++i)
        {
            if (_comps[i]->SetLocalTransform(_old_transforms[i]))
                _comps[i]->ResetRenderInterpolation();
            LOG_INFO("Undo {} on obj {}", s_name, _obj_names[i]);
        }
    }

    SceneQueuedCommand::SceneQueuedCommand(SceneManagement::Scene *scene, Scope<SceneManagement::ISceneCommand> command)
        : _scene(scene), _command(std::move(command))
    {
    }

    void SceneQueuedCommand::Execute()
    {
        if (_scene != nullptr && _command != nullptr)
            _scene->EnqueueSceneCommand(_command.get(), false);
    }

    void SceneQueuedCommand::Undo()
    {
        if (_scene != nullptr && _command != nullptr)
            _scene->EnqueueSceneCommand(_command.get(), true);
    }

    const String &SceneQueuedCommand::ToString() const
    {
        if (_command != nullptr)
            return _command->ToString();
        static String empty = "SceneCommand";
        return empty;
    }

    void CommandManager::ExecuteCommand(std::unique_ptr<ICommand> command)
    {
        command->Execute();
        _undo_views.push_back(command.get());
        m_UndoStack.push(std::move(command));
        // Clear the redo stack
        while (!m_RedoStack.empty())
            m_RedoStack.pop();
    }

    void CommandManager::Undo()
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

    void CommandManager::Redo()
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

    FoliageStrokeCommand::FoliageStrokeCommand(SceneManagement::Scene *scene, ECS::Entity entity, Guid entity_guid,
                                               Vector<FoliageChunkSnapshot> before, Vector<FoliageChunkSnapshot> after,
                                               u64 before_revision, u64 after_revision)
        : _scene(scene), _entity(entity), _entity_guid(std::move(entity_guid)), _before(std::move(before)),
          _after(std::move(after)), _before_revision(before_revision), _after_revision(after_revision)
    {
    }

    bool FoliageStrokeCommand::Apply(bool undo)
    {
        if (_scene == nullptr || !_scene->IsValidEntity(_entity))
            return false;
        const Guid *entity_guid = _scene->FindEntityGuid(_entity);
        if (entity_guid == nullptr || *entity_guid != _entity_guid)
            return false;
        auto *component = _scene->GetRegister().GetComponent<ECS::FoliageComponent>(_entity);
        if (component == nullptr)
            return false;
        const auto &snapshots = undo ? _before : _after;
        const u64 revision = undo ? _before_revision : _after_revision;
        if (!ApplyFoliageChunkSnapshots(*component, snapshots, revision))
            return false;
        _scene->MarkDocumentEdited();
        return true;
    }

    void FoliageStrokeCommand::Execute()
    {
        Apply(false);
    }

    void FoliageStrokeCommand::Undo()
    {
        Apply(true);
    }

    const String &FoliageStrokeCommand::ToString() const
    {
        static String s_name = "FoliageStroke";
        return s_name;
    }

    SceneQueuedCommand::~SceneQueuedCommand() = default;
    SceneQueuedCommand::SceneQueuedCommand(SceneQueuedCommand &&other) noexcept = default;
    SceneQueuedCommand &SceneQueuedCommand::operator=(SceneQueuedCommand &&other) noexcept = default;
}
