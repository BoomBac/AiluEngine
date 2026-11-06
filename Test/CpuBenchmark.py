"""CPU adapter for the M1 runner. Raw iteration IDs are microbenchmark iterations, never engine/GPU frames."""
import csv
import contextlib
import functools
import hashlib
import json
import math
import shutil
import statistics
import subprocess
import sys
import time
import uuid
from pathlib import Path
from BenchmarkData import Percentile, ReadJson, WriteJson, kExitCodes, kMetrics


kCpuMetrics = {
    "cpu_work_wall_ms": ("work_ms", "ms", "Transform Update, serial payload, dispatch+joins, or cold graph construct/build/compile; excludes oracle/IO"),
    "construct_ms": ("construct_ms", "ms", "cold RenderGraph constructor including initial pass pool"),
    "build_ms": ("build_ms", "ms", "cold graph logical resources, passes and access declarations"),
    "compile_ms": ("compile_ms", "ms", "production RenderGraph Compile only; no Execute/physical allocation"),
    "schedule_ms": ("schedule_ms", "ms", "sum of dispatch intervals across bounded batches; workers overlap dispatch"),
    "wait_ms": ("wait_ms", "ms", "sum of handle Get/join/bookkeeping intervals; caller can help execute jobs"),
    "completed_count": ("completed", "count", "oracle-verified updated entities, completed tasks or compiled passes"),
}
kSources = ("Test/CpuWorkloadBenchmark.cpp", "Test/CpuBenchmark.py", "Test/CpuBenchmarkTests.py", "Test/CMakeLists.txt",
            "Engine/Inc/Scene/Entity.h", "Engine/Inc/Scene/Entity.inl", "Engine/Inc/Scene/ComponentManager.h", "Engine/Inc/Scene/Component.h",
            "Engine/Src/Scene/Entity.cpp", "Engine/Src/Scene/TransformSystem.cpp", "Engine/Inc/Scene/TransformSystem.h",
            "Engine/Inc/Framework/Math/Transform.h", "Engine/Src/Framework/Math/Transform.cpp",
            "Engine/Inc/Framework/Common/JobSystem.h", "Engine/Src/Framework/Common/JobSystem.cpp",
            "Engine/Inc/Render/RenderGraph/RenderGraph.h", "Engine/Src/Render/RenderGraph/RenderGraph.cpp")
kMask = (1 << 64) - 1


def SystemCpuTimes():
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.GetSystemTimes.argtypes = [ctypes.POINTER(wintypes.FILETIME)] * 3
    kernel.GetSystemTimes.restype = wintypes.BOOL
    times = [wintypes.FILETIME() for _ in range(3)]
    if not kernel.GetSystemTimes(*(ctypes.byref(value) for value in times)):
        raise OSError(ctypes.get_last_error(), "GetSystemTimes failed")
    return tuple((value.dwHighDateTime << 32) | value.dwLowDateTime for value in times)


def CheckCpuIdle(read_times=SystemCpuTimes, sleep=time.sleep):
    result = dict(status="BLOCKED", source="Windows GetSystemTimes deltas; kernel includes idle", threshold_percent=10,
                  consecutive_required=3, interval_seconds=.5, max_intervals=40, observations=[], started_unix=time.time())
    previous = read_times()
    consecutive = 0
    for _ in range(result["max_intervals"]):
        sleep(result["interval_seconds"])
        current = read_times()
        idle, kernel, user = (after - before for before, after in zip(previous, current))
        total = kernel + user
        if min(idle, kernel, user) < 0 or total <= 0 or idle > total: raise ValueError("Invalid system CPU time deltas")
        busy = 100 * (total - idle) / total
        result["observations"].append(dict(idle_ticks=idle, kernel_ticks=kernel, user_ticks=user, busy_percent=busy))
        consecutive = consecutive + 1 if busy <= result["threshold_percent"] else 0
        previous = current
        if consecutive == result["consecutive_required"]:
            result["status"] = "PASS"
            break
    result.update(ended_unix=time.time(), reason=None if result["status"] == "PASS" else "CPU did not become idle before launch")
    return result


