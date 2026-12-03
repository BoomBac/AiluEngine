"""Analyze serialized Debug CPU/GPU timestamp baselines without treating capture/Fence wall time as GPU busy time."""
import csv
import hashlib
import json
import math
import statistics
import struct
import sys
from pathlib import Path


def Percentile(values, fraction):
    values = sorted(values)
    position = (len(values) - 1) * fraction
    first = int(position)
    return values[first] + (values[min(first + 1, len(values) - 1)] - values[first]) * (position - first)


def Analyze(directory):
    editor = (directory / "profile.rhi.csv").exists()
    settings = json.loads((directory / ("run-summary.json" if editor else "performance-settings.json")).read_text(encoding="utf-8-sig"))
    warmup = int(settings["Warmup"] if editor else settings["warmup"])
    samples = int(settings["Samples"] if editor else settings["samples"])
    enabled = settings["StatisticsEnabled"] if editor else settings["statistics_enabled"]
    with (directory / ("profile.rhi.csv" if editor else "frame-metrics.csv")).open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    failures = []
    if len(rows) != warmup + samples:
        failures.append("Frame count mismatch")
    sampled = []
    for index, row in enumerate(rows):
        if None in row or any(value is None for value in row.values()):
            failures.append("Malformed CSV columns")
            continue
        if int(row["frame"]) != index or bool(int(row["warmup"])) != (index < warmup):
            failures.append("Frame/warmup sequence mismatch")
        if int(row["statistics_enabled"]) != int(enabled) or int(row["completed"]) < int(row["submitted"]):
            failures.append("Statistics mode/Fence mismatch")
        if int(row.get("validation_errors", "0")) or int(row.get("pso_compile_failures_total", "0")):
            failures.append("D3D12/PSO failure")
        for metric in ("cpu_frame_ms", "gpu_queue_frame_ms", "working_set_bytes", "gpu_budget_bytes"):
            if not math.isfinite(float(row[metric])) or float(row[metric]) <= 0:
                failures.append("Invalid time/memory sample: " + metric)
        unavailable = ("submits", "submit_cpu_ms", "queue_entries", "descriptor_copies", "ring_used", "ring_peak", "reservations_active",
                       "reservations_submitted_total", "reservations_retired_total", "recordings_canceled_total", "ring_overflow",
                       "srv_pending", "uav_pending", "bindless_pending_peak", "recording_owners", "unique_state_touches", "new_state_entries",
                       "retired_states_total", "pending_state_retires")
        if not enabled and any(row[key] != "" for key in unavailable if key in row):
            failures.append("Disabled counters were fabricated as measured values")
        if enabled and "ring_used" in row:
            if not (0 <= int(row["reservations_active"]) <= int(row["ring_used"]) <= int(row["ring_peak"]) <= 49151):
                failures.append("Descriptor ring occupancy/peak exceeded capacity")
            if int(row["ring_overflow"]) or not (0 <= int(row["srv_pending"]) + int(row["srv_active"]) <= 65536
                                                and 0 <= int(row["uav_pending"]) + int(row["uav_active"]) <= 16384):
                failures.append("Normal workload exhausted descriptor capacity or exceeded bindless bounds")
        if enabled and "unique_state_touches" in row:
            if not (0 <= int(row["new_state_entries"]) <= int(row["unique_state_touches"]) <= int(row["touches"])
                    and int(row["pending_state_retires"]) >= 0 and int(row["retired_states_total"]) >= 0):
                failures.append("Invalid touched/new/retired state counters")
            if index and int(row["retired_states_total"]) < int(rows[index - 1]["retired_states_total"]):
                failures.append("Cumulative native state retirement counter decreased")
        if "packet_capacity" in row:
            if not (0 <= int(row["packet_live"]) <= int(row["packet_peak_live"]) <= int(row["packet_capacity"])):
                failures.append("Command packet live/peak count exceeded pool capacity")
            if int(row["packet_acquires"]) != int(row["packet_constructs"]):
                failures.append("Normal frame did not construct every acquired packet")
        if index >= warmup:
            sampled.append(row)
    if len(sampled) != samples:
        failures.append("Missing post-warmup samples")
    runtime = json.loads((directory / ("run-summary.json" if editor else "result.json")).read_text(encoding="utf-8-sig"))
    if editor:
        if runtime["ExitCode"] or not runtime["ForegroundVerified"] or not runtime["Screenshot"]:
            failures.append("Editor runtime/presented/foreground check failed")
        # Older evidence predates these fields. New captures must prove foreground at the actual desktop read.
        if "ScreenshotForegroundBefore" in runtime or "ScreenshotForegroundAfter" in runtime:
            if runtime.get("ScreenshotForegroundBefore") is not True or runtime.get("ScreenshotForegroundAfter") is not True:
                failures.append("Editor lost foreground during desktop screenshot capture")
        if not 0 < runtime["ScreenshotRow"] < warmup:
            failures.append("Desktop screenshot was not isolated to warmup")
        if runtime["Case"] == "Baseline3D" and not all(int(row["scene_draws"]) > 0 for row in sampled):
            failures.append("3D scene did not draw geometry")
    elif runtime["status"] != "PASS" or runtime["validation"]["errors"]:
        failures.append("Compute/resize runtime failed")
    elif not all(int(row["dispatches"]) == settings["passes"] for row in sampled):
        failures.append("Compute dispatch/pass count mismatch")
    golden_root = directory / ("profile.rhi-golden/native" if editor else "golden")
    manifests = list(golden_root.glob("session_*/capture.json"))
    digest = None
    image = None
    if len(manifests) != 1:
        failures.append("Missing golden manifest")
    else:
        manifest = json.loads(manifests[0].read_text())
        if manifest["state"] != "completed" or len(manifest["frames"]) != 1:
            failures.append("Golden capture incomplete")
        else:
            data = (manifests[0].parent / manifest["frames"][0]["file"]).read_bytes()
            header_size = 148 if data[84:88] == b"DX10" else 128
            payload = data[header_size:]
            digest = hashlib.sha256(payload).hexdigest()
            image = dict(width=manifest["width"], height=manifest["height"], format=manifest["format"], payload_sha256=digest)
            if editor:
                # SceneView's actual native target is packed DXGI_FORMAT_R11G11B10_FLOAT, not RGBA half.
                if manifest["format"] != 26 or len(payload) != manifest["width"] * manifest["height"] * 4:
                    failures.append("Editor golden format/dimensions mismatch")
                else:
                    finite = all(((word >> 6) & 31) != 31 and ((word >> 17) & 31) != 31 and ((word >> 27) & 31) != 31
                                 for word, in struct.iter_unpack("<I", payload))
                    image["finite_pixels"] = finite
                    if not finite:
                        failures.append("Editor golden contains packed float NaN/Inf")
            else:
                width, height = manifest["width"], manifest["height"]
                last_frame = warmup + samples - 1
                expected_size = (257, 137) if settings["resize"] and last_frame % 2 else (320, 180)
                if (width, height) != expected_size or manifest["format"] != 2 or len(payload) != width * height * 16:
                    failures.append("Compute golden format/dimensions mismatch")
                else:
                    for pixel, actual in enumerate(struct.iter_unpack("<4f", payload)):
                        x, y = pixel % width, pixel // width
                        expected = ((x + 1) / 128, (y + 1) * 3 / 256, ((settings["seed"] % 251 + last_frame) % 251) / 64, 1.0)
                        if actual != expected:
                            failures.append(f"Compute golden pixel ({x},{y}) mismatch")
                            break
    metrics = {}
    if sampled:
        for key in ("cpu_frame_ms", "gpu_queue_frame_ms", "cpu_rg_record_ms", "native_record_cpu_ms", "submit_cpu_ms", "queue_resolve_cpu_ms",
                    "descriptor_cpu_ms", "working_set_bytes", "process_peak_working_set_bytes", "private_commit_bytes", "gpu_usage_bytes"):
            values = [float(row[key]) for row in sampled if row.get(key) not in (None, "")]
            metrics[key] = (dict(p50=statistics.median(values), p95=Percentile(values, .95), maximum=max(values)) if values else None)
        for key in ("draws", "scene_draws", "dispatches", "submits", "lists", "touches", "transition_barriers", "uav_barriers", "queue_entries", "queue_peak",
                    "ring_allocations", "descriptor_copies", "descriptor_hits", "ring_wraps", "srv_active", "uav_active", "pso_lookups", "pso_hits", "pso_misses",
                    "pso_compiles_total", "pso_compile_failures_total", "native_library_hits_total", "native_library_misses_total", "unique_state_touches",
                    "new_state_entries", "retired_states_total", "pending_state_retires", "packet_acquires", "packet_constructs", "packet_destructs",
                    "packet_live", "packet_peak_live", "packet_capacity"):
            values = [float(row[key]) for row in sampled if row.get(key) not in (None, "")]
            metrics[key] = dict(minimum=min(values), maximum=max(values), median=statistics.median(values)) if values else None
    profile = None
    if editor:
        events = list(csv.DictReader((directory / "profile.csv").open()))
        frame_ids = sorted({int(row["frame_index"]) for row in events})
        render_ms, graph_passes = [], []
        for frame_id in frame_ids[:samples]:
            current = [row for row in events if int(row["frame_index"]) == frame_id]
            renders = [float(row["duration_ms"]) for row in current if row["block_name"] == "Application::Render"]
            if renders:
                render_ms.append(sum(renders))
            count = 0
            for graph in (row for row in current if row["block_name"] == "RenderGraph::Execute"):
                start, end = float(graph["start_ms"]), float(graph["start_ms"]) + float(graph["duration_ms"])
                count += sum(row["thread_id"] == graph["thread_id"] and int(row["call_depth"]) == int(graph["call_depth"]) + 1
                             and start - .0002 <= float(row["start_ms"]) <= end + .0002 for row in current)
            graph_passes.append(count)
        if len(frame_ids) < samples or len(render_ms) != samples:
            failures.append("Incomplete actual CPU profiler frame/render scopes")
        profile = dict(frames=len(frame_ids), cpu_render_scope="Application::Render on serialized main thread",
                       cpu_render_p50_ms=statistics.median(render_ms) if render_ms else None,
                       cpu_render_p95_ms=Percentile(render_ms, .95) if render_ms else None,
                       rg_pass_count_min=min(graph_passes, default=0), rg_pass_count_max=max(graph_passes, default=0))
    analysis = dict(status="FAIL" if failures else "PASS", samples=len(sampled), warmup=warmup, statistics_enabled=enabled,
                    metrics=metrics, cpu_profiler=profile, golden=image, failures=failures,
                    scope="Serialized Debug baseline; GPU queue elapsed includes idle gaps. Fence readback wait and golden capture are outside CPU samples.")
    (directory / "performance-analysis.json").write_text(json.dumps(analysis, indent=2))
    print(json.dumps({key: value for key, value in analysis.items() if key not in ("metrics", "cpu_profiler")}))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(Analyze(Path(sys.argv[1])))
