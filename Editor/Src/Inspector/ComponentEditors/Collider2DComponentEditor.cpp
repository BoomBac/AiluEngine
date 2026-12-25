#include "Inspector/ComponentEditors/Collider2DComponentEditor.h"

#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Physics/2D/Physics2DComponents.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

namespace Ailu::Editor
{
    namespace
    {
        struct ColliderCollisionState
        {
            ECS::ECollisionPreset2D _preset = ECS::ECollisionPreset2D::kDefault;
            ECS::CollisionProfile2D _profile;
        };
    }

    void Collider2DComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::Collider2DComponent>();
        if (component == nullptr || context._content == nullptr)
            return;

        _edit_session.Begin(context);
        const ComponentEditorContext editor_context = context;
        auto collision_panel = context._content->AddChild<UI::CollapsibleView>("Collision");
        collision_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        collision_panel->SetCollapsed(true);
        auto collision_content = static_cast<UI::VerticalBox *>(
            collision_panel->GetContent()->AddChild<UI::VerticalBox>());
        collision_content->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);

        const auto edit_collision = [this, editor_context](const String &key, const String &label, auto &&mutate)
        {
            ApplyComponentEdit<ECS::Collider2DComponent, ColliderCollisionState>(
                _edit_session, editor_context, key, label, false,
                [](const ECS::Collider2DComponent &c) -> ColliderCollisionState
                {
                    return {c._preset, c._collision_profile};
                },
                [](ECS::Collider2DComponent &c, const ColliderCollisionState &state)
                {
                    c._preset = state._preset;
                    c._collision_profile = state._profile;
                },
                [&mutate](ECS::Collider2DComponent &c) -> bool { return mutate(c); });
        };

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
            for (u32 response_index = 0u; response_index < response_names.size(); ++response_index)
            {
                response_options[response_index]->OnMouseClick() +=
                    [this, edit_collision, response_checkboxes, preset_dropdown, suppress_callbacks, channel_index,
                     response_index](UI::UIEvent &e) {
                    edit_collision(std::format("collision_response[{}]", channel_index), "Collision Response",
                        [response_checkboxes, preset_dropdown, suppress_callbacks, channel_index, response_index]
                        (ECS::Collider2DComponent &collider) -> bool
                        {
                            const auto before_profile = collider._collision_profile;
                            const auto before_preset = collider._preset;
                            collider._collision_profile.SetResponse(
                                static_cast<ECS::ECollisionChannel2D>(channel_index),
                                static_cast<ECS::ECollisionResponse2D>(response_index));
                            collider._preset = ECS::ECollisionPreset2D::kCustom;
                            if (before_preset == collider._preset && before_profile == collider._collision_profile)
                                return false;
                            for (u32 option_index = 0u; option_index < response_checkboxes[channel_index].size();
                                 ++option_index)
                            {
                                response_checkboxes[channel_index][option_index]->SetChecked(option_index == response_index);
                            }
                            *suppress_callbacks = true;
                            preset_dropdown->SetSelectedIndex(static_cast<i32>(ECS::ECollisionPreset2D::kCustom));
                            *suppress_callbacks = false;
                            return true;
                        });
                    e._is_handled = true;
                };
            }
        }

        preset_dropdown->_on_selected_changed +=
            [this, edit_collision, object_type_dropdown, response_checkboxes, suppress_callbacks](i32 index) {
            if (*suppress_callbacks)
                return;
            if (index < 0 || index > static_cast<i32>(ECS::ECollisionPreset2D::kCustom))
                return;
            edit_collision("collision_preset", "Collision Preset",
                [index, object_type_dropdown, response_checkboxes, suppress_callbacks](ECS::Collider2DComponent &collider) -> bool
                {
                    const auto preset = static_cast<ECS::ECollisionPreset2D>(index);
                    if (collider._preset == preset)
                        return false;
                    collider._preset = preset;
                    ECS::ApplyCollisionPreset2D(collider._collision_profile, preset);
                    *suppress_callbacks = true;
                    object_type_dropdown->SetSelectedIndex(static_cast<i32>(collider._collision_profile._object_type));
                    for (u32 channel_index = 0u; channel_index < response_checkboxes.size(); ++channel_index)
                    {
                        const auto response = static_cast<u32>(collider._collision_profile.GetResponse(
                            static_cast<ECS::ECollisionChannel2D>(channel_index)));
                        for (u32 response_index = 0u; response_index < response_checkboxes[channel_index].size();
                             ++response_index)
                        {
                            response_checkboxes[channel_index][response_index]->SetChecked(response_index == response);
                        }
                    }
                    *suppress_callbacks = false;
                    return true;
                });
        };
        object_type_dropdown->_on_selected_changed +=
            [this, edit_collision, preset_dropdown, suppress_callbacks](i32 index) {
            if (*suppress_callbacks)
                return;
            if (index < 0 || index >= static_cast<i32>(ECS::ECollisionChannel2D::kCount))
                return;
            edit_collision("object_type", "Object Type",
                [index, preset_dropdown, suppress_callbacks](ECS::Collider2DComponent &collider) -> bool
                {
                    const auto next = static_cast<ECS::ECollisionChannel2D>(index);
                    if (collider._collision_profile._object_type == next &&
                        collider._preset == ECS::ECollisionPreset2D::kCustom)
                        return false;
                    collider._collision_profile._object_type = next;
                    collider._preset = ECS::ECollisionPreset2D::kCustom;
                    *suppress_callbacks = true;
                    preset_dropdown->SetSelectedIndex(static_cast<i32>(ECS::ECollisionPreset2D::kCustom));
                    *suppress_callbacks = false;
                    return true;
                });
        };

        AddButtonRow(context._content, "Shapes", "Add Shape")->OnMouseClick() += [this, editor_context](UI::UIEvent &) {
            const bool edited = ApplyComponentEdit<ECS::Collider2DComponent, Vector<ECS::ColliderShape2D>>(
                _edit_session, editor_context, "add_shape", "Add Shape", false,
                [](const ECS::Collider2DComponent &c) -> Vector<ECS::ColliderShape2D> { return c._shapes; },
                [](ECS::Collider2DComponent &c, const Vector<ECS::ColliderShape2D> &state) { c._shapes = state; },
                [](ECS::Collider2DComponent &c) -> bool
                {
                    c._shapes.push_back(ECS::ColliderShape2D{});
                    return true;
                });
            if (edited)
                editor_context.RequestRebuild();
        };

        const Vector<String> shape_types{"Box", "Circle", "Capsule", "Polygon", "Chain"};
        for (u32 shape_index = 0u; shape_index < component->_shapes.size(); ++shape_index)
        {
            ECS::ColliderShape2D &shape = component->_shapes[shape_index];
            const String prefix = std::format("Shape {}", shape_index);
            const auto mutate_shape = [this, editor_context, shape_index](const String &key, const String &label,
                                                                         bool continuous, bool rebuild, auto &&mutate)
            {
                const bool edited = ApplyComponentEdit<ECS::Collider2DComponent, Vector<ECS::ColliderShape2D>>(
                    _edit_session, editor_context, std::format("shape:{}:{}", shape_index, key), label, continuous,
                    [](const ECS::Collider2DComponent &c) -> Vector<ECS::ColliderShape2D> { return c._shapes; },
                    [](ECS::Collider2DComponent &c, const Vector<ECS::ColliderShape2D> &state) { c._shapes = state; },
                    [shape_index, &mutate](ECS::Collider2DComponent &c) -> bool
                    {
                        if (shape_index >= c._shapes.size())
                            return false;
                        return mutate(c._shapes[shape_index]);
                    });
                if (edited && rebuild)
                    editor_context.RequestRebuild();
            };
            auto type_dropdown = AddDropdownRow(context._content, prefix + " Type", shape_types);
            type_dropdown->SetSelectedIndex(static_cast<i32>(shape._type));
            type_dropdown->_on_selected_changed += [mutate_shape](i32 index) {
                if (index < 0 || index >= 5)
                    return;
                mutate_shape("type", "Shape Type", false, true, [index](ECS::ColliderShape2D &s)
                {
                    const auto next = static_cast<ECS::ECollider2DShape>(index);
                    if (s._type == next)
                        return false;
                    s._type = next;
                    return true;
                });
            };
            AddFloatInputRow(context._content, prefix + " Center X", std::format("{:.2f}", shape._center.x),
                             [mutate_shape](f32 value) {
                if (!std::isfinite(value)) return;
                mutate_shape("center_x", "Center X", true, false, [value](ECS::ColliderShape2D &s)
                {
                    if (s._center.x == value) return false;
                    s._center.x = value;
                    return true;
                });
            });
            AddFloatInputRow(context._content, prefix + " Center Y", std::format("{:.2f}", shape._center.y),
                             [mutate_shape](f32 value) {
                if (!std::isfinite(value)) return;
                mutate_shape("center_y", "Center Y", true, false, [value](ECS::ColliderShape2D &s)
                {
                    if (s._center.y == value) return false;
                    s._center.y = value;
                    return true;
                });
            });
            AddFloatInputRow(context._content, prefix + " Rotation", std::format("{:.2f}", shape._rotation),
                             [mutate_shape](f32 value) {
                if (!std::isfinite(value)) return;
                mutate_shape("rotation", "Rotation", true, false, [value](ECS::ColliderShape2D &s)
                {
                    if (s._rotation == value) return false;
                    s._rotation = value;
                    return true;
                });
            });
            if (shape._type == ECS::ECollider2DShape::kBox)
            {
                AddFloatInputRow(context._content, prefix + " Width", std::format("{:.2f}", shape._size.x),
                                 [mutate_shape](f32 value) {
                    if (!std::isfinite(value)) return;
                    mutate_shape("width", "Width", true, false, [value](ECS::ColliderShape2D &s)
                    {
                        if (s._size.x == value) return false;
                        s._size.x = value;
                        return true;
                    });
                });
                AddFloatInputRow(context._content, prefix + " Height", std::format("{:.2f}", shape._size.y),
                                 [mutate_shape](f32 value) {
                    if (!std::isfinite(value)) return;
                    mutate_shape("height", "Height", true, false, [value](ECS::ColliderShape2D &s)
                    {
                        if (s._size.y == value) return false;
                        s._size.y = value;
                        return true;
                    });
                });
            }
            else if (shape._type == ECS::ECollider2DShape::kCircle || shape._type == ECS::ECollider2DShape::kCapsule)
            {
                AddFloatInputRow(context._content, prefix + " Radius", std::format("{:.2f}", shape._radius),
                                 [mutate_shape](f32 value) {
                    if (!std::isfinite(value)) return;
                    mutate_shape("radius", "Radius", true, false, [value](ECS::ColliderShape2D &s)
                    {
                        if (s._radius == value) return false;
                        s._radius = value;
                        return true;
                    });
                });
                if (shape._type == ECS::ECollider2DShape::kCapsule)
                    AddFloatInputRow(context._content, prefix + " Height", std::format("{:.2f}", shape._height),
                                     [mutate_shape](f32 value) {
                        if (!std::isfinite(value)) return;
                        mutate_shape("capsule_height", "Height", true, false, [value](ECS::ColliderShape2D &s)
                        {
                            if (s._height == value) return false;
                            s._height = value;
                            return true;
                        });
                    });
            }
            AddCheckBoxRow(context._content, prefix + " Trigger", shape._is_trigger)->_on_click += [mutate_shape](bool value) {
                mutate_shape("trigger", "Trigger", false, false, [value](ECS::ColliderShape2D &s)
                {
                    if (s._is_trigger == value) return false;
                    s._is_trigger = value;
                    return true;
                });
            };
            AddFloatInputRow(context._content, prefix + " Layer", std::to_string(shape._layer),
                             [mutate_shape](f32 value) {
                if (!std::isfinite(value)) return;
                const u8 next = static_cast<u8>(std::clamp(value, 0.0f, 31.0f));
                mutate_shape("layer", "Layer", true, false, [next](ECS::ColliderShape2D &s)
                {
                    if (s._layer == next) return false;
                    s._layer = next;
                    return true;
                });
            });
            AddFloatInputRow(context._content, prefix + " Density", std::format("{:.2f}", shape._density),
                             [mutate_shape](f32 value) {
                if (!std::isfinite(value)) return;
                mutate_shape("density", "Density", true, false, [value](ECS::ColliderShape2D &s)
                {
                    if (s._density == value) return false;
                    s._density = value;
                    return true;
                });
            });
            AddFloatInputRow(context._content, prefix + " Friction", std::format("{:.2f}", shape._friction),
                             [mutate_shape](f32 value) {
                if (!std::isfinite(value)) return;
                mutate_shape("friction", "Friction", true, false, [value](ECS::ColliderShape2D &s)
                {
                    if (s._friction == value) return false;
                    s._friction = value;
                    return true;
                });
            });
            AddFloatInputRow(context._content, prefix + " Restitution", std::format("{:.2f}", shape._restitution),
                             [mutate_shape](f32 value) {
                if (!std::isfinite(value)) return;
                mutate_shape("restitution", "Restitution", true, false, [value](ECS::ColliderShape2D &s)
                {
                    if (s._restitution == value) return false;
                    s._restitution = value;
                    return true;
                });
            });
            AddButtonRow(context._content, prefix, "Remove")->OnMouseClick() += [this, editor_context, shape_index](UI::UIEvent &) {
                const bool edited = ApplyComponentEdit<ECS::Collider2DComponent, Vector<ECS::ColliderShape2D>>(
                    _edit_session, editor_context, std::format("remove_shape:{}", shape_index), "Remove Shape", false,
                    [](const ECS::Collider2DComponent &c) -> Vector<ECS::ColliderShape2D> { return c._shapes; },
                    [](ECS::Collider2DComponent &c, const Vector<ECS::ColliderShape2D> &state) { c._shapes = state; },
                    [shape_index](ECS::Collider2DComponent &c) -> bool
                    {
                        if (shape_index >= c._shapes.size())
                            return false;
                        c._shapes.erase(c._shapes.begin() + shape_index);
                        return true;
                    });
                if (edited)
                    editor_context.RequestRebuild();
            };
        }
        _edit_session.BindContent(context._content);
    }
}
