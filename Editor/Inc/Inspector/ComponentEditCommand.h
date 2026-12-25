#pragma once
#ifndef INSPECTOR_COMPONENTEDITCOMMAND_H
#define INSPECTOR_COMPONENTEDITCOMMAND_H

#include "Automation/AutomationCommand.h"
#include "Framework/Core/SmartPtr.h"
#include "Framework/Core/String.h"
#include "Framework/Core/Types.h"
#include "Framework/Common/KeyCode.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Scene.h"
#include "Scene/SceneLifetimeReference.h"
#include <any>
#include <functional>
#include <memory>
#include <type_traits>
#include <utility>

namespace Ailu::UI
{
    class UIElement;
}

namespace Ailu::Editor
{
    template<typename T>
    inline constexpr bool kComparableComponentState =
        requires(const T &lhs, const T &rhs) { lhs == rhs; } &&
        !requires(const T &value) { value.begin(); value.end(); };

    // Restores a previously captured component/asset state for one entity. Never holds raw component pointers.
    class ComponentStateCommand final : public IEditorCommand
    {
    public:
        using RestoreFn = std::function<bool(SceneManagement::Scene &, ECS::Entity, const std::any &)>;

        ComponentStateCommand(std::weak_ptr<SceneManagement::SceneLifetimeReference> lifetime, Guid entity_guid,
                              String name, RestoreFn restore, std::any before, std::any after,
                              bool mark_scene_dirty = true);
        EditorCommandResult Validate(EditorCommandContext &context) override;
        EditorCommandResult Execute(EditorCommandContext &context) override;
        EditorCommandResult Undo(EditorCommandContext &context) override;
        StringView Name() const override { return StringView(_name); }
        void MergeAfter(std::any after) { _after = std::move(after); }

    private:
        EditorCommandResult Apply(bool undo);
        std::weak_ptr<SceneManagement::SceneLifetimeReference> _lifetime;
        Guid _entity_guid = Guid::EmptyGuid();
        String _name;
        RestoreFn _restore;
        std::any _before;
        std::any _after;
        bool _initially_applied = true;
        bool _mark_scene_dirty = true;
    };

    // Per-editor-component edit coalescing session. Owns at most one pending continuous edit.
    class ComponentEditSession final : public NonCopyable
    {
    public:
        ComponentEditSession();
        ~ComponentEditSession();

        void Begin(const ComponentEditorContext &context);
        void BindContent(UI::UIElement *root);
        void FinishEdit();
        std::function<void()> MakeFinishCallback();
        bool Submit(const ComponentEditorContext &context, String key, String label,
                    ComponentStateCommand::RestoreFn restore, std::any before, std::any after, bool continuous,
                    bool mark_scene_dirty = true);

    private:
        void BindControl(UI::UIElement *element);
        Scope<ComponentStateCommand> _pending_command;
        String _pending_key;
        std::function<void()> _request_rebuild;
        u32 _history_subscription = 0u;
        u32 _navigation_subscription = 0u;
        std::shared_ptr<u8> _lifetime_token;
        bool _bound = false;
    };

    // Captures before/after state around a callback mutation already applied to the live component.
    template<typename TComponent, typename TState, typename TRead, typename TWrite, typename TMutate>
    bool ApplyComponentEdit(ComponentEditSession &session, const ComponentEditorContext &context,
                            const String &key, const String &label, bool continuous,
                            TRead read, TWrite write, TMutate &&mutate)
    {
        if (context._scene == nullptr || (context._is_current && !context._is_current()))
            return false;
        auto *component = context._scene->GetRegister().template GetComponent<TComponent>(context._entity);
        if (component == nullptr)
            return false;
        TState before = read(*component);
        if (!mutate(*component))
            return false;
        TState after = read(*component);
        if constexpr (kComparableComponentState<TState>)
        {
            if (before == after)
                return false;
        }
        auto restore = [write](SceneManagement::Scene &scene, ECS::Entity entity, const std::any &state) -> bool
        {
            auto *target = scene.GetRegister().template GetComponent<TComponent>(entity);
            const auto *value = std::any_cast<TState>(&state);
            if (target == nullptr || value == nullptr)
                return false;
            write(*target, *value);
            return true;
        };
        const bool submitted = session.Submit(context, key, label, std::move(restore), std::any(std::move(before)),
                                              std::any(std::move(after)), continuous, true);
        if (submitted)
            context._scene->MarkEdited();
        return submitted;
    }

    template<typename TComponent, typename TMember, typename TAdjust>
    bool EditComponentMember(ComponentEditSession &session, const ComponentEditorContext &context,
                             const String &key, const String &label, bool continuous,
                             TMember TComponent::*member, TAdjust &&adjust)
    {
        using TState = std::decay_t<TMember>;
        return ApplyComponentEdit<TComponent, TState>(
            session, context, key, label, continuous,
            [member](const TComponent &component) -> TState { return component.*member; },
            [member](TComponent &component, const TState &value) { component.*member = value; },
            [member, adjust = std::forward<TAdjust>(adjust)](TComponent &component) -> bool
            {
                auto &field = component.*member;
                const TState before = field;
                adjust(field);
                if constexpr (kComparableComponentState<TState>)
                    return !(before == field);
                else
                    return true;
            });
    }

    template<typename TComponent, typename TMutate>
    bool EditComponentSnapshot(ComponentEditSession &session, const ComponentEditorContext &context,
                               const String &key, const String &label, bool continuous, TMutate &&mutate)
    {
        return ApplyComponentEdit<TComponent, TComponent>(
            session, context, key, label, continuous,
            [](const TComponent &component) -> TComponent { return component; },
            [](TComponent &component, const TComponent &state) { component = state; },
            [mutate = std::forward<TMutate>(mutate)](TComponent &component) -> bool { return mutate(component); });
    }
}// namespace Ailu::Editor
#endif// INSPECTOR_COMPONENTEDITCOMMAND_H