def CpuIdleAccepted(result):
    if result.get("status") != "PASS" or result.get("threshold_percent") != 10 or result.get("consecutive_required") != 3: return False
    observations = result.get("observations", [])
    if len(observations) < 3: return False
    for row in observations[-3:]:
        idle, kernel, user = (row[name] for name in ("idle_ticks", "kernel_ticks", "user_ticks"))
        total = kernel + user
        if min(idle, kernel, user) < 0 or total <= 0 or idle > total: return False
        busy = 100 * (total - idle) / total
        if not math.isfinite(row["busy_percent"]) or not math.isclose(busy, row["busy_percent"]) or busy > 10: return False
    return True


def ReadRows(path):
    with Path(path).open(encoding="utf-8", newline="") as source:
        return list(csv.DictReader(source))


def CpuEnvironment(pwsh):
    from RunBenchmark import Environment, kHiddenProcessFlags
    result = Environment(pwsh)
    command = "[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false); @{CPU=@(Get-CimInstance Win32_Processor | " \
              "Select-Object Name,CurrentClockSpeed,MaxClockSpeed,L2CacheSize,L3CacheSize); " \
              "Processes=@(Get-Process | Sort-Object CPU -Descending | Select-Object -First 8 ProcessName,CPU)} | ConvertTo-Json -Depth 5 -Compress"
    query = subprocess.run([pwsh, "-NoProfile", "-Command", command], capture_output=True, timeout=45, creationflags=kHiddenProcessFlags)
    if query.returncode: raise ValueError("CPU environment query failed")
    result["cpu_observation"] = json.loads(query.stdout)
    result["frequency_control"] = dict(status="NOT_REQUIRED", reason="User accepted idle-before-test policy on2026-11-05; frequency remains unlocked")
    result["processor_power_policy"] = []
    for setting in ("PROCTHROTTLEMIN", "PROCTHROTTLEMAX"):
        arguments = ["powercfg", "/query", "SCHEME_CURRENT", "SUB_PROCESSOR", setting]
        policy = subprocess.run(arguments, capture_output=True, timeout=15, creationflags=kHiddenProcessFlags)
        result["processor_power_policy"].append(dict(arguments=arguments, exit_code=policy.returncode,
                                                    stdout=policy.stdout.decode("oem", "replace")))
    return result


@functools.lru_cache(maxsize=512)
def ExpectedChecksum(native_case, size, seed, iteration):
    if native_case == "empty": return iteration + seed + 1
    if native_case.startswith("graph."):
        fan_in = 8 if native_case == "graph.fanin8" else 1
        edges = sum(min(i, fan_in) for i in range(size))
        return size * 3 + size * 5 + size * 2 * 7 + edges * 11 + (size + edges) * 13
    if native_case.startswith("transform."):
        phase = iteration % 2 + 1
        def Position(index, step): return ((index + seed) % 17 + step, (index * 3 + seed) % 13, (index * 7 + seed) % 11)
        total = 0
        for index in range(size):
            child = native_case == "transform.hierarchy" and index % 10 != 0
            position = Position(index, 0 if child else phase)
            if child: position = tuple(a + b for a, b in zip(position, Position(index - index % 10, phase)))
            total += sum(a * b for a, b in zip(position, (3, 5, 7)))
        return total
    rounds = 256 if native_case.endswith("medium") else 16
    total = 0
    for index in range(size):
        value = seed + 1 + index + iteration * size
        for _ in range(rounds):
            value ^= value >> 12
            value ^= (value << 25) & kMask
            value ^= value >> 27
            value = value * 2685821657736338717 & kMask
        total = (total + value) & kMask
    return total


def Stats(values, unit, scope, source, expected_count, invalid_count=0):
    return dict(unit=unit, scope=scope, source=source, availability="available" if values else "unavailable",
                unavailable_reason=None if values else "not_applicable_or_disabled_or_invalid",
                count=len(values), invalid_count=invalid_count, unavailable_count=max(0, expected_count - len(values) - invalid_count),
                missing_count=0, mean=statistics.mean(values) if values else None, min=min(values) if values else None,
                max=max(values) if values else None, p50=statistics.median(values) if values else None,
                p95=Percentile(values, .95) if values else None, p99=Percentile(values, .99) if values else None)


