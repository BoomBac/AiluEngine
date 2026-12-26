#include "Inspector/ComponentEditors/PostprocessVolumeComponentEditor.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Components/EnvironmentComponents.h"
#include "Framework/Math/Color.h"
#include "UI/ColorPicker.h"
#include "UI/Container.h"
#include "UI/UIFramework.h"

#include <algorithm>
#include <type_traits>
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

            _edit_session.Begin(context);
            const ComponentEditorContext editor_context = context;
            const auto edit_volume = [this, editor_context](const String &key, const String &label, bool continuous, auto &&mutate)
            {
                return EditComponentSnapshot<ECS::PostprocessVolumeComponent>(
                    _edit_session, editor_context, key, label, continuous, std::forward<decltype(mutate)>(mutate));
            };
            auto *settings = &component->_settings;
            AddCheckBoxRow(context._content, "Global", component->_is_global)->_on_click +=
                [edit_volume](bool value)
            {
                edit_volume("global", "Global", false, [value](ECS::PostprocessVolumeComponent &volume) -> bool
                {
                    if (volume._is_global == value)
                        return false;
                    volume._is_global = value;
                    return true;
                });
            };
            AddFloatInputRow(context._content, "Priority", std::to_string(component->_priority),
                             [edit_volume](f32 value)
            {
                if (!std::isfinite(value))
                    return;
                const i32 next = static_cast<i32>(value);
                edit_volume("priority", "Priority", true, [next](ECS::PostprocessVolumeComponent &volume) -> bool
                {
                    if (volume._priority == next)
                        return false;
                    volume._priority = next;
                    return true;
                });
            });

            AddCheckBoxRow(context._content, "Bloom", settings->_bloom._enabled)->_on_click +=
                [edit_volume](bool value)
            {
                edit_volume("bloom_enabled", "Bloom", false, [value](ECS::PostprocessVolumeComponent &volume) -> bool
                {
                    if (volume._settings._bloom._enabled == value)
                        return false;
                    volume._settings._bloom._enabled = value;
                    return true;
                });
            };
            AddFloatInputRow(context._content, "Bloom Intensity", std::format("{:.3f}", settings->_bloom._intensity),
                             [edit_volume](f32 value)
                             {
                                 if (!std::isfinite(value))
                                     return;
                                 const f32 next = value;
                                 edit_volume("bloom_intensity", "Bloom Intensity", true,
                                     [next](ECS::PostprocessVolumeComponent &volume) -> bool
                                     {
                                         if (volume._settings._bloom._intensity == next)
                                             return false;
                                         volume._settings._bloom._intensity = next;
                                         return true;
                                     });
                             });
            AddFloatInputRow(context._content, "Bloom Radius", std::format("{:.3f}", settings->_bloom._radius),
                             [edit_volume](f32 value)
                             {
                                 if (!std::isfinite(value))
                                     return;
                                 const f32 next = value;
                                 edit_volume("bloom_radius", "Bloom Radius", true,
                                     [next](ECS::PostprocessVolumeComponent &volume) -> bool
                                     {
                                         if (volume._settings._bloom._radius == next)
                                             return false;
                                         volume._settings._bloom._radius = next;
                                         return true;
                                     });
                             });
            AddFloatInputRow(context._content, "Exposure", std::format("{:.3f}", settings->_tone_mapping._exposure),
                             [edit_volume](f32 value)
                             {
                                 if (!std::isfinite(value))
                                     return;
                                 const f32 next = value;
                                 edit_volume("exposure", "Exposure", true,
                                     [next](ECS::PostprocessVolumeComponent &volume) -> bool
                                     {
                                         if (volume._settings._tone_mapping._exposure == next)
                                             return false;
                                         volume._settings._tone_mapping._exposure = next;
                                         return true;
                                     });
                             });

            AddFloatInputRow(context._content, "Output Gamma", std::format("{:.3f}", settings->_tone_mapping._gamma),
                             [edit_volume](f32 value)
                             {
                                 if (!std::isfinite(value))
                                     return;
                                 const f32 next = std::max(value, 0.01f);
                                 edit_volume("output_gamma", "Output Gamma", true,
                                     [next](ECS::PostprocessVolumeComponent &volume) -> bool
                                     {
                                         if (volume._settings._tone_mapping._gamma == next)
                                             return false;
                                         volume._settings._tone_mapping._gamma = next;
                                         return true;
                                     });
                             });

            auto *tone_mapping = AddDropdownRow(context._content, "Tone Mapping", {"None", "ACES", "AgX", "Standard"});
            tone_mapping->SetSelectedIndex(static_cast<i32>(settings->_tone_mapping._mode), false);
            tone_mapping->_on_selected_changed += [edit_volume](i32 index)
            {
                if (index < 0 || index > 3)
                    return;
                edit_volume("tone_mapping", "Tone Mapping", false,
                    [index](ECS::PostprocessVolumeComponent &volume) -> bool
                    {
                        const auto next = static_cast<Render::EToneMappingMode>(index);
                        if (volume._settings._tone_mapping._mode == next)
                            return false;
                        volume._settings._tone_mapping._mode = next;
                        return true;
                    });
            };

            auto *grading_panel = context._content->AddChild<UI::CollapsibleView>("Color Grading");
            grading_panel->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            grading_panel->SetCollapsed(true);
            auto *grading_content = grading_panel->GetContent()->AddChild<UI::VerticalBox>();
            grading_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
            const auto &grading = settings->_color_grading;
            AddCheckBoxRow(grading_content, "Enabled", grading._enabled)->_on_click += [edit_volume](bool value)
            {
                edit_volume("grading_enabled", "Color Grading Enabled", false,
                    [value](ECS::PostprocessVolumeComponent &volume) -> bool
                    {
                        if (volume._settings._color_grading._enabled == value)
                            return false;
                        volume._settings._color_grading._enabled = value;
                        return true;
                    });
            };
            const auto add_grading_slider = [grading_content, edit_volume](const String &label, f32 value,
                f32 Render::ColorGradingSettings::*member, f32 minimum, f32 maximum, const String &tooltip)
            {
                auto *slider = AddFloatSliderRow(grading_content, label, minimum, maximum, value,
                    [edit_volume, member, minimum, maximum, label](f32 new_value)
                {
                    if (!std::isfinite(new_value))
                        return;
                    const f32 next = std::clamp(new_value, minimum, maximum);
                    edit_volume("grading_" + label, label, true,
                        [member, next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._color_grading.*member;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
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
            filter_button->OnMouseClick() += [this, edit_volume, editor_context, weak_filter_button](UI::UIEvent &event)
            {
                auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                if (volume == nullptr)
                    return;
                const auto &filter = volume->_settings._color_grading._color_filter;
                ShowEditorColorPicker(event._current_target, Color(filter.x, filter.y, filter.z, 1.0f), "ColorGradingFilter",
                    [edit_volume, editor_context, weak_filter_button](Color value)
                {
                    if (editor_context._is_current && !editor_context._is_current())
                        return;
                    if (!std::isfinite(value.x) || !std::isfinite(value.y) || !std::isfinite(value.z))
                        return;
                    const Vector3f next(std::clamp(value.x, 0.0f, 4.0f), std::clamp(value.y, 0.0f, 4.0f),
                                        std::clamp(value.z, 0.0f, 4.0f));
                    const bool edited = edit_volume("grading_color_filter", "Color Filter", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            if (volume._settings._color_grading._color_filter == next)
                                return false;
                            volume._settings._color_grading._color_filter = next;
                            return true;
                        });
                    if (edited)
                        if (const auto button = weak_filter_button.lock())
                            button->SetText(FormatColorButtonText(Vector4f(next.x, next.y, next.z, 1.0f)));
                }, _edit_session.MakeFinishCallback());
                event._is_handled = true;
            };

            const auto add_grading_vector = [grading_content, edit_volume](const String &label, const Vector3f &value,
                Vector3f Render::ColorGradingSettings::*member, f32 minimum, f32 maximum, const String &tooltip)
            {
                const auto inputs = AddVec3InputRow(grading_content, label, std::format("{:.2f}", value.x), std::format("{:.2f}", value.y),
                    std::format("{:.2f}", value.z), [edit_volume, member, minimum, maximum, label](int axis, f32 new_value)
                {
                    if (axis < 0 || axis > 2 || !std::isfinite(new_value))
                        return;
                    const f32 next = std::clamp(new_value, minimum, maximum);
                    edit_volume(std::format("grading_{}[{}]", label, axis), label, true,
                        [member, axis, next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            Vector3f &field = volume._settings._color_grading.*member;
                            if (field[axis] == next)
                                return false;
                            field[axis] = next;
                            return true;
                        });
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
            AddButtonRow(grading_content, "Color Grading", "Reset")->OnMouseClick() += [edit_volume, editor_context](UI::UIEvent &event)
            {
                const bool edited = edit_volume("grading_reset", "Reset Color Grading", false,
                    [](ECS::PostprocessVolumeComponent &volume) -> bool
                    {
                        volume._settings._color_grading = Render::ColorGradingSettings{};
                        return true;
                    });
                if (edited)
                    editor_context.RequestRebuild();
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
                [edit_volume](f32 value)
                {
                    if (!std::isfinite(value) || value <= 0.0f)
                        return;
                    const f32 next = std::clamp(value, 1.0e-6f, 1.0e6f);
                    edit_volume("auto_exposure_luminance", "Scene Luminance to cd/m2", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._auto_exposure._scene_luminance_to_cd_m2;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Low Percentile (%)",
                std::format("{:.2f}", auto_exposure->_low_percentile), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::clamp(value, 0.0f, 99.8f);
                    edit_volume("auto_exposure_low_percentile", "Low Percentile (%)", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._auto_exposure._low_percentile;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            Editor::AddFloatInputRow(auto_exposure_content, "High Percentile (%)",
                std::format("{:.2f}", auto_exposure->_high_percentile), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::clamp(value, 0.1f, 100.0f);
                    edit_volume("auto_exposure_high_percentile", "High Percentile (%)", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._auto_exposure._high_percentile;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Minimum EV",
                std::format("{:.2f}", auto_exposure->_minimum_ev), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    edit_volume("auto_exposure_minimum_ev", "Minimum EV", true,
                        [value](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            auto &ae = volume._settings._auto_exposure;
                            const f32 maximum_ev = std::isfinite(ae._maximum_ev)
                                ? std::clamp(ae._maximum_ev, -23.9f, 24.0f) : 16.0f;
                            const f32 next = std::clamp(value, -24.0f, maximum_ev - 0.1f);
                            if (ae._minimum_ev == next)
                                return false;
                            ae._minimum_ev = next;
                            return true;
                        });
                });
            Editor::AddFloatInputRow(auto_exposure_content, "Maximum EV",
                std::format("{:.2f}", auto_exposure->_maximum_ev), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    edit_volume("auto_exposure_maximum_ev", "Maximum EV", true,
                        [value](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            auto &ae = volume._settings._auto_exposure;
                            const f32 minimum_ev = std::isfinite(ae._minimum_ev)
                                ? std::clamp(ae._minimum_ev, -24.0f, 23.9f) : -12.0f;
                            const f32 next = std::clamp(value, minimum_ev + 0.1f, 24.0f);
                            if (ae._maximum_ev == next)
                                return false;
                            ae._maximum_ev = next;
                            return true;
                        });
                });
            const f32 brighten_speed = auto_exposure->_adaptation_speed_brighten >= 0.0f
                ? auto_exposure->_adaptation_speed_brighten : auto_exposure->_adaptation_speed;
            Editor::AddFloatInputRow(auto_exposure_content, "Speed Brighten (EV/s)",
                std::format("{:.2f}", brighten_speed), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::clamp(value, 0.0f, 100.0f);
                    edit_volume("auto_exposure_brighten", "Speed Brighten (EV/s)", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._auto_exposure._adaptation_speed_brighten;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            const f32 darken_speed = auto_exposure->_adaptation_speed_darken >= 0.0f
                ? auto_exposure->_adaptation_speed_darken : auto_exposure->_adaptation_speed;
            Editor::AddFloatInputRow(auto_exposure_content, "Speed Darken (EV/s)",
                std::format("{:.2f}", darken_speed), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::clamp(value, 0.0f, 100.0f);
                    edit_volume("auto_exposure_darken", "Speed Darken (EV/s)", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._auto_exposure._adaptation_speed_darken;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            auto *metering_mode = Editor::AddDropdownRow(
                auto_exposure_content, "Metering", {"Average", "Center Weighted"});
            const i32 metering_index = static_cast<u8>(auto_exposure->_metering_mode) <=
                static_cast<u8>(Render::EExposureMeteringMode::kCenterWeighted)
                ? static_cast<i32>(auto_exposure->_metering_mode) : 0;
            metering_mode->SetSelectedIndex(metering_index, false);
            metering_mode->_on_selected_changed += [edit_volume](i32 index)
            {
                if (index < 0 || index > 1)
                    return;
                edit_volume("auto_exposure_metering", "Metering", false,
                    [index](ECS::PostprocessVolumeComponent &volume) -> bool
                    {
                        const auto next = static_cast<Render::EExposureMeteringMode>(index);
                        if (volume._settings._auto_exposure._metering_mode == next)
                            return false;
                        volume._settings._auto_exposure._metering_mode = next;
                        return true;
                    });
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
                [edit_volume](bool value)
            {
                edit_volume("dof_enabled", "Depth of Field Enabled", false,
                    [value](ECS::PostprocessVolumeComponent &volume) -> bool
                    {
                        if (volume._settings._depth_of_field._enabled == value)
                            return false;
                        volume._settings._depth_of_field._enabled = value;
                        return true;
                    });
            };
            Editor::AddFloatInputRow(depth_of_field_content, "Maximum CoC Diameter (px)",
                std::format("{:.1f}", depth_of_field->_maximum_coc_diameter_px), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::clamp(value, 0.0f, 64.0f);
                    edit_volume("dof_max_coc", "Maximum CoC Diameter (px)", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._depth_of_field._maximum_coc_diameter_px;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            Editor::AddFloatInputRow(depth_of_field_content, "Aperture Blade Count",
                std::to_string(depth_of_field->_aperture_blade_count), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const i32 next = std::clamp(static_cast<i32>(std::round(value)), 3, 9);
                    edit_volume("dof_blade_count", "Aperture Blade Count", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            i32 &field = volume._settings._depth_of_field._aperture_blade_count;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            auto *glare_panel = context._content->AddChild<UI::CollapsibleView>("Screen HDR Glare");
            glare_panel->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            glare_panel->SetCollapsed(true);
            auto *glare_content = static_cast<UI::VerticalBox *>(glare_panel->GetContent()->AddChild<UI::VerticalBox>());
            glare_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
            const auto &glare_settings = settings->_screen_glare;
            const auto add_glare_bool = [glare_content, edit_volume, &glare_settings](const String &label, bool Render::ScreenGlareSettings::*member)
            {
                AddCheckBoxRow(glare_content, label, glare_settings.*member)->_on_click +=
                    [edit_volume, member, label](bool value)
                {
                    edit_volume("screen_glare_" + label, label, false, [member, value](ECS::PostprocessVolumeComponent &volume)
                    {
                        auto &field = volume._settings._screen_glare.*member;
                        if (field == value)
                            return false;
                        field = value;
                        return true;
                    });
                };
            };
            const auto add_glare_float = [glare_content, edit_volume, &glare_settings](const String &label, auto member, f32 lo, f32 hi)
            {
                Editor::AddFloatInputRow(glare_content, label, std::format("{:.4f}", static_cast<f32>(glare_settings.*member)),
                    [edit_volume, member, label, lo, hi](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    edit_volume("screen_glare_" + label, label, true, [member, value, lo, hi](ECS::PostprocessVolumeComponent &volume)
                    {
                        auto &field = volume._settings._screen_glare.*member;
                        using T = std::remove_reference_t<decltype(field)>;
                        const T next = static_cast<T>(std::clamp(value, lo, hi));
                        if (field == next)
                            return false;
                        field = next;
                        return true;
                    });
                });
            };
            using GlareField = Render::ScreenGlareSettings;
            add_glare_bool("Enabled", &GlareField::_enabled);
            add_glare_float("Intensity", &GlareField::_intensity, 0.0f, 4.0f);
            add_glare_float("Threshold Scene", &GlareField::_threshold_scene, 0.0f, 100.0f);
            add_glare_float("Knee Scene", &GlareField::_knee_scene, 1e-06f, 100.0f);
            add_glare_float("Regular", &GlareField::_regular, 0.0f, 2.0f);
            add_glare_float("Reversed", &GlareField::_reversed, 0.0f, 2.0f);
            add_glare_float("Warped", &GlareField::_warped, 0.0f, 2.0f);
            add_glare_float("Ghost Count", &GlareField::_ghost_count, 1.0f, 6.0f);
            add_glare_float("Ghost Start", &GlareField::_ghost_start, 0.1f, 3.0f);
            add_glare_float("Ghost Exponent", &GlareField::_ghost_exponent, 0.1f, 2.0f);
            add_glare_float("Ghost Dimmer", &GlareField::_ghost_dimmer, 0.0f, 1.0f);
            add_glare_float("Vignette", &GlareField::_vignette, 0.0f, 1.0f);
            add_glare_float("Warp X", &GlareField::_warp_x, 0.1f, 4.0f);
            add_glare_float("Warp Y", &GlareField::_warp_y, 0.1f, 4.0f);
            add_glare_float("Chromatic", &GlareField::_chromatic, 0.0f, 0.05f);
            add_glare_float("Star", &GlareField::_star, 0.0f, 1.0f);
            add_glare_float("Star Angle", &GlareField::_star_angle, -180.0f, 180.0f);
            add_glare_float("Star Half Life Px", &GlareField::_star_half_life_px, 1.0f, 128.0f);
            add_glare_float("Star Rounds", &GlareField::_star_rounds, 1.0f, 3.0f);
            add_glare_float("Streak", &GlareField::_streak, 0.0f, 2.0f);
            add_glare_float("Streak Angle", &GlareField::_streak_angle, -180.0f, 180.0f);
            add_glare_float("Streak Length Px", &GlareField::_streak_length_px, 1.0f, 128.0f);
            add_glare_float("Wide Halo", &GlareField::_wide_halo, 0.0f, 1.0f);
            add_glare_float("Halo Radius Px", &GlareField::_halo_radius_px, 1.0f, 200.0f);
            add_glare_bool("Redistribute Star Halo", &GlareField::_redistribute_star_halo);

            auto *lens_flare_panel = context._content->AddChild<UI::CollapsibleView>("Lens Flare");
            lens_flare_panel->GetSlotAs<UI::LinearSlot>()
                .SizePolicy(UI::ESizePolicy::kFill, UI::ESizePolicy::kAuto);
            lens_flare_panel->SetCollapsed(true);
            auto *lens_flare_content = static_cast<UI::VerticalBox *>(
                lens_flare_panel->GetContent()->AddChild<UI::VerticalBox>());
            lens_flare_content->SetPadding(UI::Padding(2.0f, 2.0f, 2.0f, 2.0f));
            auto *lens_flare = &settings->_lens_flare;
            AddCheckBoxRow(lens_flare_content, "Enabled", lens_flare->_enabled)->_on_click +=
                [edit_volume](bool value)
            {
                edit_volume("lens_flare_enabled", "Lens Flare Enabled", false,
                    [value](ECS::PostprocessVolumeComponent &volume) -> bool
                    {
                        if (volume._settings._lens_flare._enabled == value)
                            return false;
                        volume._settings._lens_flare._enabled = value;
                        return true;
                    });
            };
            Editor::AddFloatInputRow(lens_flare_content, "Intensity",
                std::format("{:.3f}", lens_flare->_intensity), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::max(value, 0.0f);
                    edit_volume("lens_flare_intensity", "Lens Flare Intensity", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._lens_flare._intensity;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            Editor::AddFloatInputRow(lens_flare_content, "Blades (0=Round)",
                std::to_string(lens_flare->_aperture_blade_count), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const i32 requested_blade_count = static_cast<i32>(std::round(value));
                    const i32 next = requested_blade_count < 3 ? 0 : std::clamp(requested_blade_count, 3, 12);
                    edit_volume("lens_flare_blades", "Lens Flare Blades", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            i32 &field = volume._settings._lens_flare._aperture_blade_count;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            Editor::AddFloatInputRow(lens_flare_content, "Rotation (deg)",
                std::format("{:.1f}", lens_flare->_aperture_rotation_degrees), [edit_volume](f32 value)
                {
                    if (!std::isfinite(value))
                        return;
                    const f32 next = std::clamp(value, -180.0f, 180.0f);
                    edit_volume("lens_flare_rotation", "Lens Flare Rotation", true,
                        [next](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            f32 &field = volume._settings._lens_flare._aperture_rotation_degrees;
                            if (field == next)
                                return false;
                            field = next;
                            return true;
                        });
                });
            AddButtonRow(lens_flare_content, "Elements", "Add Element")->OnMouseClick() +=
                [edit_volume, editor_context](UI::UIEvent &event)
            {
                const bool edited = edit_volume("lens_flare_add_element", "Add Lens Flare Element", false,
                    [](ECS::PostprocessVolumeComponent &volume) -> bool
                    {
                        volume._settings._lens_flare._elements.emplace_back();
                        return true;
                    });
                if (edited)
                    editor_context.RequestRebuild();
                event._is_handled = true;
            };

            const Vector<String> element_types{"Ghost", "Halo"};
            for (u32 element_index = 0u; element_index < lens_flare->_elements.size(); ++element_index)
            {
                const String prefix = std::format("Element {}", element_index);
                auto *element_type = AddDropdownRow(lens_flare_content, prefix + " Type", element_types);
                element_type->SetSelectedIndex(static_cast<i32>(lens_flare->_elements[element_index]._type), false);
                element_type->_on_selected_changed += [edit_volume, editor_context, element_index](i32 index)
                {
                    if (index < 0 || index > 1)
                        return;
                    const bool edited = edit_volume(std::format("lens_flare_element:{}:type", element_index),
                        "Lens Flare Element Type", false,
                        [element_index, index](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            auto &elements = volume._settings._lens_flare._elements;
                            if (element_index >= elements.size())
                                return false;
                            const auto next = static_cast<Render::ELensFlareElementType>(index);
                            if (elements[element_index]._type == next)
                                return false;
                            elements[element_index]._type = next;
                            return true;
                        });
                    if (edited)
                        editor_context.RequestRebuild();
                };

                const auto add_element_float = [lens_flare_content, element_index, edit_volume, prefix]
                    (const String &label, f32 initial_value, f32 Render::LensFlareElementSettings::*member,
                     bool nonnegative)
                {
                    Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                        std::format("{:.3f}", initial_value),
                        [element_index, edit_volume, member, nonnegative, label, prefix](f32 value)
                        {
                            if (!std::isfinite(value))
                                return;
                            const f32 next = nonnegative ? std::max(value, 0.0f) : value;
                            edit_volume(std::format("lens_flare_element:{}:{}", element_index, label),
                                prefix + " " + label, true,
                                [element_index, member, next](ECS::PostprocessVolumeComponent &volume) -> bool
                                {
                                    auto &elements = volume._settings._lens_flare._elements;
                                    if (element_index >= elements.size())
                                        return false;
                                    f32 &field = elements[element_index].*member;
                                    if (field == next)
                                        return false;
                                    field = next;
                                    return true;
                                });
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
                    const auto add_ghost_range = [lens_flare_content, element_index, edit_volume, prefix]
                        (const String &label, f32 initial_value,
                         f32 Render::LensFlareElementSettings::*member, f32 minimum, f32 maximum)
                    {
                        Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                            std::format("{:.3f}", initial_value),
                            [element_index, edit_volume, member, minimum, maximum, label, prefix](f32 value)
                            {
                                if (!std::isfinite(value))
                                    return;
                                const f32 next = std::clamp(value, minimum, maximum);
                                edit_volume(std::format("lens_flare_element:{}:{}", element_index, label),
                                    prefix + " " + label, true,
                                    [element_index, member, next](ECS::PostprocessVolumeComponent &volume) -> bool
                                    {
                                        auto &elements = volume._settings._lens_flare._elements;
                                        if (element_index >= elements.size())
                                            return false;
                                        f32 &field = elements[element_index].*member;
                                        if (field == next)
                                            return false;
                                        field = next;
                                        return true;
                                    });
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
                    ghost_profile_type->_on_selected_changed += [edit_volume, editor_context, element_index](i32 index)
                    {
                        if (index < 0 || index > 2)
                            return;
                        const bool edited = edit_volume(std::format("lens_flare_element:{}:ghost_profile", element_index),
                            "Lens Flare Ghost Profile", false,
                            [element_index, index](ECS::PostprocessVolumeComponent &volume) -> bool
                            {
                                auto &elements = volume._settings._lens_flare._elements;
                                if (element_index >= elements.size())
                                    return false;
                                const auto next = static_cast<Render::ELensFlareGhostProfileType>(index);
                                if (elements[element_index]._ghost_profile_type == next)
                                    return false;
                                elements[element_index]._ghost_profile_type = next;
                                return true;
                            });
                        if (edited)
                            editor_context.RequestRebuild();
                    };

                    const auto add_profile_weight = [lens_flare_content, element_index, edit_volume, prefix]
                        (const String &label, f32 initial_value,
                         f32 Render::LensFlareElementSettings::*member, f32 maximum)
                    {
                        Editor::AddFloatInputRow(lens_flare_content, prefix + " " + label,
                            std::format("{:.3f}", initial_value),
                            [element_index, edit_volume, member, maximum, label, prefix](f32 value)
                            {
                                if (!std::isfinite(value))
                                    return;
                                const f32 next = std::clamp(value, 0.0f, maximum);
                                edit_volume(std::format("lens_flare_element:{}:{}", element_index, label),
                                    prefix + " " + label, true,
                                    [element_index, member, next](ECS::PostprocessVolumeComponent &volume) -> bool
                                    {
                                        auto &elements = volume._settings._lens_flare._elements;
                                        if (element_index >= elements.size())
                                            return false;
                                        f32 &field = elements[element_index].*member;
                                        if (field == next)
                                            return false;
                                        field = next;
                                        return true;
                                    });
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
                color_button->OnMouseClick() += [this, edit_volume, editor_context, element_index, weak_color_button]
                    (UI::UIEvent &event)
                {
                    auto *volume = editor_context.ResolveComponent<ECS::PostprocessVolumeComponent>();
                    if (volume == nullptr || element_index >= volume->_settings._lens_flare._elements.size())
                        return;
                    ShowEditorColorPicker(event._current_target, Color(volume->_settings._lens_flare._elements[element_index]._color),
                        std::format("LensFlareElementColor_{}", element_index),
                        [edit_volume, editor_context, element_index, weak_color_button](Color value)
                    {
                        if (editor_context._is_current && !editor_context._is_current())
                            return;
                        const bool edited = edit_volume(std::format("lens_flare_element:{}:color", element_index),
                            "Lens Flare Element Color", true,
                            [element_index, value](ECS::PostprocessVolumeComponent &volume) -> bool
                            {
                                auto &elements = volume._settings._lens_flare._elements;
                                if (element_index >= elements.size())
                                    return false;
                                if (elements[element_index]._color.r == value.r && elements[element_index]._color.g == value.g &&
                                    elements[element_index]._color.b == value.b && elements[element_index]._color.a == value.a)
                                    return false;
                                elements[element_index]._color = value;
                                return true;
                            });
                        if (edited)
                            if (const auto btn_locked = weak_color_button.lock())
                                btn_locked->SetText(FormatColorButtonText(value, true));
                    }, _edit_session.MakeFinishCallback());
                    event._is_handled = true;
                };

                AddButtonRow(lens_flare_content, prefix, "Remove")->OnMouseClick() +=
                    [edit_volume, editor_context, element_index](UI::UIEvent &event)
                {
                    const bool edited = edit_volume(std::format("lens_flare_remove:{}", element_index),
                        "Remove Lens Flare Element", false,
                        [element_index](ECS::PostprocessVolumeComponent &volume) -> bool
                        {
                            auto &elements = volume._settings._lens_flare._elements;
                            if (element_index >= elements.size())
                                return false;
                            elements.erase(elements.begin() + element_index);
                            return true;
                        });
                    if (edited)
                        editor_context.RequestRebuild();
                    event._is_handled = true;
                };
            }
            _edit_session.BindContent(context._content);
        }
    }// namespace Editor
}// namespace Ailu
