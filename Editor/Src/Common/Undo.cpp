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
#include "Terrain/TerrainAuthoring.h"
#include "Terrain/TerrainEditSession.h"

#include <format>

namespace Ailu::Editor
{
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

    Vector<const IEditorCommand *> EditorCommandManager::UndoViews() const
    {
        Vector<const IEditorCommand *> views;
        views.reserve(_undo_stack.size());
        for (const auto &command : _undo_stack)
            views.push_back(command.get());
        return views;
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
            const bool state_restored = restored == result._details.end() || !restored->second.IsBool() ||
                std::get<bool>(restored->second.StorageRef());
            if (!state_restored)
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
        _before_history_change.Invoke();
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
        _after_history_navigation.Invoke();
        return result;
    }

    EditorCommandResult EditorCommandManager::Redo()
    {
        _before_history_change.Invoke();
        if (_redo_stack.empty())
            return {false, AutomationErrors::kCommandFailed, "nothing to redo"};
        auto command = std::move(_redo_stack.back());
        _redo_stack.pop_back();

        EditorCommandContext context = MakeContext();
        EditorCommandResult result = command->Execute(context);
        if (!result._success)
        {
            const auto restored = result._details.find("state_restored");
            const bool state_restored = restored == result._details.end() || !restored->second.IsBool() ||
                std::get<bool>(restored->second.StorageRef());
            if (!state_restored)
            {
                _undo_stack.push_back(std::move(command));
                _redo_stack.clear();
            }
            else
            {
                _redo_stack.push_back(std::move(command));
            }
            return result;
        }

        AutomationPropertyChangedEvent event;
        if (command->GetPropertyChange(event))
            _on_property_changed.Invoke(event);

        _undo_stack.push_back(std::move(command));
        _after_history_navigation.Invoke();
        return result;
    }

    AssetEditCommand::AssetEditCommand(Ref<AssetEditSession> session, String name)
        : _session(std::move(session)), _name(std::move(name))
    {
    }

    EditorCommandResult AssetEditCommand::Validate(EditorCommandContext &)
    {
        if (!_session || !_session->_working)
            return {false, "asset_edit_unavailable", "Asset edit session is unavailable"};
        return {true, {}, {}};
    }

    EditorCommandResult AssetEditCommand::Execute(EditorCommandContext &)
    {
        if (!_session || !_session->_working)
            return {false, "asset_edit_unavailable", "Asset edit session is unavailable"};
        const u64 before = AssetSystem::Get().Authoring().EditState(_session->_guid)._revision;
        if (!ApplyEdit(_has_executed))
            return {false, "asset_edit_failed", "Failed to apply asset edit"};
        String error;
        if (!PublishWorking(&error))
            return {false, "asset_edit_publish_failed", error.empty() ? "Asset edit publication failed" : error};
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
        return {true, {}, {}};
    }

    EditorCommandResult AssetEditCommand::Undo(EditorCommandContext &)
    {
        if (!_session || !_session->_working || !_has_executed)
            return {false, "asset_edit_unavailable", "Asset edit session is unavailable"};
        if (!UndoEdit())
            return {false, "asset_edit_failed", "Failed to restore asset edit"};
        String error;
        if (!PublishWorking(&error))
            return {false, "asset_edit_publish_failed", error.empty() ? "Asset edit publication failed" : error};
        AssetSystem::Get().Authoring().RestoreRevision(_session->_guid, _before_revision);
        _session->_edit_revision = _before_revision;
        return {true, {}, {}};
    }