def AnalyzeCpu(directory):
    directory = Path(directory)
    run = ReadJson(directory / "run.json")
    failures, frames = [], []
    status = run["launch"]["status"]
    if status not in kExitCodes: status = "INVALID"
    case = run["case"]["native_case"]
    size, seed = run["workload"]["size"], run["workload"]["seed"]
    warmup, samples = run["warmup_frames"], run["sample_frames"]
    native = None
    metrics = dict(kMetrics, **kCpuMetrics)
    try:
        if run.get("cpu_idle_required") and not CpuIdleAccepted(run.get("cpu_idle_preflight", {})):
            failures.append("CPU idle launch preflight missing/invalid")
        for log_name in ("stdout.log", "stderr.log", "native/FileAppender_log.txt"):
            log = directory / log_name
            if log.exists() and any(marker in log.read_text(encoding="utf-8-sig", errors="replace")
                                    for marker in ("[ERROR]", "[FATAL]", "ASSERT FAILED", "CPU benchmark FAIL")):
                failures.append("Runtime error marker: " + log_name)
        candidate = ReadJson(directory / "native/cpu-native.json")
        json.dumps(candidate, allow_nan=False)
        native = candidate
        if native["status"] != "PASS" or native["gpu_initialized"] is not False: failures.append("Native correctness/device status")
        expected_workers = run["workload"]["workers"] if case.startswith("jobs.parallel.") else 0
        for name, value in dict(case=case, size=size, seed=seed, workers=expected_workers, warmup=warmup, samples=samples,
                                statistics_enabled=run["statistics_enabled"], batch_size=256).items():
            if native[name] != value: failures.append("Native metadata mismatch: " + name)
        if not native["process_affinity_mask"]: failures.append("Missing CPU affinity")
        for name in ("warmup_loop_wall_ms", "sample_loop_wall_ms", "setup_ms"):
            value = native[name]
            if not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0:
                failures.append("Invalid native duration: " + name)
        rows = ReadRows(directory / "native/cpu-raw.csv")
        if len(rows) != warmup + samples: failures.append("Incomplete iteration cohort")
        for index, raw in enumerate(rows):
            reasons = []
            identity = int(raw["iteration_id"])
            stage = "warmup" if index < warmup else "sample"
            if identity != index or raw["stage"] != stage: reasons.append("iteration_or_stage")
            expected_completed = 1 if case == "empty" else size
            if int(raw["completed"]) != expected_completed: reasons.append("completed_count")
            expected_dirty = size // (10 if case == "transform.hierarchy" else 1) if case.startswith("transform.") else 0
            if int(raw["dirty"]) != expected_dirty: reasons.append("dirty_count")
            if case.startswith("graph."):
                fan_in = 8 if case == "graph.fanin8" else 1
                edges = sum(min(i, fan_in) for i in range(size))
                expected = dict(passes=size, resources=size, versions=2 * size, edges=edges, usages=size + edges)
                if any(int(raw[name]) != value for name, value in expected.items()): reasons.append("graph_counts")
            elif any(int(raw[name]) != 0 for name in ("passes", "resources", "versions", "edges", "usages")):
                reasons.append("unexpected_graph_counts")
            checksum = int(raw["checksum"])
            if not 0 <= checksum <= kMask: reasons.append("checksum_uint64")
            # Every native iteration validates every output. An independent Python oracle checks the two endpoints;
            # the suite additionally compares ALL iteration checksums between serial/parallel and statistics on/off.
            oracle_iteration = index in (0, warmup + samples - 1)
            if oracle_iteration and checksum != ExpectedChecksum(case, size, seed, index): reasons.append("independent_checksum")
            frame = dict(frame_id=identity, source_frame_id=identity, source_frame_kind="cpu_micro_iteration", engine_frame_id=None,
                         gpu_frame_id=None, queue_id=None, submit_id=None, completed_fence=None, query_completed=None,
                         stage=stage, warmup=stage == "warmup", sample=stage == "sample", valid=True, invalid_reason="",
                         render_width=None, render_height=None, checksum=checksum, independent_oracle=oracle_iteration)
            for name, (column, unit, scope) in metrics.items():
                applies = name == "completed_count" or (run["statistics_enabled"] and (name == "cpu_work_wall_ms" or
                    (name in ("construct_ms", "build_ms", "compile_ms") and case.startswith("graph.")) or
                     (name in ("schedule_ms", "wait_ms") and case.startswith("jobs.parallel."))))
                value = float(raw[column]) if applies and raw.get(column) else None
                if applies and (value is None or not math.isfinite(value) or value < 0): reasons.append(name + "_invalid")
                if name == "cpu_work_wall_ms" and value == 0 and case != "empty": reasons.append("zero_resolution_duration")
                if not applies and name in kCpuMetrics and raw.get(column): reasons.append(name + "_unexpected")
                frame[name] = value
                frame[name + "_availability"] = "available" if value is not None else "unavailable"
                frame[name + "_reason"] = "" if value is not None else "CPU_fixture_no_GPU_or_not_applicable_or_statistics_disabled"
            frame.update(valid=not reasons, invalid_reason=";".join(reasons))
            frames.append(frame)
        if any(not frame["valid"] for frame in frames): failures.append("Invalid iteration data")
    except (OSError, ValueError, KeyError, TypeError, OverflowError) as error:
        failures.append("Missing/corrupt CPU evidence: " + str(error))
    if failures and status == "PASS": status = "INVALID"
    sample_rows = [frame for frame in frames if frame["stage"] == "sample"]
    invalid = sum(not frame["valid"] for frame in sample_rows)
    summaries = {name: Stats([frame[name] for frame in sample_rows if frame["valid"] and frame[name] is not None], unit, scope,
                            column, samples, invalid) for name, (column, unit, scope) in metrics.items()}
    for metric in summaries.values():
        metric["missing_count"] = max(0, samples - len(sample_rows))
        metric["unavailable_count"] = max(0, len(sample_rows) - metric["count"] - invalid)
    wall = summaries["cpu_work_wall_ms"]["p50"]
    count = 1 if case == "empty" else size
    summary = dict(schema_version=1, status=status, percentile_method="linear interpolation (n-1)*q; P50 median",
                   metrics=summaries, warmup_count=sum(frame["stage"] == "warmup" for frame in frames), sample_count=len(sample_rows),
                   invalid_count=sum(not frame["valid"] for frame in frames), native=native,
                   throughput=dict(unit="count/s", p50=count * 1000 / wall if wall else None, count_per_iteration=count),
                   golden=None, golden_reason="CPU output oracle/checksum replaces image golden", warnings=run["warnings"])
    fields = list(frames[0]) if frames else ["frame_id", "source_frame_id", "source_frame_kind", "stage", "valid", "invalid_reason"] + \
        [column for name in metrics for column in (name, name + "_availability", name + "_reason")]
    with (directory / "frames.csv").open("w", encoding="utf-8", newline="") as output:
        writer = csv.DictWriter(output, fields)
        writer.writeheader()
        writer.writerows(frames)
    validation = dict(schema_version=1, status=status, failures=failures, row_count=len(frames), invalid_count=summary["invalid_count"],
                      performance_threshold="NOT_EVALUATED")
    WriteJson(directory / "summary.json", summary)
    WriteJson(directory / "validation.json", validation)
    return validation


