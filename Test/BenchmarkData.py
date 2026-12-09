"""Schema v1 post-processing for existing serialized probes and the bounded Editor wall collector."""
import csv
import hashlib
import json
import math
import statistics
import struct
from pathlib import Path


kExitCodes = {"PASS": 0, "FAIL": 1, "INVALID": 2, "BLOCKED": 3, "SKIPPED": 4}
# source column, unit, scope; retain legacy meaning and never manufacture unavailable counters.
kMetrics = {
    "cpu_probe_frame_ms": ("cpu_frame_ms", "ms", "serialized validation Begin/End; excludes trailing probe/readback"),
    "cpu_frame_wall_ms": ("cpu_frame_wall_ms", "ms", "consecutive serialized main-thread before-update boundaries; includes Present/waits"),
    "gpu_queue_elapsed_ms": ("gpu_queue_frame_ms", "ms", "validation direct-queue timestamp interval, including idle gaps"),
    "cpu_rg_record_ms": ("cpu_rg_record_ms", "ms", "last published RenderGraph frontend recording sum"),
    "native_record_cpu_ms": ("native_record_cpu_ms", "ms", "last published native recording work sum, possibly including PSO waits"),
    "submit_cpu_ms": ("submit_cpu_ms", "ms", "validation submit counter delta, excluding trailing probe"),
    "queue_resolve_cpu_ms": ("queue_resolve_cpu_ms", "ms", "validation queue-state resolve delta"),
    "descriptor_cpu_ms": ("descriptor_cpu_ms", "ms", "inside-lock descriptor lookup/copy/reserve delta"),
    "draw_count": ("draws", "count", "last published rendering snapshot"),
    "scene_draw_count": ("scene_draws", "count", "last published scene rendering snapshot"),
    "dispatch_count": ("dispatches", "count", "last published dispatch snapshot"),
    "working_set_bytes": ("working_set_bytes", "bytes", "process working set at probe end"),
    "process_peak_working_set_bytes": ("process_peak_working_set_bytes", "bytes", "process lifetime peak working set"),
    "private_commit_bytes": ("private_commit_bytes", "bytes", "process private commit at probe end"),
    "gpu_usage_bytes": ("gpu_usage_bytes", "bytes", "process adapter local-segment usage at probe end"),
    "gpu_budget_bytes": ("gpu_budget_bytes", "bytes", "OS adapter local-segment budget at probe end"),
}


def ReadJson(path):
    return json.loads(Path(path).read_text(encoding="utf-8-sig"))


def WriteJson(path, value):
    Path(path).write_text(json.dumps(value, indent=2, ensure_ascii=False, allow_nan=False), encoding="utf-8")


def Percentile(values, fraction):
    values = sorted(values)
    position = (len(values) - 1) * fraction
    first = int(position)
    return values[first] + (values[min(first + 1, len(values) - 1)] - values[first]) * (position - first)


def ReadGolden(native, adapter):
    location = {"rhi": "golden", "editor": "profile.rhi-golden/native", "wall": "frame-wall.rhi-golden/native"}[adapter]
    manifests = list((native / location).glob("session_*/capture.json"))
    if len(manifests) != 1:
        raise ValueError("Expected exactly one native golden manifest")
    manifest = ReadJson(manifests[0])
    if manifest["state"] != "completed" or len(manifest["frames"]) != 1:
        raise ValueError("Incomplete golden capture")
    payload_path = (manifests[0].parent / manifest["frames"][0]["file"]).resolve()
    if not payload_path.is_relative_to(manifests[0].parent.resolve()):
        raise ValueError("Golden payload escapes session directory")
    data = payload_path.read_bytes()
    if len(data) < 128 or data[:4] != b"DDS ": raise ValueError("Corrupt DDS golden header")
    header = 148 if data[84:88] == b"DX10" else 128
    payload = data[header:]
    width, height, format_id = int(manifest["width"]), int(manifest["height"]), int(manifest["format"])
    stride = 16 if adapter == "rhi" else 4
    if width <= 0 or height <= 0 or format_id != (2 if adapter == "rhi" else 26) or len(payload) != width * height * stride:
        raise ValueError("Golden format/dimensions/payload mismatch")
    if adapter != "rhi" and any(((word >> 6) & 31) == 31 or ((word >> 17) & 31) == 31 or ((word >> 27) & 31) == 31
                                for word, in struct.iter_unpack("<I", payload)):
        raise ValueError("Golden packed float NaN/Inf")
    return dict(width=width, height=height, format=format_id, payload_sha256=hashlib.sha256(payload).hexdigest())


