#include "Inspector/ComponentEditors/PostprocessVolumeComponentEditor.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Component.h"
#include "UI/ColorPicker.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"

#include <algorithm>
#include <cmath>

using namespace Ailu;
using namespace Ailu::UI;

namespace Ailu
{
    namespace Editor
    {
        void PostprocessVolumeComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *component = context.GetComponent<ECS::PostprocessVolumeComponent>();
            if (component == nullptr || context._content == nullptr)
                return;

            auto *settings = &component->_settings;
            AddCheckBoxRow(context._content, "Global", component->_is_global)->_on_click +=
                [component, context](bool value)
            {
                component->_is_global = value;
                context.MarkSceneDirty();
            };
            AddFloatInputRow(context._content, "Priority", std::to_string(component->_priority),
                             [component, context](f32 value)
            {
                component->_priority = static_cast<i32>(value);
                context.MarkSceneDirty();
            });

            AddCheckBoxRow(context._content, "Bloom", settings->_bloom._enabled)->_on_click +=
                [settings, context](bool value)
            {
                settings->_bloom._enabled = value;
                context.MarkSceneDirty();
            };
            AddFloatInputRow(context._content, "Bloom Intensity", std::format("{:.3f}", settings->_bloom._intensity),
                             [settings, context](f32 value)
                             {
                                 settings->_bloom._intensity = value;
                                 context.MarkSceneDirty();
                             });
            AddFloatInputRow(context._content, "Bloom Radius", std::format("{:.3f}", settings->_bloom._radius),
                             [settings, context](f32 value)
                             {
                                 settings->_bloom._radius = value;
                                 context.MarkSceneDirty();
                             });
            AddFloatInputRow(context._content, "Exposure", std::format("{:.3f}", settings->_tone_mapping._exposure),
                             [settings, context](f32 value)
                             {
                                 settings->_tone_mapping._exposure = value;
                                 context.MarkSceneDirty();
                             });

            AddFloatInputRow(context._content, "Gamma", std::format("{:.3f}", settings->_tone_mapping._gamma),
                             [settings, context](f32 value)
                             {
                                 settings->_tone_mapping._gamma = std::max(value, 0.01f);
                                 context.MarkSceneDirty();
                             });

            auto *tone_mapping = AddDropdownRow(context._content, "Tone Mapping", {"None", "ACES", "AgX", "Standard"});
            tone_mapping->SetSelectedIndex(static_cast<i32>(settings->_tone_mapping._mode), false);
            tone_mapping->_on_selected_changed += [settings, context](i32 index)
            {
                settings->_tone_mapping._mode = static_cast<Render::EToneMappingMode>(index);
                context.MarkSceneDirty();
            };

            auto *auto_exposure_panel = context._content->AddChild<UI::CollapsibleView>("Auto Exposure");
            auto_exposure_panel->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            auto_exposure_panel->SetCollapsed(true);
            auto *auto_exposure_content = static_cast<UI::VerticalBox *>(
                auto_exposure_panel->GetContent()->AddChild<UI::VerticalBox>());
            auto_exposure_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
            auto *auto_exposure = &settings->_auto_exposure;

