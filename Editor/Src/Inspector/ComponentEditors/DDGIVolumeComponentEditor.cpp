#include "Inspector/ComponentEditors/DDGIVolumeComponentEditor.h"

#include "Inspector/ComponentEditorHelpers.h"
#include "Inspector/ComponentEditorRegistry.h"
#include "Scene/Components/GIComponents.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>

namespace Ailu::Editor
{
    void DDGIVolumeComponentEditor::Build(ComponentEditorContext &context)
    {
        auto *component = context.GetComponent<ECS::DDGIVolumeComponent>();
        if (component == nullptr || context._content == nullptr)
            return;

        _edit_session.Begin(context);
        const ComponentEditorContext editor_context = context;
        AddVec3InputRow(context._content, "Probe Count", std::to_string(component->_probe_count.x),
                        std::to_string(component->_probe_count.y), std::to_string(component->_probe_count.z),
                        [this, editor_context](int axis, f32 value)
                        {
                            if (axis < 0 || axis > 2 || !std::isfinite(value))
                                return;
                            const double rounded = std::round(static_cast<double>(value));
                            const double max_count = static_cast<double>(std::numeric_limits<u32>::max());
                            const u32 next = static_cast<u32>(std::clamp(rounded, 1.0, max_count));
                            ApplyComponentEdit<ECS::DDGIVolumeComponent, u32>(
                                _edit_session, editor_context, std::format("probe_count[{}]", axis), "Probe Count", true,
                                [axis](const ECS::DDGIVolumeComponent &c) -> u32 { return c._probe_count[axis]; },
                                [axis](ECS::DDGIVolumeComponent &c, const u32 &v) { c._probe_count[axis] = v; },
                                [axis, next](ECS::DDGIVolumeComponent &c) -> bool
                                {
                                    if (c._probe_count[axis] == next)
                                        return false;
                                    c._probe_count[axis] = next;
                                    return true;
                                });
                        });
        AddVec3InputRow(context._content, "Probe Spacing", std::format("{:.2f}", component->_probe_spacing.x),
                        std::format("{:.2f}", component->_probe_spacing.y),
                        std::format("{:.2f}", component->_probe_spacing.z),
                        [this, editor_context](int axis, f32 value)
                        {
                            if (axis < 0 || axis > 2 || !std::isfinite(value))
                                return;
                            const f32 next = std::max(0.001f, value);
                            ApplyComponentEdit<ECS::DDGIVolumeComponent, f32>(
                                _edit_session, editor_context, std::format("probe_spacing[{}]", axis), "Probe Spacing", true,
                                [axis](const ECS::DDGIVolumeComponent &c) -> f32 { return c._probe_spacing[axis]; },
                                [axis](ECS::DDGIVolumeComponent &c, const f32 &v) { c._probe_spacing[axis] = v; },
                                [axis, next](ECS::DDGIVolumeComponent &c) -> bool
                                {
                                    if (c._probe_spacing[axis] == next)
                                        return false;
                                    c._probe_spacing[axis] = next;
                                    return true;
                                });
                        });
        auto *draw = AddCheckBoxRow(context._content, "Draw Probes", component->_draw_probes);
        draw->_on_click += [this, editor_context](bool enabled)
        {
            EditComponentMember<ECS::DDGIVolumeComponent>(_edit_session, editor_context, "draw_probes", "Draw Probes", false,
                &ECS::DDGIVolumeComponent::_draw_probes, [enabled](bool &field) { field = enabled; });
        };

        auto *use_relocation = AddCheckBoxRow(context._content, "Probe Relocation", component->_use_probe_relocation);
        use_relocation->_on_click += [this, editor_context](bool enabled)
        {
            EditComponentMember<ECS::DDGIVolumeComponent>(_edit_session, editor_context, "use_probe_relocation", "Probe Relocation", false,
                &ECS::DDGIVolumeComponent::_use_probe_relocation, [enabled](bool &field) { field = enabled; });
        };

        auto *relocation_debug = AddCheckBoxRow(context._content, "Relocation Debug",
                                                component->_draw_relocation_debug);
        relocation_debug->_on_click += [this, editor_context](bool enabled)
        {
            EditComponentMember<ECS::DDGIVolumeComponent>(_edit_session, editor_context, "draw_relocation_debug", "Relocation Debug", false,
                &ECS::DDGIVolumeComponent::_draw_relocation_debug, [enabled](bool &field) { field = enabled; });
        };

        AddFloatSliderRow(context._content, "Backface Threshold", 0.0f, 1.0f,
                          component->_relocation_backface_threshold,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::DDGIVolumeComponent>(_edit_session, editor_context, "relocation_backface_threshold", "Backface Threshold", true,
                &ECS::DDGIVolumeComponent::_relocation_backface_threshold, [value](f32 &field) { field = std::clamp(value, 0.0f, 1.0f); });
        });
        AddFloatSliderRow(context._content, "Random Ray Backface Threshold", 0.0f, 1.0f,
                          component->_random_ray_backface_threshold,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::DDGIVolumeComponent>(_edit_session, editor_context, "random_ray_backface_threshold", "Random Ray Backface Threshold", true,
                &ECS::DDGIVolumeComponent::_random_ray_backface_threshold, [value](f32 &field) { field = std::clamp(value, 0.0f, 1.0f); });
        });
        AddFloatSliderRow(context._content, "Min Frontface Ratio", 0.0f, 0.5f,
                          component->_relocation_min_frontface_distance_ratio,
                          [this, editor_context](f32 value)
        {
            if (!std::isfinite(value))
                return;
            EditComponentMember<ECS::DDGIVolumeComponent>(_edit_session, editor_context, "relocation_min_frontface_distance_ratio", "Min Frontface Ratio", true,
                &ECS::DDGIVolumeComponent::_relocation_min_frontface_distance_ratio, [value](f32 &field) { field = std::clamp(value, 0.0f, 0.5f); });
        });

        auto *freeze_ray_rotation = AddCheckBoxRow(context._content, "Freeze Ray Rotation",
                                                    component->_freeze_ray_rotation);
        freeze_ray_rotation->_on_click += [this, editor_context](bool enabled)
        {
            EditComponentMember<ECS::DDGIVolumeComponent>(_edit_session, editor_context, "freeze_ray_rotation", "Freeze Ray Rotation", false,
                &ECS::DDGIVolumeComponent::_freeze_ray_rotation, [enabled](bool &field) { field = enabled; });
        };

        const Vector<String> debug_mode_names{"Radiance", "Distance", "Hit Type", "Ray Direction", "Irradiance",
                                              "Distance Mean", "Distance Variance", "Final Weight"};
        auto *debug_mode = AddDropdownRow(context._content, "Debug Mode", debug_mode_names);
        const i32 debug_mode_index = std::clamp(static_cast<i32>(component->_debug_mode), 0,
                                                static_cast<i32>(debug_mode_names.size()) - 1);
        debug_mode->SetSelectedIndex(debug_mode_index, false);
        debug_mode->_on_selected_changed += [this, editor_context](i32 index)
        {
            if (index < 0 || index >= 8)
                return;
            EditComponentMember<ECS::DDGIVolumeComponent>(_edit_session, editor_context, "debug_mode", "Debug Mode", false,
                &ECS::DDGIVolumeComponent::_debug_mode, [index](ECS::EDDGIProbeDebugMode &field)
                {
                    field = static_cast<ECS::EDDGIProbeDebugMode>(index);
                });
        };
        _edit_session.BindContent(context._content);
    }

    void DDGIVolumeComponentEditor::Refresh(ComponentEditorContext &)
    {
    }
}
