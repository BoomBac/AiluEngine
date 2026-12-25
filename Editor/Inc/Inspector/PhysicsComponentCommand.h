#pragma once
#include "Scene/Scene.h"
#include "Automation/AutomationCommand.h"
#include "Scene/Components/Physics3DComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include <optional>

namespace Ailu::Editor
{
    // Configuration only: undo never resurrects an SDK handle or an instantaneous velocity/force.
    template<typename TComponent> class PhysicsComponentCommand final : public IEditorCommand
    {
    public:
        PhysicsComponentCommand(const Ref<SceneManagement::Scene> &scene, ECS::Entity entity, bool add)
            : _scene(scene), _add(add), _name(add ? "Add Physics Component" : "Remove Physics Component")
        {
            if (const auto *guid = scene->FindEntityGuid(entity)) _guid = *guid;
            if (const auto *component = scene->GetRegister().GetComponent<TComponent>(entity))
            {
                _before = *component;
                _enabled = scene->GetRegister().IsComponentEnabled<TComponent>(entity);
                if constexpr (std::is_same_v<TComponent, ECS::CRigidBody>)
                {
                    _before->_velocity = _before->_angular_velocity = Vector3f::kZero;
                    _before->_force = _before->_torque = Vector3f::kZero;
                    _before->_inertia = 1.0f;
                }
            }
        }
        EditorCommandResult Validate(EditorCommandContext &context) override
        {
            const auto scene = _scene.lock();
            if (scene == nullptr || _guid.IsEmpty() || (context._scene != nullptr && context._scene != scene.get()))
                return {false, "scene_revision_conflict", "The original physics target is unavailable"};
            const auto entity = scene->FindEntity(_guid);
            if (!scene->IsValidEntity(entity) || scene->IsEntityPendingDelete(entity))
                return {false, "scene_revision_conflict", "The original physics target is unavailable"};
            return {true, {}, {}};
        }
        EditorCommandResult Execute(EditorCommandContext &) override { return Apply(_add); }
        EditorCommandResult Undo(EditorCommandContext &) override { return Apply(!_add); }
        EditorCommandResult Execute()
        {
            EditorCommandContext context;
            return Execute(context);
        }
        EditorCommandResult Undo()
        {
            EditorCommandContext context;
            return Undo(context);
        }
        StringView Name() const override { return StringView(_name); }
    private:
        EditorCommandResult Apply(bool present)
        {
            const auto scene = _scene.lock();
            if (scene == nullptr || _guid.IsEmpty())
                return {false, "scene_revision_conflict", "The original physics target is unavailable"};
            const auto entity = scene->FindEntity(_guid);
            if (!scene->IsValidEntity(entity) || scene->IsEntityPendingDelete(entity))
                return {false, "scene_revision_conflict", "The original physics target is unavailable"};
            auto &registry = scene->GetRegister();
            if (present)
            {
                if (registry.HasComponent<TComponent>(entity))
                    return {true, {}, {}};
                registry.AddComponent<TComponent>(entity);
                if (_before) *registry.GetComponent<TComponent>(entity) = *_before;
                registry.SetComponentEnabled<TComponent>(entity, _enabled);
            }
            else
            {
                if (!registry.HasComponent<TComponent>(entity))
                    return {true, {}, {}};
                registry.RemoveComponent<TComponent>(entity);
            }
            scene->MarkStructureChanged();
            return {true, {}, {}};
        }
        Weak<SceneManagement::Scene> _scene;
        Guid _guid;
        std::optional<TComponent> _before;
        bool _add;
        bool _enabled = true;
        String _name;
    };
}
