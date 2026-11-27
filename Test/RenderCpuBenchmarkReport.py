"""Aggregate Renderer CPU E2E runs into comparable Release curves and a Markdown report."""
import argparse
import csv
import hashlib
import json
import statistics
from pathlib import Path

from BenchmarkData import ReadJson, WriteJson, kMetrics as kLegacyMetrics
from E2eBenchmark import kMetrics as kE2eMetrics


kCurveMetrics = ("cpu_frame_wall_ms", "cpu_main_work_ms", "cpu_render_work_ms", "cpu_render_frontend_ms", "cpu_wait_ms",
                 "cpu_render_recording_ms", "visible_primitive_count", "draw_sort_item_count")
def _metric_definitions():
    result = {name: dict(unit=unit, scope=scope) for name, (unit, scope) in kE2eMetrics.items()}
    for name, (_, unit, scope) in kLegacyMetrics.items():
        result.setdefault(name, dict(unit=unit, scope=scope))
    return result


kMetricDefinitions = _metric_definitions()
kMetricNames = tuple(kMetricDefinitions)
kDerivedDefinitions = {
    "primitive_per_second_p50": dict(unit="primitive/s", scope="Fixture Primitive count / per-repeat P50 cpu_frame_wall_ms",
        source="summary.json render_cpu_workload.derived_metrics.primitive_per_second_p50"),
    "cpu_frame_wall_ms_per_primitive_p50": dict(unit="ms/primitive", scope="Per-repeat P50 cpu_frame_wall_ms / Primitive count",
        source="summary.json render_cpu_workload.derived_metrics.cpu_frame_wall_ms_per_primitive_p50"),
    "cpu_frame_wall_ms_per_visible_primitive_p50": dict(unit="ms/visible_primitive",
        scope="Per-repeat P50 cpu_frame_wall_ms / visible Primitive count",
        source="summary.json render_cpu_workload.derived_metrics.cpu_frame_wall_ms_per_visible_primitive_p50"),
    "draw_sort_items_per_second_p50": dict(unit="draw_item/s", scope="Per-repeat P50 DrawSortItem count / P50 cpu_frame_wall_ms",
        source="summary.json render_cpu_workload.derived_metrics.draw_sort_items_per_second_p50"),
    "cpu_render_recording_ms_per_draw_sort_item_p50": dict(unit="ms/draw_item",
        scope="Per-repeat P50 cpu_render_recording_ms / P50 DrawSortItem count",
        source="summary.json render_cpu_workload.derived_metrics.cpu_render_recording_ms_per_draw_sort_item_p50"),
    "average_batch_size": dict(unit="items/batch",
        scope="GBuffer queued DrawSortItem count / DrawBatchCount; excludes direct MotionVector/Pick SceneDraw calls",
        source="summary.json metrics.draw_sort_item_count.p50 / metrics.draw_batch_count.p50"),
}


def _percentile_summary(runs, name):
    observations = []
    valid_values = []
    metadata = []
    for run in runs:
        summary = run.get("summary", {})
        metric = summary.get("metrics", {}).get(name)
        if metric is not None:
            metadata.append(metric)
        repeat_value = dict(repeat_id=(run.get("run") or {}).get("repeat_id"), run_status=run["status"],
                            p50=metric.get("p50") if metric else None,
                            p95=metric.get("p95") if metric else None,
                            p99=metric.get("p99") if metric else None,
                            unit=metric.get("unit") if metric else None,
                            scope=metric.get("scope") if metric else None,
                            source=metric.get("source") if metric else None,
                            availability=metric.get("availability", "unavailable") if metric else "unavailable",
                            reason=(metric.get("unavailable_reason") or metric.get("reason")) if metric else "Metric missing from summary.json")
        if run["status"] == "PASS" and metric and metric.get("availability") == "available" and metric.get("p50") is not None:
            valid_values.append(repeat_value)
            repeat_value["included_in_aggregate"] = True
        else:
            repeat_value["included_in_aggregate"] = False
            if run["status"] != "PASS":
                repeat_value["exclusion_reason"] = "Repeat validation did not PASS"
            elif repeat_value["reason"] is None:
                repeat_value["reason"] = "Metric unavailable in this Release repeat"
        observations.append(repeat_value)

    definition = kMetricDefinitions.get(name, {})
    first = metadata[0] if metadata else {}
    metadata_values = {(item.get("unit"), item.get("scope"), item.get("source")) for item in metadata}
    consistent = len(metadata_values) <= 1
    reasons = list(dict.fromkeys(item["reason"] for item in observations if item.get("reason")))
    if not observations:
        reason = "No Release process was collected"
    elif not valid_values:
        reason = "; ".join(reasons) if reasons else "No valid Release metric observations"
    else:
        reason = None
    return dict(unit=first.get("unit", definition.get("unit")), scope=first.get("scope", definition.get("scope")),
                source=first.get("source", "summary.json metrics." + name), availability="available" if valid_values else "unavailable",
                reason=reason, metadata_consistent=consistent, repeat_count=len(observations), valid_repeat_count=len(valid_values),
                repeat_values=observations,
                repeat_p50=[item["p50"] for item in observations],
                repeat_p95=[item["p95"] for item in observations],
                repeat_p99=[item["p99"] for item in observations],
                p50=statistics.median(item["p50"] for item in valid_values) if valid_values else None,
                p95=statistics.median(item["p95"] for item in valid_values) if valid_values else None,
                p99=statistics.median(item["p99"] for item in valid_values) if valid_values else None)


