"""M3 Engine GPU workloads: strict identity/output oracle, offline normalization and sequential repeats."""
import csv
import functools
import json
import math
import shutil
import statistics
import struct
import subprocess
import sys
import time
import uuid
import xml.etree.ElementTree as ET
from pathlib import Path
from BenchmarkData import ReadJson, WriteJson, kExitCodes, kMetrics
from CpuBenchmark import CheckCpuIdle, CpuIdleAccepted, ReadRows, Stats


kSources = ("Test/GpuBenchmark.py", "Test/GpuWorkloadBenchmark.cpp", "Test/GpuWorkloadRaster.hlsl", "Test/GpuWorkloadCompute.hlsl",
            "Test/BenchmarkGpuQueries.h", "Test/GpuBenchmarkTests.py", "Test/CMakeLists.txt", "Engine/Inc/RHI/DX12/D3DContext.h",
            "Engine/Src/RHI/DX12/D3DQueue.cpp", "Engine/Src/RHI/DX12/D3DContext.cpp", "Engine/Src/RHI/DX12/D3DCommandBuffer.cpp",
            "Engine/Src/Render/RenderGraph/RenderGraph.cpp")
kGpuMetrics = {
    "cpu_build_ms": ("build_ms", "ms", "frontend packet/logical graph build; excludes initialization/PSO compilation"),
    "cpu_construct_ms": ("construct_ms", "ms", "cold RenderGraph object construction"),
    "cpu_compile_ms": ("compile_ms", "ms", "cold full graph Compile; not GPU execution"),
    "cpu_recompile_ms": ("recompile_ms", "ms", "explicit second full graph Compile; no incremental compilation supported"),
    "cpu_execute_wall_ms": ("execute_cpu_ms", "ms", "immediate native recording+submit, or graph frontend Execute+EndFrame drain; excludes GPU wait"),
    "cpu_record_ms": ("native_record_ms", "ms", "tool callback wall interval around immediate Draw/Dispatch replay; graph uses production recording sum"),
    "cpu_submit_ms": ("submit_cpu_ms", "ms", "production submission timing sum; serialized case only"),
    "worker_record_sum_ms": ("worker_record_sum_ms", "ms", "sum of per-pass native Dispatch replay wall intervals; parallel intervals can overlap"),
    "worker_record_span_ms": ("worker_record_span_ms", "ms", "first pass replay start to last pass replay end; includes scheduling gaps"),
    "cpu_join_submit_wall_ms": ("join_submit_wall_ms", "ms", "EndFrame RunSync drain wall including recording, worker joins, submission and frame cleanup"),
    "cpu_wait_ms": ("record_wait_ms", "ms", "production RunSync worker join wall, includes helping, queue search and yields; not pure CPU spin"),
    "cpu_wait_help_ms": ("record_wait_help_ms", "ms", "caller work executed while joining recording jobs; overlaps the join wall"),
    "gpu_pass_elapsed_ms": ("derived_pass_ms", "ms", "same native command list timestamp pair around one Raster/Compute pass; not pure busy time"),
    "pso_bind_count": ("pso_binds", "count", "production emitted graphics PSO binds"),
    "pso_lookup_count": ("pso_lookups", "count", "production pipeline lookups"),
    "pso_hit_count": ("pso_hits", "count", "production pipeline lookup hits"),
    "pso_miss_count": ("pso_misses", "count", "production pipeline lookup misses"),
    "descriptor_copy_count": ("descriptor_copies", "count", "production shader-visible descriptor copies"),
    "root_bind_count": ("descriptor_binds", "count", "production actual root-slot binds; not exclusively descriptor tables"),
}


@functools.lru_cache(maxsize=502)
def Payload(value, high):
    for _ in range(128 if high else 1): value = (value * 17 + 23) % 251
    return value


@functools.lru_cache(maxsize=4096)
def GraphToken(case, size, value):
    values = []
    for index in range(size):
        inputs = min(index, 4 if case.endswith("fanin4") else 1)
        values.append((value + sum(values[index - offset - 1] for offset in range(inputs))) % 251)
    return values[-1]


