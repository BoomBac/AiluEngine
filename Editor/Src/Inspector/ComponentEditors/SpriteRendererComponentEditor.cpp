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

using namespace Ailu;
using namespace Ailu::UI;
using SceneManagement::SceneMgr;

namespace Ailu
{
    namespace Editor
    {
        namespace
        {
        }// namespace

        void SpriteRendererComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::SpriteRendererComponent>();
            if (comp == nullptr || context._content == nullptr)
                return;

            const ComponentEditorContext editor_context = context;
            {
                auto *dropdown = Editor::AddObjectAssetDropdownRow(context._content, "Sprite", Render::Sprite::StaticType(),
                    comp->_sprite_guid.IsEmpty() ? AssetSystem::Get().GetAssetGuid(comp->SpriteSnapshot().get()) : comp->_sprite_guid);
                dropdown->_on_object_asset_selected += [editor_context](const Guid &, const Ref<Object> &selected)
                {
                    if (auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>(); sprite != nullptr)
                    {
                        sprite->SetSprite(selected == nullptr ? Guid::EmptyGuid() : AssetSystem::Get().GetAssetGuid(selected.get()),
                                          std::dynamic_pointer_cast<Render::Sprite>(selected));
                        editor_context.MarkSceneDirty();
                    }
                };
            }

            {
                auto *dropdown = Editor::AddObjectAssetDropdownRow(context._content, "Material", Render::Material::StaticType(),
                    comp->_material_guid.IsEmpty() ?
                        AssetSystem::Get().GetAssetGuid(comp->MaterialSnapshot().get()) : comp->_material_guid);
                dropdown->_on_object_asset_selected += [editor_context](const Guid &, const Ref<Object> &selected)
                {
                    if (auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>(); sprite != nullptr)
                    {
                        sprite->SetMaterial(selected == nullptr ? Guid::EmptyGuid() : AssetSystem::Get().GetAssetGuid(selected.get()),
                                            std::dynamic_pointer_cast<Render::Material>(selected));
                        editor_context.MarkSceneDirty();
                    }
                };
            }

            {
                auto btn = Editor::AddButtonRow(context._content, "Color", FormatColorButtonText(Vector4f(comp->_color.r, comp->_color.g, comp->_color.b, comp->_color.a), true));
                const Weak<Button> weak_btn = std::static_pointer_cast<Button>(btn->SharedFromThis());
                btn->OnMouseClick() += [editor_context, weak_btn](UIEvent &e)
                {
                    auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>();
                    if (sprite == nullptr)
                        return;
                    ShowEditorColorPicker(e._current_target, sprite->_color, "SpriteColor", [editor_context, weak_btn](Color color)
                    {
                        auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>();
                        if (sprite == nullptr)
                            return;
                        sprite->_color = Color(color.x, color.y, color.z, color.w);
                        if (const auto btn_locked = weak_btn.lock())
                            btn_locked->SetText(FormatColorButtonText(color, true));
                        editor_context.MarkSceneDirty();
                    });
                };
            }

            Editor::AddFloatInputRow(context._content, "Sorting Layer", std::to_string(comp->_sorting_layer), [editor_context](f32 v)
            {
                if (auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>(); sprite != nullptr)
                {
                    sprite->_sorting_layer = static_cast<i16>(v);
                    editor_context.MarkSceneDirty();
                }
            });

            Editor::AddFloatInputRow(context._content, "Order In Layer", std::to_string(comp->_order_in_layer), [editor_context](f32 v)
            {
                if (auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>(); sprite != nullptr)
                {
                    sprite->_order_in_layer = static_cast<i32>(v);
                    editor_context.MarkSceneDirty();
                }
            });

            {
                auto blend_items = Vector<String>{"Alpha", "Additive", "Multiply", "Opaque"};
                auto dropdown = Editor::AddDropdownRow(context._content, "Blend Mode", blend_items);
                dropdown->SetSelectedIndex(static_cast<i32>(comp->_blend_mode));
                dropdown->_on_selected_changed += [editor_context](i32 idx)
                {
                    if (auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>(); sprite != nullptr)
                    {
                        sprite->_blend_mode = static_cast<Render::ESpriteBlendMode>(idx);
                        editor_context.MarkSceneDirty();
                    }
                };
            }

            Editor::AddCheckBoxRow(context._content, "Flip X", comp->_flip_x)->_on_click += [editor_context](bool checked)
            {
                if (auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>(); sprite != nullptr)
                {
                    sprite->_flip_x = checked;
                    editor_context.MarkSceneDirty();
                }
            };

            Editor::AddCheckBoxRow(context._content, "Flip Y", comp->_flip_y)->_on_click += [editor_context](bool checked)
            {
                if (auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>(); sprite != nullptr)
                {
                    sprite->_flip_y = checked;
                    editor_context.MarkSceneDirty();
                }
            };

            Editor::AddCheckBoxRow(context._content, "Visible", comp->_visible)->_on_click += [editor_context](bool checked)
            {
                if (auto *sprite = editor_context.ResolveComponent<ECS::SpriteRendererComponent>(); sprite != nullptr)
                {
                    sprite->_visible = checked;
                    editor_context.MarkSceneDirty();
                }
            };
        }
    }// namespace Editor
}// namespace Ailu