def _derived_summary(runs):
    names = set(kDerivedDefinitions)
    names.update(name for run in runs for name in
                 ((run.get("summary", {}).get("render_cpu_workload") or {}).get("derived_metrics") or {}))
    result = {}
    for name in sorted(names):
        definition = kDerivedDefinitions.get(name, {})
        repeat_values = []
        included_values = []
        for run in runs:
            workload = run.get("summary", {}).get("render_cpu_workload") or {}
            item = (workload.get("derived_metrics") or {}).get(name)
            if name == "average_batch_size":
                draw_items = run.get("summary", {}).get("metrics", {}).get("draw_sort_item_count", {})
                batches = run.get("summary", {}).get("metrics", {}).get("draw_batch_count", {})
                draw_items_p50 = draw_items.get("p50") if draw_items.get("availability") == "available" else None
                batches_p50 = batches.get("p50") if batches.get("availability") == "available" else None
                value = draw_items_p50 / batches_p50 if draw_items_p50 is not None and batches_p50 is not None and batches_p50 > 0 else None
                reason = None if value is not None else ("DrawBatchCount P50 is zero" if batches_p50 == 0 else
                    "DrawSortItem or DrawBatchCount is unavailable")
                item = dict(value=value, availability="available" if value is not None else "unavailable", reason=reason)
            value = item.get("value") if item else None
            available = bool(item and item.get("availability") == "available" and value is not None)
            repeat_value = dict(repeat_id=(run.get("run") or {}).get("repeat_id"), run_status=run["status"],
                                value=value, availability="available" if available else "unavailable",
                                reason=(item.get("reason") if item else "Derived metric missing from summary.json"),
                                included_in_aggregate=run["status"] == "PASS" and available)
            if run["status"] != "PASS":
                repeat_value["exclusion_reason"] = "Repeat validation did not PASS"
            if repeat_value["included_in_aggregate"]:
                included_values.append(value)
            repeat_values.append(repeat_value)
        if not runs:
            reason = "No Release process was collected"
        elif not included_values:
            reason = next((item.get("reason") for item in repeat_values if item.get("reason")), None)
            reason = reason or "No passing Release derived observations"
        else:
            reason = None
        result[name] = dict(value=statistics.median(included_values) if included_values else None,
                            unit=definition.get("unit"), scope=definition.get("scope"),
                            source=definition.get("source"), availability="available" if included_values else "unavailable",
                            reason=reason, repeat_values=repeat_values)
    return result


def ResolveHardware(run):
    hardware = run.get("hardware") or {}
    environment = hardware.get("environment") or {}
    luid_value = hardware.get("gpu_luid")
    try:
        active_luid = luid_value if isinstance(luid_value, int) else int(str(luid_value), 0)
    except (TypeError, ValueError):
        active_luid = None
    adapter = next((item for item in environment.get("Adapters", [])
                    if active_luid is not None and item.get("AdapterLuid") == active_luid), None)
    adapter_name = (adapter or {}).get("Description")
    gpu_name = hardware.get("gpu_name") or adapter_name or "Unknown GPU"
    gpu_entries = environment.get("GPU", [])
    matching_gpu = next((item for item in gpu_entries if item.get("Name") == gpu_name), None)
    driver = hardware.get("driver_version") or (matching_gpu or {}).get("DriverVersion") or "Unknown driver"
    cpu = ((environment.get("CPU") or {}).get("Name") or hardware.get("cpu_name") or "Unknown CPU")
    return dict(gpu_luid=luid_value, gpu_name=gpu_name, driver_version=driver, cpu_name=cpu,
                adapter_match="available" if adapter_name else "unavailable",
                adapter_reason=None if adapter_name else "No environment adapter matched hardware.gpu_luid")


