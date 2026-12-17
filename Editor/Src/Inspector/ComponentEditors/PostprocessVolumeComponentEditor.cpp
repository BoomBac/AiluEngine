#include "Inspector/ComponentEditors/PostprocessVolumeComponentEditor.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Framework/Math/Color.h"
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

            const ComponentEditorContext editor_context = context;
            auto *settings = &component->_settings;
            AddCheckBoxRow(context._content, "Global", component->_is_global)->_on_click +=
                [editor_context](bool value)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_is_global = value;
                    editor_context.MarkSceneDirty();
                }
            };
            AddFloatInputRow(context._content, "Priority", std::to_string(component->_priority),
                             [editor_context](f32 value)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_priority = static_cast<i32>(value);
                    editor_context.MarkSceneDirty();
                }
            });

            AddCheckBoxRow(context._content, "Bloom", settings->_bloom._enabled)->_on_click +=
                [editor_context](bool value)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_settings._bloom._enabled = value;
                    editor_context.MarkSceneDirty();
                }
            };
            AddFloatInputRow(context._content, "Bloom Intensity", std::format("{:.3f}", settings->_bloom._intensity),
                             [editor_context](f32 value)
                             {
                                 if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                                 {
                                     volume->_settings._bloom._intensity = value;
                                     editor_context.MarkSceneDirty();
                                 }
                             });
            AddFloatInputRow(context._content, "Bloom Radius", std::format("{:.3f}", settings->_bloom._radius),
                             [editor_context](f32 value)
                             {
                                 if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                                 {
                                     volume->_settings._bloom._radius = value;
                                     editor_context.MarkSceneDirty();
                                 }
                             });
            AddFloatInputRow(context._content, "Exposure", std::format("{:.3f}", settings->_tone_mapping._exposure),
                             [editor_context](f32 value)
                             {
                                 if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                                 {
                                     volume->_settings._tone_mapping._exposure = value;
                                     editor_context.MarkSceneDirty();
                                 }
                             });

            AddFloatInputRow(context._content, "Output Gamma", std::format("{:.3f}", settings->_tone_mapping._gamma),
                             [editor_context](f32 value)
                             {
                                 if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                                 {
                                     volume->_settings._tone_mapping._gamma = std::max(value, 0.01f);
                                     editor_context.MarkSceneDirty();
                                 }
                             });

            auto *tone_mapping = AddDropdownRow(context._content, "Tone Mapping", {"None", "ACES", "AgX", "Standard"});
            tone_mapping->SetSelectedIndex(static_cast<i32>(settings->_tone_mapping._mode), false);
            tone_mapping->_on_selected_changed += [editor_context](i32 index)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_settings._tone_mapping._mode = static_cast<Render::EToneMappingMode>(index);
                    editor_context.MarkSceneDirty();
                }
            };

            auto *grading_panel = context._content->AddChild<UI::CollapsibleView>("Color Grading");
            grading_panel->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            grading_panel->SetCollapsed(true);
            auto *grading_content = grading_panel->GetContent()->AddChild<UI::VerticalBox>();
            grading_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
            const auto &grading = settings->_color_grading;
            AddCheckBoxRow(grading_content, "Enabled", grading._enabled)->_on_click += [editor_context](bool value)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_settings._color_grading._enabled = value;
                    editor_context.MarkSceneDirty();
                }
            };
            const auto add_grading_slider = [grading_content, editor_context](const String &label, f32 value,
                f32 Render::ColorGradingSettings::*member, f32 minimum, f32 maximum, const String &tooltip)
            {
                auto *slider = AddFloatSliderRow(grading_content, label, minimum, maximum, value,
                    [editor_context, member, minimum, maximum](f32 new_value)
                {
                    if (!std::isfinite(new_value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._color_grading.*member = std::clamp(new_value, minimum, maximum);
                        editor_context.MarkSceneDirty();
                    }
                });
                slider->SetTooltip(tooltip);
            };
            add_grading_slider("Temperature", grading._temperature, &Render::ColorGradingSettings::_temperature, -100.0f, 100.0f,
                "Relative adjustment. Positive values warm the image.");
            add_grading_slider("Tint", grading._tint, &Render::ColorGradingSettings::_tint, -100.0f, 100.0f,
                "Positive values shift toward magenta. Negative values shift toward green.");
            add_grading_slider("Saturation", grading._saturation, &Render::ColorGradingSettings::_saturation, 0.0f, 2.0f, {});
            add_grading_slider("Contrast", grading._contrast, &Render::ColorGradingSettings::_contrast, 0.0f, 2.0f, {});

            auto *filter_button = AddButtonRow(grading_content, "Color Filter", FormatColorButtonText(
                Vector4f(grading._color_filter.x, grading._color_filter.y, grading._color_filter.z, 1.0f)));
            filter_button->SetTooltip("Linear RGB multipliers applied to the image.");
            const Weak<UI::Button> weak_filter_button = std::static_pointer_cast<UI::Button>(filter_button->SharedFromThis());
            filter_button->OnMouseClick() += [editor_context, weak_filter_button](UI::UIEvent &event)
            {
                auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                if (volume == nullptr)
                    return;
                const auto &filter = volume->_settings._color_grading._color_filter;
                ShowEditorColorPicker(event._current_target, Color(filter.x, filter.y, filter.z, 1.0f), "ColorGradingFilter",
                    [editor_context, weak_filter_button](Color value)
                {
                    auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                    if (volume == nullptr || !std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
                        return;
                    auto &filter = volume->_settings._color_grading._color_filter;
                    filter = {std::clamp(value.x, 0.0f, 4.0f), std::clamp(value.y, 0.0f, 4.0f), std::clamp(value.z, 0.0f, 4.0f)};
                    if (const auto button = weak_filter_button.lock())
                        button->SetText(FormatColorButtonText(Vector4f(filter.x, filter.y, filter.z, 1.0f)));
                    editor_context.MarkSceneDirty();
                });
                event._is_handled = true;
            };

            const auto add_grading_vector = [grading_content, editor_context](const String &label, const Vector3f &value,
                Vector3f Render::ColorGradingSettings::*member, f32 minimum, f32 maximum, const String &tooltip)
            {
                const auto inputs = AddVec3InputRow(grading_content, label, std::format("{:.2f}", value.x), std::format("{:.2f}", value.y),
                    std::format("{:.2f}", value.z), [editor_context, member, minimum, maximum](int axis, f32 new_value)
                {
                    if (!std::isfinite(new_value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        (volume->_settings._color_grading.*member)[axis] = std::clamp(new_value, minimum, maximum);
                        editor_context.MarkSceneDirty();
                    }
                });
                for (auto *input : inputs)
                    input->SetTooltip(tooltip);
            };
            add_grading_vector("Lift RGB", grading._lift, &Render::ColorGradingSettings::_lift, -1.0f, 1.0f,
                "Shadow offsets scaled by middle gray.");
            add_grading_vector("Grading Gamma RGB", grading._gamma, &Render::ColorGradingSettings::_gamma, 0.2f, 3.0f,
                "Midtone brightness per channel. Values above 1 brighten midtones.");
            add_grading_vector("Gain RGB", grading._gain, &Render::ColorGradingSettings::_gain, 0.0f, 4.0f,
                "Highlight multipliers per channel.");
            AddButtonRow(grading_content, "Color Grading", "Reset")->OnMouseClick() += [editor_context](UI::UIEvent &event)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_settings._color_grading = Render::ColorGradingSettings{};
                    editor_context.MarkSceneDirty();
                    editor_context.RequestRebuild();
                }
                event._is_handled = true;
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
                [editor_context](f32 value)
                {
                    if (!std::isfinite(value) || value <= 0.0f)
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._auto_exposure._scene_luminance_to_cd_m2 = std::clamp(value, 1.0e-6f, 1.0e6f);
                        editor_context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Low Percentile (%)",
                std::format("{:.2f}", auto_exposure->_low_percentile), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._auto_exposure._low_percentile = std::clamp(value, 0.0f, 99.8f);
                        editor_context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(auto_exposure_content, "High Percentile (%)",
                std::format("{:.2f}", auto_exposure->_high_percentile), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._auto_exposure._high_percentile = std::clamp(value, 0.1f, 100.0f);
                        editor_context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Minimum EV",
                std::format("{:.2f}", auto_exposure->_minimum_ev), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        auto &ae = volume->_settings._auto_exposure;
                        const f32 maximum_ev = std::isfinite(ae._maximum_ev)
                            ? std::clamp(ae._maximum_ev, -23.9f, 24.0f) : 16.0f;
                        ae._minimum_ev = std::clamp(value, -24.0f, maximum_ev - 0.1f);
                        editor_context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Maximum EV",
                std::format("{:.2f}", auto_exposure->_maximum_ev), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        auto &ae = volume->_settings._auto_exposure;
                        const f32 minimum_ev = std::isfinite(ae._minimum_ev)
                            ? std::clamp(ae._minimum_ev, -24.0f, 23.9f) : -12.0f;
                        ae._maximum_ev = std::clamp(value, minimum_ev + 0.1f, 24.0f);
                        editor_context.MarkSceneDirty();
                    }
                });
            const f32 brighten_speed = auto_exposure->_adaptation_speed_brighten >= 0.0f
                ? auto_exposure->_adaptation_speed_brighten : auto_exposure->_adaptation_speed;
            Editor::AddFloatInputRow(auto_exposure_content, "Speed Brighten (EV/s)",
                std::format("{:.2f}", brighten_speed), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._auto_exposure._adaptation_speed_brighten = std::clamp(value, 0.0f, 100.0f);
                        editor_context.MarkSceneDirty();
                    }
                });
            const f32 darken_speed = auto_exposure->_adaptation_speed_darken >= 0.0f
                ? auto_exposure->_adaptation_speed_darken : auto_exposure->_adaptation_speed;
            Editor::AddFloatInputRow(auto_exposure_content, "Speed Darken (EV/s)",
                std::format("{:.2f}", darken_speed), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._auto_exposure._adaptation_speed_darken = std::clamp(value, 0.0f, 100.0f);
                        editor_context.MarkSceneDirty();
                    }
                });
            auto *metering_mode = Editor::AddDropdownRow(
                auto_exposure_content, "Metering", {"Average", "Center Weighted"});
            const i32 metering_index = static_cast<u8>(auto_exposure->_metering_mode) <=
                static_cast<u8>(Render::EExposureMeteringMode::kCenterWeighted)
                ? static_cast<i32>(auto_exposure->_metering_mode) : 0;
            metering_mode->SetSelectedIndex(metering_index, false);
            metering_mode->_on_selected_changed += [editor_context](i32 index)
            {
                if (index < 0 || index > 1)
                    return;
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_settings._auto_exposure._metering_mode = static_cast<Render::EExposureMeteringMode>(index);
                    editor_context.MarkSceneDirty();
                }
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
                [editor_context](bool value)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_settings._depth_of_field._enabled = value;
                    editor_context.MarkSceneDirty();
                }
            };
            Editor::AddFloatInputRow(depth_of_field_content, "Maximum CoC Diameter (px)",
                std::format("{:.1f}", depth_of_field->_maximum_coc_diameter_px), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._depth_of_field._maximum_coc_diameter_px = std::clamp(value, 0.0f, 64.0f);
                        editor_context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(depth_of_field_content, "Aperture Blade Count",
                std::to_string(depth_of_field->_aperture_blade_count), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._depth_of_field._aperture_blade_count =
                            std::clamp(static_cast<i32>(std::round(value)), 3, 9);
                        editor_context.MarkSceneDirty();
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
                [editor_context](bool value)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_settings._lens_flare._enabled = value;
                    editor_context.MarkSceneDirty();
                }
            };
            Editor::AddFloatInputRow(lens_flare_content, "Intensity",
                std::format("{:.3f}", lens_flare->_intensity), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._lens_flare._intensity = std::max(value, 0.0f);
                        editor_context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(lens_flare_content, "Blades (0=Round)",
                std::to_string(lens_flare->_aperture_blade_count), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        const i32 requested_blade_count = static_cast<i32>(std::round(value));
                        volume->_settings._lens_flare._aperture_blade_count = requested_blade_count < 3
                            ? 0 : std::clamp(requested_blade_count, 3, 12);
                        editor_context.MarkSceneDirty();
                    }
                });
            Editor::AddFloatInputRow(lens_flare_content, "Rotation (deg)",
                std::format("{:.1f}", lens_flare->_aperture_rotation_degrees), [editor_context](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                    {
                        volume->_settings._lens_flare._aperture_rotation_degrees = std::clamp(value, -180.0f, 180.0f);
                        editor_context.MarkSceneDirty();
                    }
                });
            AddButtonRow(lens_flare_content, "Elements", "Add Element")->OnMouseClick() +=
                [editor_context](UI::UIEvent &event)
            {
                if (auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>(); volume != nullptr)
                {
                    volume->_settings._lens_flare._elements.emplace_back();
                    editor_context.MarkSceneDirty();
                    editor_context.RequestRebuild();
                }
                event._is_handled = true;
            };

            const Vector<String> element_types{"Ghost", "Halo"};
            for (u32 element_index = 0u; element_index < lens_flare->_elements.size(); ++element_index)
            {
                const String prefix = std::format("Element {}", element_index);
                auto *element_type = AddDropdownRow(lens_flare_content, prefix + " Type", element_types);
                element_type->SetSelectedIndex(static_cast<i32>(lens_flare->_elements[element_index]._type), false);
                element_type->_on_selected_changed += [element_index, editor_context](i32 index)
                {
                    auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                    if (volume == nullptr || index < 0 || index > 1 || element_index >= volume->_settings._lens_flare._elements.size())
                        return;
                    volume->_settings._lens_flare._elements[element_index]._type =
                        static_cast<Render::ELensFlareElementType>(index);
                    editor_context.MarkSceneDirty();
                    editor_context.RequestRebuild();
                };

                const auto add_element_float = [lens_flare_content, element_index, editor_context, prefix]
                    (const String &label, f32 initial_value, f32 Render::LensFlareElementSettings::*member,
                     bool nonnegative)
                {
                    Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                        std::format("{:.3f}", initial_value),
                        [element_index, editor_context, member, nonnegative](f32 value)
                        {
                            auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                            if (!std::isfinite(value) || volume == nullptr || element_index >= volume->_settings._lens_flare._elements.size())
                                return;
                            volume->_settings._lens_flare._elements[element_index].*member =
                                nonnegative ? std::max(value, 0.0f) : value;
                            editor_context.MarkSceneDirty();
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
                    const auto add_ghost_range = [lens_flare_content, element_index, editor_context, prefix]
                        (const String &label, f32 initial_value,
                         f32 Render::LensFlareElementSettings::*member, f32 minimum, f32 maximum)
                    {
                        Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                            std::format("{:.3f}", initial_value),
                            [element_index, editor_context, member, minimum, maximum](f32 value)
                            {
                                auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                                if (!std::isfinite(value) || volume == nullptr || element_index >= volume->_settings._lens_flare._elements.size())
                                    return;
                                volume->_settings._lens_flare._elements[element_index].*member = std::clamp(value, minimum, maximum);
                                editor_context.MarkSceneDirty();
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
                    ghost_profile_type->_on_selected_changed += [element_index, editor_context](i32 index)
                    {
                        auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                        if (volume == nullptr || index < 0 || index > 2 || element_index >= volume->_settings._lens_flare._elements.size())
                            return;
                        volume->_settings._lens_flare._elements[element_index]._ghost_profile_type =
                            static_cast<Render::ELensFlareGhostProfileType>(index);
                        editor_context.MarkSceneDirty();
                        editor_context.RequestRebuild();
                    };

                    const auto add_profile_weight = [lens_flare_content, element_index, editor_context, prefix]
                        (const String &label, f32 initial_value,
                         f32 Render::LensFlareElementSettings::*member, f32 maximum)
                    {
                        Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                            std::format("{:.3f}", initial_value),
                            [element_index, editor_context, member, maximum](f32 value)
                            {
                                auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                                if (!std::isfinite(value) || volume == nullptr || element_index >= volume->_settings._lens_flare._elements.size())
                                    return;
                                volume->_settings._lens_flare._elements[element_index].*member = std::clamp(value, 0.0f, maximum);
                                editor_context.MarkSceneDirty();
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
                const Weak<UI::Button> weak_color_button = std::static_pointer_cast<UI::Button>(color_button->SharedFromThis());
                color_button->OnMouseClick() += [element_index, editor_context, weak_color_button]
                    (UI::UIEvent &event)
                {
                    auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                    if (volume == nullptr || element_index >= volume->_settings._lens_flare._elements.size())
                        return;
                    ShowEditorColorPicker(event._current_target, Color(volume->_settings._lens_flare._elements[element_index]._color),
                        std::format("LensFlareElementColor_{}", element_index), [element_index, editor_context, weak_color_button](Color value)
                    {
                        auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                        if (volume == nullptr || element_index >= volume->_settings._lens_flare._elements.size())
                            return;
                        volume->_settings._lens_flare._elements[element_index]._color = value;
                        if (const auto btn_locked = weak_color_button.lock())
                            btn_locked->SetText(FormatColorButtonText(value, true));
                        editor_context.MarkSceneDirty();
                    });
                    event._is_handled = true;
                };

                AddButtonRow(lens_flare_content, prefix, "Remove")->OnMouseClick() +=
                    [element_index, editor_context](UI::UIEvent &event)
                {
                    auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                    if (volume != nullptr && element_index < volume->_settings._lens_flare._elements.size())
                    {
                        volume->_settings._lens_flare._elements.erase(volume->_settings._lens_flare._elements.begin() + element_index);
                        editor_context.MarkSceneDirty();
                        editor_context.RequestRebuild();
                    }
                    event._is_handled = true;
                };
            }
        }
    }// namespace Editor
}// namespace Ailu
