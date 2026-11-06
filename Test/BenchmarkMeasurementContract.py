"""Small M0 compatibility checks; no runner, timing collector or legacy schema rewrite."""
import math


kIdentityFields = (
    "case_version", "workload_hash", "shader_hash", "build_config", "compiler", "cpu", "os", "gpu_name", "gpu_luid", "driver",
    "power_plan", "clock_policy", "render_width", "render_height", "vsync", "frame_limit", "worker_mode", "window_mode",
    "statistics_enabled", "engine_profiler", "tracy", "debug_layer", "gbv", "pix",
)


def RecordingTimeMs(stats):
    # Both wire fields contain truncated integer microseconds, including the legacy name ending in _ms.
    values = [float(stats[key]) for key in ("cpu_render_recording_us", "cpu_render_recording_ms") if key in stats]
    if not values or any(not math.isfinite(value) or value < 0 for value in values):
        raise ValueError("Missing or invalid render recording time")
    if any(value != values[0] for value in values[1:]):
        raise ValueError("Conflicting legacy/current render recording units")
    return values[0] / 1000.0


def CompareIdentity(baseline, candidate):
    # Unknown metadata does not become comparable merely because it is absent on both sides.
    reasons = [field for field in kIdentityFields
               if any(record.get(field) is None or record.get(field) in ("", "UNKNOWN", "UNAVAILABLE") for record in (baseline, candidate))
               or baseline.get(field) != candidate.get(field)]
    return ("INCOMPARABLE" if reasons else "COMPARABLE", reasons)