def Analyze(directory):
    if ReadJson(Path(directory) / "run.json")["case"]["adapter"] == "e2e":
        from E2eBenchmark import AnalyzeE2e
        return AnalyzeE2e(directory)[0]
    if ReadJson(Path(directory) / "run.json")["case"]["adapter"] == "gpu":
        from GpuBenchmark import AnalyzeGpu
        return AnalyzeGpu(directory)
    if ReadJson(Path(directory) / "run.json")["case"]["adapter"] == "cpu":
        from CpuBenchmark import AnalyzeCpu
        return AnalyzeCpu(directory)
    directory = Path(directory)
    run = ReadJson(directory / "run.json")
    native = directory / "native"
    adapter = run["case"]["adapter"]
    failures, frames, diagnostics = [], [], []
    status = run["launch"]["status"]
    if status not in kExitCodes:
        status = "INVALID"
        failures.append("Unknown launch status")
    if status != "PASS":
        failures.append(run["launch"].get("reason") or "Launch did not succeed")
    if run.get("schema_version") != 1:
        failures.append("Unsupported run schema_version")
    try:
        runtime = ReadJson(native / "run-summary.json")
        if runtime["ExitCode"] != 0 or runtime["TimedOut"]:
            if status == "PASS": status = "FAIL"
            failures.append("Native exit failure/timeout")
        if runtime["EngineSHA256"].upper() != run["build"]["engine_sha256"].upper():
            failures.append("Runtime Engine hash differs from declared build")
        if run["build"].get("executable_sha256") and runtime.get("ExecutableSHA256") != run["build"]["executable_sha256"]:
            failures.append("Runtime executable hash differs from declared build")
        log = native / "FileAppender_log.txt"
        if log.exists():
            text = log.read_text(encoding="utf-8-sig", errors="replace")
            empty_database = False
            if run["case"].get("initial_project_database") == "native_fixture_creates_empty" and adapter == "rhi":
                database = native / "Library/AssetDatabase.json"
                empty_database = database.exists() and ReadJson(database) == {"assets": []}
            database_path = str((native / "Library/AssetDatabase.json").resolve()).replace("\\", "/").lower()
            for line in text.splitlines():
                if not any(marker in line for marker in ("[ERROR]", "ASSERT FAILED", "D3D12 debug layer immediate: severity=0",
                                                         "D3D12 debug layer immediate: severity=1")): continue
                expected_database = empty_database and "[ERROR]" in line and database_path in line.replace("\\", "/").lower() and any(
                    signature in line for signature in ("JsonArchive::Impl::Load", "JsonArchive::Load", "AssetSystem::LoadAssetDB", "ResourceMgr::LoadAssetDB"))
                if expected_database:
                    diagnostics.append(dict(reason="documented_initial_empty_project_database", message=line))
                else:
                    failures.append("Runtime error/assert/debug validation log marker: " + line)
        integrity = ReadJson(native / "workspace-integrity.json")
        if not integrity or not all(item.get("Restored", item.get("Unchanged", False)) for item in integrity):
            if status == "PASS": status = "FAIL"
            failures.append("Workspace restoration failed")
        if adapter != "rhi" and runtime.get("ForegroundVerified") is not True:
            failures.append("Editor foreground activation not verified")
        if adapter != "wall":
            legacy = ReadJson(native / "performance-analysis.json")
            if legacy["status"] != "PASS" or run["launch"].get("legacy_analysis_exit") != 0:
                failures.append("Legacy correctness analyzer did not pass")
            if legacy["warmup"] != run["warmup_frames"] or legacy["samples"] != run["sample_frames"]:
                failures.append("Legacy analyzer counts differ from declared run")
        source_path = native / {"rhi": "frame-metrics.csv", "editor": "profile.rhi.csv", "wall": "frame-wall.csv"}[adapter]
        with source_path.open(encoding="utf-8-sig", newline="") as source:
            raw = list(csv.DictReader(source))
        if len(raw) != run["warmup_frames"] + run["sample_frames"]:
            failures.append("Missing/extra raw frames")
        previous = None
        for index, row in enumerate(raw):
            reasons, values = [], {}
            def Number(key, integer=False, required=True):
                try:
                    value = int(row[key]) if integer else float(row[key])
                    if value < 0 or (integer and value > 0xffffffffffffffff) or (not integer and not math.isfinite(value)):
                        raise ValueError()
                    return value
                except (KeyError, TypeError, ValueError, OverflowError):
                    if required: reasons.append("invalid:" + key)
                    return None
            if None in row or any(value is None for value in row.values()): reasons.append("malformed_columns")
            frame_id = Number("frame_id" if adapter == "wall" else "frame", True)
            warmup = Number("warmup", True)
            if warmup not in (0, 1) or warmup != int(index < run["warmup_frames"]): reasons.append("warmup_sequence")
            if frame_id is None or (previous is not None and frame_id != previous + 1): reasons.append("frame_sequence")
            if adapter != "wall" and index == 0 and frame_id != 0: reasons.append("probe_origin")
            previous = frame_id
            submitted = completed = None
            if adapter != "wall":
                if Number("statistics_enabled", True) != int(run["statistics_enabled"]): reasons.append("statistics_mode")
                submitted, completed = Number("submitted", True), Number("completed", True)
                if submitted is None or completed is None or completed < submitted: reasons.append("gpu_fence_incomplete")
                if Number("validation_errors", True) != 0: reasons.append("validation_errors")
                if Number("pso_compile_failures_total", True, False) not in (None, 0): reasons.append("pso_failure")
            required_metric = "cpu_frame_wall_ms" if adapter == "wall" else "cpu_probe_frame_ms"
            for name, (column, unit, scope) in kMetrics.items():
                required = name == required_metric or (adapter != "wall" and name == "gpu_queue_elapsed_ms")
                present = row.get(column) not in (None, "")
                value = Number(column, unit in ("bytes", "count"), required or present) if present or required else None
                if required and value is not None and value <= 0: reasons.append("nonpositive:" + column)
                if not run["statistics_enabled"] and column in ("submit_cpu_ms", "queue_resolve_cpu_ms", "descriptor_cpu_ms") and present:
                    reasons.append("fabricated_disabled:" + column)
                values[name] = value
            if adapter == "rhi" and Number("dispatches", True) != 65: reasons.append("dispatch_workload")
            if adapter == "wall" and warmup == 0:
                if Number("draws", True) in (None, 0): reasons.append("empty_workload")
                if Number("render_width", True) in (None, 0) or Number("render_height", True) in (None, 0): reasons.append("render_extent")
            frame = dict(frame_id=frame_id, source_frame_id=frame_id, source_frame_kind="engine" if adapter == "wall" else "validation_probe",
                         engine_frame_id=frame_id if adapter == "wall" else None, gpu_frame_id=frame_id if adapter != "wall" else None,
                         queue_id="direct:" + run["hardware"]["gpu_luid"] if adapter != "wall" and run["hardware"].get("gpu_luid") else None,
                         submit_id=submitted, completed_fence=completed,
                         query_completed=(completed >= submitted) if completed is not None and submitted is not None else None,
                         stage="warmup" if warmup else "sample", warmup=warmup, sample=int(not warmup), valid=not reasons,
                         invalid_reason=";".join(reasons))
            frame["render_width"] = row.get("render_width") if adapter == "wall" else run.get("collection", {}).get("render_width")
            frame["render_height"] = row.get("render_height") if adapter == "wall" else run.get("collection", {}).get("render_height")
            for name, value in values.items():
                frame[name] = value
                frame[name + "_availability"] = "available" if value is not None else "unavailable"
                frame[name + "_reason"] = "" if value is not None else "not_collected_by_adapter_or_statistics_disabled"
            frames.append(frame)
        if any(not frame["valid"] for frame in frames): failures.append("Invalid raw frame(s)")
        golden = ReadGolden(native, adapter)
        if adapter == "wall" and any(int(row["render_width"]) != golden["width"] or int(row["render_height"]) != golden["height"]
                                     for row in raw if row.get("warmup") == "0"):
            failures.append("Sample render extent changed from fixed golden workload")
        expected = run.get("golden_reference")
        if expected and golden != expected: failures.append("Native golden differs from correctness reference")
        if adapter == "wall" and not expected: failures.append("Optimized wall case requires Debug correctness golden reference")
    except (OSError, ValueError, KeyError, TypeError, OverflowError) as error:
        golden = None
        failures.append(f"Missing/corrupt evidence: {error}")
    if failures and status == "PASS": status = "INVALID"
    metrics = {}
    samples = [frame for frame in frames if frame["stage"] == "sample"]
    for name, (column, unit, scope) in kMetrics.items():
        values = [frame[name] for frame in samples if frame["valid"] and frame[name] is not None]
        invalid = sum(not frame["valid"] for frame in samples)
        metrics[name] = dict(count=len(values), invalid_count=invalid, unavailable_count=sum(frame["valid"] and frame[name] is None for frame in samples),
                             missing_count=max(0, run["sample_frames"] - len(samples)), unit=unit, scope=scope, source=column,
                             availability="available" if values else "unavailable", unavailable_reason=None if values else "no_valid_collected_samples",
                             mean=statistics.mean(values) if values else None, min=min(values) if values else None, max=max(values) if values else None,
                             p50=statistics.median(values) if values else None, p95=Percentile(values, .95) if values else None,
                             p99=Percentile(values, .99) if values else None)
    # Headers are present even for failed launches with zero readable rows.
    fields = list(frames[0]) if frames else ["frame_id", "source_frame_id", "source_frame_kind", "engine_frame_id", "gpu_frame_id", "queue_id",
                                          "submit_id", "completed_fence", "query_completed", "stage", "warmup", "sample", "valid", "invalid_reason"]
    if not frames:
        fields += ["render_width", "render_height"]
        fields += [column for name in kMetrics for column in (name, name + "_availability", name + "_reason")]
    with (directory / "frames.csv").open("w", encoding="utf-8", newline="") as output:
        writer = csv.DictWriter(output, fieldnames=fields)
        writer.writeheader()
        writer.writerows(frames)
    validation = dict(schema_version=1, status=status, failures=failures, row_count=len(frames),
                      invalid_count=sum(not frame["valid"] for frame in frames), diagnostics=diagnostics, performance_threshold="NOT_EVALUATED")
    summary = dict(schema_version=1, status=status, percentile_method="linear interpolation (n-1)*q; P50 median", metrics=metrics,
                   warmup_count=sum(frame["stage"] == "warmup" for frame in frames), sample_count=len(samples),
                   invalid_count=validation["invalid_count"], golden=golden, warnings=run.get("warnings", []))
    WriteJson(directory / "validation.json", validation)
    WriteJson(directory / "summary.json", summary)
    return validation
