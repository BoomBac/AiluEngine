#pragma once

#include "Automation/AutomationTypes.h"
#include "Vfx/VfxSystem.h"
#include <optional>

namespace Ailu::Editor
{
    // Readback values remain tied to the completed generation/tick. Owner timeline values
    // are separate, and no zero placeholder is published when no GPU receipt exists.
    inline std::optional<u64> VfxGpuCommonCompletedTick(const ECS::VfxRuntimeSnapshot &runtime)
    {
        if (runtime._gpu_emitters.empty())
            return {};
        const auto &first = runtime._gpu_emitters.front();
        if (!first._completed_valid)
            return {};
        for (const auto &emitter : runtime._gpu_emitters)
        {
            if (!emitter._completed_valid || emitter._completed_tick != first._completed_tick)
                return {};
        }
        return first._completed_tick;
    }

    inline void AppendVfxGpuTelemetry(AutomationObject &output, const ECS::VfxRuntimeSnapshot &runtime)
    {
        if (!runtime._gpu_backend)
            return;
        AutomationArray emitters;
        u64 logical_bytes = 0u;
        bool logical_bytes_available = !runtime._gpu_emitters.empty();
        u64 placed_bytes = 0u, committed_bytes = 0u;
        bool allocation_complete = !runtime._gpu_emitters.empty();
        for (const auto &emitter : runtime._gpu_emitters)
        {
            const auto value = [](auto item, bool valid) { return valid ? AutomationValue(item) : AutomationValue(nullptr); };
            const bool actual = emitter._completed_valid && emitter._actual_counts_available;
            logical_bytes += emitter._logical_bytes;
            logical_bytes_available = logical_bytes_available && emitter._submitted_valid;
            allocation_complete = allocation_complete && emitter._allocation_sampled && emitter._allocation_coverage_complete &&
                                  emitter._allocation_sample_logical_bytes == emitter._logical_bytes;
            placed_bytes += emitter._managed_placed_bytes;
            committed_bytes += emitter._managed_committed_bytes;
            AutomationArray views;
            for (const auto &view : emitter._views)
            {
                views.emplace_back(AutomationObject{
                    {"view_id", AutomationValue(view._view_id)},
                    {"completed_tick", value(view._completed_tick, view._counts_available)},
                    {"sample_frame", value(view._sample_frame, view._counts_available)},
                    {"counts_available", AutomationValue(view._counts_available)},
                    {"visible", value(view._visible, view._counts_available)},
                    {"args_instance_count", value(view._args_count, view._counts_available)}});
            }
            emitters.emplace_back(AutomationObject{
                {"emitter_id", AutomationValue(emitter._emitter_id.ToString())},
                {"scene_id", AutomationValue(emitter._scene_id)},
                {"entity_identity", AutomationValue(emitter._entity_identity)},
                {"epoch", AutomationValue(emitter._epoch)},
                {"asset_revision", AutomationValue(emitter._asset_revision)},
                {"snapshot_revision", AutomationValue(emitter._snapshot_revision)},
                {"compute_shader_revision", value(emitter._compute_shader_revision, emitter._compute_shader_revision != 0u)},
                {"graphics_shader_revision", value(emitter._graphics_shader_revision, emitter._graphics_shader_revision != 0u)},
                {"last_lifecycle_event", emitter._last_lifecycle_event.empty() ? AutomationValue(nullptr) : AutomationValue(emitter._last_lifecycle_event)},
                {"requested_tick", value(emitter._requested_tick, emitter._requested_valid)},
                {"scheduled_tick", value(emitter._scheduled_tick, emitter._scheduled_valid)},
                {"submitted_tick", value(emitter._submitted_tick, emitter._submitted_valid)},
                {"completed_tick", value(emitter._completed_tick, emitter._completed_valid)},
                {"stale_ticks", value(emitter._scheduled_tick >= emitter._completed_tick ? emitter._scheduled_tick - emitter._completed_tick : 0u,
                                      emitter._scheduled_valid && emitter._completed_valid)},
                {"sample_frame", value(emitter._sample_frame, emitter._completed_valid)},
                {"submitted_frame", value(emitter._submitted_frame, emitter._submitted_valid)},
                {"counts_available", AutomationValue(actual)},
                {"capacity", AutomationValue(emitter._capacity)},
                {"alive", value(emitter._alive, actual)},
                {"free", value(emitter._free_count, actual)},
                {"spawn_requested_last_tick", value(emitter._spawn_requested, actual)},
                {"spawn_accepted_last_tick", value(emitter._spawn_accepted, actual)},
                {"invalid_last_tick", value(emitter._invalid, actual)},
                {"spawned_total", value(emitter._spawned, actual)},
                {"died_total", value(emitter._died, actual)},
                {"dropped_total", value(emitter._dropped, actual)},
                {"logical_bytes", value(emitter._logical_bytes, emitter._submitted_valid)},
                {"allocation_sampled", AutomationValue(emitter._allocation_sampled)},
                {"allocation_coverage_complete", value(emitter._allocation_coverage_complete, emitter._allocation_sampled)},
                {"allocation_sample_frame", value(emitter._allocation_sample_frame, emitter._allocation_sampled)},
                {"allocation_sample_logical_bytes", value(emitter._allocation_sample_logical_bytes, emitter._allocation_sampled)},
                {"managed_allocation_count", value(emitter._managed_allocation_count, emitter._allocation_sampled)},
                {"allocation_buffer_count", value(emitter._allocation_buffer_count, emitter._allocation_sampled)},
                {"managed_placed_bytes", value(emitter._managed_placed_bytes, emitter._allocation_sampled && emitter._managed_allocation_count != 0u)},
                {"managed_committed_bytes", value(emitter._managed_committed_bytes, emitter._allocation_sampled && emitter._managed_allocation_count != 0u)},
                {"allocation_scope", AutomationValue("sampled_persistent_owned_buffers_excludes_shared_heap_reservation_transient_staging_and_retired_generations")},
                {"resident_bytes", AutomationValue(nullptr)},
                {"cpu_upload_bytes", value(emitter._cpu_upload_bytes, emitter._submitted_valid)},
                {"cpu_submit_ms", value(emitter._cpu_submit_ms, emitter._submitted_valid)},
                {"gpu_pass_ms", AutomationValue(nullptr)},
                {"fallback_reason", AutomationValue(emitter._fallback_reason)},
                {"restart_required", AutomationValue(emitter._restart_required)},
                {"views", AutomationValue(std::move(views))}});
        }
        output["gpu_telemetry"] = AutomationValue(std::move(emitters));
        output["logical_pool_bytes"] = logical_bytes_available ? AutomationValue(logical_bytes) : AutomationValue(nullptr);
        output["managed_allocation_coverage_complete"] = AutomationValue(allocation_complete);
        output["managed_placed_bytes"] = allocation_complete ? AutomationValue(placed_bytes) : AutomationValue(nullptr);
        output["managed_committed_bytes"] = allocation_complete ? AutomationValue(committed_bytes) : AutomationValue(nullptr);
        output["managed_allocation_scope"] = AutomationValue("opt_in_persistent_buffer_allocation_charges_not_residency");
        output["resident_bytes"] = AutomationValue(nullptr);
        output["allocated_bytes_scope"] = AutomationValue("logical_gpu_pool_not_resident");
        output["tick_scope"] = AutomationValue("completed_gpu_readback");
        output["scheduled_time"] = AutomationValue(runtime._simulation_time);
        output["gpu_view_counts_source"] = AutomationValue("gpu_telemetry.views");
        output["simulation_time_scope"] = AutomationValue("owner_timeline");
        const auto completed = VfxGpuCommonCompletedTick(runtime);
        output["scheduled_tick"] = AutomationValue(runtime._diagnostics._tick);
        output["tick"] = completed ? AutomationValue(*completed) : AutomationValue(nullptr);
        output["completed_tick"] = completed ? AutomationValue(*completed) : AutomationValue(nullptr);
        const bool aggregate_valid = completed.has_value() && runtime._gpu_counts_available;
        output["counts_available"] = AutomationValue(aggregate_valid);
        output["count_scope"] = AutomationValue("completed_gpu_readback");
        // No peak or resident bytes are captured by the current low-frequency counters/allocator ledger.
        output["peak_alive"] = AutomationValue(nullptr);
        for (auto &item : output.at("emitters").Array())
            item.Object()["peak_alive"] = AutomationValue(nullptr);
        if (!aggregate_valid)
        {
            for (const char *key : {"alive", "spawned", "died", "dropped_spawn", "spawn_requested", "used_payload_bytes", "invalid_particles"})
                output[key] = AutomationValue(nullptr);
        }
    }
}