def _run_provenance(item):
    run = item.get("run", {})
    summary = item.get("summary", {})
    golden = summary.get("golden") or {}
    golden_comparison = summary.get("golden_comparison")
    if golden_comparison is None:
        golden_comparison = dict(availability="unavailable", reason="No independent Debug golden comparison in summary.json")
    else:
        golden_comparison = dict(availability="available", reason=None, **golden_comparison)
    return dict(directory=item["directory"], status=item["status"], run_id=run.get("run_id"), repeat_id=run.get("repeat_id"),
                git_sha=run.get("git_sha"), dirty=run.get("dirty"), build=run.get("build"), hardware=run.get("hardware"),
                hardware_identity=ResolveHardware(run),
                source_sha256=run.get("source_sha256"), source_hashes=run.get("source_hashes"),
                shader_tree_sha256=run.get("shader_tree_sha256"), workload_fingerprint=run.get("workload_fingerprint"),
                cpu_idle_preflight=run.get("cpu_idle_preflight"), collection=run.get("collection"), warnings=run.get("warnings"),
                launch=run.get("launch"), fixture=run.get("render_cpu"), validation=item.get("validation"),
                golden=dict(width=golden.get("width"), height=golden.get("height"), format=golden.get("format"),
                            payload_sha256=golden.get("payload_sha256"), distinct_pixels=golden.get("distinct_pixels"),
                            availability="available" if golden else "unavailable",
                            reason=None if golden else "No golden metadata in summary.json"),
                golden_comparison=golden_comparison)