def RunCpu(options, case, environment=None, run_root=None):
    from RunBenchmark import BuildInfo, CpuLock, FailureEvidence, Hash, RunProcess, kHiddenProcessFlags, kRepo, kSourceFiles
    output = Path(options.output_root).resolve()
    output.mkdir(parents=True, exist_ok=True)
    run_id = time.strftime("%Y%m%d-%H%M%S") + "-" + uuid.uuid4().hex[:8]
    suite = (run_root if run_root else output / run_id) / (options.case + "." + str(options.size) + (".off" if options.no_statistics else ".on"))
    suite.mkdir(parents=True, exist_ok=False)
    reports = []
    WriteJson(suite / "invocation.json", vars(options))
    with FailureEvidence(suite), (contextlib.nullcontext() if run_root else CpuLock()):
        build = BuildInfo(options.build_directory, options.executable, case)
        import xml.etree.ElementTree as xml
        project_path = Path(options.build_directory) / "Test/CpuWorkloadBenchmark.vcxproj"
        project = xml.parse(project_path).getroot()
        namespace = {"m": "http://schemas.microsoft.com/developer/msbuild/2003"}
        release = next(group for group in project.findall("m:ItemDefinitionGroup", namespace) if "'Release|x64'" in group.get("Condition", ""))
        optimization = release.find("m:ClCompile/m:Optimization", namespace).text
        if case["configuration"] == "Release" and optimization != "MaxSpeed": raise ValueError("CPU target requires Release /O2")
        build.update(cpu_target_optimization=optimization, cpu_project_sha256=Hash(project_path))
        expected_sources = {relative: Hash(kRepo / relative) for relative in dict.fromkeys(kSourceFiles + kSources)}
        if not environment: environment = CpuEnvironment(shutil.which("pwsh") or "pwsh")
        git_sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=kRepo, text=True, creationflags=kHiddenProcessFlags).strip()
        dirty = subprocess.check_output(["git", "status", "--short"], cwd=kRepo, text=True, creationflags=kHiddenProcessFlags).splitlines()
        workload = dict(seed=options.seed, size=options.size, workers=options.workers if "parallel" in case["native_case"] else 0,
                        batch_size=256, manifest_sha256=Hash(kRepo / "Test/BenchmarkCases.json"), case_version=case["version"],
                        hierarchy_depth=2 if case["native_case"] == "transform.hierarchy" else 1,
                        dirty_fraction=.1 if case["native_case"] == "transform.hierarchy" else 1,
                        payload_rounds=256 if case["native_case"].endswith("medium") else 16,
                        cache_policy="no flush; input preparation and preceding oracle touch fixture data; working set/cache sizes in metadata",
                        graph_policy="cold graph per iteration; fanin8 is bounded, not all-to-all")
        for repeat in range(1, options.repeats + 1):
            directory = suite / f"{repeat:02d}"
            directory.mkdir()
            command = [str(Path(options.executable).resolve()), "--case", case["native_case"], "--size", str(options.size), "--seed", str(options.seed),
                       "--warmup", str(options.warmup_frames), "--samples", str(options.sample_frames), "--workers", str(options.workers),
                       "--output", str(directory / "native")]
            if options.no_statistics: command.append("--no-statistics")
            injection = getattr(options, "regression_rounds", 0)
            if injection: command.extend(["--regression-rounds", str(injection)])
            run = dict(schema_version=1, run_id=run_id, repeat_id=repeat, case=dict(id=options.case, **case), git_sha=git_sha, dirty=dirty,
                       build=build, hardware=dict(environment=environment, gpu_luid=None, gpu_reason="CPU-only; no GPU selected"), workload=workload,
                       collection=dict(worker_mode="workers_plus_helping_caller" if workload["workers"] else "sequential_main", window_mode="none",
                                       render_width=None, render_height=None, vsync=None, frame_limit=None, gpu_initialized=False),
                       warmup_frames=options.warmup_frames, sample_frames=options.sample_frames, statistics_enabled=not options.no_statistics,
                       cpu_idle_required=True,
                       measurement_tier="optimized_cpu_micro" if case["configuration"] == "Release" else "debug_cpu_correctness",
                       warnings=["CPU clocks/background load not controlled; affinity and power plan observed, no frequency lock",
                                 "No performance regression threshold; iteration wall time is not engine frame time",
                                 "Statistics-off disables every per-iteration timer; retains correctness and aggregate harness stage envelope"],
                       source_hashes={})
            for relative in dict.fromkeys(kSourceFiles + kSources):
                data = (kRepo / relative).read_bytes()
                destination = directory / "source" / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                destination.write_bytes(data)
                run["source_hashes"][relative] = hashlib.sha256(data).hexdigest().upper()
            if run["source_hashes"] != expected_sources: raise ValueError("Measurement sources changed between CPU repeats")
            run["fault_injection"] = dict(regression_rounds=injection, scope="extra CPU work inside work_ms; logical oracle unchanged")
            WriteJson(directory / "run.json", run)
            run["cpu_idle_preflight"] = CheckCpuIdle()
            WriteJson(directory / "cpu-idle-preflight.json", run["cpu_idle_preflight"])
            if run["cpu_idle_preflight"]["status"] == "PASS":
                run["launch"] = RunProcess(command, directory, options.timeout_seconds)
            else:
                run["launch"] = dict(status="BLOCKED", reason=run["cpu_idle_preflight"]["reason"], exit_code=None)
            if any(Hash(kRepo / path) != value for path, value in run["source_hashes"].items()):
                run["launch"].update(status="INVALID", reason="Measurement source changed during CPU run")
            if Hash(options.executable) != build["executable_sha256"] or Hash(Path(options.executable).parent / "Engine.dll") != build["engine_sha256"]:
                run["launch"].update(status="INVALID", reason="CPU benchmark binary changed during repeats")
            WriteJson(directory / "run.json", run)
            validation = AnalyzeCpu(directory)
            reports.append(dict(directory=str(directory), validation=validation, summary=ReadJson(directory / "summary.json")))
            WriteJson(suite / "repeats.json", dict(schema_version=1, order="sequential independent native processes", runs=reports))
            print(str(directory) + " " + validation["status"], flush=True)
            if validation["status"] != "PASS": return kExitCodes[validation["status"]], suite
        values = [report["summary"]["metrics"]["cpu_work_wall_ms"]["p50"] for report in reports]
        loop_means = [report["summary"]["native"]["sample_loop_wall_ms"] / options.sample_frames for report in reports]
        comparable_values = loop_means if options.no_statistics else values
        hashes = [hashlib.sha256((Path(report["directory"]) / "native/cpu-raw.csv").read_bytes()).hexdigest() for report in reports]
        checksums = [[row["checksum"] for row in ReadRows(Path(report["directory"]) / "frames.csv")] for report in reports]
        native = [report["summary"]["native"] for report in reports]
        identical = all(item == checksums[0] for item in checksums)
        affinity_same = len({item["process_affinity_mask"] for item in native}) == 1
        result = dict(schema_version=1, status="PASS" if identical and affinity_same else "INVALID", case=options.case, workload=workload,
                      statistics_enabled=not options.no_statistics, repeats=len(reports), p50_runs=values,
                      sample_loop_mean_runs=loop_means, loop_scope="includes preparation, oracle, timing and correctness storage; excludes IO/setup",
                      p95_runs=[report["summary"]["metrics"]["cpu_work_wall_ms"]["p95"] for report in reports],
                      min=min(comparable_values), max=max(comparable_values), mean=statistics.mean(comparable_values), raw_sha256=hashes,
                      checksums_identical=identical, affinity_identical=affinity_same, process_affinity_mask=native[0]["process_affinity_mask"],
                      cpu_idle_before_each_repeat=True,
                      data_identity=dict(git_sha=git_sha, sources=expected_sources, executable_sha256=build["executable_sha256"],
                                         engine_sha256=build["engine_sha256"], compiler=build["compiler"], sdk=build["sdk"], flags=build["flags"]),
                      directories=[report["directory"] for report in reports])
        WriteJson(suite / "summary.json", result)
        WriteJson(suite / "validation.json", dict(status=result["status"], checksums_identical=identical, affinity_identical=affinity_same))
        return kExitCodes[result["status"]], suite


