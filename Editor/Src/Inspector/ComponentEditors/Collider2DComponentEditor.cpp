#include "Inspector/ComponentEditors/Collider2DComponentEditor.h"

#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Physics/2D/Physics2DComponents.h"

namespace Ailu::Editor
{
    void Collider2DComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::Collider2DComponent>();
        if (component == nullptr || context._content == nullptr)
            return;

        auto collision_panel = context._content->AddChild<UI::CollapsibleView>("Collision");
        collision_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        collision_panel->SetCollapsed(true);
        auto collision_content = static_cast<UI::VerticalBox *>(
            collision_panel->GetContent()->AddChild<UI::VerticalBox>());
        collision_content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);

        const Vector<String> preset_names{"Default", "Player", "Enemy", "WorldStatic", "WorldDynamic", "Projectile",
                                          "Trigger", "Pickup", "Custom"};
        auto preset_dropdown = AddDropdownRow(collision_content, "Collision Preset", preset_names);
        preset_dropdown->SetSelectedIndex(static_cast<i32>(component->_preset));

        const Vector<String> channel_names{"WorldStatic", "WorldDynamic", "Player", "Enemy", "Projectile", "Trigger",
                                           "Pickup"};
        auto object_type_dropdown = AddDropdownRow(collision_content, "Object Type", channel_names);
        object_type_dropdown->SetSelectedIndex(static_cast<i32>(component->_collision_profile._object_type));

        const Vector<String> response_names{"Ignore", "Overlap", "Block"};
        auto suppress_callbacks = std::make_shared<bool>(false);
        Vector<Array<UI::CheckBox *, 3>> response_checkboxes(channel_names.size());
        for (u32 channel_index = 0u; channel_index < channel_names.size(); ++channel_index)
        {
            UI::HorizontalBox *value_box = nullptr;
            AddPropertyRow(collision_content, channel_names[channel_index], &value_box);
            Array<UI::HorizontalBox *, 3> response_options{};
            for (u32 response_index = 0u; response_index < response_names.size(); ++response_index)
            {
                auto response_option = value_box->AddChild<UI::HorizontalBox>();
                response_options[response_index] = response_option;
                response_option->GetSlotAs<UI::LinearSlot>().Margin(kPropInnerMargin)
                    .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto).FillRate(1.0f);
                auto response_checkbox = response_option->AddChild<UI::CheckBox>();
                response_checkboxes[channel_index][response_index] = response_checkbox;
                response_checkbox->GetSlotAs<UI::LinearSlot>().Margin({0.0f, 0.0f, 4.0f, 0.0f})
                    .SizePolicy(UI::ESizePolicy::kFixed, UI::ESizePolicy::kFixed).Size({16.0f, 16.0f});
                response_option->AddChild<UI::Text>(response_names[response_index])
                    ->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
                response_checkbox->SetChecked(static_cast<u32>(component->_collision_profile.GetResponse(
                    static_cast<ECS::ECollisionChannel2D>(channel_index))) == response_index);
            }
            const ComponentEditorContext editor_context = context;
            for (u32 response_index = 0u; response_index < response_names.size(); ++response_index)
            {
                response_options[response_index]->OnMouseClick() +=
                    [response_checkboxes, editor_context, preset_dropdown, suppress_callbacks, channel_index,
                     response_index](UI::UIEvent &e) {
                    auto *collider = editor_context.ResolveComponent<ECS::Collider2DComponent>();
                    if (collider == nullptr)
                        return;
                    for (u32 option_index = 0u; option_index < response_checkboxes[channel_index].size();
                         ++option_index)
                    {
                        response_checkboxes[channel_index][option_index]->SetChecked(option_index == response_index);
                    }
                    collider->_collision_profile.SetResponse(
                        static_cast<ECS::ECollisionChannel2D>(channel_index),
                        static_cast<ECS::ECollisionResponse2D>(response_index));
                    collider->_preset = ECS::ECollisionPreset2D::kCustom;
                    *suppress_callbacks = true;
                    preset_dropdown->SetSelectedIndex(static_cast<i32>(ECS::ECollisionPreset2D::kCustom));
                    *suppress_callbacks = false;
                    editor_context.MarkSceneDirty();
                    e._is_handled = true;
                };
            }
        }

        const ComponentEditorContext editor_context = context;
        preset_dropdown->_on_selected_changed +=
            [editor_context, object_type_dropdown, response_checkboxes, suppress_callbacks](i32 index) {
            if (*suppress_callbacks)
                return;
            auto *collider = editor_context.ResolveComponent<ECS::Collider2DComponent>();
            if (collider == nullptr)
                return;
            const auto preset = static_cast<ECS::ECollisionPreset2D>(index);
            collider->_preset = preset;
            ECS::ApplyCollisionPreset2D(collider->_collision_profile, preset);
            *suppress_callbacks = true;
            object_type_dropdown->SetSelectedIndex(static_cast<i32>(collider->_collision_profile._object_type));
            for (u32 channel_index = 0u; channel_index < response_checkboxes.size(); ++channel_index)
            {
                const auto response = static_cast<u32>(collider->_collision_profile.GetResponse(
                    static_cast<ECS::ECollisionChannel2D>(channel_index)));
                for (u32 response_index = 0u; response_index < response_checkboxes[channel_index].size();
                     ++response_index)
                {
                    response_checkboxes[channel_index][response_index]->SetChecked(response_index == response);
                }
            }
            *suppress_callbacks = false;
            editor_context.MarkSceneDirty();
        };
        object_type_dropdown->_on_selected_changed +=
            [editor_context, preset_dropdown, suppress_callbacks](i32 index) {
            if (*suppress_callbacks)
                return;
            auto *collider = editor_context.ResolveComponent<ECS::Collider2DComponent>();
            if (collider == nullptr)
                return;
            collider->_collision_profile._object_type = static_cast<ECS::ECollisionChannel2D>(index);
            collider->_preset = ECS::ECollisionPreset2D::kCustom;
            *suppress_callbacks = true;
            preset_dropdown->SetSelectedIndex(static_cast<i32>(ECS::ECollisionPreset2D::kCustom));
            *suppress_callbacks = false;
            editor_context.MarkSceneDirty();
        };

        AddButtonRow(context._content, "Shapes", "Add Shape")->OnMouseClick() += [editor_context](UI::UIEvent &) {
            if (auto *collider = editor_context.ResolveComponent<ECS::Collider2DComponent>(); collider != nullptr)
            {
                collider->_shapes.push_back(ECS::ColliderShape2D{});
                editor_context.MarkSceneDirty();
                editor_context.RequestRebuild();
            }
        };

        const Vector<String> shape_types{"Box", "Circle", "Capsule", "Polygon", "Chain"};
        for (u32 shape_index = 0u; shape_index < component->_shapes.size(); ++shape_index)
        {
            ECS::ColliderShape2D &shape = component->_shapes[shape_index];
            const String prefix = std::format("Shape {}", shape_index);
            const auto mutate_shape = [shape_index, editor_context](const std::function<void(ECS::ColliderShape2D &)> &fn, bool rebuild)
            {
                auto *collider = editor_context.ResolveComponent<ECS::Collider2DComponent>();
                if (collider == nullptr || shape_index >= collider->_shapes.size())
                    return;
                fn(collider->_shapes[shape_index]);
                editor_context.MarkSceneDirty();
                if (rebuild)
                    editor_context.RequestRebuild();
            };
            auto type_dropdown = AddDropdownRow(context._content, prefix + " Type", shape_types);
            type_dropdown->SetSelectedIndex(static_cast<i32>(shape._type));
            type_dropdown->_on_selected_changed += [mutate_shape](i32 index) {
                mutate_shape([index](ECS::ColliderShape2D &s) { s._type = static_cast<ECS::ECollider2DShape>(index); }, true);
            };
            AddFloatInputRow(context._content, prefix + " Center X", std::format("{:.2f}", shape._center.x),
                             [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._center.x = value; }, false); });
            AddFloatInputRow(context._content, prefix + " Center Y", std::format("{:.2f}", shape._center.y),
                             [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._center.y = value; }, false); });
            AddFloatInputRow(context._content, prefix + " Rotation", std::format("{:.2f}", shape._rotation),
                             [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._rotation = value; }, false); });
            if (shape._type == ECS::ECollider2DShape::kBox)
            {
                AddFloatInputRow(context._content, prefix + " Width", std::format("{:.2f}", shape._size.x),
                                 [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._size.x = value; }, false); });
                AddFloatInputRow(context._content, prefix + " Height", std::format("{:.2f}", shape._size.y),
                                 [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._size.y = value; }, false); });
            }
            else if (shape._type == ECS::ECollider2DShape::kCircle || shape._type == ECS::ECollider2DShape::kCapsule)
            {
                AddFloatInputRow(context._content, prefix + " Radius", std::format("{:.2f}", shape._radius),
                                 [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._radius = value; }, false); });
                if (shape._type == ECS::ECollider2DShape::kCapsule)
                    AddFloatInputRow(context._content, prefix + " Height", std::format("{:.2f}", shape._height),
                                     [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._height = value; }, false); });
            }
            AddCheckBoxRow(context._content, prefix + " Trigger", shape._is_trigger)->_on_click += [mutate_shape](bool value) {
                mutate_shape([value](ECS::ColliderShape2D &s) { s._is_trigger = value; }, false);
            };
            AddFloatInputRow(context._content, prefix + " Layer", std::to_string(shape._layer),
                             [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._layer = static_cast<u8>(std::clamp(value, 0.0f, 31.0f)); }, false); });
            AddFloatInputRow(context._content, prefix + " Density", std::format("{:.2f}", shape._density),
                             [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._density = value; }, false); });
            AddFloatInputRow(context._content, prefix + " Friction", std::format("{:.2f}", shape._friction),
                             [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._friction = value; }, false); });
            AddFloatInputRow(context._content, prefix + " Restitution", std::format("{:.2f}", shape._restitution),
                             [mutate_shape](f32 value) { mutate_shape([value](ECS::ColliderShape2D &s) { s._restitution = value; }, false); });
            AddButtonRow(context._content, prefix, "Remove")->OnMouseClick() += [shape_index, editor_context](UI::UIEvent &) {
                auto *collider = editor_context.ResolveComponent<ECS::Collider2DComponent>();
                if (collider != nullptr && shape_index < collider->_shapes.size())
                {
                    collider->_shapes.erase(collider->_shapes.begin() + shape_index);
                    editor_context.MarkSceneDirty();
                    editor_context.RequestRebuild();
                }
            };
        }
    }
}