def Token(case, size, seed, frame, x=0, y=0):
    value = ((seed + frame) & 0xFFFFFFFF) % 251
    if case.startswith("compute."):
        value = (value + x + y) % 251
        value = Payload(value, case.endswith("high"))
    elif case.startswith("graph."):
        value = GraphToken(case, size, value)
    material = (size - 1) % 64 if case == "draw.material" else 0
    return (value, x % 251, y % 251, 1) if case.startswith(("compute.", "graph.")) else (value, material, .625, 1)


def AnalyzeGpu(directory):
    directory = Path(directory)
    run = ReadJson(directory / "run.json")
    case, size, seed = run["case"]["native_case"], run["workload"]["size"], run["workload"]["seed"]
    warmup, samples, enabled = run["warmup_frames"], run["sample_frames"], run["statistics_enabled"]
    status, failures, frames, native, geometry = run["launch"]["status"], [], [], None, None
    if status not in kExitCodes: status = "INVALID"
    if status != "PASS": failures.append(run["launch"].get("reason") or "Launch did not pass")
    metrics = dict(kMetrics, **kGpuMetrics)
    metrics["gpu_queue_elapsed_ms"] = ("derived_query_ms", "ms", "native DIRECT queue timestamp interval; not GPU busy sum")
    graph_case = case.startswith("graph.")
    try:
        for log_name in ("stdout.log", "stderr.log", "native/FileAppender_log.txt"):
            log = directory / log_name
            if log.exists() and any(marker in log.read_text(encoding="utf-8-sig", errors="replace") for marker in ("[ERROR]", "[FATAL]", "ASSERT FAILED")):
                failures.append("Runtime error marker: " + log_name)
        if run.get("cpu_idle_required", True) and not CpuIdleAccepted(run["cpu_idle_preflight"]):
            failures.append("CPU idle preflight invalid/missing")
        candidate = ReadJson(directory / "native/result.json")
        json.dumps(candidate, allow_nan=False)
        if not isinstance(candidate, dict): raise ValueError("Native result is not an object")
        native = candidate
        duration = native.get("sample_loop_wall_ms")
        if isinstance(duration, bool) or not isinstance(duration, (int, float)) or not math.isfinite(duration) or duration < 0:
            failures.append("Invalid aggregate sample-loop duration")
        for name, value in dict(status="PASS", case=case, size=size, seed=seed, warmup=warmup, samples=samples, statistics=enabled,
                                gbv=run.get("gbv", False), present=False, vsync=False, queue="direct", format=2, sample_count=1,
                                parallel_recording=case == "graph.parallel.chain").items():
            if native[name] != value: failures.append("Native metadata mismatch: " + name)
        if native["adapter_luid"] != run["hardware"]["gpu_luid"]: failures.append("Adapter LUID changed")
        width, height = (16, 16) if case.startswith("draw.") else (64, 64) if graph_case else (size, size * 9 // 16)
        if (native["width"], native["height"]) != (width, height): failures.append("Render dimensions mismatch")
        candidate_geometry = ReadJson(directory / "native/geometry-oracle.json")
        json.dumps(candidate_geometry, allow_nan=False)
        geometry = candidate_geometry
        if case.startswith("draw.") or case == "pixel":
            count = size if case.startswith("draw.") else 1
            if not isinstance(geometry, dict) or geometry.get("scope") != "after_sampling_same_draw_packet_generator":
                failures.append("Missing independent GPU geometry oracle")
            elif any(type(geometry.get(key)) is not int or not 0 <= geometry[key] < 2**64 - 1
                     for key in ("ia_vertices", "ia_primitives", "submitted", "completed")):
                failures.append("Corrupt GPU geometry counts/Fence")
            elif geometry["ia_vertices"] != count * 3 or geometry["ia_primitives"] != count or not 0 < geometry["submitted"] <= geometry["completed"]:
                failures.append("GPU instance/geometry oracle mismatch")
        elif geometry is not None: failures.append("Unexpected geometry oracle for Compute/graph")
        if run["case"]["configuration"] == "Debug":
            debug = ReadJson(directory / "native/native-validation.json")
            if not debug["completed"] or debug["errors"] or debug["gbv"] != run.get("gbv", False): failures.append("Incomplete/failed Debug/GBV")
        raw_rows = ReadRows(directory / "native/gpu-raw.csv")
        if len(raw_rows) != warmup + samples: failures.append("Incomplete frame cohort")
        last_tick, last_fence, last_engine = 0, 0, -1
        frequencies = set()
        for index, raw in enumerate(raw_rows):
            reasons = []
            def Integer(name):
                value = raw[name]
                if not value.isdecimal() or int(value) >= 2**64: raise ValueError("Invalid uint64 " + name)
                return int(value)
            frame, gpu_frame, engine_frame, fence, completed = (Integer(name) for name in
                ("frame_id", "gpu_frame_id", "engine_frame_id", "fence_value", "completed_value"))
            stage = "warmup" if index < warmup else "sample"
            if frame != index or engine_frame != gpu_frame or raw["stage"] != stage or engine_frame <= last_engine: reasons.append("frame_identity")
            if Integer("submit_id") != fence or fence <= last_fence or completed < fence or completed == 2**64 - 1 or raw["readback_ready"] != "1":
                reasons.append("submit_fence_identity")
            if raw["queue_type"] != "direct" or Integer("slot") != frame % 3: reasons.append("queue_slot")
            pass_id = "graph_queue_interval" if graph_case else "compute_scale" if case.startswith("compute.") else "raster"
            if raw["pass_id"] != pass_id: reasons.append("pass_identity")
            expected_pixel = Token(case, size, seed, frame)
            pixel = tuple(float(raw[name]) for name in ("pixel_x", "pixel_y", "pixel_z", "pixel_w"))
            material_id = expected_pixel[1] if not graph_case and not case.startswith("compute.") else 0
            if pixel != expected_pixel or float(raw["token"]) != expected_pixel[0] or float(raw["material_id"]) != material_id:
                reasons.append("independent_per_frame_pixel_oracle")
            draws = size if case.startswith("draw.") and case != "draw.instanced" else 0 if case.startswith(("compute.", "graph.")) else 1
            dispatches = size if graph_case else 1 if case.startswith("compute.") else 0
            if Integer("draws") != draws or Integer("dispatches") != dispatches or Integer("pso_skipped") != 0: reasons.append("actual_work_count")
            if stage == "sample" and Integer("pso_misses") != 0: reasons.append("sample_pso_cache_miss_after_warmup")
            if case == "draw.pso" and Integer("pso_binds") != draws: reasons.append("pso_not_alternating")
            if Integer("base_vertices") != draws * 3: reasons.append("base_vertex_count")
            if case == "graph.parallel.chain" and Integer("record_join_count") < 1: reasons.append("parallel_recording_not_observed")
            if graph_case:
                edges = sum(min(i, 4 if case.endswith("fanin4") else 1) for i in range(size))
                expected = dict(passes=size, resources=size + 1, versions=2 * size + 1, edges=edges, usages=size + edges)
                if case == "graph.reuse2": expected.update(resources=3, versions=size + 3, edges=2 * size - 3)
                if any(Integer(name) != value for name, value in expected.items()): reasons.append("graph_dag_counts")
            queue_ms = pass_ms = None
            if enabled:
                ticks = [Integer(name) for name in ("start_tick", "pass_start_tick", "pass_end_tick", "end_tick")]
                frequency = Integer("frequency")
                if not frequency or not ticks[0] or ticks != sorted(ticks) or ticks[0] < last_tick: reasons.append("query_missing_or_reversed")
                if Integer("query_pair") != frame % 3 * 4: reasons.append("query_pair")
                if frequency:
                    queue_ms = (ticks[3] - ticks[0]) * 1000 / frequency
                    if not graph_case: pass_ms = (ticks[2] - ticks[1]) * 1000 / frequency
                frequencies.add(frequency)
                last_tick = ticks[3]
            elif any(raw[name] for name in ("query_pair", "frequency", "start_tick", "pass_start_tick", "pass_end_tick", "end_tick",
                                            "build_ms", "compile_ms", "recompile_ms", "execute_cpu_ms", "native_record_ms", "submit_cpu_ms")):
                reasons.append("statistics_off_has_timing")
            if not enabled and any(raw.get(name) for name in ("construct_ms", "worker_record_sum_ms", "worker_record_span_ms",
                                                              "join_submit_wall_ms", "record_wait_ms", "record_wait_help_ms")):
                reasons.append("statistics_off_has_graph_timing")
            last_fence, last_engine = fence, engine_frame
            item = dict(frame_id=frame, source_frame_id=frame, source_frame_kind="gpu_workload_iteration", engine_frame_id=engine_frame,
                        gpu_frame_id=gpu_frame, queue_id="direct", submit_id=Integer("submit_id"), completed_fence=completed,
                        submitted_fence=fence, query_completed=True if enabled else None, query_pair=raw["query_pair"],
                        stage=stage, warmup=stage == "warmup", sample=stage == "sample", valid=True, invalid_reason="",
                        render_width=native["width"], render_height=native["height"], output_token=pixel[0], output_material=pixel[1])
            for name, (column, unit, scope) in metrics.items():
                if name == "gpu_queue_elapsed_ms": value = queue_ms
                elif name == "gpu_pass_elapsed_ms": value = pass_ms
                elif name == "draw_count": value = Integer("draws")
                elif name == "dispatch_count": value = Integer("dispatches")
                elif name in ("cpu_wait_ms", "cpu_wait_help_ms"):
                    value = float(raw[column]) if enabled and case == "graph.parallel.chain" and raw.get(column) else None
                    if enabled and case == "graph.parallel.chain" and value is None: reasons.append(name + "_missing")
                elif name in kGpuMetrics and (unit == "count" or enabled) and (graph_case or name not in
                    ("cpu_construct_ms", "cpu_compile_ms", "cpu_recompile_ms", "worker_record_sum_ms", "worker_record_span_ms", "cpu_join_submit_wall_ms")):
                    value = float(raw[column]) if raw.get(column) else None
                    if value is None: reasons.append(name + "_missing")
                else: value = None
                if value is not None and (not math.isfinite(value) or value < 0): reasons.append(name + "_invalid")
                item[name] = value
                item[name + "_availability"] = "available" if value is not None else "unavailable"
                item[name + "_reason"] = "" if value is not None else "no_worker_joins_in_serialized_mode_or_collection_disabled" \
                    if name in ("cpu_wait_ms", "cpu_wait_help_ms") else \
                    "not_applicable_or_disabled; graph_has_no_per_pass_query; no_GPU_busy_sum"
            item.update(valid=not reasons, invalid_reason=";".join(reasons))
            frames.append(item)
        if enabled and (len(frequencies) != 1 or 0 in frequencies): failures.append("Frequency missing/changed")
        if any(not frame["valid"] for frame in frames): failures.append("Invalid raw frames")
        # The final full native output is read only after the sampling envelope. Every pixel has an independent oracle.
        full = directory / "native/output.rgba32f"
        if full.exists():
            data = full.read_bytes()
            if len(data) != native["width"] * native["height"] * 16: failures.append("Full output byte count")
            else:
                for offset, pixel in enumerate(struct.iter_unpack("<4f", data)):
                    if pixel != Token(case, size, seed, warmup + samples - 1, offset % native["width"], offset // native["width"]):
                        failures.append("Full output pixel oracle")
                        break
        else: failures.append("Missing full output readback")
    except (OSError, ValueError, TypeError, KeyError, OverflowError) as error:
        failures.append("Corrupt/missing GPU evidence: " + str(error))
    if failures and status == "PASS": status = "INVALID"
    sample_rows = [frame for frame in frames if frame["stage"] == "sample"]
    invalid = sum(not frame["valid"] for frame in sample_rows)
    summaries = {name: Stats([frame[name] for frame in sample_rows if frame["valid"] and frame[name] is not None], unit,
                            "native DIRECT queue interval; includes GPU pipeline stalls, not busy sum" if name == "gpu_queue_elapsed_ms" else scope,
                            column, samples, invalid) for name, (column, unit, scope) in metrics.items()}
    for metric in summaries.values():
        metric["missing_count"] = max(0, samples - len(sample_rows))
        metric["unavailable_count"] = max(0, len(sample_rows) - metric["count"] - invalid)
    summary = dict(schema_version=1, status=status, metrics=summaries, native=native, geometry_oracle=geometry, sample_count=len(sample_rows),
                   warmup_count=len(frames) - len(sample_rows), invalid_count=sum(not frame["valid"] for frame in frames),
                   percentile_method="linear interpolation (n-1)*q; P50 median", warnings=run["warnings"])
    fields = list(frames[0]) if frames else ["frame_id", "source_frame_id", "source_frame_kind", "engine_frame_id", "gpu_frame_id", "queue_id",
        "submit_id", "completed_fence", "submitted_fence", "query_completed", "query_pair", "stage", "warmup", "sample", "valid", "invalid_reason",
        "render_width", "render_height", "output_token", "output_material"] + \
        [column for name in metrics for column in (name, name + "_availability", name + "_reason")]
    with (directory / "frames.csv").open("w", newline="", encoding="utf-8") as output:
        writer = csv.DictWriter(output, fields)
        writer.writeheader()
        writer.writerows(frames)
    validation = dict(schema_version=1, status=status, failures=failures, row_count=len(frames), invalid_count=summary["invalid_count"],
                      performance_threshold="NOT_EVALUATED")
    WriteJson(directory / "summary.json", summary)
    WriteJson(directory / "validation.json", validation)
    return validation


def RunGpu(options, case, environment=None, parent=None):
    from RunBenchmark import BuildInfo, ClockObservation, Environment, FailureEvidence, GpuLock, Hash, ShaderHash, kProtected, kRepo, kSourceFiles
    from RunBenchmark import RunProcess
    root = Path(parent or options.output_root).resolve() / (time.strftime("%Y%m%d-%H%M%S") + "-gpu-" + uuid.uuid4().hex[:8]) / options.case
    root.mkdir(parents=True, exist_ok=False)
    WriteJson(root / "invocation.json", vars(options))
    import contextlib
    with FailureEvidence(root), (contextlib.nullcontext() if parent else GpuLock()):
        build = BuildInfo(options.build_directory, options.executable, case)
        build["optimization"] = {}
        for name in ("Engine", "GpuWorkloadBenchmark"):
            project = Path(options.build_directory) / ("Engine" if name == "Engine" else "Test") / (name + ".vcxproj")
            xml = ET.parse(project).getroot()
            namespace = {"m": "http://schemas.microsoft.com/developer/msbuild/2003"}
            groups = [group for group in xml.findall("m:ItemDefinitionGroup", namespace)
                      if build["configuration"] + "|x64" in group.get("Condition", "")]
            if len(groups) != 1: raise ValueError("Missing compiler configuration for " + name)
            optimization = groups[0].find("m:ClCompile/m:Optimization", namespace)
            value = optimization.text if optimization is not None else None
            if build["configuration"] == "Release" and value != "MaxSpeed": raise ValueError(name + " requires Release MaxSpeed (/O2)")
            build["optimization"][name] = dict(value=value, project_sha256=Hash(project))
        environment = environment or Environment(shutil.which("pwsh") or "pwsh")
        paths = tuple(dict.fromkeys(kSourceFiles + kSources))
        hashes = {path: Hash(kRepo / path) for path in paths}
        git_sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=kRepo, text=True).strip()
        dirty = subprocess.check_output(["git", "status", "--short"], cwd=kRepo, text=True).splitlines()
        fixture = (Path(parent) if parent else root) / "fixture"
        if not fixture.exists():
            shutil.copytree(kRepo / "Engine/Res", fixture / "Engine/Res")
            (fixture / "Engine/Inc/Render").mkdir(parents=True)
            for header in ("ShaderInterop.h", "ShaderFeatureInterop.h", "ShaderInteropTypes.h"):
                shutil.copyfile(kRepo / "Engine/Inc/Render" / header, fixture / "Engine/Inc/Render" / header)
            (fixture / "Test").mkdir()
            for filename in ("GpuWorkloadRaster.hlsl", "GpuWorkloadCompute.hlsl"):
                shutil.copyfile(kRepo / "Test" / filename, fixture / "Test" / filename)
        reports = []
        for repeat in range(1, options.repeats + 1):
            directory = root / f"{repeat:02d}"
            directory.mkdir()
            for relative in paths:
                destination = directory / "source" / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(kRepo / relative, destination)
            command = [str(Path(options.executable).resolve()), "--case", case["native_case"], "--size", str(options.size), "--seed", str(options.seed),
                       "--warmup", str(options.warmup_frames), "--samples", str(options.sample_frames), "--output", str(directory / "native"),
                       "--resources", str(fixture / "Engine/Res"), "--shaders", str(fixture / "Test")]
            if options.no_statistics: command.append("--no-statistics")
            if options.gbv: command.append("--gbv")
            run = dict(schema_version=1, run_id=root.parent.name, repeat_id=repeat, case=dict(id=options.case, **case), git_sha=git_sha, dirty=dirty,
                       build=build, hardware=dict(environment=environment, gpu_luid=None), workload=dict(size=options.size, seed=options.seed,
                       shader_tree_sha256=ShaderHash()), collection=dict(worker_mode="parallel_graphics_jobs" if ".parallel." in options.case else "serialized",
                       window_mode="hidden_offscreen_no_present",
                       vsync=False, frame_limit=None), warmup_frames=options.warmup_frames, sample_frames=options.sample_frames,
                       statistics_enabled=not options.no_statistics, source_hashes=hashes, gbv=options.gbv,
                       measurement_tier="optimized_gpu_workload" if case["configuration"] == "Release" else "debug_gpu_correctness",
                       cpu_idle_required=case["configuration"] == "Release",
                       warnings=["No continuous clock/temperature/background-load control; no frequency lock", "Offscreen; no Present/foreground cadence",
                                 "Statistics OFF disables collector clocks/queries; production counters and output oracles remain enabled",
                                 "No M5 regression/causal performance conclusion"], clocks_before=ClockObservation())
            run["cpu_idle_preflight"] = CheckCpuIdle() if run["cpu_idle_required"] else dict(status="NOT_REQUIRED",
                reason="Debug correctness only; durations are not accepted as production performance")
            WriteJson(directory / "cpu-idle-preflight.json", run["cpu_idle_preflight"])
            WriteJson(directory / "run.json", run)
            if run["cpu_idle_preflight"]["status"] == "PASS" or not run["cpu_idle_required"]:
                run["launch"] = RunProcess(command, directory, options.timeout_seconds, [kRepo / path for path in kProtected])
            else: run["launch"] = dict(status="BLOCKED", reason="CPU idle preflight failed", exit_code=None)
            run["clocks_after"] = ClockObservation()
            native_path = directory / "native/result.json"
            if native_path.exists(): run["hardware"]["gpu_luid"] = ReadJson(native_path).get("adapter_luid")
            if any(Hash(kRepo / path) != value for path, value in hashes.items()):
                run["launch"].update(status="INVALID", reason="Measurement sources changed")
            if Hash(options.executable) != build["executable_sha256"]:
                run["launch"].update(status="INVALID", reason="Binary changed")
            engine_path = Path(options.executable).parent / ("Engine_d.dll" if case["configuration"] == "Debug" else "Engine.dll")
            if Hash(engine_path) != build["engine_sha256"]:
                run["launch"].update(status="INVALID", reason="Runtime Engine changed")
            WriteJson(directory / "run.json", run)
            validation = AnalyzeGpu(directory)
            reports.append(dict(directory=str(directory), validation=validation, summary=ReadJson(directory / "summary.json")))
            WriteJson(root / "repeats.json", dict(runs=reports))
            print(str(directory) + " " + validation["status"], flush=True)
            if validation["status"] != "PASS": return kExitCodes[validation["status"]], root
        def Values(name): return [report["summary"]["metrics"][name]["p50"] for report in reports]
        identity = dict(sources=hashes, build=build, shader_tree_sha256=ShaderHash(), seed=options.seed,
                        warmup=options.warmup_frames, samples=options.sample_frames,
                        gpu_luid=reports[0]["summary"]["native"]["adapter_luid"])
        outputs = [Hash(Path(report["directory"]) / "native/output.rgba32f") for report in reports]
        if len(set(outputs)) != 1 or any(report["summary"]["native"]["adapter_luid"] != identity["gpu_luid"] for report in reports):
            WriteJson(root / "validation.json", dict(status="INVALID", reason="Repeat output/device mismatch"))
            return 2, root
        summary = dict(schema_version=1, status="PASS", case=options.case, size=options.size, statistics_enabled=not options.no_statistics,
                       data_identity=identity, output_sha256=outputs[0],
                       directories=[report["directory"] for report in reports], gpu_queue_p50_runs=Values("gpu_queue_elapsed_ms"),
                       gpu_pass_p50_runs=Values("gpu_pass_elapsed_ms"), cpu_build_p50_runs=Values("cpu_build_ms"),
                       cpu_record_p50_runs=Values("cpu_record_ms"), cpu_submit_p50_runs=Values("cpu_submit_ms"),
                       sample_loop_mean_runs=[report["summary"]["native"]["sample_loop_wall_ms"] / options.sample_frames for report in reports])
        WriteJson(root / "summary.json", summary)
        WriteJson(root / "validation.json", dict(status="PASS", repeats=len(reports)))
        return 0, root


def RunGpuSuite(options, cases):
    from copy import copy
    from RunBenchmark import Environment, GpuLock, FailureEvidence
    if options.repeats < 3 or options.warmup_frames < 120 or options.sample_frames < 120:
        raise ValueError("M3 suite requires >=3 repeats and >=120 warmup/sample frames")
    root = Path(options.output_root).resolve() / (time.strftime("%Y%m%d-%H%M%S") + "-gpu-suite-" + uuid.uuid4().hex[:8])
    root.mkdir(parents=True, exist_ok=False)
    WriteJson(root / "invocation.json", vars(options))
    results = []
    with FailureEvidence(root), GpuLock():
        environment = Environment(shutil.which("pwsh") or "pwsh")
        for case_id, case in cases.items():
            if case["adapter"] != "gpu" or case["configuration"] != "Release": continue
            for size in case["sizes"]:
                for enabled in (True, False):
                    selected = copy(options)
                    selected.case, selected.size, selected.no_statistics = case_id, size, not enabled
                    attempts = []
                    for attempt in range(3):
                        code, location = RunGpu(selected, case, environment, root)
                        attempts.append(dict(attempt=attempt + 1, exit_code=code, directory=str(location)))
                        WriteJson(root / "attempts.json", dict(completed=results, current=attempts, case=case_id, size=size, enabled=enabled))
                        if code != 3: break
                        # Retry only a launch-idle block; discard the entire incomplete cohort, keep every failed directory.
                        launches = ReadJson(location / "repeats.json").get("runs", []) if (location / "repeats.json").exists() else []
                        if not launches or launches[-1]["validation"]["status"] != "BLOCKED": break
                    if code:
                        WriteJson(root / "validation.json", dict(status=next(name for name, value in kExitCodes.items() if value == code),
                                                               failed_case=str(location), completed_cohorts=results))
                        return code
                    results.append(ReadJson(location / "summary.json"))
                    WriteJson(root / "completed.json", results)
        errors, curves, overhead = [], [], []
        lookup = {(item["case"], item["size"], item["statistics_enabled"]): item for item in results}
        identity = results[0]["data_identity"]
        for item in results:
            if item["data_identity"] != identity: errors.append("Suite source/build/device identity differs")
        for (case_id, size, enabled), item in lookup.items():
            if not enabled: continue
            control = lookup[(case_id, size, False)]
            if control["output_sha256"] != item["output_sha256"]: errors.append(case_id + " on/off GPU output differs")
            overhead.append(dict(case=case_id, size=size, on_loop_mean_runs=item["sample_loop_mean_runs"],
                                 off_loop_mean_runs=control["sample_loop_mean_runs"],
                                 signed_delta_ms=statistics.median(item["sample_loop_mean_runs"]) - statistics.median(control["sample_loop_mean_runs"]),
                                 scope="whole sample harness wall including CPU/GPU pacing, oracle and production counters; not pure timestamp cost"))
        for case_id, case in cases.items():
            if case["adapter"] != "gpu" or case["configuration"] != "Release": continue
            points = []
            for size in case["sizes"]:
                item = lookup[(case_id, size, True)]
                gpu_ms = statistics.median(item["gpu_queue_p50_runs"])
                width, height = (16, 16) if case["native_case"].startswith("draw.") else (64, 64) if "graph." in case_id else (size, size * 9 // 16)
                points.append(dict(size=size, gpu_queue_p50_runs=item["gpu_queue_p50_runs"], gpu_pass_p50_runs=item["gpu_pass_p50_runs"],
                                   cpu_build_p50_runs=item["cpu_build_p50_runs"], cpu_record_p50_runs=item["cpu_record_p50_runs"],
                                   cpu_submit_p50_runs=item["cpu_submit_p50_runs"],
                                   gpu_ms_per_mpix=gpu_ms / (width * height / 1e6) if case["native_case"] in ("pixel", "compute.low", "compute.high") else None,
                                   queue_us_per_dispatch=gpu_ms * 1000 / size if "graph." in case_id else gpu_ms * 1000 if "compute." in case_id else None,
                                   gpu_draw_commands_per_second=(1 if case_id.endswith("instanced") else size) * 1000 / gpu_ms
                                       if ".draw." in case_id and gpu_ms else None,
                                   geometry_instances_per_second=size * 1000 / gpu_ms if ".draw." in case_id and gpu_ms else None))
            curves.append(dict(case=case_id, points=points))
        report = dict(schema_version=1, status="INVALID" if errors else "PASS", errors=errors, cohorts=results, curves=curves, overhead=overhead,
                      measurement_gate="PASS only covers optimized data; Debug/GBV, old strict RHI and final milestone audit are separate gates",
                      limitations=["No fixed clocks/continuous background-load control", "Graph GPU is a queue interval, no per-pass busy sum",
                                   "Offscreen; parallel recording reported separately; no Editor visual acceptance or M5 performance threshold"])
        WriteJson(root / "report.json", report)
        lines = ["# M3 optimized GPU workload data", "", "Status: " + report["status"], "",
                 "Queue intervals include pipeline stalls and possible queue gaps; they are not GPU busy sums. No M5 regression threshold.", "",
                 "| Case | Scale | GPU queue P50 per repeat (ms) | CPU record P50 per repeat (ms) |", "| --- | --- | --- | --- |"]
        for curve in curves:
            for point in curve["points"]:
                lines.append(f"| {curve['case']} | {point['size']} | {point['gpu_queue_p50_runs']} | {point['cpu_record_p50_runs']} |")
        lines += ["", "ON/OFF deltas in report.json include whole harness pacing, output oracles, production counters and noise.",
                  "Debug/GBV, strict legacy golden/Fence, builds and independent audit are separate milestone gates."]
        (root / "report.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
        WriteJson(root / "validation.json", dict(status=report["status"], errors=errors, cohorts=len(results)))
        return kExitCodes[report["status"]]
