#include "Inspector/ComponentEditors/RigidBody2DComponentEditor.h"

#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Physics/2D/Physics2DComponents.h"

namespace Ailu::Editor
{
    void RigidBody2DComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::RigidBody2DComponent>();
        if (component == nullptr || context._content == nullptr)
            return;

        const ComponentEditorContext editor_context = context;
        const Vector<String> body_types{"Static", "Kinematic", "Dynamic"};
        auto type_dropdown = AddDropdownRow(context._content, "Body Type", body_types);
        type_dropdown->SetSelectedIndex(static_cast<i32>(component->_type));
        type_dropdown->_on_selected_changed += [editor_context](i32 index) {
            if (auto *rb = editor_context.ResolveComponent<ECS::RigidBody2DComponent>(); rb != nullptr)
            {
                rb->_type = static_cast<ECS::EBody2DType>(index);
                editor_context.MarkSceneDirty();
            }
        };
        AddFloatInputRow(context._content, "Gravity Scale", std::format("{:.2f}", component->_gravity_scale),
                         [editor_context](f32 value) {
            if (auto *rb = editor_context.ResolveComponent<ECS::RigidBody2DComponent>(); rb != nullptr)
            {
                rb->_gravity_scale = value;
                editor_context.MarkSceneDirty();
            }
        });
        AddFloatInputRow(context._content, "Linear Damping", std::format("{:.2f}", component->_linear_damping),
                         [editor_context](f32 value) {
            if (auto *rb = editor_context.ResolveComponent<ECS::RigidBody2DComponent>(); rb != nullptr)
            {
                rb->_linear_damping = value;
                editor_context.MarkSceneDirty();
            }
        });
        AddFloatInputRow(context._content, "Angular Damping", std::format("{:.2f}", component->_angular_damping),
                         [editor_context](f32 value) {
            if (auto *rb = editor_context.ResolveComponent<ECS::RigidBody2DComponent>(); rb != nullptr)
            {
                rb->_angular_damping = value;
                editor_context.MarkSceneDirty();
            }
        });
        AddCheckBoxRow(context._content, "Fixed Rotation", component->_fixed_rotation)->_on_click += [editor_context](bool value) {
            if (auto *rb = editor_context.ResolveComponent<ECS::RigidBody2DComponent>(); rb != nullptr)
            {
                rb->_fixed_rotation = value;
                editor_context.MarkSceneDirty();
            }
        };
        AddCheckBoxRow(context._content, "Continuous", component->_continuous)->_on_click += [editor_context](bool value) {
            if (auto *rb = editor_context.ResolveComponent<ECS::RigidBody2DComponent>(); rb != nullptr)
            {
                rb->_continuous = value;
                editor_context.MarkSceneDirty();
            }
        };
        AddCheckBoxRow(context._content, "Allow Sleep", component->_allow_sleep)->_on_click += [editor_context](bool value) {
            if (auto *rb = editor_context.ResolveComponent<ECS::RigidBody2DComponent>(); rb != nullptr)
            {
                rb->_allow_sleep = value;
                editor_context.MarkSceneDirty();
            }
        };
    }
}