    bool AssetEditCommand::PublishWorking(String *error)
    {
        String publication_error;
        if (!AssetSystem::Get().Authoring().PublishEdit(*_session, publication_error))
        {
            LOG_ERROR("Asset undo publication failed: {}", publication_error);
            if (error != nullptr)
                *error = std::move(publication_error);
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

    TransformCommand::TransformCommand(SceneManagement::Scene &scene, ECS::Entity entity, const Transform &old_transform)
        : _scene_lifetime(scene.LifetimeReference()), _old_transform(old_transform), _new_transform(old_transform)
    {
        if (const Guid *guid = scene.FindEntityGuid(entity))
            _entity_guid = *guid;
        if (const auto *component = scene.GetRegister().GetComponent<ECS::TransformComponent>(entity))
            _new_transform = component->_local_transform;
    }

    EditorCommandResult TransformCommand::Validate(EditorCommandContext &context)
    {
        const auto lifetime = _scene_lifetime.lock();
        auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
        if (scene == nullptr || _entity_guid.IsEmpty() ||
            (context._scene != nullptr && context._scene != scene))
            return {false, "scene_revision_conflict", "The original Transform target is unavailable"};
        const auto entity = scene->FindEntity(_entity_guid);
        if (!scene->IsValidEntity(entity) || scene->IsEntityPendingDelete(entity) ||
            scene->GetRegister().GetComponent<ECS::TransformComponent>(entity) == nullptr)
            return {false, "scene_revision_conflict", "The original Transform target is unavailable"};
        return {true, {}, {}};
    }

    EditorCommandResult TransformCommand::Execute(EditorCommandContext &)
    {
        return Apply(_new_transform);
    }

    EditorCommandResult TransformCommand::Undo(EditorCommandContext &)
    {
        return Apply(_old_transform);
    }

    EditorCommandResult TransformCommand::Apply(const Transform &transform)
    {
        const auto lifetime = _scene_lifetime.lock();
        auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
        if (scene == nullptr || _entity_guid.IsEmpty())
            return {false, "scene_revision_conflict", "The original Transform target is unavailable"};
        const auto entity = scene->FindEntity(_entity_guid);
        auto *component = scene->IsValidEntity(entity) && !scene->IsEntityPendingDelete(entity) ?
            scene->GetRegister().GetComponent<ECS::TransformComponent>(entity) : nullptr;
        if (component == nullptr)
            return {false, "scene_revision_conflict", "The original Transform target is unavailable"};
        if (component->SetLocalTransform(transform))
            component->ResetRenderInterpolation();
        scene->MarkEdited();
        return {true, {}, {}};
    }

    SceneQueuedCommand::SceneQueuedCommand(SceneManagement::Scene &scene, Scope<SceneManagement::ISceneCommand> command)
        : _scene_lifetime(scene.LifetimeReference()), _command(std::move(command))
    {
    }

    SceneQueuedCommand::~SceneQueuedCommand() = default;
    SceneQueuedCommand::SceneQueuedCommand(SceneQueuedCommand &&other) noexcept = default;
    SceneQueuedCommand &SceneQueuedCommand::operator=(SceneQueuedCommand &&other) noexcept = default;

    EditorCommandResult SceneQueuedCommand::Validate(EditorCommandContext &context)
    {
        if (_command == nullptr)
            return {false, "scene_command_invalid", "Scene command is unavailable"};
        const auto lifetime = _scene_lifetime.lock();
        auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
        if (scene == nullptr || (context._scene != nullptr && context._scene != scene))
            return {false, "scene_revision_conflict", "The original Scene is unavailable"};
        return {true, {}, {}};
    }

    EditorCommandResult SceneQueuedCommand::Execute(EditorCommandContext &)
    {
        return Apply(false);
    }

    EditorCommandResult SceneQueuedCommand::Undo(EditorCommandContext &)
    {
        return Apply(true);
    }

    EditorCommandResult SceneQueuedCommand::Apply(bool undo)
    {
        if (_command == nullptr)
            return {false, "scene_command_invalid", "Scene command is unavailable"};
        const auto lifetime = _scene_lifetime.lock();
        auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
        if (scene == nullptr)
            return {false, "scene_revision_conflict", "The original Scene is unavailable"};
        scene->EnqueueSceneCommand(_command.get(), undo);
        return {true, {}, {}};
    }

    StringView SceneQueuedCommand::Name() const
    {
        return _command != nullptr ? StringView(_command->ToString()) : StringView("SceneCommand");
    }

    FoliageStrokeCommand::FoliageStrokeCommand(SceneManagement::Scene &scene, ECS::Entity entity, Guid entity_guid,
                                               Vector<FoliageChunkSnapshot> before, Vector<FoliageChunkSnapshot> after,
                                               u64 before_revision, u64 after_revision)
        : _scene_lifetime(scene.LifetimeReference()), _entity(entity), _entity_guid(std::move(entity_guid)),
          _before(std::move(before)), _after(std::move(after)), _before_revision(before_revision),
          _after_revision(after_revision)
    {
    }

    EditorCommandResult FoliageStrokeCommand::Validate(EditorCommandContext &context)
    {
        const auto lifetime = _scene_lifetime.lock();
        auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
        if (scene == nullptr || (context._scene != nullptr && context._scene != scene))
            return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
        if (!scene->IsValidEntity(_entity) || scene->IsEntityPendingDelete(_entity))
            return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
        const Guid *guid = scene->FindEntityGuid(_entity);
        if (guid == nullptr || *guid != _entity_guid ||
            scene->GetRegister().GetComponent<ECS::FoliageComponent>(_entity) == nullptr)
            return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
        return {true, {}, {}};
    }

    EditorCommandResult FoliageStrokeCommand::Execute(EditorCommandContext &)
    {
        return Apply(false);
    }

    EditorCommandResult FoliageStrokeCommand::Undo(EditorCommandContext &)
    {
        return Apply(true);
    }

    EditorCommandResult FoliageStrokeCommand::Execute()
    {
        EditorCommandContext context;
        return Execute(context);
    }

    EditorCommandResult FoliageStrokeCommand::Undo()
    {
        EditorCommandContext context;
        return Undo(context);
    }

    EditorCommandResult FoliageStrokeCommand::Apply(bool undo)
    {
        const auto lifetime = _scene_lifetime.lock();
        auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
        if (scene == nullptr || !scene->IsValidEntity(_entity) || scene->IsEntityPendingDelete(_entity))
            return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
        const Guid *guid = scene->FindEntityGuid(_entity);
        auto *component = scene->GetRegister().GetComponent<ECS::FoliageComponent>(_entity);
        if (guid == nullptr || *guid != _entity_guid || component == nullptr)
            return {false, "scene_revision_conflict", "The original Foliage target is unavailable"};
        const auto &snapshots = undo ? _before : _after;
        const u64 revision = undo ? _before_revision : _after_revision;
        if (!ApplyFoliageChunkSnapshots(*component, snapshots, revision))
            return {false, "foliage_restore_failed", "Failed to restore Foliage chunk snapshots"};
        scene->MarkDocumentEdited();
        return {true, {}, {}};
    }
}// namespace Ailu::Editor