            Editor::AddFloatInputRow(auto_exposure_content, "Scene Luminance to cd/m2",
                std::format("{:.3f}", auto_exposure->_scene_luminance_to_cd_m2),
                [auto_exposure, context](f32 value)
                {
                    if (std::isfinite(value) && value > 0.0f)
                    {
                        auto_exposure->_scene_luminance_to_cd_m2 = std::clamp(value, 1.0e-6f, 1.0e6f);
                        context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Low Percentile (%)",
                std::format("{:.2f}", auto_exposure->_low_percentile), [auto_exposure, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        auto_exposure->_low_percentile = std::clamp(value, 0.0f, 99.8f);
                        context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(auto_exposure_content, "High Percentile (%)",
                std::format("{:.2f}", auto_exposure->_high_percentile), [auto_exposure, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        auto_exposure->_high_percentile = std::clamp(value, 0.1f, 100.0f);
                        context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Minimum EV",
                std::format("{:.2f}", auto_exposure->_minimum_ev), [auto_exposure, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        const f32 maximum_ev = std::isfinite(auto_exposure->_maximum_ev)
                            ? std::clamp(auto_exposure->_maximum_ev, -23.9f, 24.0f) : 16.0f;
                        auto_exposure->_minimum_ev = std::clamp(value, -24.0f, maximum_ev - 0.1f);
                        context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Maximum EV",
                std::format("{:.2f}", auto_exposure->_maximum_ev), [auto_exposure, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        const f32 minimum_ev = std::isfinite(auto_exposure->_minimum_ev)
                            ? std::clamp(auto_exposure->_minimum_ev, -24.0f, 23.9f) : -12.0f;
                        auto_exposure->_maximum_ev = std::clamp(value, minimum_ev + 0.1f, 24.0f);
                        context.MarkSceneDirty();
                    }
                });
            const f32 brighten_speed = auto_exposure->_adaptation_speed_brighten >= 0.0f
                ? auto_exposure->_adaptation_speed_brighten : auto_exposure->_adaptation_speed;
            Editor::AddFloatInputRow(auto_exposure_content, "Speed Brighten (EV/s)",
                std::format("{:.2f}", brighten_speed), [auto_exposure, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        auto_exposure->_adaptation_speed_brighten = std::clamp(value, 0.0f, 100.0f);
                        context.MarkSceneDirty();
                    }
                });
            const f32 darken_speed = auto_exposure->_adaptation_speed_darken >= 0.0f
                ? auto_exposure->_adaptation_speed_darken : auto_exposure->_adaptation_speed;
            Editor::AddFloatInputRow(auto_exposure_content, "Speed Darken (EV/s)",
                std::format("{:.2f}", darken_speed), [auto_exposure, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        auto_exposure->_adaptation_speed_darken = std::clamp(value, 0.0f, 100.0f);
                        context.MarkSceneDirty();
                    }
                });
            auto *metering_mode = Editor::AddDropdownRow(
                auto_exposure_content, "Metering", {"Average", "Center Weighted"});
            const i32 metering_index = static_cast<u8>(auto_exposure->_metering_mode) <=
                static_cast<u8>(Render::EExposureMeteringMode::kCenterWeighted)
                ? static_cast<i32>(auto_exposure->_metering_mode) : 0;
            metering_mode->SetSelectedIndex(metering_index, false);
            metering_mode->_on_selected_changed += [auto_exposure, context](i32 index)
            {
                if (index < 0 || index > 1)
                    return;
                auto_exposure->_metering_mode = static_cast<Render::EExposureMeteringMode>(index);
                context.MarkSceneDirty();
            };

            auto *depth_of_field_panel = context._content->AddChild<UI::CollapsibleView>("Depth of Field");
            depth_of_field_panel->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            depth_of_field_panel->SetCollapsed(true);
            auto *depth_of_field_content = static_cast<UI::VerticalBox *>(
                depth_of_field_panel->GetContent()->AddChild<UI::VerticalBox>());
            depth_of_field_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
            auto *depth_of_field = &settings->_depth_of_field;
            AddCheckBoxRow(depth_of_field_content, "Enabled", depth_of_field->_enabled)->_on_click +=
                [depth_of_field, context](bool value)
            {
                depth_of_field->_enabled = value;
                context.MarkSceneDirty();
            };
            Editor::AddFloatInputRow(depth_of_field_content, "Maximum CoC Diameter (px)",
                std::format("{:.1f}", depth_of_field->_maximum_coc_diameter_px), [depth_of_field, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        depth_of_field->_maximum_coc_diameter_px = std::clamp(value, 0.0f, 64.0f);
                        context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(depth_of_field_content, "Aperture Blade Count",
                std::to_string(depth_of_field->_aperture_blade_count), [depth_of_field, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        depth_of_field->_aperture_blade_count = std::clamp(static_cast<i32>(std::round(value)),
                                                                          3, 9);
                        context.MarkSceneDirty();
                    }
                });
            auto *lens_flare_panel = context._content->AddChild<UI::CollapsibleView>("Lens Flare");
            lens_flare_panel->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            lens_flare_panel->SetCollapsed(true);
            auto *lens_flare_content = static_cast<UI::VerticalBox *>(
                lens_flare_panel->GetContent()->AddChild<UI::VerticalBox>());
            lens_flare_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
            auto *lens_flare = &settings->_lens_flare;
            AddCheckBoxRow(lens_flare_content, "Enabled", lens_flare->_enabled)->_on_click +=
                [lens_flare, context](bool value)
            {
                lens_flare->_enabled = value;
                context.MarkSceneDirty();
            };
            Editor::AddFloatInputRow(lens_flare_content, "Intensity",
                std::format("{:.3f}", lens_flare->_intensity), [lens_flare, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        lens_flare->_intensity = std::max(value, 0.0f);
                        context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(lens_flare_content, "Blades (0=Round)",
                std::to_string(lens_flare->_aperture_blade_count), [lens_flare, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        const i32 requested_blade_count = static_cast<i32>(std::round(value));
                        lens_flare->_aperture_blade_count = requested_blade_count < 3
                            ? 0 : std::clamp(requested_blade_count, 3, 12);
                        context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(lens_flare_content, "Rotation (deg)",
                std::format("{:.1f}", lens_flare->_aperture_rotation_degrees), [lens_flare, context](f32 value)
                {
                    if (std::isfinite(value))
                    {
                        lens_flare->_aperture_rotation_degrees = std::clamp(value, -180.0f, 180.0f);
                        context.MarkSceneDirty();
                    }
                });
            AddButtonRow(lens_flare_content, "Elements", "Add Element")->OnMouseClick() +=
                [lens_flare, context](UI::UIEvent &event)
            {
                lens_flare->_elements.emplace_back();
                context.MarkSceneDirty();
                context.RequestRebuild();
                event._is_handled = true;
            };

            const Vector<String> element_types{"Ghost", "Halo"};
            for (u32 element_index = 0u; element_index < lens_flare->_elements.size(); ++element_index)
            {
                const String prefix = std::format("Element {}", element_index);
                auto *element_type = AddDropdownRow(lens_flare_content, prefix + " Type", element_types);
                element_type->SetSelectedIndex(static_cast<i32>(lens_flare->_elements[element_index]._type), false);
                element_type->_on_selected_changed += [lens_flare, element_index, context](i32 index)
                {
                    if (index < 0 || index > 1 || element_index >= lens_flare->_elements.size())
                        return;
                    lens_flare->_elements[element_index]._type =
                        static_cast<Render::ELensFlareElementType>(index);
                    context.MarkSceneDirty();
                    context.RequestRebuild();
                };

                const auto add_element_float = [lens_flare, lens_flare_content, element_index, context, prefix]
                    (const String &label, f32 initial_value, f32 Render::LensFlareElementSettings::*member,
                     bool nonnegative)
                {
                    Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                        std::format("{:.3f}", initial_value),
                        [lens_flare, element_index, context, member, nonnegative](f32 value)
                        {
                            if (!std::isfinite(value) || element_index >= lens_flare->_elements.size())
                                return;
                            lens_flare->_elements[element_index].*member =
                                nonnegative ? std::max(value, 0.0f) : value;
                            context.MarkSceneDirty();
                        });
                };
                const auto &element = lens_flare->_elements[element_index];
                add_element_float("Position Factor", element._position_factor,
                                  &Render::LensFlareElementSettings::_position_factor, false);
                add_element_float("Radius", element._radius, &Render::LensFlareElementSettings::_radius, true);
                add_element_float("Ring Radius", element._ring_radius,
                                  &Render::LensFlareElementSettings::_ring_radius, true);
                add_element_float("Edge Width", element._edge_width,
                                  &Render::LensFlareElementSettings::_edge_width, true);
                add_element_float("Intensity", element._intensity,
                                  &Render::LensFlareElementSettings::_intensity, true);
                add_element_float("Chromatic Aberration", element._chromatic_aberration,
                                  &Render::LensFlareElementSettings::_chromatic_aberration, false);

                if (element._type == Render::ELensFlareElementType::kGhost)
                {
                    const auto add_ghost_range = [lens_flare, lens_flare_content, element_index, context, prefix]
                        (const String &label, f32 initial_value,
                         f32 Render::LensFlareElementSettings::*member, f32 minimum, f32 maximum)
                    {
                        Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                            std::format("{:.3f}", initial_value),
                            [lens_flare, element_index, context, member, minimum, maximum](f32 value)
                            {
                                if (!std::isfinite(value) || element_index >= lens_flare->_elements.size())
                                    return;
                                lens_flare->_elements[element_index].*member = std::clamp(value, minimum, maximum);
                                context.MarkSceneDirty();
                            });
                    };
                    add_ghost_range("Ellipticity", element._ellipticity,
                        &Render::LensFlareElementSettings::_ellipticity, -0.35f, 0.35f);
                    add_ghost_range("Cat Eye Strength", element._cat_eye_strength,
                        &Render::LensFlareElementSettings::_cat_eye_strength, 0.0f, 1.0f);

                    const Vector<String> ghost_profile_types{"Gaussian Aperture", "Soft Rim", "Multi Lobe"};
                    auto *ghost_profile_type = AddDropdownRow(lens_flare_content,
                        prefix + " Ghost Profile", ghost_profile_types);
                    ghost_profile_type->SetSelectedIndex(static_cast<i32>(element._ghost_profile_type), false);
                    ghost_profile_type->_on_selected_changed += [lens_flare, element_index, context](i32 index)
                    {
                        if (index < 0 || index > 2 || element_index >= lens_flare->_elements.size())
                            return;
                        lens_flare->_elements[element_index]._ghost_profile_type =
                            static_cast<Render::ELensFlareGhostProfileType>(index);
                        context.MarkSceneDirty();
                        context.RequestRebuild();
                    };

                    const auto add_profile_weight = [lens_flare, lens_flare_content, element_index, context, prefix]
                        (const String &label, f32 initial_value,
                         f32 Render::LensFlareElementSettings::*member, f32 maximum)
                    {
                        Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                            std::format("{:.3f}", initial_value),
                            [lens_flare, element_index, context, member, maximum](f32 value)
                            {
                                if (!std::isfinite(value) || element_index >= lens_flare->_elements.size())
                                    return;
                                lens_flare->_elements[element_index].*member = std::clamp(value, 0.0f, maximum);
                                context.MarkSceneDirty();
                            });
                    };
                    add_profile_weight("Gaussian Weight", element._gaussian_weight,
                        &Render::LensFlareElementSettings::_gaussian_weight, 1.0f);
                    if (element._ghost_profile_type == Render::ELensFlareGhostProfileType::kSoftRim)
                        add_profile_weight("Rim Weight", element._rim_weight,
                            &Render::LensFlareElementSettings::_rim_weight, 0.25f);
                    else if (element._ghost_profile_type == Render::ELensFlareGhostProfileType::kMultiLobe)
                        add_profile_weight("Secondary Lobe Weight", element._secondary_lobe_weight,
                            &Render::LensFlareElementSettings::_secondary_lobe_weight, 1.0f);
                }

                auto *color_button = AddButtonRow(lens_flare_content, prefix + " Color",
                    FormatColorButtonText(lens_flare->_elements[element_index]._color, true));
                color_button->OnMouseClick() += [lens_flare, element_index, context, color_button]
                    (UI::UIEvent &event)
                {
                    if (element_index >= lens_flare->_elements.size())
                        return;
                    auto picker = MakeRef<UI::ColorPicker>(lens_flare->_elements[element_index]._color);
                    picker->Name(std::format("LensFlareElementColor_{}", element_index));
                    picker->GetSlot()->Size({320.0f, 240.0f});
                    picker->OnValueChanged() += [lens_flare, element_index, context, color_button](Vector4f value)
                    {
                        if (element_index >= lens_flare->_elements.size())
                            return;
                        lens_flare->_elements[element_index]._color = value;
                        color_button->SetText(FormatColorButtonText(value, true));
                        context.MarkSceneDirty();
                    };
                    const Vector4f rect = event._current_target->GetArrangeRect();
                    UI::UIManager::Get()->ShowPopupAt(rect.x, rect.y + rect.w, picker);
                    event._is_handled = true;
                };

                AddButtonRow(lens_flare_content, prefix, "Remove")->OnMouseClick() +=
                    [lens_flare, element_index, context](UI::UIEvent &event)
                {
                    if (element_index < lens_flare->_elements.size())
                    {
                        lens_flare->_elements.erase(lens_flare->_elements.begin() + element_index);
                        context.MarkSceneDirty();
                        context.RequestRebuild();
                    }
                    event._is_handled = true;
                };
            }
        }
    }// namespace Editor
}// namespace Ailu