def BuildRenderCpuReport(report_paths, cases_path=None, e2e_cases_path=None, window_mode=None, _mode_filtered=False):
    report_paths = [Path(path) for path in report_paths]
    if not _mode_filtered:
        modes = set()
        for report_path in report_paths:
            for item in ReadJson(report_path).get("runs", []):
                summary = item.get("summary", {})
                directory = Path(item.get("directory", ""))
                run_path = directory / "run.json"
                run = ReadJson(run_path) if run_path.is_file() else {}
                modes.add(run.get("window_mode", summary.get("window_mode", "foreground_window")))
        if window_mode is not None:
            modes = {window_mode}
        if not modes:
            modes = {"foreground_window"}
        groups = [BuildRenderCpuReport(report_paths, cases_path, e2e_cases_path, mode, True) for mode in sorted(modes)]
        if len(groups) == 1:
            return groups[0]
        cases = [case for group in groups for case in group["cases"]]
        curves = [curve for group in groups for curve in group["curves"]]
        debug = [case for group in groups for case in group["debug_smoke_cases"]]
        return dict(schema_version=1, status="PASS" if cases and all(case["status"] == "PASS" for case in cases) else "INCOMPLETE",
                    window_modes=sorted(modes), formal_case_count=sum(group["formal_case_count"] for group in groups),
                    observed_case_count=sum(group["observed_case_count"] for group in groups), cases=cases, curves=curves,
                    debug_smoke_cases=debug, report_source_sha256=groups[0]["report_source_sha256"],
                    scope="CPU Renderer Release measurements are grouped by window mode; modes are never combined in one curve")
    observations = {}
    debug_observations = {}
    for report_path in report_paths:
        report_path = Path(report_path)
        report = ReadJson(report_path)
        for item in report.get("runs", []):
            summary = item.get("summary", {})
            case_id = summary.get("case_id", "")
            if not case_id.startswith("render.cpu."):
                continue
            directory = Path(item.get("directory", ""))
            run = ReadJson(directory / "run.json") if (directory / "run.json").is_file() else {}
            summary_file = directory / "summary.json"
            validation_file = directory / "validation.json"
            if summary_file.is_file(): summary = ReadJson(summary_file)
            run_mode = run.get("window_mode", summary.get("window_mode", "foreground_window"))
            if run_mode != window_mode:
                continue
            validation = ReadJson(validation_file) if validation_file.is_file() else item.get("validation", {})
            observation = dict(status=validation.get("status", summary.get("status", "INVALID")), summary=summary,
                               validation=validation, run=run, directory=str(directory), source=str(report_path))
            is_debug = (run.get("configuration") == "Debug" or case_id.startswith("render.cpu.debug.") or
                        str(summary.get("measurement_tier", "")).startswith("Debug"))
            observation_case_id = case_id
            if is_debug and not observation_case_id.startswith("render.cpu.debug."):
                observation_case_id = observation_case_id.replace("render.cpu.", "render.cpu.debug.", 1)
            target = debug_observations if is_debug else observations
            target.setdefault(observation_case_id, []).append(observation)

    formal_cases = {}
    if cases_path:
        benchmark_cases = ReadJson(cases_path)["cases"]
        formal_cases = {case_id: entry for case_id, entry in benchmark_cases.items()
                        if case_id.startswith("render.cpu.") and not case_id.startswith("render.cpu.debug.")
                        and entry.get("configuration") == "Release"}
    fixture_cases = ReadJson(e2e_cases_path)["cases"] if e2e_cases_path else {}

    result = []
    for case_id in sorted(set(formal_cases) | set(observations)):
        runs = observations.get(case_id, [])
        status = "PASS" if len(runs) >= 3 and all(run["status"] == "PASS" for run in runs) else (
            "NOT_RUN" if not runs else "INCOMPLETE")
        summaries = [run["summary"] for run in runs if run["status"] == "PASS"]
        first_run = next((run["run"] for run in runs if run["run"]), {})
        fixture_key = first_run.get("case", {}).get("fixture_case", case_id)
        fixture_parameters = fixture_cases.get(fixture_key, {}).get("render_cpu")
        workload = next((summary.get("render_cpu_workload") for summary in summaries if summary.get("render_cpu_workload")), None)
        metrics = {name: _percentile_summary(runs, name) for name in kMetricNames}
        result.append(dict(case_id=case_id, window_mode=window_mode, status=status, repeat_count=len(runs),
                           fixture_sha256=workload.get("fixture_sha256") if workload else None,
                           fixture_parameters=fixture_parameters, workload=workload, metrics=metrics,
                           derived_metrics=_derived_summary(runs),
                           unavailable_metrics={name: metric["reason"] for name, metric in metrics.items()
                                                if metric["availability"] == "unavailable"},
                           repeats=[_run_provenance(run) for run in runs],
                           sources=sorted({run["source"] for run in runs})))

    by_case = {item["case_id"]: item for item in result}
    curves = []
    def AddCurve(curve_id, family, x_axis, cases, controls):
        points = []
        for case in cases:
            workload = case.get("workload") or {}
            fixture = case.get("fixture_parameters") or {}
            x_value = workload.get(x_axis, fixture.get(x_axis))
            if x_value is None:
                suffix = case["case_id"].rsplit(".", 1)[-1]
                x_value = int(suffix[:-1]) * 1000 if x_axis == "primitive_count" and suffix.endswith("k") else (
                    int(suffix) if x_axis in ("dirty_percent", "view_count") and suffix.isdigit() else
                    suffix if x_axis == "submission_mode" else None)
            point_workload = dict(fixture)
            point_workload.update(workload)
            points.append(dict(case_id=case["case_id"], window_mode=window_mode, status=case["status"], x_value=x_value,
                               repeat_count=case["repeat_count"], fixture_sha256=case.get("fixture_sha256"),
                               workload=point_workload, metrics=case["metrics"], derived_metrics=case.get("derived_metrics", {})))
        points.sort(key=lambda point: point["x_value"] if isinstance(point["x_value"], (int, float)) else str(point["x_value"]))
        controls_match = all(all(point["workload"].get(name) == value for name, value in controls.items()) for point in points)
        adjacent = []
        if x_axis != "submission_mode" and all(isinstance(point["x_value"], (int, float)) for point in points):
            for left, right in zip(points, points[1:]):
                left_ms = left["metrics"].get("cpu_frame_wall_ms", {}).get("p50")
                right_ms = right["metrics"].get("cpu_frame_wall_ms", {}).get("p50")
                delta_x = right["x_value"] - left["x_value"]
                valid = controls_match and left["status"] == right["status"] == "PASS" and left_ms is not None and right_ms is not None and delta_x > 0
                adjacent.append(dict(from_case=left["case_id"], to_case=right["case_id"], delta_x=delta_x,
                                     delta_cpu_frame_wall_ms=(right_ms - left_ms) if valid else None,
                                     ms_per_x_unit=((right_ms - left_ms) / delta_x) if valid else None,
                                     scale_ratio=(right_ms / left_ms) if valid and left_ms else None,
                                     unit="ms/" + x_axis, availability="available" if valid else "unavailable",
                                     reason=None if valid else ("Control metadata drift in curve" if not controls_match else
                                         "Both adjacent Release cases require three valid repeats and positive measurements")))
        # Reject metadata drift before presenting points as one controlled curve.
        qualified_curve_id = curve_id if window_mode == "foreground_window" else window_mode + "." + curve_id
        curves.append(dict(curve_id=qualified_curve_id, window_mode=window_mode, family=family, x_axis=x_axis,
                           controls=dict(controls, window_mode=window_mode),
                           status="PASS" if points and controls_match and all(point["status"] == "PASS" for point in points) else "INCOMPLETE",
                           metadata_consistent=controls_match, points=points, adjacent_costs=adjacent))

    release_rows = list(by_case.values())
    def Select(kind, **fixed):
        selected = []
        for row in release_rows:
            fixture = row.get("fixture_parameters") or {}
            workload = row.get("workload") or {}
            values = dict(fixture)
            values.update(workload)
            if values.get("kind") != kind: continue
            if all(values.get(key) == value for key, value in fixed.items()): selected.append(row)
        return selected

    prep = Select("prepare", geometry_class_count=1, visible_percent=0, dirty_percent=0, view_count=1, material_count=1)
    if prep: AddCurve("prepare.primitive_scale", "prepare", "primitive_count", prep,
                      dict(kind="prepare", material_count=1, geometry_class_count=1, visible_percent=0, dirty_percent=0, view_count=1))
    for primitive_count in sorted({row.get("fixture_parameters", {}).get("primitive_count") for row in Select("prepare")
                                   if row.get("fixture_parameters", {}).get("primitive_count") is not None}):
        group = [row for row in Select("prepare", primitive_count=primitive_count, geometry_class_count=1, visible_percent=0,
                                       dirty_percent=0, view_count=1)]
        if len({(row.get("fixture_parameters") or {}).get("material_count") for row in group}) > 1:
            AddCurve("prepare.material_count." + str(primitive_count), "prepare", "material_count", group,
                     dict(kind="prepare", primitive_count=primitive_count, geometry_class_count=1, visible_percent=0, dirty_percent=0, view_count=1))
    dirty = Select("prepare_dirty", primitive_count=16000, view_count=1, material_count=1, geometry_class_count=1, visible_percent=0)
    if dirty: AddCurve("prepare_dirty.transform_change", "prepare_dirty", "dirty_percent", dirty,
                       dict(kind="prepare_dirty", primitive_count=16000, view_count=1))
    culling = Select("culling", material_count=1, geometry_class_count=1, dirty_percent=0, view_count=1, visible_percent=50)
    if culling: AddCurve("culling.primitive_scale.visible_50", "culling", "primitive_count", culling,
                         dict(kind="culling", visible_percent=50, material_count=1, geometry_class_count=1, dirty_percent=0, view_count=1))
    for primitive_count in sorted({row.get("fixture_parameters", {}).get("primitive_count") for row in Select("culling")
                                   if row.get("fixture_parameters", {}).get("primitive_count") is not None}):
        group = Select("culling", primitive_count=primitive_count, material_count=1, geometry_class_count=1, dirty_percent=0, view_count=1)
        if len({(row.get("fixture_parameters") or {}).get("visible_percent") for row in group}) > 1:
            AddCurve("culling.visibility." + str(primitive_count), "culling", "visible_percent", group,
                     dict(kind="culling", primitive_count=primitive_count, material_count=1, geometry_class_count=1, dirty_percent=0, view_count=1))
    submission_same = Select("submission", material_count=1, geometry_class_count=1, submission_mode="same", visible_percent=100, view_count=1)
    if submission_same: AddCurve("submission.primitive_scale.same", "submission", "primitive_count", submission_same,
                                 dict(kind="submission", material_count=1, geometry_class_count=1, submission_mode="same", visible_percent=100, view_count=1))
    for primitive_count in sorted({row.get("fixture_parameters", {}).get("primitive_count") for row in Select("submission")
                                   if row.get("fixture_parameters", {}).get("primitive_count") is not None}):
        group = Select("submission", primitive_count=primitive_count, visible_percent=100, view_count=1)
        if len({(row.get("fixture_parameters") or {}).get("submission_mode") for row in group}) > 1:
            AddCurve("submission.state_distribution." + str(primitive_count), "submission", "submission_mode", group,
                     dict(kind="submission", primitive_count=primitive_count, visible_percent=100, view_count=1))
    multiview = Select("multiview", primitive_count=16000, visible_percent=100, material_count=1,
                       geometry_class_count=1, dirty_percent=0)
    if multiview: AddCurve("multiview.view_count", "multiview", "view_count", multiview,
                           dict(kind="multiview", primitive_count=16000, visible_percent=100, material_count=1,
                                geometry_class_count=1, dirty_percent=0))

    debug_smoke = []
    debug_cases = {(case_id if case_id.startswith("render.cpu.debug.") else case_id.replace("render.cpu.", "render.cpu.debug.", 1)): entry
                   for case_id, entry in ReadJson(cases_path)["cases"].items()
                   if case_id.startswith("render.cpu.") and entry.get("configuration") == "Debug"} if cases_path else {}
    for case_id in sorted(set(debug_cases) | set(debug_observations)):
        runs = debug_observations.get(case_id, [])
        summaries = [run["summary"] for run in runs]
        workload = next((summary.get("render_cpu_workload") for summary in summaries if summary.get("render_cpu_workload")), None)
        fixture_key = debug_cases.get(case_id, {}).get("fixture_case", case_id.removeprefix("render.cpu.debug."))
        fixture = fixture_cases.get(fixture_key, {}).get("render_cpu")
        counts = workload or fixture or {}
        debug_smoke.append(dict(case_id=case_id, status=("NOT_RUN" if not runs else
                                "PASS" if all(run["status"] == "PASS" for run in runs) else "INVALID"),
                                repeat_count=len(runs), window_mode=window_mode, workload=workload,
                                counts_only={key: counts.get(key) for key in
                                             ("primitive_count", "expected_visible_primitive_count", "view_count", "material_count", "geometry_class_count")},
                                provenance=[_run_provenance(run) for run in runs]))
    source_sha256 = hashlib.sha256(Path(__file__).read_bytes()).hexdigest().upper()
    return dict(schema_version=1, window_mode=window_mode,
                status="PASS" if result and all(row["status"] == "PASS" for row in result) else "INCOMPLETE",
                formal_case_count=len(formal_cases), observed_case_count=len(observations), cases=result, curves=curves,
                debug_smoke_cases=debug_smoke, report_source_sha256=source_sha256,
                scope="Release CPU Renderer measurements; Debug correctness remains separate; no GPU time ranking or absolute performance threshold")