def RunSuite(options, cases):
    from copy import copy
    from RunBenchmark import CpuLock, FailureEvidence, Hash, kRepo
    if options.repeats < 3 or options.warmup_frames < 120 or options.sample_frames < 120:
        raise ValueError("M2 suite acceptance requires repeats>=3, warmup>=120 and samples>=120; use individual cases for smoke")
    root = Path(options.output_root).resolve() / (time.strftime("%Y%m%d-%H%M%S") + "-cpu-" + uuid.uuid4().hex[:8])
    root.mkdir(parents=True, exist_ok=False)
    WriteJson(root / "invocation.json", vars(options))
    results = []
    with FailureEvidence(root), CpuLock():
        environment = CpuEnvironment(shutil.which("pwsh") or "pwsh")
        for case_id, case in cases.items():
            if case["adapter"] != "cpu": continue
            for size in case["sizes"]:
                for statistics_off in (False, True):
                    selected = copy(options)
                    selected.case, selected.size, selected.no_statistics = case_id, size, statistics_off
                    exit_code, suite = RunCpu(selected, case, environment, root)
                    if exit_code:
                        status = next(name for name, value in kExitCodes.items() if value == exit_code)
                        WriteJson(root / "validation.json", dict(status=status, failed_case=str(suite), exit_code=exit_code))
                        return exit_code
                    results.append(ReadJson(suite / "summary.json"))
        after = CpuEnvironment(shutil.which("pwsh") or "pwsh")
        WriteJson(root / "environment.json", dict(before=environment, after=after))
        stable_power = environment["PowerPlan"] == after["PowerPlan"]
        errors = [] if stable_power else ["Power plan changed"]
        if len({item["process_affinity_mask"] for item in results}) != 1: errors.append("Suite CPU affinity differs")
        if any(item["data_identity"] != results[0]["data_identity"] for item in results): errors.append("Suite source/build identity differs")
        lookup = {(item["case"], item["workload"]["size"], item["statistics_enabled"]): item for item in results}
        def Checksums(item, repeat):
            return [row["checksum"] for row in ReadRows(Path(item["directories"][repeat]) / "frames.csv")]
        overhead, curves = [], []
        for (case_id, size, enabled), item in lookup.items():
            if not enabled: continue
            control = lookup[(case_id, size, False)]
            for repeat in range(options.repeats):
                if Checksums(item, repeat) != Checksums(control, repeat): errors.append(case_id + " statistics on/off output mismatch")
                if ".parallel." in case_id:
                    serial = lookup[(case_id.replace(".parallel.", ".serial."), size, True)]
                    if Checksums(item, repeat) != Checksums(serial, repeat): errors.append(case_id + " serial/parallel output mismatch")
            delta = statistics.median(item["sample_loop_mean_runs"]) - statistics.median(control["sample_loop_mean_runs"])
            overhead.append(dict(case=case_id, size=size, on_loop_mean_runs=item["sample_loop_mean_runs"],
                                 off_loop_mean_runs=control["sample_loop_mean_runs"], signed_delta_ms=delta,
                                 interpretation="whole harness sample-loop mean delta including oracle + noise; no work-only P50 when timing is off"))
        for case_id, case in cases.items():
            if case["adapter"] != "cpu": continue
            points = []
            for size in case["sizes"]:
                item = lookup[(case_id, size, True)]
                median = statistics.median(item["p50_runs"])
                point = dict(size=size, p50_runs=item["p50_runs"], p95_runs=item["p95_runs"], p50_ms=median,
                             throughput_count_per_sec=(1 if case_id == "cpu.empty" else size) * 1000 / median if median else None)
                if points:
                    previous = points[-1]
                    point.update(marginal_ms_per_count=(median - previous["p50_ms"]) / (size - previous["size"]),
                                 time_ratio=median / previous["p50_ms"] if previous["p50_ms"] else None, size_ratio=size / previous["size"])
                points.append(point)
            # Three points can expose nonlinearity, but cannot establish a meaningful constant/intercept fit.
            curves.append(dict(case=case_id, points=points, fixed_cost_estimate="empty-control clock floor only; no unsupported linear fit"))
        report = dict(schema_version=1, status="PASS" if not errors else "INVALID", errors=errors, cohorts=results, curves=curves,
                      overhead=overhead, repeats=options.repeats, warmup=options.warmup_frames, samples=options.sample_frames,
                      environment_stable_power=stable_power, manifest_sha256=Hash(kRepo / "Test/BenchmarkCases.json"),
                      milestone_gate=dict(status="PASS" if not errors else "INVALID", policy="CPU idle before every native repeat; no frequency lock",
                                          reason="User acceptance policy2026-11-05; all launch preflights passed" if not errors else "Data/identity failure"),
                      limitations=["No continuous CPU clock/temperature/load control; endpoint power/affinity checks only",
                                   "Translation-only Transform oracle, depth2 forest; graph compile-only, no record/execute",
                                   "No algorithm optimization or M5 regression conclusion"])
        WriteJson(root / "report.json", report)
        WriteJson(root / "validation.json", dict(status=report["status"], errors=errors, cohorts=len(results),
                                               milestone_gate=report["milestone_gate"],
                                               gates={"CPU-01": report["status"], "CPU-02": report["status"], "CPU-03": report["status"],
                                                      "CPU-04": report["status"], "CPU-05": report["status"]}))
        lines = ["# CPU workload scaling", "", "Data status: " + report["status"] + "; M2 gate: " + report["milestone_gate"]["status"] +
                 " (user-approved idle-before-test policy; CPU frequency unlocked).", "",
                 "| Case | N | P50 ms (3 runs) | P95 ms (3 runs) | count/s (median P50) |",
                 "| --- | ---: | --- | --- | ---: |"]
        for curve in curves:
            for point in curve["points"]:
                throughput = f"{point['throughput_count_per_sec']:.2f}" if point['throughput_count_per_sec'] is not None else "null (clock floor)"
                lines.append(f"| {curve['case']} | {point['size']} | " + "/".join(f"{value:.6f}" for value in point["p50_runs"]) +
                             " | " + "/".join(f"{value:.6f}" for value in point["p95_runs"]) + f" | {throughput} |")
        lines += ["", "Marginal costs/ratios and signed phase-timing on/off deltas: report.json. No slow-frame filtering or timing subtraction.",
                  "", *report["limitations"]]
        (root / "report.md").write_text("\n".join(lines) + "\n", encoding="utf-8")
        print("CPU suite " + report["status"] + ": " + str(root), flush=True)
        return kExitCodes[report["status"]]
