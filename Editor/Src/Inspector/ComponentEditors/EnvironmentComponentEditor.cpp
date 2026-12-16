#include "Inspector/ComponentEditors/EnvironmentComponentEditor.h"

#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Framework/Math/Vector.hpp"
#include "Framework/Math/Guid.h"
#include "Framework/Math/Color.h"
#include "UI/Basic.h"
#include "UI/ColorPicker.h"
#include "UI/Container.h"
#include "UI/ObjectAssetDropdown.h"
#include "UI/UIFramework.h"
#include "Render/Texture.h"

#include <algorithm>

namespace Ailu::Editor
{
    namespace
    {
        constexpr f32 kPreviewMaxMip = 12.0f;

        enum class EEnvColorTarget : u8
        {
            kSkyColor,
            kGroundColor
        };

        void AddColorRow(UI::UIElement *parent, const String &label, const Color &initial_color, EEnvColorTarget target,
                         const ComponentEditorContext &context)
        {
            auto *button = AddButtonRow(parent, label, FormatColorButtonText(Vector4f(initial_color)));
            const Weak<UI::Button> weak_button = std::static_pointer_cast<UI::Button>(button->SharedFromThis());
            button->OnMouseClick() += [context, target, weak_button](UI::UIEvent &event)
            {
                auto *component = context.ResolveComponent<ECS::EnvironmentComponent>();
                if (component == nullptr)
                    return;
                const Color current = target == EEnvColorTarget::kSkyColor
                    ? component->_procedural_sky._sky_color
                    : component->_procedural_sky._ground_color;
                ShowEditorColorPicker(event._current_target, current, "EnvironmentColorPicker",
                    [context, target, weak_button](Color value)
                {
                    auto *component = context.ResolveComponent<ECS::EnvironmentComponent>();
                    if (component == nullptr)
                        return;
                    Color &dst = target == EEnvColorTarget::kSkyColor
                        ? component->_procedural_sky._sky_color
                        : component->_procedural_sky._ground_color;
                    dst = Color(value);
                    if (const auto btn_locked = weak_button.lock())
                        btn_locked->SetText(FormatColorButtonText(value));
                    context.MarkSceneDirty();
                });
                event._is_handled = true;
            };
        }
    }

    void EnvironmentComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::EnvironmentComponent>();
        if (component == nullptr || context._content == nullptr)
            return;

        _cached_source = component->_source;
        const ComponentEditorContext editor_context = context;

        auto *source = AddDropdownRow(context._content, "Source", {"Procedural Sky", "Texture"});
        source->SetSelectedIndex(static_cast<i32>(component->_source), false);
        source->_on_selected_changed += [editor_context](i32 index)
        {
            if (auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>(); env != nullptr)
            {
                env->_source = static_cast<ECS::EEnvironmentSource>(std::clamp(index, 0, 1));
                editor_context.MarkSceneDirty();
                editor_context.RequestRebuild();
            }
        };

        if (component->_source == ECS::EEnvironmentSource::kTexture)
        {
            auto *texture = AddObjectAssetDropdownRow(context._content, "Texture", Render::Texture::StaticType(),
                                                      component->_texture, true);
            texture->_on_object_asset_selected += [editor_context](const Guid &guid, const Ref<Object> &)
            {
                if (auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>(); env != nullptr)
                {
                    env->_texture = guid;
                    editor_context.MarkSceneDirty();
                }
            };
        }
        else
        {
            AddColorRow(context._content, "Sky Color", component->_procedural_sky._sky_color, EEnvColorTarget::kSkyColor, editor_context);
            AddColorRow(context._content, "Ground Color", component->_procedural_sky._ground_color, EEnvColorTarget::kGroundColor, editor_context);
        }

        AddFloatSliderRow(context._content, "Intensity", 0.0f, 8.0f, component->_intensity,
                          [editor_context](f32 value)
        {
            if (auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>(); env != nullptr)
            {
                env->_intensity = value;
                editor_context.MarkSceneDirty();
            }
        });
        AddFloatSliderRow(context._content, "Rotation", -6.283185f, 6.283185f, component->_rotation,
                          [editor_context](f32 value)
        {
            if (auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>(); env != nullptr)
            {
                env->_rotation = value;
                editor_context.MarkSceneDirty();
            }
        });
        AddCheckBoxRow(context._content, "Render Sky", component->_render_sky)->_on_click += [editor_context](bool value)
        {
            if (auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>(); env != nullptr)
            {
                env->_render_sky = value;
                editor_context.MarkSceneDirty();
            }
        };
        AddCheckBoxRow(context._content, "Enable IBL", component->_enable_ibl)->_on_click += [editor_context](bool value)
        {
            if (auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>(); env != nullptr)
            {
                env->_enable_ibl = value;
                editor_context.MarkSceneDirty();
            }
        };

        auto *preview_panel = context._content->AddChild<UI::CollapsibleView>("Scene Preview");
        preview_panel->GetSlotAs<UI::LinearSlot>().SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
        auto *preview_content = static_cast<UI::VerticalBox *>(preview_panel->GetContent()->AddChild<UI::VerticalBox>());
        preview_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));

        auto *preview_source = AddDropdownRow(preview_content, "Texture", {"Original", "IBL Diffuse", "IBL Specular"});
        preview_source->SetSelectedIndex(std::clamp(component->_src_type, 0, 2), false);
        preview_source->_on_selected_changed += [editor_context](i32 index)
        {
            if (auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>(); env != nullptr)
            {
                env->_src_type = std::clamp(index, 0, 2);
                editor_context.MarkSceneDirty();
            }
        };
        AddFloatSliderRow(preview_content, "Mip", 0.0f, kPreviewMaxMip,
                          std::clamp(component->_mipmap, 0.0f, kPreviewMaxMip), [editor_context](f32 value)
        {
            if (auto *env = editor_context.ResolveComponent<ECS::EnvironmentComponent>(); env != nullptr)
            {
                env->_mipmap = std::clamp(value, 0.0f, kPreviewMaxMip);
                editor_context.MarkSceneDirty();
            }
        });
    }

    bool EnvironmentComponentEditor::NeedsRebuild(const ComponentEditorContext &context) const
    {
        auto *component = context.GetComponent<ECS::EnvironmentComponent>();
        return component != nullptr && component->_source != _cached_source;
    }
}