def WriteCurveCsv(path, report):
    fields = ("curve_id", "case_id", "status", "x_axis", "x_value", "repeat_count", "fixture_sha256",
              "primitive_count", "expected_visible_primitive_count", "view_count", "material_count", "geometry_class_count",
              "visible_percent", "dirty_percent", "cpu_frame_wall_p50_ms", "cpu_frame_wall_p95_ms", "cpu_frame_wall_p99_ms",
              "primitive_per_second_p50", "cpu_frame_wall_ms_per_primitive_p50", "draw_sort_item_p50", "draw_sort_item_p95",
              "draw_state_bucket_p50", "draw_batch_p50", "draw_instanced_batch_p50", "draw_instanced_primitive_p50",
              "average_batch_size", "draw_sort_items_per_second_p50")
    with Path(path).open("w", encoding="utf-8", newline="") as target:
        writer = csv.DictWriter(target, fieldnames=fields)
        writer.writeheader()
        for curve in report["curves"]:
            for point in curve["points"]:
                workload = point.get("workload") or {}
                cpu = point["metrics"].get("cpu_frame_wall_ms", {})
                sort = point["metrics"].get("draw_sort_item_count", {})
                buckets = point["metrics"].get("draw_state_bucket_count", {})
                batches = point["metrics"].get("draw_batch_count", {})
                instanced_batches = point["metrics"].get("draw_instanced_batch_count", {})
                instanced_primitives = point["metrics"].get("draw_instanced_primitive_count", {})
                derived = point.get("derived_metrics", {})
                writer.writerow(dict(curve_id=curve["curve_id"], case_id=point["case_id"], status=point["status"],
                    x_axis=curve["x_axis"], x_value=point.get("x_value"), repeat_count=point["repeat_count"],
                    fixture_sha256=point.get("fixture_sha256"), primitive_count=workload.get("primitive_count"),
                    expected_visible_primitive_count=workload.get("expected_visible_primitive_count"),
                    view_count=workload.get("view_count"), material_count=workload.get("material_count"),
                    geometry_class_count=workload.get("geometry_class_count"), visible_percent=workload.get("visible_percent"),
                    dirty_percent=workload.get("dirty_percent"), cpu_frame_wall_p50_ms=cpu.get("p50"),
                    cpu_frame_wall_p95_ms=cpu.get("p95"), cpu_frame_wall_p99_ms=cpu.get("p99"),
                    primitive_per_second_p50=derived.get("primitive_per_second_p50", {}).get("value"),
                    cpu_frame_wall_ms_per_primitive_p50=derived.get("cpu_frame_wall_ms_per_primitive_p50", {}).get("value"),
                    draw_sort_item_p50=sort.get("p50"), draw_sort_item_p95=sort.get("p95"), draw_state_bucket_p50=buckets.get("p50"),
                    draw_batch_p50=batches.get("p50"), draw_instanced_batch_p50=instanced_batches.get("p50"),
                    draw_instanced_primitive_p50=instanced_primitives.get("p50"),
                    average_batch_size=derived.get("average_batch_size", {}).get("value"),
                    draw_sort_items_per_second_p50=derived.get("draw_sort_items_per_second_p50", {}).get("value")))


