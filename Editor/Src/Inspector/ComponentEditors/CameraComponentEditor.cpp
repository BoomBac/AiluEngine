#include "Inspector/ComponentEditors/CameraComponentEditor.h"
#include "Scene/Components/CameraComponents.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Inspector/ComponentEditorHelpers.h"
#include "Scene/Scene.h"

#include <cmath>

using namespace Ailu;
using namespace Ailu::UI;

namespace Ailu
{
    namespace Editor
    {
        void CameraComponentEditor::Build(ComponentEditorContext &context)
        {
            auto *comp = context.GetComponent<ECS::CCamera>();
            if (comp == nullptr || context._content == nullptr)
                return;

            _edit_session.Begin(context);
            auto *type_dropdown = Editor::AddDropdownRow(context._content, "Type", {});
            auto *near_input = Editor::AddFloatInputRow(context._content, "Near", {}, {});
            auto *far_input = Editor::AddFloatInputRow(context._content, "Far", {}, {});
            auto *aspect_input = Editor::AddFloatInputRow(context._content, "Aspect", {}, {});
            UI::InputBlock *size_input = nullptr;
            UI::InputBlock *fov_input = nullptr;

            const ComponentEditorContext editor_context = context;
            Editor::AddFloatInputRow(context._content, "Render Scale",
                std::format("{:.2f}", comp->_camera.RenderScale()), [this, editor_context](f32 value)
            {
                if (!std::isfinite(value))
                    return;
                ApplyComponentEdit<ECS::CCamera, f32>(
                    _edit_session, editor_context, "render_scale", "Render Scale", true,
                    [](const ECS::CCamera &c) -> f32 { return c._camera.RenderScale(); },
                    [](ECS::CCamera &c, const f32 &v) { c._camera.RenderScale(v); },
                    [value](ECS::CCamera &c) -> bool
                    {
                        if (c._camera.RenderScale() == value)
                            return false;
                        c._camera.RenderScale(value);
                        return true;
                    });
            });

            auto upsampling_dropdown = Editor::AddDropdownRow(
                context._content, "Upsampling", Vector<String>{"Bilinear", "Point"});
            upsampling_dropdown->SetSelectedIndex(static_cast<i32>(comp->_camera.UpsamplingFilter()));
            upsampling_dropdown->_on_selected_changed += [this, editor_context](i32 index)
            {
                if (index < 0 || index > 1) return;
                ApplyComponentEdit<ECS::CCamera, Render::EUpsamplingFilter>(
                    _edit_session, editor_context, "upsampling_filter", "Upsampling", false,
                    [](const ECS::CCamera &c) -> Render::EUpsamplingFilter { return c._camera.UpsamplingFilter(); },
                    [](ECS::CCamera &c, const Render::EUpsamplingFilter &v) { c._camera.UpsamplingFilter(v); },
                    [index](ECS::CCamera &c) -> bool
                    {
                        const auto filter = static_cast<Render::EUpsamplingFilter>(index);
                        if (c._camera.UpsamplingFilter() == filter)
                            return false;
                        c._camera.UpsamplingFilter(filter);
                        return true;
                    });
            };

            if (comp->_camera.Type() == Render::ECameraType::kOrthographic)
                size_input = Editor::AddFloatInputRow(context._content, "Size", {}, {});

            const auto edit_physical_settings = [this, editor_context](
                const String &key, const String &label, bool continuous, auto &&mutate)
            {
                ApplyComponentEdit<ECS::CCamera, Render::PhysicalCameraSettings>(
                    _edit_session, editor_context, key, label, continuous,
                    [](const ECS::CCamera &c) -> Render::PhysicalCameraSettings { return c._camera.PhysicalSettings(); },
                    [](ECS::CCamera &c, const Render::PhysicalCameraSettings &settings)
                    {
                        c._camera.PhysicalSettings(settings);
                    },
                    [&mutate](ECS::CCamera &c) -> bool
                    {
                        Render::PhysicalCameraSettings settings = c._camera.PhysicalSettings();
                        if (!mutate(settings))
                            return false;
                        c._camera.PhysicalSettings(settings);
                        return true;
                    });
            };

            if (comp->_camera.Type() == Render::ECameraType::kPerspective)
            {
                Render::PhysicalCameraSettings settings = comp->_camera.PhysicalSettings();
                auto lens_mode = Editor::AddDropdownRow(
                    context._content, "Lens Projection", {"Legacy FOV", "Physical Focal Length"});
                lens_mode->SetSelectedIndex(static_cast<i32>(settings._lens_projection_mode), false);
                lens_mode->_on_selected_changed += [edit_physical_settings](i32 index)
                {
                    if (index < 0 || index > 1)
                        return;
                    edit_physical_settings("lens_projection_mode", "Lens Projection", false,
                        [index](Render::PhysicalCameraSettings &value) -> bool
                        {
                            const auto mode = static_cast<Render::ELensProjectionMode>(index);
                            if (value._lens_projection_mode == mode)
                                return false;
                            value._lens_projection_mode = mode;
                            return true;
                        });
                };

                if (settings._lens_projection_mode == Render::ELensProjectionMode::kPhysicalFocalLength)
                {
                    Editor::AddFloatInputRow(context._content, "Sensor Width (mm)",
                        std::format("{:.2f}", settings._sensor_width_mm),
                        [edit_physical_settings](f32 value)
                        {
                            if (!std::isfinite(value)) return;
                            edit_physical_settings("sensor_width_mm", "Sensor Width (mm)", true,
                                [value](Render::PhysicalCameraSettings &physical) -> bool
                                {
                                    if (physical._sensor_width_mm == value) return false;
                                    physical._sensor_width_mm = value;
                                    return true;
                                });
                        });
                    Editor::AddFloatInputRow(context._content, "Sensor Height (mm)",
                        std::format("{:.2f}", settings._sensor_height_mm),
                        [edit_physical_settings](f32 value)
                        {
                            if (!std::isfinite(value)) return;
                            edit_physical_settings("sensor_height_mm", "Sensor Height (mm)", true,
                                [value](Render::PhysicalCameraSettings &physical) -> bool
                                {
                                    if (physical._sensor_height_mm == value) return false;
                                    physical._sensor_height_mm = value;
                                    return true;
                                });
                        });
                    Editor::AddFloatInputRow(context._content, "Focal Length (mm)",
                        std::format("{:.2f}", settings._focal_length_mm),
                        [edit_physical_settings](f32 value)
                        {
                            if (!std::isfinite(value)) return;
                            edit_physical_settings("focal_length_mm", "Focal Length (mm)", true,
                                [value](Render::PhysicalCameraSettings &physical) -> bool
                                {
                                    if (physical._focal_length_mm == value) return false;
                                    physical._focal_length_mm = value;
                                    return true;
                                });
                        });
                    const auto add_read_only_row = [context](const String &label, const String &value)
                    {
                        UI::HorizontalBox *value_box = nullptr;
                        Editor::AddPropertyRow(context._content, label, &value_box);
                        value_box->AddChild<UI::Text>(value);
                    };
                    add_read_only_row("Vertical FOV", std::format("{:.2f} deg", comp->_camera.VerticalFov()));
                }
                else
                {
                    fov_input = Editor::AddFloatInputRow(context._content, "Vertical FOV (deg)", {}, {});
                }
            }

            const Vector<String> exposure_modes = {
                "Legacy Manual", "Manual Physical", "Auto", "Aperture Priority", "Shutter Priority", "Auto ISO"};
            auto exposure_mode = Editor::AddDropdownRow(context._content, "Exposure Mode", exposure_modes);
            exposure_mode->SetSelectedIndex(static_cast<i32>(comp->_camera.PhysicalSettings()._exposure_mode), false);
            exposure_mode->_on_selected_changed += [edit_physical_settings](i32 index)
            {
                if (index < 0 || index > static_cast<i32>(Render::EExposureMode::kAutoISO))
                    return;
                edit_physical_settings("exposure_mode", "Exposure Mode", false,
                    [index](Render::PhysicalCameraSettings &value) -> bool
                    {
                        const auto mode = static_cast<Render::EExposureMode>(index);
                        if (value._exposure_mode == mode)
                            return false;
                        value._exposure_mode = mode;
                        return true;
                    });
            };

            const Render::PhysicalCameraSettings settings = comp->_camera.PhysicalSettings();
            Editor::AddFloatInputRow(context._content, "Focus Distance (m; used by DOF)",
                std::format("{:.2f}", settings._focus_distance_m), [edit_physical_settings](f32 value)
                {
                    if (!std::isfinite(value)) return;
                    edit_physical_settings("focus_distance_m", "Focus Distance", true,
                        [value](Render::PhysicalCameraSettings &physical) -> bool
                        {
                            if (physical._focus_distance_m == value) return false;
                            physical._focus_distance_m = value;
                            return true;
                        });
                });
            Editor::AddFloatInputRow(context._content, "Aperture (f/; used by DOF)",
                std::format("{:.2f}", settings._aperture_f_number), [edit_physical_settings](f32 value)
                {
                    if (!std::isfinite(value)) return;
                    edit_physical_settings("aperture_f_number", "Aperture", true,
                        [value](Render::PhysicalCameraSettings &physical) -> bool
                        {
                            if (physical._aperture_f_number == value) return false;
                            physical._aperture_f_number = value;
                            return true;
                        });
                });
            if (settings._exposure_mode != Render::EExposureMode::kLegacyManual)
            {
                Editor::AddFloatInputRow(context._content, "Shutter (seconds)",
                    std::format("{:.6f}", settings._shutter_seconds), [edit_physical_settings](f32 value)
                    {
                        if (!std::isfinite(value)) return;
                        edit_physical_settings("shutter_seconds", "Shutter", true,
                            [value](Render::PhysicalCameraSettings &physical) -> bool
                            {
                                if (physical._shutter_seconds == value) return false;
                                physical._shutter_seconds = value;
                                return true;
                            });
                    });
                Editor::AddFloatInputRow(context._content, "ISO", std::format("{:.0f}", settings._iso),
                    [edit_physical_settings](f32 value)
                    {
                        if (!std::isfinite(value)) return;
                        edit_physical_settings("iso", "ISO", true,
                            [value](Render::PhysicalCameraSettings &physical) -> bool
                            {
                                if (physical._iso == value) return false;
                                physical._iso = value;
                                return true;
                            });
                    });
                Editor::AddFloatInputRow(context._content, "Exposure Compensation (EV)",
                    std::format("{:.2f}", settings._exposure_compensation_ev),
                    [edit_physical_settings](f32 value)
                    {
                        if (!std::isfinite(value)) return;
                        edit_physical_settings("exposure_compensation_ev", "Exposure Compensation", true,
                            [value](Render::PhysicalCameraSettings &physical) -> bool
                            {
                                if (physical._exposure_compensation_ev == value) return false;
                                physical._exposure_compensation_ev = value;
                                return true;
                            });
                    });
                UI::HorizontalBox *ev_box = nullptr;
                Editor::AddPropertyRow(context._content, "Camera EV100 (settings)", &ev_box);
                ev_box->AddChild<UI::Text>(std::format("{:.2f}", comp->_camera.ComputeEv100()));
                UI::HorizontalBox *exposure_box = nullptr;
                Editor::AddPropertyRow(context._content, "Reference Exposure Multiplier", &exposure_box);
                exposure_box->AddChild<UI::Text>(
                    std::format("{:.5f}", comp->_camera.ComputeExposureMultiplier()));
            }
            else
            {
                UI::HorizontalBox *legacy_box = nullptr;
                Editor::AddPropertyRow(context._content, "Legacy exposure", &legacy_box);
                legacy_box->AddChild<UI::Text>("Controlled by Postprocess Volume");
            }

            const auto format_float = [](double value) { return std::format("{}", static_cast<f32>(value)); };
            const auto format_fov = [](double value) { return std::format("{:.2f}", value); };
            _shared_fields.BindControls(context, {
                {"component_enabled", context._enabled_checkbox}, {"type", type_dropdown}, {"near", near_input, format_float},
                {"far", far_input, format_float}, {"aspect", aspect_input, format_float}, {"size", size_input, format_float}, {"fov", fov_input, format_fov}});
            _edit_session.BindContent(context._content);
            _cached_type = static_cast<i32>(comp->_camera.Type());
            _cached_lens_mode = static_cast<i32>(comp->_camera.PhysicalSettings()._lens_projection_mode);
            _cached_exposure_mode = static_cast<i32>(comp->_camera.PhysicalSettings()._exposure_mode);
        }

        bool CameraComponentEditor::NeedsRebuild(const ComponentEditorContext &context) const
        {
            const auto *comp = context.GetComponent<ECS::CCamera>();
            return comp == nullptr || _cached_type != static_cast<i32>(comp->_camera.Type()) ||
                   _cached_lens_mode != static_cast<i32>(comp->_camera.PhysicalSettings()._lens_projection_mode) ||
                   _cached_exposure_mode != static_cast<i32>(comp->_camera.PhysicalSettings()._exposure_mode);
        }
    }// namespace Editor
}// namespace Ailu
