#include "Inspector/ComponentEditors/RigidBody2DComponentEditor.h"

#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Physics/2D/Physics2DComponents.h"
#include <cmath>
#include <format>

namespace Ailu::Editor
{
    void RigidBody2DComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::RigidBody2DComponent>();
        if (component == nullptr || context._content == nullptr)
            return;

        _edit_session.Begin(context);
        const ComponentEditorContext editor_context = context;
        const Vector<String> body_types{"Static", "Kinematic", "Dynamic"};
        auto type_dropdown = AddDropdownRow(context._content, "Body Type", body_types);
        type_dropdown->SetSelectedIndex(static_cast<i32>(component->_type));
        type_dropdown->_on_selected_changed += [this, editor_context](i32 index) {
            EditComponentMember<ECS::RigidBody2DComponent>(_edit_session, editor_context, "type", "Body Type", false,
                &ECS::RigidBody2DComponent::_type, [index](auto &value)
                {
                    if (index >= 0 && index <= 2)
                        value = static_cast<ECS::EBody2DType>(index);
                });
        };
        AddFloatInputRow(context._content, "Gravity Scale", std::format("{:.2f}", component->_gravity_scale),
                         [this, editor_context](f32 value) {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::RigidBody2DComponent>(_edit_session, editor_context, "gravity_scale", "Gravity Scale", true,
                &ECS::RigidBody2DComponent::_gravity_scale, [value](f32 &field) { field = value; });
        });
        AddFloatInputRow(context._content, "Linear Damping", std::format("{:.2f}", component->_linear_damping),
                         [this, editor_context](f32 value) {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::RigidBody2DComponent>(_edit_session, editor_context, "linear_damping", "Linear Damping", true,
                &ECS::RigidBody2DComponent::_linear_damping, [value](f32 &field) { field = value; });
        });
        AddFloatInputRow(context._content, "Angular Damping", std::format("{:.2f}", component->_angular_damping),
                         [this, editor_context](f32 value) {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::RigidBody2DComponent>(_edit_session, editor_context, "angular_damping", "Angular Damping", true,
                &ECS::RigidBody2DComponent::_angular_damping, [value](f32 &field) { field = value; });
        });
        AddCheckBoxRow(context._content, "Fixed Rotation", component->_fixed_rotation)->_on_click += [this, editor_context](bool value) {
            EditComponentMember<ECS::RigidBody2DComponent>(_edit_session, editor_context, "fixed_rotation", "Fixed Rotation", false,
                &ECS::RigidBody2DComponent::_fixed_rotation, [value](bool &field) { field = value; });
        };
        AddCheckBoxRow(context._content, "Continuous", component->_continuous)->_on_click += [this, editor_context](bool value) {
            EditComponentMember<ECS::RigidBody2DComponent>(_edit_session, editor_context, "continuous", "Continuous", false,
                &ECS::RigidBody2DComponent::_continuous, [value](bool &field) { field = value; });
        };
        AddCheckBoxRow(context._content, "Allow Sleep", component->_allow_sleep)->_on_click += [this, editor_context](bool value) {
            EditComponentMember<ECS::RigidBody2DComponent>(_edit_session, editor_context, "allow_sleep", "Allow Sleep", false,
                &ECS::RigidBody2DComponent::_allow_sleep, [value](bool &field) { field = value; });
        };
        _edit_session.BindContent(context._content);
    }
}
