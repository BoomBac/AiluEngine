#pragma once

#include "Automation/AutomationTypes.h"
#include "Render/Vfx/VfxRenderPass.h"
#include "Vfx/VfxSystem.h"
#include <cctype>

namespace Ailu::Editor
{
    inline bool VfxAutomationGuidText(StringView text)
    {
        if (text.size() != 36u)
            return false;
        for (size_t index = 0u; index < text.size(); ++index)
        {
            const bool dash = index == 8u || index == 13u || index == 18u || index == 23u;
            if (dash ? text[index] != '-' : !std::isxdigit(static_cast<unsigned char>(text[index])))
                return false;
        }
        return true;
    }
    inline const char *VfxCompositionStateName(EVfxInstanceState state)
    {
        switch (state)
        {
            case EVfxInstanceState::kStopped: return "stopped";
            case EVfxInstanceState::kPlaying: return "playing";
            case EVfxInstanceState::kPaused: return "paused";
            case EVfxInstanceState::kDraining: return "draining";
            case EVfxInstanceState::kFinished: return "finished";
            default: return "unknown";
        }
    }

    inline AutomationValue VfxCompositionDiagnosticsValue(const VfxSimulationDiagnostics &diagnostics)
    {
        return AutomationValue(AutomationObject{{"tick", AutomationValue(diagnostics._tick)}, {"steps", AutomationValue(diagnostics._steps)},
                {"alive", AutomationValue(diagnostics._alive)}, {"spawned", AutomationValue(diagnostics._spawned)},
                {"died", AutomationValue(diagnostics._died)}, {"dropped_spawn", AutomationValue(diagnostics._dropped_spawn)},
                {"peak_alive", AutomationValue(diagnostics._peak_alive)}, {"allocated_bytes", AutomationValue(diagnostics._allocated_bytes)},
                {"trail_points", AutomationValue(diagnostics._trail_points)}, {"trail_capacity", AutomationValue(diagnostics._trail_capacity)},
                {"trail_allocated_bytes", AutomationValue(diagnostics._trail_allocated_bytes)},
                {"event_requests", AutomationValue(diagnostics._event_requests)}, {"events_generated", AutomationValue(diagnostics._events_generated)},
                {"dropped_events", AutomationValue(diagnostics._dropped_events)},
                {"last_event_error_code", AutomationValue(diagnostics._last_event_error_code)},
                {"invalid_inputs", AutomationValue(diagnostics._invalid_inputs)}, {"last_error_code", AutomationValue(diagnostics._last_error_code)}});
    }

    inline void AppendVfxCompositionFields(AutomationObject &output, const ECS::VfxRuntimeSnapshot &runtime)
    {
        AutomationArray children;
        for (const auto &child: runtime._children)
        {
            children.emplace_back(AutomationObject{{"instance_serial", AutomationValue(child._instance_serial)},
                    {"parent_serial", AutomationValue(child._parent_serial)}, {"depth", AutomationValue(child._depth)},
                    {"asset_guid", AutomationValue(child._asset_guid.ToString())}, {"source_event_id", AutomationValue(child._source_event_id.ToString())},
                    {"source_emitter_id", AutomationValue(child._source_emitter_id.ToString())},
                    {"root_source_emitter_id", AutomationValue(child._root_source_emitter_id.ToString())},
                    {"state", AutomationValue(VfxCompositionStateName(child._state))}, {"simulation_time", AutomationValue(child._simulation_time)},
                    {"diagnostics", VfxCompositionDiagnosticsValue(child._diagnostics)}});
        }
        output["composition_scope"] = AutomationValue("root_and_owned_children");
        output["composition_tick"] = AutomationValue(runtime._composition_tick);
        output["composition_time"] = AutomationValue(runtime._composition_time);
        output["root_state"] = AutomationValue(VfxCompositionStateName(runtime._root_state));
        output["root_simulation_time"] = AutomationValue(runtime._root_simulation_time);
        output["root_diagnostics"] = VfxCompositionDiagnosticsValue(runtime._root_diagnostics);
        output["children"] = AutomationValue(std::move(children));
        output["pending_events"] = AutomationValue(runtime._pending_events);
        output["children_spawned"] = AutomationValue(runtime._children_spawned);
        output["children_retired"] = AutomationValue(runtime._children_retired);
        output["event_requests"] = AutomationValue(runtime._diagnostics._event_requests);
        output["events_generated"] = AutomationValue(runtime._diagnostics._events_generated);
        output["dropped_events"] = AutomationValue(runtime._dropped_events);
        output["last_event_error_code"] = AutomationValue(runtime._last_event_error_code);
        output["dispatch_enabled"] = AutomationValue(runtime._dispatch_enabled);
    }

    inline AutomationValue VfxPinnedAssetsValue(const Vector<ECS::VfxPinnedAssetSnapshot> &assets)
    {
        AutomationArray values;
        for (const auto &asset: assets)
            values.emplace_back(AutomationObject{{"asset_guid", AutomationValue(asset._asset_guid.ToString())},
                    {"snapshot_revision", AutomationValue(asset._snapshot_revision)}});
        return AutomationValue(std::move(values));
    }

    inline AutomationValue VfxDrawSourcesValue(const Vector<Render::VfxRenderDrawSource> &sources)
    {
        AutomationArray values;
        for (const auto &source: sources)
            values.emplace_back(AutomationObject{{"instance_serial", AutomationValue(source._instance_serial)},
                    {"entity_identity", AutomationValue(source._entity_identity)}, {"emitter_id", AutomationValue(source._emitter_id.ToString())},
                    {"renderer_id", AutomationValue(source._renderer_id.ToString())}, {"particle_count", AutomationValue(source._particle_count)},
                    {"trail_points", AutomationValue(source._trail_points)}});
        return AutomationValue(std::move(values));
    }
}// namespace Ailu::Editor