def _format_metric(metric, percentiles=("p50",)):
    if not metric or metric.get("availability") != "available":
        reason = metric.get("reason") if metric else "Metric missing from report"
        return "unavailable (" + str(reason or "reason unavailable") + ")"
    values = [metric.get(percentile) for percentile in percentiles]
    if any(value is None for value in values):
        return "unavailable (percentile missing)"
    return "/".join(f"{value:.4g}" if isinstance(value, float) else str(value) for value in values)


def _format_number(value):
    if value is None:
        return "unavailable"
    return f"{value:.4g}" if isinstance(value, float) else str(value)


def _format_derived(metric):
    if not metric or metric.get("availability") != "available" or metric.get("value") is None:
        return "unavailable (" + str((metric or {}).get("reason") or "reason unavailable") + ")"
    value = metric["value"]
    return f"{value:.4g}" if isinstance(value, float) else str(value)


def WriteMarkdown(path, report):
    modes = report.get("window_modes", [report.get("window_mode", "unknown")])
    mode_title = ", ".join(modes)
    lines = [f"# AiluEngine CPU Renderer Benchmark — {mode_title}", "", report["scope"], "",
             f"Status: **{report['status']}**. Formal Release cases: {report['formal_case_count']}; observed Release cases: {report['observed_case_count']}.", "",
             "All P50/P95/P99 values summarize independent Release process repeats. No absolute performance threshold is applied.", "",
             "## Release cases", "", "| Case | Window mode | Status | Repeats | Primitive count | Views | Frame P50 (ms) | Frame P95 (ms) | Frame P99 (ms) | ms/primitive |",
             "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|"]
    for item in report["cases"]:
        workload, metrics = item.get("workload") or {}, item["metrics"]
        derived = item.get("derived_metrics", {})
        cpu = metrics["cpu_frame_wall_ms"]
        unit_cost = derived.get("cpu_frame_wall_ms_per_primitive_p50", {}).get("value")
        values = (item["case_id"], item.get("window_mode", "unavailable"), item["status"], item["repeat_count"], workload.get("primitive_count", ""),
                  workload.get("view_count", ""), _format_number(cpu.get("p50")), _format_number(cpu.get("p95")),
                  _format_number(cpu.get("p99")), _format_number(unit_cost))
        lines.append("| " + " | ".join(str(value) for value in values) + " |")
    lines.extend(("", "## Case and repeat provenance", ""))
    for item in report["cases"]:
        lines.append(f"### {item['case_id']}")
        lines.append("")
        lines.append(f"Status: `{item['status']}`; window mode: `{item.get('window_mode', 'unavailable')}`; repeats: {item['repeat_count']}.")
        if item.get("fixture_sha256"):
            lines.append(f"\nFixture SHA256: `{item['fixture_sha256']}`.")
        if item.get("unavailable_metrics"):
            reasons = "; ".join(f"`{name}`: {reason}" for name, reason in item["unavailable_metrics"].items())
            lines.append("\nUnavailable metrics: " + reasons + ".")
        failures = [failure for repeat in item.get("repeats", [])
                    for failure in (repeat.get("validation") or {}).get("failures", [])]
        if failures:
            lines.append("\nValidation findings: " + "; ".join(failures) + ".")
        if item["status"] == "NOT_RUN":
            lines.append("\nPerformance observation: `NOT_RUN`; no Release process was collected.")
        for repeat in item.get("repeats", []):
            hardware = repeat.get("hardware_identity") or {}
            gpu_name = hardware.get("gpu_name") or "Unknown GPU"
            driver = hardware.get("driver_version") or "Unknown driver"
            cpu_name = hardware.get("cpu_name") or "Unknown CPU"
            luid = hardware.get("gpu_luid") or "Unknown LUID"
            lines.append(f"\nRepeat {repeat.get('repeat_id')}: GPU {gpu_name}, driver {driver}, CPU {cpu_name}, LUID {luid}; "
                         f"executable SHA `{(repeat.get('build') or {}).get('executable_sha256')}`, "
                         f"Engine SHA `{(repeat.get('build') or {}).get('engine_sha256')}`.")
            comparison = repeat.get("golden_comparison") or {}
            golden = repeat.get("golden") or {}
            if comparison.get("availability") == "available":
                max_ulp = comparison.get("max_channel_ulp")
                lines.append("Golden payload comparison: "
                             f"{comparison.get('pixel_acceptance', 'enforced')}; exact={comparison.get('exact')}; "
                             f"changed pixels={comparison.get('changed_pixels')}; max channel ULP={max_ulp}; "
                             f"payload SHA256=`{golden.get('payload_sha256')}`.")
                if comparison.get("diagnostic_reason"):
                    lines.append("Golden diagnostic: " + comparison["diagnostic_reason"] + ".")
            else:
                lines.append("Golden payload comparison unavailable: " +
                             str(comparison.get("reason") or "reason unavailable") + ".")
    lines.extend(("", "## CPU timing detail", "",
                  "P50/P95/P99 values are per-process aggregates; unavailable measurements retain their source reason in `report.json`.", "",
                  "| Case | Main work P50/P95/P99 (ms) | Render work P50/P95/P99 (ms) | Frontend P50/P95/P99 (ms) | Recording P50/P95/P99 (ms) | Wait P50/P95/P99 (ms) | UI P50/P95/P99 (ms) | Transform driver P50/P95/P99 (ms) |",
                  "|---|---|---|---|---|---|---|---|"))
    for item in report["cases"]:
        metrics = item["metrics"]
        names = ("cpu_main_work_ms", "cpu_render_work_ms", "cpu_render_frontend_ms", "cpu_render_recording_ms",
                 "cpu_wait_ms", "ui_prepare_record_ms", "driver_transform_ms")
        values = [item["case_id"]] + [_format_metric(metrics.get(name), ("p50", "p95", "p99")) for name in names]
        lines.append("| " + " | ".join(str(value) for value in values) + " |")
    lines.extend(("", "## Renderer workload and memory", "",
                  "| Case | Entities | Views | Prepared primitives | Visible primitives | Graph executions | Graph passes | Graph resources | Draws | Dispatches | Working set (bytes) | Private commit (bytes) | Render textures (bytes) |",
                  "|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|"))
    for item in report["cases"]:
        metrics = item["metrics"]
        names = ("entity_count", "view_count", "scene_primitive_count", "visible_primitive_count", "render_graph_execution_count",
                 "render_graph_pass_count", "render_graph_resource_count", "draw_count", "dispatch_count",
                 "working_set_bytes", "private_commit_bytes", "render_texture_bytes")
        values = [item["case_id"]] + [_format_metric(metrics.get(name)) for name in names]
        lines.append("| " + " | ".join(str(value) for value in values) + " |")
    submission_cases = [item for item in report["cases"]
                        if ((item.get("fixture_parameters") or {}).get("kind") == "submission" or
                            (item.get("workload") or {}).get("kind") == "submission")]
    lines.extend(("", "## Draw Submission", "",
                  "Submission counters cover queued GBuffer draws. Direct MotionVector and Editor Pick `SceneDrawCount` calls do not enter these counters.", "",
                  "| Case | State mode | Visible primitives | Draw items | Buckets | Batches | Instanced batches | Instanced primitives | Average batch size (items/batch) | Draw items/s |",
                  "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|"))
    for item in submission_cases:
        metrics = item["metrics"]
        workload = dict(item.get("fixture_parameters") or {})
        workload.update(item.get("workload") or {})
        derived = item.get("derived_metrics", {})
        values = (item["case_id"], workload.get("submission_mode", "unavailable"),
                  _format_metric(metrics.get("visible_primitive_count")), _format_metric(metrics.get("draw_sort_item_count")),
                  _format_metric(metrics.get("draw_state_bucket_count")), _format_metric(metrics.get("draw_batch_count")),
                  _format_metric(metrics.get("draw_instanced_batch_count")), _format_metric(metrics.get("draw_instanced_primitive_count")),
                  _format_derived(derived.get("average_batch_size")),
                  _format_derived(derived.get("draw_sort_items_per_second_p50")))
        lines.append("| " + " | ".join(str(value) for value in values) + " |")
    lines.extend(("", "## Comparable curves", ""))
    for curve in report["curves"]:
        controls = ", ".join(f"`{key}={value}`" for key, value in curve["controls"].items())
        lines.extend((f"### {curve['curve_id']}", "", f"X axis: `{curve['x_axis']}`. Fixed controls: {controls}.", "",
                      "| Case | Status | X | P50 frame (ms) | P95 frame (ms) | P99 frame (ms) |", "|---|---:|---:|---:|---:|---:|"))
        for point in curve["points"]:
            metric = point["metrics"].get("cpu_frame_wall_ms", {})
            lines.append("| " + " | ".join(str(value if value is not None else "unavailable") for value in
                (point["case_id"], point["status"], point.get("x_value"), metric.get("p50"), metric.get("p95"), metric.get("p99"))) + " |")
        lines.append("")
    lines.extend(("## Debug correctness smoke", "", "Debug cases validate workload and rendering correctness. Their timings are excluded from Release curves.", "",
                  "| Case | Status | Repeats | Primitive count | Visible count | Views |", "|---|---:|---:|---:|---:|---:|"))
    for item in report["debug_smoke_cases"]:
        counts = item["counts_only"]
        lines.append("| " + " | ".join(str(value if value is not None else "unavailable") for value in
            (item["case_id"], item["status"], item["repeat_count"], counts.get("primitive_count"),
             counts.get("expected_visible_primitive_count"), counts.get("view_count"))) + " |")
    lines.extend(("", "Each case row includes source, build, hardware, driver, executable/Engine hashes, Fixture hash and per-repeat provenance in `report.json`.",
                  "Unavailable metrics retain a reason; Debug/Release data are not compared as performance measurements.", ""))
    Path(path).write_text("\n".join(lines), encoding="utf-8")


def Main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reports", nargs="+", help="E2E report.json files or directories containing them")
    parser.add_argument("--cases", default="Test/BenchmarkCases.json")
    parser.add_argument("--fixtures", default="Test/E2eBenchmarkCases.json")
    parser.add_argument("--window-mode", choices=("foreground_window", "background_hidden_window"))
    parser.add_argument("--output", required=True, help="Output report.json path")
    options = parser.parse_args(argv)
    paths = []
    for item in options.reports:
        path = Path(item)
        paths.extend(sorted(path.rglob("report.json")) if path.is_dir() else [path])
    output = Path(options.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    report = BuildRenderCpuReport(paths, options.cases, options.fixtures, options.window_mode)
    WriteJson(output, report)
    WriteCurveCsv(output.with_name("curves.csv"), report)
    WriteMarkdown(output.with_name("report.md"), report)
    print(json.dumps(dict(status=report["status"], cases=report["observed_case_count"], output=str(output))))
    return 0 if report["status"] == "PASS" else 2


if __name__ == "__main__":
    raise SystemExit(Main())
