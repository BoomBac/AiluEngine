#include "Inspector/ComponentEditors/SpriteRendererComponentEditor.h"
#include "UI/ObjectAssetDropdown.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Framework/Common/AssetSystem.h"
#include "Scene/Scene.h"
#include "Scene/Components/SpriteComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Color.h"
#include "Render/Material.h"
#include "Render/2D/Sprite.h"
#include "UI/ColorPicker.h"
#include "UI/UIFramework.h"

#include <cmath>

using namespace Ailu;
using namespace Ailu::UI;

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
            struct SpriteSelectionState
            {
                Guid _guid = Guid::EmptyGuid();
                Ref<Render::Sprite> _sprite;
            };
            struct MaterialSelectionState
            {
                Guid _guid = Guid::EmptyGuid();
                Ref<Render::Material> _material;
            };
        }

        void SpriteRendererComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::SpriteRendererComponent>();
            if (comp == nullptr || context._content == nullptr)
                return;

            _edit_session.Begin(context);
            const ComponentEditorContext editor_context = context;
            {
                auto *dropdown = Editor::AddObjectAssetDropdownRow(context._content, "Sprite", Render::Sprite::StaticType(),
                    comp->_sprite_guid.IsEmpty() ? AssetSystem::Get().GetAssetGuid(comp->SpriteSnapshot().get()) : comp->_sprite_guid);
                dropdown->_on_object_asset_selected += [this, editor_context](const Guid &, const Ref<Object> &selected)
                {
                    const Ref<Render::Sprite> selected_sprite = std::dynamic_pointer_cast<Render::Sprite>(selected);
                    ApplyComponentEdit<ECS::SpriteRendererComponent, SpriteSelectionState>(
                        _edit_session, editor_context, "sprite", "Sprite", false,
                        [](const ECS::SpriteRendererComponent &c) -> SpriteSelectionState
                        {
                            const Guid guid = c._sprite_guid.IsEmpty() ? AssetSystem::Get().GetAssetGuid(c.SpriteSnapshot().get()) : c._sprite_guid;
                            return {guid, c.SpriteSnapshot()};
                        },
                        [](ECS::SpriteRendererComponent &c, const SpriteSelectionState &state)
                        {
                            c.SetSprite(state._guid, state._sprite);
                        },
                        [selected_sprite](ECS::SpriteRendererComponent &c)
                        {
                            const Guid guid = selected_sprite == nullptr ? Guid::EmptyGuid() :
                                AssetSystem::Get().GetAssetGuid(selected_sprite.get());
                            const Guid current = c._sprite_guid.IsEmpty() ? AssetSystem::Get().GetAssetGuid(c.SpriteSnapshot().get()) : c._sprite_guid;
                            if (guid == current && c.SpriteSnapshot().get() == selected_sprite.get())
                                return false;
                            c.SetSprite(guid, selected_sprite);
                            return true;
                        });
                };
            }

            {
                auto *dropdown = Editor::AddObjectAssetDropdownRow(context._content, "Material", Render::Material::StaticType(),
                    comp->_material_guid.IsEmpty() ?
                        AssetSystem::Get().GetAssetGuid(comp->MaterialSnapshot().get()) : comp->_material_guid);
                dropdown->_on_object_asset_selected += [this, editor_context](const Guid &, const Ref<Object> &selected)
                {
                    const Ref<Render::Material> selected_material = std::dynamic_pointer_cast<Render::Material>(selected);
                    ApplyComponentEdit<ECS::SpriteRendererComponent, MaterialSelectionState>(
                        _edit_session, editor_context, "material", "Material", false,
                        [](const ECS::SpriteRendererComponent &c) -> MaterialSelectionState
                        {
                            const Guid guid = c._material_guid.IsEmpty() ? AssetSystem::Get().GetAssetGuid(c.MaterialSnapshot().get()) : c._material_guid;
                            return {guid, c.MaterialSnapshot()};
                        },
                        [](ECS::SpriteRendererComponent &c, const MaterialSelectionState &state)
                        {
                            c.SetMaterial(state._guid, state._material);
                        },
                        [selected_material](ECS::SpriteRendererComponent &c)
                        {
                            const Guid guid = selected_material == nullptr ? Guid::EmptyGuid() :
                                AssetSystem::Get().GetAssetGuid(selected_material.get());
                            const Guid current = c._material_guid.IsEmpty() ? AssetSystem::Get().GetAssetGuid(c.MaterialSnapshot().get()) : c._material_guid;
                            if (guid == current && c.MaterialSnapshot().get() == selected_material.get())
                                return false;
                            c.SetMaterial(guid, selected_material);
                            return true;
                        });
                };
            }

            {
                auto btn = Editor::AddButtonRow(context._content, "Color",
                    FormatColorButtonText(Vector4f(comp->_color.r, comp->_color.g, comp->_color.b, comp->_color.a), true));
                const Weak<Button> weak_btn = std::static_pointer_cast<Button>(btn->SharedFromThis());
                btn->OnMouseClick() += [this, editor_context, weak_btn](UIEvent &e)
                {
                    auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>();
                    if (sprite == nullptr)
                        return;
                    ShowEditorColorPicker(e._current_target, sprite->_color, "SpriteColor",
                        [this, editor_context, weak_btn](Color color)
                    {
                        if (editor_context._is_current && !editor_context._is_current())
                            return;
                        const bool edited = ApplyComponentEdit<ECS::SpriteRendererComponent, Color>(
                            _edit_session, editor_context, "color", "Color", true,
                            [](const ECS::SpriteRendererComponent &c) -> Color { return c._color; },
                            [](ECS::SpriteRendererComponent &c, const Color &value) { c._color = value; },
                            [color](ECS::SpriteRendererComponent &c)
                            {
                                if (c._color.r == color.r && c._color.g == color.g && c._color.b == color.b && c._color.a == color.a)
                                    return false;
                                c._color = color;
                                return true;
                            });
                        if (edited)
                            if (const auto btn_locked = weak_btn.lock())
                                btn_locked->SetText(FormatColorButtonText(color, true));
                    }, _edit_session.MakeFinishCallback());
                };
            }

            Editor::AddFloatInputRow(context._content, "Sorting Layer", std::to_string(comp->_sorting_layer),
                [this, editor_context](f32 v)
            {
                if (!std::isfinite(v))
                    return;
                EditComponentMember<ECS::SpriteRendererComponent>(_edit_session, editor_context, "sorting_layer", "Sorting Layer", true,
                    &ECS::SpriteRendererComponent::_sorting_layer, [v](i16 &field) { field = static_cast<i16>(v); });
            });

            Editor::AddFloatInputRow(context._content, "Order In Layer", std::to_string(comp->_order_in_layer),
                [this, editor_context](f32 v)
            {
                if (!std::isfinite(v))
                    return;
                EditComponentMember<ECS::SpriteRendererComponent>(_edit_session, editor_context, "order_in_layer", "Order In Layer", true,
                    &ECS::SpriteRendererComponent::_order_in_layer, [v](i32 &field) { field = static_cast<i32>(v); });
            });

            {
                auto blend_items = Vector<String>{"Alpha", "Additive", "Multiply", "Opaque"};
                auto dropdown = Editor::AddDropdownRow(context._content, "Blend Mode", blend_items);
                dropdown->SetSelectedIndex(static_cast<i32>(comp->_blend_mode));
                dropdown->_on_selected_changed += [this, editor_context](i32 idx)
                {
                    if (idx < 0 || idx > 3)
                        return;
                    EditComponentMember<ECS::SpriteRendererComponent>(_edit_session, editor_context, "blend_mode", "Blend Mode", false,
                        &ECS::SpriteRendererComponent::_blend_mode, [idx](Render::ESpriteBlendMode &field)
                        {
                            field = static_cast<Render::ESpriteBlendMode>(idx);
                        });
                };
            }

            Editor::AddCheckBoxRow(context._content, "Flip X", comp->_flip_x)->_on_click += [this, editor_context](bool checked)
            {
                EditComponentMember<ECS::SpriteRendererComponent>(_edit_session, editor_context, "flip_x", "Flip X", false,
                    &ECS::SpriteRendererComponent::_flip_x, [checked](bool &field) { field = checked; });
            };

            Editor::AddCheckBoxRow(context._content, "Flip Y", comp->_flip_y)->_on_click += [this, editor_context](bool checked)
            {
                EditComponentMember<ECS::SpriteRendererComponent>(_edit_session, editor_context, "flip_y", "Flip Y", false,
                    &ECS::SpriteRendererComponent::_flip_y, [checked](bool &field) { field = checked; });
            };

            Editor::AddCheckBoxRow(context._content, "Visible", comp->_visible)->_on_click += [this, editor_context](bool checked)
            {
                EditComponentMember<ECS::SpriteRendererComponent>(_edit_session, editor_context, "visible", "Visible", false,
                    &ECS::SpriteRendererComponent::_visible, [checked](bool &field) { field = checked; });
            };
            _edit_session.BindContent(context._content);
        }
    }// namespace Editor
}// namespace Ailu
