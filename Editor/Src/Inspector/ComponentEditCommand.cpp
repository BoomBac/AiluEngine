#include "Inspector/ComponentEditCommand.h"
#include "UI/Basic.h"
#include "UI/UIElement.h"

namespace Ailu::Editor
{
    ComponentStateCommand::ComponentStateCommand(std::weak_ptr<SceneManagement::SceneLifetimeReference> lifetime,
                                                 Guid entity_guid, String name, RestoreFn restore,
                                                 std::any before, std::any after, bool mark_scene_dirty)
        : _lifetime(std::move(lifetime)), _entity_guid(std::move(entity_guid)), _name(std::move(name)),
          _restore(std::move(restore)), _before(std::move(before)), _after(std::move(after)),
          _mark_scene_dirty(mark_scene_dirty)
    {
    }

    EditorCommandResult ComponentStateCommand::Validate(EditorCommandContext &context)
    {
        const auto lifetime = _lifetime.lock();
        auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
        if (scene == nullptr || _entity_guid.IsEmpty() || (context._scene != nullptr && context._scene != scene))
            return {false, "scene_revision_conflict", "The original component target is unavailable"};
        const auto entity = scene->FindEntity(_entity_guid);
        if (!scene->IsValidEntity(entity) || scene->IsEntityPendingDelete(entity))
            return {false, "scene_revision_conflict", "The original component target is unavailable"};
        return {true, {}, {}};
    }

    EditorCommandResult ComponentStateCommand::Execute(EditorCommandContext &)
    {
        if (_initially_applied)
        {
            _initially_applied = false;
            return {true, {}, {}};
        }
        return Apply(false);
    }

    EditorCommandResult ComponentStateCommand::Undo(EditorCommandContext &)
    {
        return Apply(true);
    }

    EditorCommandResult ComponentStateCommand::Apply(bool undo)
    {
        const auto lifetime = _lifetime.lock();
        auto *scene = lifetime != nullptr ? lifetime->_scene : nullptr;
        if (scene == nullptr || _entity_guid.IsEmpty())
            return {false, "scene_revision_conflict", "The original component target is unavailable"};
        const auto entity = scene->FindEntity(_entity_guid);
        if (!scene->IsValidEntity(entity) || scene->IsEntityPendingDelete(entity))
            return {false, "scene_revision_conflict", "The original component target is unavailable"};
        const auto &state = undo ? _before : _after;
        if (!state.has_value() || !_restore || !_restore(*scene, entity, state))
            return {false, "component_edit_failed", "Failed to restore component state"};
        if (_mark_scene_dirty)
            scene->MarkEdited();
        return {true, {}, {}};
    }

    ComponentEditSession::ComponentEditSession()
        : _lifetime_token(std::make_shared<u8>(0u))
    {
    }

    ComponentEditSession::~ComponentEditSession()
    {
        _lifetime_token.reset();
        if (_history_subscription != 0u)
        {
            EditorCommandManager::Get().BeforeHistoryChange().Unsubscribe(_history_subscription);
            _history_subscription = 0u;
        }
        if (_navigation_subscription != 0u)
        {
            EditorCommandManager::Get().AfterHistoryNavigation().Unsubscribe(_navigation_subscription);
            _navigation_subscription = 0u;
        }
        FinishEdit();
    }

    void ComponentEditSession::Begin(const ComponentEditorContext &context)
    {
        FinishEdit();
        _bound = false;
        _request_rebuild = context._request_rebuild;
        if (_history_subscription == 0u)
        {
            _history_subscription = EditorCommandManager::Get().BeforeHistoryChange().Subscribe(
                [this]() { FinishEdit(); });
        }
        if (_navigation_subscription == 0u)
        {
            _navigation_subscription = EditorCommandManager::Get().AfterHistoryNavigation().Subscribe(
                [this]()
                {
                    // Custom editors keep lightweight UI snapshots; rebuild after Undo/Redo so every control
                    // reflects the restored component/asset values without per-editor Refresh bookkeeping.
                    if (_request_rebuild)
                        _request_rebuild();
                });
        }
    }

    void ComponentEditSession::BindContent(UI::UIElement *root)
    {
        if (_bound)
            return;
        _bound = true;
        BindControl(root);
    }

    void ComponentEditSession::BindControl(UI::UIElement *element)
    {
        if (element == nullptr)
            return;
        if (auto *input = dynamic_cast<UI::InputBlock *>(element))
        {
            input->_on_focus_lost += [this]() { FinishEdit(); };
            input->OnMouseUp() += [this, input](UI::UIEvent &)
            {
                if (!input->IsEditing())
                    FinishEdit();
            };
            input->OnKeyDown() += [this](UI::UIEvent &event)
            {
                if (event._key_code == EKey::kRETURN)
                    FinishEdit();
            };
        }
        else if (auto *slider = dynamic_cast<UI::Slider *>(element))
        {
            slider->OnMouseUp() += [this](UI::UIEvent &) { FinishEdit(); };
        }
        for (const auto &child : element->GetChildren())
            BindControl(child.get());
    }

    void ComponentEditSession::FinishEdit()
    {
        if (_pending_command == nullptr)
            return;
        EditorCommandManager::Get().ExecuteCommand(std::move(_pending_command));
        _pending_command.reset();
        _pending_key.clear();
    }

    std::function<void()> ComponentEditSession::MakeFinishCallback()
    {
        std::weak_ptr<u8> token = _lifetime_token;
        return [this, token]()
        {
            if (!token.expired())
                FinishEdit();
        };
    }

    bool ComponentEditSession::Submit(const ComponentEditorContext &context, String key, String label,
                                      ComponentStateCommand::RestoreFn restore, std::any before, std::any after,
                                      bool continuous, bool mark_scene_dirty)
    {
        if (context._scene == nullptr)
            return false;
        const Guid *guid = context._scene->FindEntityGuid(context._entity);
        if (guid == nullptr || guid->IsEmpty())
            return false;
        if (continuous && _pending_command != nullptr && _pending_key == key)
        {
            _pending_command->MergeAfter(std::move(after));
            return true;
        }
        FinishEdit();
        auto command = MakeScope<ComponentStateCommand>(context._scene->LifetimeReference(), *guid, label,
                                                        std::move(restore), std::move(before), std::move(after),
                                                        mark_scene_dirty);
        if (continuous)
        {
            _pending_command = std::move(command);
            _pending_key = std::move(key);
            return true;
        }
        return EditorCommandManager::Get().ExecuteCommand(std::move(command))._success;
    }
}// namespace Ailu::Editor
