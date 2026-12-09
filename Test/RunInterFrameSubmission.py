"""Isolated real-Application cap1/cap2 pairs; no builds, fake delays or serialized E2E query driver.

Run with --help. --analyze DIRECTORY rechecks a previously staged run without launching anything.
Release requires an existing optimized EditorTestHarness build. Artifacts remain under F:/AiluEngine/TestArtifacts.
"""
import argparse
import copy
import csv
import ctypes
import hashlib
import json
import math
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
from pathlib import Path
from types import SimpleNamespace

from BenchmarkData import Percentile, ReadJson, WriteJson
from CpuBenchmark import CheckCpuIdle, CpuIdleAccepted
from E2eBenchmark import Build, Stage, LoadRenderCpuFixture, RenderCpuAssetFingerprint
from RunBenchmark import BuildInfo, Environment, GpuLock, Hash, kRepo, kProtected

kInvalid = (1 << 64) - 1
kNodeReuseImage = "D:/VS2026/MSBuild/Current/Bin/amd64/MSBuild.exe"
kArtifactRoot = Path("F:/AiluEngine/TestArtifacts")
kProcessPattern = re.compile(r"^(cl|link|msbuild|cmake|ninja|devenv|dxc|fxc|clang.*|Editor.*|SDKEditor.*|Player.*|RhiValidation|"
                             r"Gpu.*Benchmark|.*Smoke|Ailu.*Test.*|Blender|VSDiagnostics|xperf|wpr|tracy.*)\.exe$", re.I)
kStreamlineLog = "Streamline/sl.log"
kSourceSuffixes = {".cpp", ".c", ".h", ".hpp", ".inl", ".py", ".ps1", ".cmake", ".txt", ".json", ".hlsl", ".hlsli"}
kWaitPhases = {"FrameCreditWait", "SlotCpuWait", "SlotGpuWait", "GroupCreditWait", "SpecialDrain"}
kFrontendPhases = {"FrontendSetup", "PrepareViews", "Graph", "Views", "UI"}
kBackendPhases = {"WorkerRecord", "WorkerSubmit"}
kSubmissionBatchFields = ("draw_sort_item_count", "draw_state_bucket_count", "draw_batch_count",
                         "draw_instanced_batch_count", "draw_instanced_primitive_count")


def Require(condition, message):
    if not condition:
        raise ValueError(message)


def Integer(row, name, positive=False):
    value = row.get(name, "")
    Require(isinstance(value, str) and re.fullmatch(r"[0-9]+", value) is not None, "Missing/invalid integer: " + name)
    result = int(value)
    Require(result < kInvalid and (not positive or result > 0), "Invalid identity/count: " + name)
    return result


def Number(row, name, optional=False):
    value = row.get(name, "")
    if optional and value == "":
        return None
    result = float(value)
    Require(math.isfinite(result) and result >= 0, "Nonfinite/negative metric: " + name)
    return result


def Rows(path):
    with Path(path).open(encoding="utf-8-sig", newline="") as source:
        reader = csv.DictReader(source)
        Require(reader.fieldnames is not None and len(set(reader.fieldnames)) == len(reader.fieldnames), "Duplicate/missing CSV header: " + str(path))
        result = list(reader)
    Require(all(None not in row for row in result), "Malformed CSV row: " + str(path))
    return result


def Summary(values):
    values = list(values)
    if not values:
        return dict(availability="unavailable", samples=0)
    Require(all(math.isfinite(value) for value in values), "Nonfinite summary input")
    return dict(availability="available", samples=len(values), min=min(values), max=max(values), mean=statistics.mean(values),
                p50=Percentile(values, .5), p95=Percentile(values, .95), p99=Percentile(values, .99))


def Merge(intervals):
    result = []
    for begin, end in sorted(intervals):
        if end <= begin:
            continue
        if result and begin <= result[-1][1]:
            result[-1] = (result[-1][0], max(result[-1][1], end))
        else:
            result.append((begin, end))
    return result


def Clip(intervals, begin, end):
    return Merge((max(first, begin), min(last, end)) for first, last in intervals)


def Subtract(intervals, exclusions):
    result = Merge(intervals)
    for first, last in Merge(exclusions):
        next_result = []
        for begin, end in result:
            if end <= first or begin >= last:
                next_result.append((begin, end))
            else:
                if begin < first:
                    next_result.append((begin, first))
                if end > last:
                    next_result.append((last, end))
        result = next_result
    return result


def Intersection(left, right):
    left, right = Merge(left), Merge(right)
    index = other = total = 0
    while index < len(left) and other < len(right):
        total += max(0, min(left[index][1], right[other][1]) - max(left[index][0], right[other][0]))
        if left[index][1] <= right[other][1]:
            index += 1
        else:
            other += 1
    return total


def AnalyzeTrace(path, telemetry, requested):
    if not requested:
        return dict(availability="not_requested", work_overlap_ms=None, scope="No work-overlap claim without explicit work scopes")
    events = {}
    for row in Rows(path):
        # Unbound SpecialDrain events intentionally use the invalid source identity; retain them only as exclusions by time.
        Require(re.fullmatch(r"[0-9]+", row.get("source_frame_id", "")) is not None, "Malformed trace source identity")
        frame = int(row["source_frame_id"])
        Require(frame <= kInvalid, "Trace source identity overflow")
        begin, end = Integer(row, "begin_ns", True), Integer(row, "end_ns", True)
        Require(end >= begin and Integer(row, "os_thread_id", True) > 0, "Invalid trace interval/thread")
        phase = row["phase"]
        Require(phase in kFrontendPhases | kBackendPhases | kWaitPhases | {"Terminal"}, "Unknown trace phase: " + phase)
        events.setdefault(frame, []).append((phase, begin, end))
    overlaps, envelopes, work_ns = [], [], []
    ordered = list(telemetry)
    global_waits = [(begin, end) for phase, begin, end in events.get(kInvalid, []) if phase in kWaitPhases]
    for index, source in enumerate(ordered):
        value = telemetry[source]
        current = events.get(source, [])
        Require(current, "Measured source has no trace events: " + str(source))
        frontend = [(begin, end) for phase, begin, end in current if phase in kFrontendPhases]
        waits = [(begin, end) for phase, begin, end in current if phase in kWaitPhases | {"Terminal"}] + global_waits
        frontend = Subtract(Clip(frontend, value["frontend_begin_ns"], value["frontend_end_ns"]), waits)
        Require(frontend, "Measured source has no actual frontend work scope: " + str(source))
        work_ns.append(sum(end - begin for begin, end in frontend))
        if index == 0:
            continue
        previous = ordered[index - 1]  # Adjacent admitted samples, never infer arithmetic frame+1.
        prior = telemetry[previous]
        backend_events = events.get(previous, [])
        terminal = [(begin, end) for phase, begin, end in backend_events if phase == "Terminal"]
        backend = [(begin, end) for phase, begin, end in backend_events if phase in kBackendPhases]
        backend = Subtract(Clip(backend, prior["worker_begin_ns"], prior["cpu_complete_ns"]), terminal)
        Require(backend, "Measured predecessor has no nonterminal backend work scope")
        overlaps.append(Intersection(frontend, backend) / 1e6)
        envelopes.append(max(0, min(value["frontend_end_ns"], prior["cpu_complete_ns"]) -
                             max(value["frontend_begin_ns"], prior["worker_begin_ns"])) / 1e6)
    return dict(availability="available", work_overlap_ms=Summary(overlaps), frontend_work_ms=Summary(value / 1e6 for value in work_ns),
                envelope_overlap_ms=Summary(envelopes), positive_pairs=sum(value > 0 for value in overlaps), pairs=len(overlaps),
                scope="Union of explicit frontend work minus waits, intersect nonterminal WorkerRecord/Submit; nested scopes counted once; "
                      "wall scopes can retain uninstrumented blocking, not sampled CPU utilization")


def AnalyzeMemory(path):
    if not path.is_file():
        return dict(availability="not_exported", scope="No fabricated memory plateau")
    pools, dxgi, queries = {}, [], {}
    for row in Rows(path):
        source = Integer(row, "source_frame_id")
        begin, end = Integer(row, "query_begin_ns", True), Integer(row, "query_end_ns", True)
        Require(end >= begin and Integer(row, "query_ns") == end - begin, "Memory observation interval mismatch")
        queries[source] = end - begin
        if row["kind"] == "dxgi":
            if Integer(row, "dxgi_available") == 1:
                dxgi.append(Integer(row, "dxgi_local_usage_bytes"))
            continue
        Require(row["kind"] == "pool", "Unknown memory observation kind")
        key = "|".join(row[name] for name in ("domain", "name", "slot_index", "shares_backing", "backing_group"))
        values = pools.setdefault(key, dict(used=[], capacity=[], retired=[], samples=0))
        for field, output in (("used_bytes", "used"), ("capacity_bytes", "capacity"), ("retired_bytes", "retired")):
            values[output].append(Integer(row, field))
        values["samples"] += 1
    return dict(availability="available", observation_points=len(queries), query_ns=Summary(queries.values()), dxgi_local_usage_bytes=Summary(dxgi),
                pools={key: dict(samples=value["samples"], used_bytes=Summary(value["used"]), capacity_bytes=Summary(value["capacity"]),
                                 retired_bytes=Summary(value["retired"]), first_capacity=value["capacity"][0], last_capacity=value["capacity"][-1])
                       for key, value in pools.items()},
                scope="Sparse Main observations; overlapping logical pools/backing/DXGI are never summed; no leak-free or plateau certification")


def ImmutableSdkHashes(binary_directory):
    binary_directory = Path(binary_directory)
    return {path.relative_to(binary_directory).as_posix(): Hash(path) for name in ("Streamline", "FSR")
            for path in sorted((binary_directory / name).rglob("*"))
            if path.is_file() and path.relative_to(binary_directory).as_posix() != kStreamlineLog}


def ArchiveStreamlineLog(binary_directory, archive_root):
    path = Path(binary_directory) / kStreamlineLog
    record = dict(relative_path=kStreamlineLog, sha256=Hash(path) if path.is_file() else None, archive=None)
    if record["sha256"] is not None:
        archive = Path(archive_root) / kStreamlineLog
        archive.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, archive)
        Require(Hash(archive) == record["sha256"], "Streamline log changed while being archived")
        record["archive"] = str(archive)
    return record


def EvidenceHashes(directory):
    directory = Path(directory)
    paths = list(directory.glob("profile.submission*"))
    paths += [directory / name for name in ("stdout.log", "stderr.log", "process-polls.jsonl", "d3d-validation.json",
                                           "runtime/FileAppender_log.txt", "cpu-idle-preflight.json", "process-preflight.json", "idle-node-proof.json")]
    paths += [directory / name for name in ("runtime/Streamline/sl.log", "sdk-runtime-output.json",
                                           "sdk-runtime-output/before/Streamline/sl.log", "sdk-runtime-output/after/Streamline/sl.log")]
    return {str(path.relative_to(directory)): Hash(path) for path in paths if path.is_file()}


def UpdateForeground(pid, window, run, user=None):
    from ctypes import wintypes
    user = ctypes.WinDLL("user32", use_last_error=True) if user is None else user
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user.GetForegroundWindow.restype = wintypes.HWND
    user.ShowWindowAsync.argtypes = [wintypes.HWND, ctypes.c_int]
    user.IsWindowVisible.argtypes = user.IsIconic.argtypes = [wintypes.HWND]
    user.SetForegroundWindow.argtypes = [wintypes.HWND]
    def Owned(hwnd):
        owner, name = wintypes.DWORD(), ctypes.create_unicode_buffer(256)
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        user.GetClassNameW(hwnd, name, len(name))
        return owner.value == pid and name.value == "AiluEngineClass"
    requests = run.setdefault("foreground_requests", [])
    def Request(kind, hwnd, call):
        item = dict(kind=kind, hwnd=int(hwnd), requested_ns=time.perf_counter_ns())
        requests.append(item)
        item["result"] = int(call())
    if not run.get("foreground_activation_attempted") and window["windows"]:
        hwnd = int(window["windows"][0]["hwnd"])
        Require(Owned(hwnd), "Foreground activation requires the owned PID and AiluEngineClass")
        run["foreground_activation_attempted"], run["foreground_target_hwnd"] = True, hwnd
        Request("ShowWindowAsync_restore", hwnd, lambda: user.ShowWindowAsync(hwnd, 9))
        Require(Owned(hwnd), "Foreground window owner/class changed before activation")
        Request("SetForegroundWindow", hwnd, lambda: user.SetForegroundWindow(hwnd))
        if int(user.GetForegroundWindow() or 0) != hwnd:
            Require(Owned(hwnd), "Foreground window owner/class changed before Alt workaround")
            class KeyboardInput(ctypes.Structure):
                _fields_ = [("virtual_key", wintypes.WORD), ("scan_code", wintypes.WORD), ("flags", wintypes.DWORD),
                            ("time", wintypes.DWORD), ("extra_info", ctypes.c_size_t)]
            class InputUnion(ctypes.Union):
                _fields_ = [("keyboard", KeyboardInput), ("padding", ctypes.c_byte * 32)]
            class Input(ctypes.Structure):
                _fields_ = [("type", wintypes.DWORD), ("data", InputUnion)]
            user.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(Input), ctypes.c_int]
            user.SendInput.restype = wintypes.UINT
            inputs = (Input * 2)()
            inputs[0].type = inputs[1].type = 1
            inputs[0].data.keyboard.virtual_key = inputs[1].data.keyboard.virtual_key = 0x12
            inputs[1].data.keyboard.flags = 2
            run["foreground_alt_attempted"] = True
            Request("SendInput_Alt_down_up", hwnd, lambda: user.SendInput(2, inputs, ctypes.sizeof(Input)))
            Require(Owned(hwnd), "Foreground window owner/class changed after Alt workaround")
            Request("SetForegroundWindow_after_Alt", hwnd, lambda: user.SetForegroundWindow(hwnd))
    hwnd = int(user.GetForegroundWindow() or 0)
    target = run.get("foreground_target_hwnd")
    owner = wintypes.DWORD()
    if hwnd:
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
    windows = [dict(item, visible=bool(user.IsWindowVisible(item["hwnd"])), iconic=bool(user.IsIconic(item["hwnd"])))
               for item in window["windows"]]
    window = dict(window, windows=windows, foreground_pid=int(owner.value), foreground_hwnd=hwnd,
                  target_foreground=bool(target and hwnd == target and Owned(hwnd)), foreground_sample_ns=time.perf_counter_ns())
    if window["target_foreground"] and not run.get("foreground_observed_ns"):
        run["foreground_observed"], run["foreground_observed_ns"] = True, window["foreground_sample_ns"]
        run["foreground_clock_scope"] = "Python perf_counter_ns / MSVC steady_clock_ns share machine QPC; see RT shared-clock provenance"
    return window


def RestoreForeground(pid, run, user=None):
    from ctypes import wintypes
    user = ctypes.WinDLL("user32", use_last_error=True) if user is None else user
    user.GetForegroundWindow.restype = wintypes.HWND
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.IsWindow.argtypes = [wintypes.HWND]
    user.SetForegroundWindow.argtypes = [wintypes.HWND]
    current, previous = int(user.GetForegroundWindow() or 0), run.get("previous_foreground_hwnd", 0)
    owner = wintypes.DWORD()
    if current:
        user.GetWindowThreadProcessId(current, ctypes.byref(owner))
    if owner.value != pid or current != run.get("foreground_target_hwnd") or not previous or not user.IsWindow(previous):
        run["foreground_restore"] = dict(attempted=False, reason="Target no longer owns foreground or previous window is unavailable")
        return
    user.GetWindowThreadProcessId(previous, ctypes.byref(owner))
    if owner.value != run.get("previous_foreground_pid") or int(user.GetForegroundWindow() or 0) != current:
        run["foreground_restore"] = dict(attempted=False, reason="Previous owner changed or user switched foreground")
        return
    run["foreground_restore"] = dict(attempted=True, hwnd=previous, requested_ns=time.perf_counter_ns(),
                                      result=bool(user.SetForegroundWindow(previous)))


def ValidateForegroundMeasurement(run, polls, telemetry_rows):
    observed = run.get("foreground_observed_ns")
    Require(run.get("foreground_observed") and isinstance(observed, int) and observed > 0, "Actual foreground timestamp was not observed")
    begins = [Integer(row, "frontend_begin_ns", True) for row in telemetry_rows]
    Require(all(value >= observed for value in begins), "Measured frontend began before actual foreground observation")
    end = max(Integer(row, "cpu_complete_ns", True) for row in telemetry_rows)
    active_polls = [row["window"] for row in polls if row.get("phase") != "postflight" and
                    min(begins) <= row.get("window", {}).get("foreground_sample_ns", -1) <= end]
    Require(active_polls and all(row["target_foreground"] and row["windows"] and
            all(item["visible"] and not item["iconic"] for item in row["windows"]) for row in active_polls),
            "Foreground/minimize polling failed during measured frontend interval")
    return dict(first_observed_ns=observed, first_measured_frontend_ns=begins[0], measured_polls=len(active_polls),
                scope="Owned primary window observed during1Hz polls; no claim about unobserved intervals between polls")

def ValidateSubmissionWorkload(frame, workload, visible, draws):
    if not any(name in frame for name in kSubmissionBatchFields):
        Require(draws >= visible, "Real submission scene recorded fewer draws than its frozen visible-primitive oracle")
        result = dict(schema="legacy_unbatched_draw_count", logical_primitive_coverage=None)
    else:
        fields = kSubmissionBatchFields + ("view_count", "visible_primitive_count")
        Require(all(name in frame for name in fields), "Incomplete logical submission counter schema")
        counts = {name: Integer(frame, name) for name in fields}
        Require(counts["view_count"] == workload["view_count"] and counts["visible_primitive_count"] == visible,
                "Actual submission view/visibility counters differ from the frozen fixture")
        items, buckets, batches = (counts[name] for name in kSubmissionBatchFields[:3])
        instanced_batches, instanced_primitives = (counts[name] for name in kSubmissionBatchFields[3:])
        minimum_buckets, minimum_batches = (workload.get(name) for name in
                                            ("minimum_draw_state_bucket_count", "minimum_draw_batch_count"))
        Require(all(isinstance(value, int) and not isinstance(value, bool) and value > 0
                    for value in (minimum_buckets, minimum_batches)), "Missing/invalid frozen submission distribution minima")
        Require(items >= visible, "Logical submission items do not cover the frozen visible primitives")
        Require(buckets == batches and buckets >= minimum_buckets and batches >= minimum_batches,
                "Submission state buckets/batches violate the frozen distribution oracle")
        Require(instanced_batches <= batches and 2 * instanced_batches <= instanced_primitives and
                (instanced_batches != 0 or instanced_primitives == 0), "Invalid instanced batch/primitive accounting")
        coverage = instanced_primitives + (batches - instanced_batches)
        Require(coverage == items, "Logical submission primitive coverage is not conserved")
        Require(draws >= batches, "Recorded SceneDraw count is below the completed submission batch count")
        result = dict(schema="logical_batch_counters", logical_primitive_coverage=coverage, **counts)
    draw_range = workload.get("scene_draw_count_range")
    if draw_range:
        Require(draw_range[0] <= draws <= draw_range[1], "Scene draw count is outside the frozen workload range")
    return result


def AnalyzeRun(directory):
    directory = Path(directory).resolve()
    run = ReadJson(directory / "run.json")
    Require(run.get("exit_code") == 0 and not run.get("timed_out") and not run.get("pollution"), "Abnormal/contaminated native run")
    Require(Hash(directory / "stage.json") == run["stage_sha256"], "Staged input manifest changed")
    stage = ReadJson(directory / "stage.json")
    Require(all(Hash(directory / "inputs" / name) == digest for name, digest in stage["inputs"].items()), "Archived input bytes changed")
    Require(ReadJson(directory / "inputs/EngineConfig.json") == run["engine_config"] and
            ReadJson(directory / "inputs/EditorConfig.json") == run["editor_config"], "Run controls disagree with archived configs")
    Require(run.get("source_unchanged") is True and run.get("binaries_unchanged") is True and run.get("fixture_unchanged") is True,
            "Input identity changed or was not checked")
    Require(all(run.get("workspace_integrity", {}).values()) and bool(run.get("workspace_integrity")), "Protected workspace was not verified")
    Require(CpuIdleAccepted(ReadJson(directory / "cpu-idle-preflight.json")), "Missing/rejected CPU idle preflight")
    log = (directory / "runtime/FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
    Require(not re.search(r"\[(?:ERROR|FATAL)\]|ASSERT FAILED", log), "Native logger reported an error")
    if run["configuration"] == "Debug":
        debug = ReadJson(directory / "d3d-validation.json")
        Require(debug.get("completed") is True and debug.get("errors") == 0, "Debug native validation missing/incomplete")
    status = ReadJson(directory / "profile.submission-status.json")
    Require(run.get("artifact_hashes") == EvidenceHashes(directory), "Raw evidence files changed or were not archived by hash")
    sdk_output = ReadJson(directory / "sdk-runtime-output.json")
    Require(sdk_output == run.get("sdk_runtime_output") and sdk_output["relative_path"] == kStreamlineLog,
            "Known SDK runtime-output evidence changed or is missing")
    Require(sdk_output["before"]["sha256"] is None and sdk_output["before"]["archive"] is None,
            "A previous Streamline log was copied into the fresh runtime")
    final_log = directory / "runtime" / kStreamlineLog
    final_hash = Hash(final_log) if final_log.is_file() else None
    Require(sdk_output["after"]["sha256"] == final_hash, "Final Streamline log hash changed")
    if final_hash is not None:
        Require(Hash(directory / "sdk-runtime-output/after" / kStreamlineLog) == final_hash,
                "Final Streamline log diagnostic archive changed")
    with (directory / "process-polls.jsonl").open(encoding="utf-8") as source:
        polls = [json.loads(line) for line in source if line.strip()]
    Require(polls and not any(row["competitors"] for row in polls), "Recorded process/window pollution or missing monitor evidence")
    idle_proof = ReadJson(directory / "idle-node-proof.json")
    preflight = ReadJson(directory / "process-preflight.json")
    Require(not preflight["competitors"], "Process preflight rejected")
    ValidateIdleNodeEvidence(idle_proof, preflight["idle_nodes"])
    for row in polls:
        ValidateIdleNodeEvidence(idle_proof, row["idle_nodes"])
    samples, capacity = run["samples"], run["capacity"]
    Require(capacity in (1, 2) and run["configuration"] in ("Debug", "Release"), "Unsupported recorded mode/build")
    Require(run["engine_config"].get("_enable_inter_frame_streaming") == (capacity == 2), "Config mode bit disagrees with requested capacity")
    Require(status.get("valid") is True and status.get("requested_frames") == samples and status.get("completed_frames") == samples and
            status.get("pending_frames") == 0 and not status.get("reason"), "Incomplete/invalid native collector status")
    Require(all(status.get(key) == 0 for key in ("frame_overflow", "event_overflow", "gpu_overflow")), "Collector overflow/missing overflow status")
    Require(status.get("trace_requested") == run["trace"] and status.get("gpu_requested") == run["gpu_timing"] and
            status.get("clock_domain") == "steady_clock_ns", "Wrong capture settings or CPU clock domain")
    frames, telemetry_rows = Rows(directory / "profile.submission.csv"), Rows(directory / "profile.submission-telemetry.csv")
    Require(len(frames) == len(telemetry_rows) == samples, "Wrong exact CPU sample count")
    if run["window_mode"] == "foreground" and not run["offscreen"]:
        ValidateForegroundMeasurement(run, polls, telemetry_rows)
    ids = [Integer(row, "snapshot_frame_id") for row in frames]
    Require(all(right > left for left, right in zip(ids, ids[1:])), "Duplicate/nonmonotonic admitted source IDs")
    Require([Integer(row, "source_frame_id") for row in telemetry_rows] == ids, "CPU metadata/source order mismatch")
    telemetry, last_epochs, last_fence = {}, {}, 0
    workload, scene_draws, submission_oracles = run.get("workload"), [], []
    for frame, row, source in zip(frames, telemetry_rows, ids):
        Require(frame["build_configuration"] == run["configuration"] and Integer(frame, "async_rendering") == 1 and
                Integer(frame, "graphics_jobs") == int(run["jobs"]) and Integer(frame, "vsync") == int(run["vsync"]), "Wrong runtime control/build mode")
        Require(Integer(frame, "entity_count") == run["expected_entities"] and
                [Integer(frame, "render_width", True), Integer(frame, "render_height", True)] == run["expected_render_size"],
                "Actual scene entity count/render dimensions differ from the frozen oracle")
        Require(Integer(frame, "pso_skip_count") == 0, "Skipped production PSO draws")
        value = {key: Integer(row, key, key.endswith("_ns") and "wait" not in key and key != "special_drain_ns")
                 for key in ("logic_frame_id", "logic_begin_ns", "frontend_begin_ns", "frontend_end_ns", "worker_begin_ns", "cpu_complete_ns",
                             "terminal_return_ns", "frame_credit_wait_ns", "slot_cpu_wait_ns", "slot_gpu_wait_ns", "group_credit_wait_ns",
                             "slot_index", "slot_epoch", "final_fence", "requested_capacity", "effective_capacity", "peak_cpu_occupied",
                             "compatibility_reason", "special_drain_count", "special_drain_ns", "terminal_kind", "explicit_frame")}
        Require(value["logic_frame_id"] == Integer(frame, "observed_main_frame_id") and value["explicit_frame"] == 1,
                "Logic observation was joined to the wrong source identity")
        Require(value["logic_begin_ns"] <= value["frontend_begin_ns"] <= value["frontend_end_ns"] <= value["cpu_complete_ns"] and
                value["worker_begin_ns"] <= value["terminal_return_ns"] <= value["cpu_complete_ns"], "Invalid CPU phase order")
        Require(value["requested_capacity"] == value["effective_capacity"] == capacity and 0 < value["peak_cpu_occupied"] <= capacity and
                value["compatibility_reason"] == 0, "Unexpected capture downgrade or CPU occupancy/capacity violation")
        Require(value["terminal_kind"] == (2 if run["offscreen"] else 1) and value["slot_index"] < 3 and value["slot_epoch"] > 0 and
                value["final_fence"] > last_fence and value["slot_epoch"] > last_epochs.get(value["slot_index"], 0),
                "Invalid/duplicate ticket generation or terminal/fence order")
        last_epochs[value["slot_index"]], last_fence = value["slot_epoch"], value["final_fence"]
        latency = (value["terminal_return_ns"] - value["logic_begin_ns"]) / 1e6
        Require(math.isclose(Number(row, "logic_to_terminal_return_ms"), latency, rel_tol=1e-8, abs_tol=1e-7), "Latency proxy arithmetic mismatch")
        telemetry[source] = value
        draws = Integer(frame, "scene_draw_count")
        scene_draws.append(draws)
        if workload:
            visible = workload.get("expected_visible_primitive_count_total", workload["expected_visible_primitive_count"])
            if workload["kind"] == "submission":
                submission_oracles.append(ValidateSubmissionWorkload(frame, workload, visible, draws))
            for field, expected in (("scene_primitive_count", workload["primitive_count"]), ("visible_primitive_count", visible),
                                    ("view_count", workload["view_count"])):
                if field in frame:
                    Require(Integer(frame, field) == expected, "Exported runtime workload counter mismatch: " + field)
    complete = [telemetry[source]["cpu_complete_ns"] for source in ids]
    Require(all(right > left for left, right in zip(complete, complete[1:])), "CPU completion order is not strict")
    metrics = dict(cpu_completion_interval_ms=Summary((right - left) / 1e6 for left, right in zip(complete, complete[1:])),
                   main_tick_interval_ms=Summary(Number(row, "frame_interval_ms") for row in frames),
                   frontend_envelope_ms=Summary((row["frontend_end_ns"] - row["frontend_begin_ns"]) / 1e6 for row in telemetry.values()),
                   worker_envelope_ms=Summary((row["cpu_complete_ns"] - row["worker_begin_ns"]) / 1e6 for row in telemetry.values()),
                   logic_to_terminal_return_proxy_ms=Summary((row["terminal_return_ns"] - row["logic_begin_ns"]) / 1e6 for row in telemetry.values()),
                   scene_draw_count=Summary(scene_draws))
    for key in ("frame_credit_wait_ns", "slot_cpu_wait_ns", "slot_gpu_wait_ns", "group_credit_wait_ns"):
        metrics[key.replace("_ns", "_ms")] = Summary(row[key] / 1e6 for row in telemetry.values())
    for key, output, divisor in (("special_drain_ns", "special_drain_ms", 1e6), ("special_drain_count", "special_drain_count", 1)):
        values = [row[key] for row in telemetry.values()]
        deltas = [right - left for left, right in zip(values, values[1:])]
        Require(all(value >= 0 for value in deltas), "Cumulative special-drain total reversed")
        metrics[output] = Summary(value / divisor for value in deltas)
        metrics[output].update(first_sample=None,
            scope="Observed between adjacent CPU-published source samples; an operation need not belong to that frame; first interval excluded")
        cumulative = output.replace("special_drain_", "special_drain_cumulative_")
        metrics[cumulative] = dict(first=values[0] / divisor, last=values[-1] / divisor,
                                   measured_interval_delta=(values[-1] - values[0]) / divisor)
    for key in ("command_groups", "command_lists", "command_submits", "fence_signals", "record_batches", "pso_miss_count", "draw_count"):
        metrics[key] = Summary(Integer(row, key) for row in frames)
    for key in ("recording_sum_ms", "submission_sum_ms", "batch_sum_ms", "batch_max_ms", "record_wait_ms"):
        metrics[key] = Summary(Number(row, key) for row in frames)
    for key in ("working_set_bytes", "private_commit_bytes", "peak_working_set_bytes"):
        values = [Number(row, key, True) for row in frames]
        metrics[key] = Summary(value for value in values if value is not None)
        metrics[key]["unavailable_samples"] = sum(value is None for value in values)
    throughput = (len(complete) - 1) * 1e9 / (complete[-1] - complete[0]) if len(complete) > 1 else None
    gpu_rows = Rows(directory / "profile.submission-gpu.csv")
    Require([Integer(row, "source_frame_id") for row in gpu_rows] == ids, "GPU sidecar/source order mismatch")
    gpu_intervals, external_waits = [], 0
    for source, row in zip(ids, gpu_rows):
        if not run["gpu_timing"]:
            Require(row["availability"] == "not_requested" and Integer(row, "valid") == 0, "Unexpected GPU data in a no-query run")
            continue
        cpu = telemetry[source]
        Require(row["availability"] == "available" and Integer(row, "valid") == 1 and Integer(row, "reason") == 0,
                "Missing/invalid requested GPU sample")
        Require(Integer(row, "slot_index") == cpu["slot_index"] and Integer(row, "slot_epoch", True) == cpu["slot_epoch"] and
                Integer(row, "final_fence", True) == cpu["final_fence"] and Integer(row, "completed_fence", True) >= cpu["final_fence"],
                "GPU sample does not prove the exact source ticket's terminal fence")
        Require(Integer(row, "query_pair") == cpu["slot_index"] * 2, "Query pair is not keyed by the actual GPU slot")
        begin, end, frequency = Integer(row, "begin_tick", True), Integer(row, "end_tick", True), Integer(row, "frequency", True)
        Require(end >= begin, "Reversed GPU ticks")
        elapsed = (end - begin) * 1000 / frequency
        Require(math.isclose(Number(row, "gpu_direct_interval_ms"), elapsed, rel_tol=1e-8, abs_tol=1e-7), "GPU interval arithmetic mismatch")
        gpu_intervals.append(elapsed)
        external_waits += Integer(row, "external_wait_count")
    Require(status.get("gpu_samples") == (samples if run["gpu_timing"] else 0), "GPU count/status mismatch")
    trace = AnalyzeTrace(directory / "profile.submission-trace.csv", telemetry, run["trace"])
    if run["trace"]:
        trace_rows = Rows(directory / "profile.submission-trace.csv")
        # Native status counts all collected events; WriteTrace/IncludeTrace exports only measured-source/target events and intersecting drains.
        collected = status.get("trace_events")
        Require(type(collected) is int and collected >= len(trace_rows), "Collected trace count is smaller than the filtered export")
        chrome = ReadJson(directory / "profile.submission-trace.json")
        Require(chrome.get("clock_domain") == "steady_clock_ns" and chrome.get("displayTimeUnit") == "ms", "Trace clock metadata mismatch")
        origin = int(chrome["origin_ns"])
        exported = chrome["traceEvents"]
        Require(len(exported) == len(trace_rows) and origin == min(Integer(row, "begin_ns", True) for row in trace_rows),
                "CSV/Chrome filtered trace count or origin mismatch")
        for row, event in zip(trace_rows, exported):
            Require(event.get("ph") == "X" and event.get("pid") == run["pid"] and
                    event.get("tid") == Integer(row, "os_thread_id", True) and event.get("name") == row["phase"],
                    "CSV/Chrome trace identity mismatch")
            args = event.get("args", {})
            Require(all(args.get(key) == row[key] for key in ("source_frame_id", "target_frame_id", "fence")) and
                    args.get("reason") == Integer(row, "reason"), "CSV/Chrome trace ticket mismatch")
            Require(math.isclose(event["ts"], (Integer(row, "begin_ns", True) - origin) / 1000, rel_tol=1e-12, abs_tol=1e-4) and
                    math.isclose(event["dur"], (Integer(row, "end_ns", True) - Integer(row, "begin_ns", True)) / 1000,
                                 rel_tol=1e-12, abs_tol=1e-4), "CSV/Chrome trace timing mismatch")
        trace["collected_events"] = collected
        trace["exported_events"] = len(trace_rows)
        trace["export_filter_scope"] = "Native IncludeTrace measured source/target or intersecting SpecialDrain; event_overflow must remain zero"
        Require(capacity != 1 or trace["positive_pairs"] == 0, "Capacity1 showed forbidden nonterminal cross-frame work overlap")
    return dict(status="PASS", capacity=capacity, samples=samples, configuration=run["configuration"], metrics=metrics,
                cpu_completed_frames_per_second=throughput, trace=trace,
                gpu=dict(availability="available" if run["gpu_timing"] else "not_requested", direct_interval_ms=Summary(gpu_intervals),
                         external_wait_count=external_waits, headroom_eligible=bool(run["gpu_timing"] and external_waits == 0),
                         scope="DIRECT interval upper bound including queue holes; not GPU busy/CPU-clock aligned; external waits disqualify headroom"),
                memory=AnalyzeMemory(directory / "profile.submission-memory.csv"), tail_collection=dict(
                    cpu_drain_ns=status.get("cpu_tail_drain_ns"), gpu_collect_ns=status.get("gpu_tail_collect_ns")),
                workload_oracle=dict(manifest_verified=bool(workload), scene_entity_count=run["expected_entities"],
                    runtime_primitive_view_counters="required_and_strict_for_logical_schema; checked_if_exported_for_legacy",
                    submission_accounting=dict(schemas=sorted({item["schema"] for item in submission_oracles}),
                        validated_frames=len(submission_oracles),
                        logical_primitive_coverage=Summary(item["logical_primitive_coverage"] for item in submission_oracles
                                                           if item["logical_primitive_coverage"] is not None),
                        completed_counters={name: Summary(item[name] for item in submission_oracles if name in item)
                                            for name in kSubmissionBatchFields + ("view_count", "visible_primitive_count")}),
                    image_acceptance="separate_unmeasured_gate"),
                process_monitor=dict(polls=len(polls), poll_cost_ns=Summary(row["poll_cost_ns"] for row in polls),
                                     scope=run["process_monitor_scope"], idle_node_count=len(idle_proof["nodes"]),
                                     idle_node_proof_cost_ns=idle_proof["cost_ns"]),
                performance_eligible=run["configuration"] == "Release" and not run["trace"] and samples >= 1000,
                scope="Driver input/identity/query validation, not M5 visual/latency/scene acceptance or a speedup claim")


def ProcessInventory():
    from ctypes import wintypes
    class Entry(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("usage", wintypes.DWORD), ("pid", wintypes.DWORD), ("heap", ctypes.c_size_t),
                    ("module", wintypes.DWORD), ("threads", wintypes.DWORD), ("parent", wintypes.DWORD),
                    ("priority", wintypes.LONG), ("flags", wintypes.DWORD), ("name", wintypes.WCHAR * 260)]
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateToolhelp32Snapshot.argtypes = [wintypes.DWORD, wintypes.DWORD]
    kernel.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    kernel.Process32FirstW.argtypes = kernel.Process32NextW.argtypes = [wintypes.HANDLE, ctypes.POINTER(Entry)]
    kernel.Process32FirstW.restype = kernel.Process32NextW.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    snapshot = kernel.CreateToolhelp32Snapshot(2, 0)
    if snapshot == ctypes.c_void_p(-1).value:
        raise OSError(ctypes.get_last_error(), "Process snapshot failed")
    result, entry = [], Entry()
    entry.size = ctypes.sizeof(entry)
    try:
        valid = kernel.Process32FirstW(snapshot, ctypes.byref(entry))
        if not valid:
            raise OSError(ctypes.get_last_error(), "Process enumeration could not start")
        while valid:
            if kProcessPattern.fullmatch(entry.name):
                result.append(dict(pid=int(entry.pid), name=entry.name))
            valid = kernel.Process32NextW(snapshot, ctypes.byref(entry))
        if ctypes.get_last_error() != 18:  # ERROR_NO_MORE_FILES
            raise OSError(ctypes.get_last_error(), "Process enumeration ended unexpectedly")
    finally:
        kernel.CloseHandle(snapshot)
    return result


def ProcessCpuIdentity(pid):
    from ctypes import wintypes
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
    kernel.GetProcessTimes.restype = wintypes.BOOL
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x1000, False, pid)  # Query only; never suspend/terminate another process.
    if not handle:
        raise OSError(ctypes.get_last_error(), "Cannot query process identity: " + str(pid))
    try:
        values = [wintypes.FILETIME() for _ in range(4)]
        if not kernel.GetProcessTimes(handle, *(ctypes.byref(value) for value in values)):
            raise OSError(ctypes.get_last_error(), "GetProcessTimes failed: " + str(pid))
        ticks = [(value.dwHighDateTime << 32) | value.dwLowDateTime for value in values]
        return dict(pid=pid, creation_ticks=ticks[0], kernel_ticks=ticks[2], user_ticks=ticks[3], cpu_ticks=ticks[2] + ticks[3])
    finally:
        kernel.CloseHandle(handle)


def ProveIdleNodes(path):
    # One CIM discovery for the cohort. Later runs may only reuse these exact identities and unchanged CPU totals.
    started = time.perf_counter_ns()
    proof = dict(status="IN_PROGRESS", started_unix=time.time(), expected_image=kNodeReuseImage, nodes=[], minimum_idle_seconds=2,
                 cpu_clock="GetProcessTimes 100ns kernel+user ticks", discovery="one Get-CimInstance Win32_Process query")
    try:
        processes = ProcessInventory()
        blocked = [item for item in processes if item["name"].lower() != "msbuild.exe"]
        Require(not blocked, "Compiler/Editor/native competition before freeze: " + str(blocked))
        pids = sorted(item["pid"] for item in processes)
        if pids:
            before = {pid: ProcessCpuIdentity(pid) for pid in pids}
            proof["baseline_samples"] = list(before.values())
            sampled = time.perf_counter_ns()
            pwsh = shutil.which("pwsh")
            Require(pwsh is not None, "PowerShell 7 required to verify idle MSBuild nodes")
            filters = " OR ".join("ProcessId=" + str(pid) for pid in pids)
            command = ("$ErrorActionPreference='Stop'; @(Get-CimInstance Win32_Process -Filter '" + filters +
                       "' | Select-Object ProcessId,ExecutablePath,CommandLine) | ConvertTo-Json -Depth 3 -Compress")
            query = subprocess.run([pwsh, "-NoProfile", "-Command", command], capture_output=True, timeout=30,
                                   creationflags=subprocess.CREATE_NO_WINDOW)
            proof["cim_returncode"] = query.returncode
            proof["cim_stderr"] = query.stderr.decode("utf-8-sig", errors="replace")
            Require(query.returncode == 0, "CIM process identity query failed")
            rows = json.loads(query.stdout.decode("utf-8-sig"))
            rows = rows if isinstance(rows, list) else [rows]
            proof["cim_rows"] = rows
            Require(len(rows) == len(pids) and sorted(int(row["ProcessId"]) for row in rows) == pids,
                    "CIM did not return the exact discovered PID set")
            by_pid = {int(row["ProcessId"]): row for row in rows}
            for pid in pids:
                row = by_pid[pid]
                image = row.get("ExecutablePath")
                Require(isinstance(image, str) and os.path.normcase(os.path.normpath(image)) ==
                        os.path.normcase(os.path.normpath(kNodeReuseImage)), "Unapproved MSBuild executable: " + str(row))
                command_line = row.get("CommandLine")
                Require(isinstance(command_line, str), "CIM command line unavailable: " + str(pid))
                flags = re.findall(r"(?i)(?:^|\s)/(nodemode|nodeReuse):([^\s\"]+)(?=\s|$)", command_line)
                flags = [(name.lower(), value.lower()) for name, value in flags]
                Require(flags.count(("nodemode", "1")) == flags.count(("nodereuse", "true")) == 1 and len(flags) == 2,
                        "MSBuild is not an unambiguous nodeReuse service: " + command_line)
                proof["nodes"].append(dict(pid=pid, executable=image, command_line=command_line, baseline=before[pid]))
            time.sleep(2)  # One bounded proof interval for all candidates, outside measured native execution.
            for node in proof["nodes"]:
                after = ProcessCpuIdentity(node["pid"])
                node.update(after=after, cpu_delta_ticks=after["cpu_ticks"] - node["baseline"]["cpu_ticks"])
                Require(after["creation_ticks"] == node["baseline"]["creation_ticks"] and node["cpu_delta_ticks"] == 0,
                        "MSBuild identity changed or consumed CPU during idle proof: " + str(node))
            proof["observed_interval_ns"] = time.perf_counter_ns() - sampled
            Require(proof["observed_interval_ns"] >= 2_000_000_000, "Idle proof interval too short")
        proof["status"] = "PASS"
        return proof
    except Exception as error:
        proof.update(status="FAIL", reason=str(error))
        raise
    finally:
        proof.update(ended_unix=time.time(), cost_ns=time.perf_counter_ns() - started)
        WriteJson(path, proof)


def CheckProcesses(proof, owned_pid=None):
    processes = [item for item in ProcessInventory() if item["pid"] != owned_pid]
    permitted = {node["pid"]: node for node in proof["nodes"]}
    others, observations = [], []
    present = {item["pid"]: item for item in processes}
    for pid, node in permitted.items():
        observation = dict(pid=pid, valid=False)
        try:
            Require(pid in present and present[pid]["name"].lower() == "msbuild.exe", "Proved node missing from Toolhelp inventory")
            observation.update(ProcessCpuIdentity(pid))
            Require(observation["creation_ticks"] == node["baseline"]["creation_ticks"], "Proved PID creation identity changed")
            Require(observation["cpu_ticks"] == node["baseline"]["cpu_ticks"], "Proved idle MSBuild consumed CPU")
            observation["valid"] = True
        except Exception as error:
            observation["reason"] = str(error)
            others.append(dict(pid=pid, name="idle_node_identity_or_cpu_changed", reason=str(error)))
        observations.append(observation)
    others += [item for item in processes if item["pid"] not in permitted]
    return dict(competitors=others, idle_nodes=observations)


def ValidateIdleNodeEvidence(proof, observations):
    Require(proof.get("status") == "PASS", "Idle-node proof missing/rejected")
    nodes = proof["nodes"]
    if nodes:
        Require(proof.get("observed_interval_ns", 0) >= 2_000_000_000, "Idle-node interval was not proved")
    Require(len({node["pid"] for node in nodes}) == len(nodes), "Duplicate proved idle PID")
    expected = {node["pid"]: node for node in nodes}
    Require(len(observations) == len(expected) and {row["pid"] for row in observations} == set(expected), "Missing idle-node monitor observation")
    for row in observations:
        node = expected[row["pid"]]
        Require(node["baseline"]["creation_ticks"] == node["after"]["creation_ticks"] and
                node["baseline"]["cpu_ticks"] == node["after"]["cpu_ticks"] and node["cpu_delta_ticks"] == 0, "Idle-node proof changed")
        Require(row.get("valid") is True and row["creation_ticks"] == node["baseline"]["creation_ticks"] and
                row["cpu_ticks"] == node["baseline"]["cpu_ticks"], "Idle-node identity/CPU monitor rejected")


def Git(*arguments):
    return subprocess.check_output(["git", "-c", "safe.directory=" + str(kRepo), *arguments], cwd=kRepo)


def NativeEnvironmentHash():
    # Hash environment inputs without serializing credentials or arbitrary user environment values.
    values = {name: value for name, value in os.environ.items() if name.startswith("AILU_") or name.upper() == "PATH"}
    for name in ("AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL", "AILU_D3D12_GBV", "AILU_D3D12_VALIDATION_REPORT"):
        values.pop(name, None)
    return hashlib.sha256(json.dumps(values, sort_keys=True).encode()).hexdigest()


def SourceFiles():
    paths = set(Git("ls-files", "-z").decode("utf-8").split("\0"))
    paths.update(Git("ls-files", "--others", "--exclude-standard", "-z").decode("utf-8").split("\0"))
    return sorted(name for name in paths if name and not name.startswith("Engine/Ext/") and (kRepo / name).is_file() and
                  (kRepo / name).suffix.lower() in kSourceSuffixes)


def Freeze(output, options):
    case = dict(host="Editor", configuration=options.configuration)
    original = Build(options, case)
    checked = BuildInfo(Path(options.build_directory), Path(options.executable), case)
    Require(original["engine_sha256"] == checked["engine_sha256"], "Canonical/runtime Engine hashes disagree")
    frozen = output / "frozen"
    binary = frozen / "bin"
    binary.mkdir(parents=True)
    source_binary = Path(options.executable).resolve()
    paths = [source_binary, Path(original["engine"]), *source_binary.parent.glob("*.dll"), *source_binary.parent.glob("*.pdb")]
    paths += [kRepo / "Engine/Ext/Packages/dxc/bin/x64" / name for name in ("dxcompiler.dll", "dxil.dll")]
    paths.append(kRepo / "Engine/Ext/Packages/fbxsdk/lib/vs2019/x64" / options.configuration.lower() / "libfbxsdk.dll")
    engine_pdb = Path(original["engine"]).with_suffix(".pdb")
    if engine_pdb.is_file():
        paths.append(engine_pdb)
    binaries = {}
    for path in paths:
        digest = Hash(path)
        Require(path.name not in binaries or binaries[path.name] == digest, "Conflicting frozen dependency: " + path.name)
        shutil.copy2(path, binary / path.name)
        binaries[path.name] = digest
    sdk_runtime_output = ArchiveStreamlineLog(source_binary.parent, frozen / "sdk-runtime-output/source")
    sdk_directories = {}
    for name in ("Streamline", "FSR"):
        sdk_source = source_binary.parent / name
        present = sdk_source.is_dir()
        if present:
            (binary / name).mkdir(parents=True, exist_ok=True)
        files = sorted(path for path in sdk_source.rglob("*") if path.is_file() and
                       path.relative_to(source_binary.parent).as_posix() != kStreamlineLog) if present else []
        sdk_directories[name] = dict(source=str(sdk_source), status="provided" if present else "not_provided_by_build", file_count=len(files))
        for path in files:
            relative = path.relative_to(source_binary.parent)
            key = relative.as_posix()
            digest = Hash(path)
            Require(key not in binaries or binaries[key] == digest, "Conflicting frozen SDK dependency: " + key)
            destination = binary / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(path, destination)
            binaries[key] = digest
    hashes = {}
    for name in SourceFiles():
        path = kRepo / name
        hashes[name] = Hash(path)
        destination = frozen / "source" / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, destination)
    (frozen / "source.patch").write_bytes(Git("diff", "--binary", "--ignore-submodules=all"))
    plugins = []
    for path in sorted((kRepo / "Plugins").glob("*/plugin.json")):
        manifest = ReadJson(path)
        if not manifest.get("autoload", False):
            continue
        relative = Path(manifest["library"].replace("{config}", options.configuration.lower()))
        Require(not relative.is_absolute() and ".." not in relative.parts, "Unsafe plugin relative library")
        library = path.parent / relative
        destination = frozen / "autoload-plugins" / path.parent.name
        (destination / relative).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(path, destination / "plugin.json")
        shutil.copy2(library, destination / relative)
        plugins.append(dict(id=manifest["id"], manifest=str(path), manifest_sha256=Hash(path), library=str(library),
                            sha256=Hash(library), archive=str(destination / relative)))
    build = dict(original, executable=str(binary / source_binary.name), engine=str(binary / Path(original["engine"]).name))
    return dict(commit=Git("rev-parse", "HEAD").decode().strip(), build=build, original_build=original,
                binaries=binaries, sdk_directories=sdk_directories, sdk_runtime_output=sdk_runtime_output, source_hashes=hashes, plugins=plugins,
                native_environment_sha256=NativeEnvironmentHash(),
                environment=Environment(shutil.which("pwsh")), source_scope="Tracked/untracked source/config/shader inputs; vendor DLLs frozen separately")


def CheckFrozen(freeze):
    binary = Path(freeze["build"]["executable"]).parent
    Require(NativeEnvironmentHash() == freeze["native_environment_sha256"], "Runtime environment inputs changed")
    Require(SourceFiles() == sorted(freeze["source_hashes"]), "Source file set changed")
    Require(all((binary / name).is_file() and Hash(binary / name) == digest for name, digest in freeze["binaries"].items()), "Frozen binary changed")
    expected_sdk = {name: digest for name, digest in freeze["binaries"].items() if Path(name).parts[0] in freeze["sdk_directories"]}
    Require(ImmutableSdkHashes(binary) == expected_sdk, "Frozen immutable SDK file set or bytes changed")
    Require(all((kRepo / name).is_file() and Hash(kRepo / name) == digest for name, digest in freeze["source_hashes"].items()),
            "Source/protected input changed")
    for plugin in freeze["plugins"]:
        Require(Hash(plugin["manifest"]) == plugin["manifest_sha256"] and Hash(plugin["library"]) == plugin["sha256"], "Autoload plugin changed")


def WindowObservation(pid):
    from ctypes import wintypes
    user = ctypes.WinDLL("user32", use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.IsWindowVisible.argtypes = [wintypes.HWND]
    user.IsIconic.argtypes = [wintypes.HWND]
    user.GetForegroundWindow.restype = wintypes.HWND
    user.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    windows = []
    @callback_type
    def observe(window, unused):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if owner.value == pid:
            name = ctypes.create_unicode_buffer(256)
            user.GetClassNameW(window, name, len(name))
            if name.value == "AiluEngineClass":
                windows.append(dict(hwnd=int(window), visible=bool(user.IsWindowVisible(window)), iconic=bool(user.IsIconic(window))))
        return True
    user.EnumWindows(observe, 0)
    owner = wintypes.DWORD()
    foreground = user.GetForegroundWindow()
    if foreground:
        user.GetWindowThreadProcessId(foreground, ctypes.byref(owner))
    return dict(windows=windows, foreground_pid=int(owner.value), target_foreground=int(owner.value) == pid)


def Execute(directory, command, options, freeze, run):
    runtime = directory / "runtime"
    protected = {name: Hash(kRepo / name) if (kRepo / name).is_file() else None for name in kProtected}
    CheckFrozen(freeze)
    run["sdk_runtime_output"] = dict(relative_path=kStreamlineLog,
        before=ArchiveStreamlineLog(runtime, directory / "sdk-runtime-output/before"), after=None,
        scope="Exact Streamline/sl.log is a known SDK runtime output; every other SDK file stays immutable")
    Require(run["sdk_runtime_output"]["before"]["sha256"] is None, "Fresh runtime contains a prior Streamline log")
    idle = CheckCpuIdle()
    WriteJson(directory / "cpu-idle-preflight.json", idle)
    Require(CpuIdleAccepted(idle), "CPU idle gate did not pass")
    idle_proof = freeze["idle_node_proof"]
    WriteJson(directory / "idle-node-proof.json", idle_proof)
    started = time.perf_counter_ns()
    preflight = CheckProcesses(idle_proof)
    preflight["poll_cost_ns"] = time.perf_counter_ns() - started
    WriteJson(directory / "process-preflight.json", preflight)
    Require(not preflight["competitors"], "Compiler/Editor/native competition before launch: " + str(preflight["competitors"]))
    env = os.environ.copy()
    env.pop("AILU_RENDER_SUBMISSION_DEFER_UNTIL_SEAL", None)
    env.pop("AILU_D3D12_GBV", None)
    env.pop("AILU_D3D12_VALIDATION_REPORT", None)
    if options.configuration == "Debug":
        env["AILU_D3D12_VALIDATION_REPORT"] = str(directory / "d3d-validation.json")
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 5 if options.window_mode == "foreground" and not options.offscreen else 0
    run.update(command=command, cwd=str(runtime), exit_code=None, timed_out=False, pollution=[],
               runtime_environment=dict(defer_until_seal="explicitly_removed", gbv="removed", inputs_sha256=NativeEnvironmentHash(),
                   path_sha256=hashlib.sha256(env.get("PATH", "").encode()).hexdigest(),
                   AILU_BLENDER_LIVE_LINK_PORT=env.get("AILU_BLENDER_LIVE_LINK_PORT")), poll_interval_seconds=1)
    if options.window_mode == "foreground" and not options.offscreen:
        from ctypes import wintypes
        user = ctypes.WinDLL("user32", use_last_error=True)
        user.GetForegroundWindow.restype = wintypes.HWND
        user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        previous = int(user.GetForegroundWindow() or 0)
        owner = wintypes.DWORD()
        if previous:
            user.GetWindowThreadProcessId(previous, ctypes.byref(owner))
        run.update(previous_foreground_hwnd=previous, previous_foreground_pid=int(owner.value))
    WriteJson(directory / "run.json", run)
    with (directory / "stdout.log").open("wb") as stdout, (directory / "stderr.log").open("wb") as stderr:
        process = subprocess.Popen(command, cwd=runtime, env=env, startupinfo=startup, stdout=stdout, stderr=stderr)
        run.update(pid=process.pid, started_unix=time.time())
        WriteJson(directory / "run.json", run)
        try:
            with (directory / "process-polls.jsonl").open("w", encoding="utf-8") as polls:
                while process.poll() is None:
                    started = time.perf_counter_ns()
                    observation = CheckProcesses(idle_proof, process.pid)
                    others = observation["competitors"]
                    window = WindowObservation(process.pid)
                    if options.offscreen and window["windows"]:
                        others.append(dict(pid=process.pid, name="unexpected_window_in_offscreen_run"))
                    if not options.offscreen and options.window_mode == "hidden-compat" and any(item["visible"] for item in window["windows"]):
                        others.append(dict(pid=process.pid, name="hidden_compat_window_became_visible"))
                    if options.window_mode == "foreground" and not options.offscreen:
                        window = UpdateForeground(process.pid, window, run)
                        run["foreground_observed"] = run.get("foreground_observed", False) or window["target_foreground"]
                        if run["foreground_observed"] and any(item["iconic"] for item in window["windows"]):
                            others.append(dict(pid=process.pid, name="target_minimized_after_activation"))
                        if run["foreground_observed"] and not window["target_foreground"] and window["windows"]:
                            others.append(dict(pid=process.pid, name="target_lost_foreground_after_activation"))
                    row = dict(unix=time.time(), competitors=others, idle_nodes=observation["idle_nodes"], window=window)
                    row["poll_cost_ns"] = time.perf_counter_ns() - started
                    polls.write(json.dumps(row) + "\n")
                    polls.flush()
                    if others:
                        run["pollution"].append(row)
                        raise ValueError("Process/window monitor rejected this run: " + str(others))
                    if time.time() - run["started_unix"] > options.timeout_seconds:
                        run["timed_out"] = True
                        process.terminate()  # Only this runner's owned process; no other process/window is modified.
                        break
                    time.sleep(1)
                # Check cumulative CPU again after the child exits, including its last sub-second interval.
                started = time.perf_counter_ns()
                observation = CheckProcesses(idle_proof, process.pid)
                row = dict(unix=time.time(), phase="postflight", window={}, **observation)
                row["poll_cost_ns"] = time.perf_counter_ns() - started
                polls.write(json.dumps(row) + "\n")
                polls.flush()
                if observation["competitors"]:
                    run["pollution"].append(row)
                    raise ValueError("Postflight process monitor rejected this run: " + str(observation["competitors"]))
            run["exit_code"] = process.wait(timeout=15)
        finally:
            if options.window_mode == "foreground" and not options.offscreen:
                try:
                    RestoreForeground(process.pid, run)
                except Exception as error:
                    run["foreground_restore_error"] = str(error)
            if process.poll() is None:
                process.kill()
                process.wait(timeout=15)
            run["ended_unix"] = time.time()
            run["exit_code"] = process.returncode
            run["workspace_integrity"] = {name: (Hash(kRepo / name) if (kRepo / name).is_file() else None) == digest
                                           for name, digest in protected.items()}
            try:
                CheckFrozen(freeze)
                run["source_unchanged"] = all(run["workspace_integrity"].values())
                run["binaries_unchanged"] = all(Hash(runtime / ("Editor.exe" if name == Path(freeze["build"]["executable"]).name else name)) == digest
                    for name, digest in freeze["binaries"].items()
                    if Path(name).suffix.lower() != ".pdb" or Path(name).parts[0] in freeze["sdk_directories"])
                expected_sdk = {name: digest for name, digest in freeze["binaries"].items() if Path(name).parts[0] in freeze["sdk_directories"]}
                Require(ImmutableSdkHashes(runtime) == expected_sdk, "Runtime immutable SDK file set or bytes changed")
            except Exception as error:
                run["source_unchanged"] = run["binaries_unchanged"] = False
                run["identity_error"] = str(error)
            run["sdk_runtime_output"]["after"] = ArchiveStreamlineLog(runtime, directory / "sdk-runtime-output/after")
            WriteJson(directory / "sdk-runtime-output.json", run["sdk_runtime_output"])
            run["artifact_hashes"] = EvidenceHashes(directory)
            WriteJson(directory / "run.json", run)
    Require(options.offscreen or options.window_mode != "foreground" or run.get("foreground_observed"), "Requested foreground was never observed")
    Require(not run["pollution"], "Compiler/Editor/native/window competition contaminated this run; it is rejected")
    Require(run["exit_code"] == 0 and not run["timed_out"], "Native exit/timeout: " + str(run["exit_code"]))
    Require(run["source_unchanged"] and run["binaries_unchanged"], "Source, frozen binary or protected workspace changed")
    if options.configuration == "Debug":
        report = ReadJson(directory / "d3d-validation.json")
        Require(report.get("completed") is True and report.get("errors") == 0, "Native debug validation was incomplete or reported errors")
    log_path = runtime / "FileAppender_log.txt"
    Require(log_path.is_file(), "Native logger evidence is missing")
    log = log_path.read_text(encoding="utf-8-sig", errors="replace")
    Require(not re.search(r"\[(?:ERROR|FATAL)\]|ASSERT FAILED", log), "Native error/assert marker in logger evidence")
    for plugin in freeze["plugins"]:
        Require("[Plugin] Loaded " + plugin["id"] in log, "Frozen autoload plugin did not actually load: " + plugin["id"])


def CreateRuntimeInputLinker(directory, options, freeze):
    output = Path(options.output_root).absolute()
    directory = Path(directory).absolute()
    binary = output / "frozen/bin"
    runtime = directory / "runtime"
    Require(output.is_relative_to(kArtifactRoot.absolute()) and output != kArtifactRoot.absolute() and output.drive.lower() == "f:",
            "Linked inputs require a task output on F:")
    Require(directory.is_relative_to(output) and directory != output and not directory.is_relative_to(output / "frozen"),
            "Linked runtime must belong to the current cohort run")
    Require(Path(freeze["build"]["executable"]).absolute().parent == binary and Path(freeze["build"]["engine"]).absolute().parent == binary,
            "Link only this cohort's private frozen/bin archive")

    def CheckNoReparse(path):
        for current in (path, *path.parents):
            Require(not (os.lstat(current).st_file_attributes & 0x400), "Reparse path is forbidden for runtime hardlinks: " + str(current))

    CheckNoReparse(binary)
    sources, destinations = {}, {}
    expected = freeze["binaries"]
    host_name = Path(freeze["build"]["executable"]).name
    for name, digest in expected.items():
        relative = Path(name)
        Require(not relative.is_absolute() and ".." not in relative.parts and ":" not in name and relative.as_posix() == name and
                re.fullmatch(r"[a-fA-F0-9]{64}", digest) is not None, "Invalid frozen runtime input: " + name)
        Require(name.casefold() != kStreamlineLog.casefold() and
                ((len(relative.parts) == 1 and relative.suffix.lower() in (".exe", ".dll", ".pdb")) or
                 (len(relative.parts) > 1 and relative.parts[0] in freeze["sdk_directories"])),
                "Mutable/unknown runtime input cannot be linked: " + name)
        source = binary / relative
        target = runtime / ("Editor.exe" if name == host_name else relative)
        Require(target not in destinations, "Colliding linked runtime input: " + name)
        sources[source] = name
        destinations[target] = name
    for name in ("dxcompiler.dll", "dxil.dll"):
        Require(name in expected, "Frozen DXC input is missing: " + name)
        sources[(kRepo / "Engine/Ext/Packages/dxc/bin/x64" / name).absolute()] = name
    Require("libfbxsdk.dll" in expected, "Frozen FBX input is missing")
    sources[(kRepo / ("Engine/Ext/Packages/fbxsdk/lib/vs2019/x64/" + options.configuration.lower() + "/libfbxsdk.dll")).absolute()] = "libfbxsdk.dll"
    receipts = []

    def Link(source, destination):
        requested, destination = Path(source).absolute(), Path(destination).absolute()
        Require(requested in sources and destination in destinations and sources[requested] == destinations[destination],
                "Unknown source/destination for linked runtime input: " + str(requested) + " -> " + str(destination))
        name = sources[requested]
        private_source = binary / name
        Require(private_source.is_relative_to(binary) and destination.is_relative_to(runtime), "Runtime link escaped its private roots")
        CheckNoReparse(private_source)
        CheckNoReparse(destination.parent)
        Require(private_source.is_file() and destination.parent.is_dir(), "Missing private link source or runtime parent")
        digest = expected[name]
        Require(Hash(private_source) == digest and (requested == private_source or Hash(requested) == digest),
                "Frozen/requested runtime input changed: " + name)
        before = private_source.stat()
        Require(before.st_dev == destination.parent.stat().st_dev, "Runtime hardlink crosses volumes")
        already_linked = os.path.lexists(destination)
        if already_linked:
            CheckNoReparse(destination)
            Require(destination.is_file() and os.path.samefile(private_source, destination) and Hash(destination) == digest,
                    "Refuse to replace an existing runtime destination: " + str(destination))
        else:
            os.link(private_source, destination, follow_symlinks=False)
        after, linked = private_source.stat(), destination.stat()
        Require((after.st_dev, after.st_ino) == (linked.st_dev, linked.st_ino) == (before.st_dev, before.st_ino) and
                os.path.samefile(private_source, destination) and Hash(destination) == digest and Hash(private_source) == digest,
                "Runtime hardlink identity/content verification failed: " + name)
        receipts.append(dict(requested_source=str(requested), source=str(private_source), destination=str(destination), sha256=digest,
                             source_volume_id=after.st_dev, source_file_id=after.st_ino, destination_volume_id=linked.st_dev,
                             destination_file_id=linked.st_ino, link_count=linked.st_nlink, already_linked=already_linked))
        return str(destination)

    return Link, receipts

def StageRun(directory, options, case, fixture, freeze, capacity, pair):
    original_case = copy.deepcopy(case)
    local_case = copy.deepcopy(case)
    local_case.pop("render_cpu", None)  # Never activate E2E's serialized RenderCpu transform/query driver.
    local = SimpleNamespace(**vars(options))
    local.fixture_root = str(fixture)
    local.executable = freeze["build"]["executable"]
    runtime_copy, link_receipts = None, []
    if getattr(options, "link_runtime_inputs", False):
        runtime_copy, link_receipts = CreateRuntimeInputLinker(directory, options, freeze)
    command, entities = Stage(directory, local, local_case, freeze["build"], runtime_copy=runtime_copy)
    command[command.index("--e2e-capture")] = "--submission-profile-capture"
    command[-1] = str(directory / "profile.csv")
    command += ["--render-size", options.render_size, "--graphics", "offscreen" if options.offscreen else
                "hidden-compat" if options.window_mode == "hidden-compat" else "windowed"]
    if options.trace:
        command.append("--submission-trace")
    if options.gpu_timing:
        command.append("--submission-gpu-timing")
    runtime = directory / "runtime"
    config = ReadJson(runtime / "EngineConfig.json")
    config.update(isMultiThreadRender=True, _enable_inter_frame_streaming=capacity == 2, enable_graphics_job=options.graphics_jobs == "on",
                  _enable_vsync=options.vsync == "on", _enable_pix=False, _enable_rdc=False, _enable_async_pso_compilation=False,
                  _enable_d3d12_debug_layer=options.configuration == "Debug", CaptureRecipe=False, PrewarmRecipe=False)
    # Retain the legacy request identically for both capacities. Current EmitQueuedDraws batches independently of this field;
    # its completed logical/batch counters and actual view visibility, not physical draw count alone, validate workload coverage.
    if original_case.get("render_cpu", {}).get("kind") == "submission":
        config["EnableCpuStateBatchedSubmission"] = False
    WriteJson(runtime / "EngineConfig.json", config)
    camera = ReadJson(runtime / "EditorConfig.json")
    pose = original_case.get("render_cpu", {}).get("camera_pose", {"position": [0., 3., -10.]})
    Require(pose.get("forward", [0., 0., 1.]) == [0., 0., 1.], "First-version runner requires the existing fixed +Z camera fixture")
    position = pose.get("position", [pose.get(axis, value) for axis, value in zip("xyz", [0., 3., -10.])])
    camera.update(_position=list(position), _rotation=[0., 0., 0., 1.], _controller_rot=[0., 0.], _near=.1, _far=100., _fov=60.)
    WriteJson(runtime / "EditorConfig.json", camera)
    stage = ReadJson(directory / "stage.json")
    stage["sdk_directories"] = freeze["sdk_directories"]
    for name, sdk in freeze["sdk_directories"].items():
        if sdk["status"] == "provided":
            sdk_source = Path(freeze["build"]["executable"]).parent / name
            shutil.copytree(sdk_source, runtime / name, dirs_exist_ok=True,
                **({"copy_function": runtime_copy} if runtime_copy is not None else {}),
                ignore=lambda directory, entries: ["sl.log"] if name == "Streamline" and Path(directory) == sdk_source and "sl.log" in entries else [])
    for name, digest in freeze["binaries"].items():
        if Path(name).parts[0] in freeze["sdk_directories"]:
            stage["files"][str(Path("runtime") / name)] = Hash(runtime / name)
            Require(stage["files"][str(Path("runtime") / name)] == digest, "Staged SDK differs from frozen bytes: " + name)
    for name in ("EngineConfig.json", "EditorConfig.json"):
        shutil.copy2(runtime / name, directory / "inputs" / name)
        stage["files"][str(Path("runtime") / name)] = Hash(runtime / name)
        stage["inputs"][name] = Hash(runtime / name)
    for name, digest in freeze["binaries"].items():
        target = runtime / ("Editor.exe" if name == Path(freeze["build"]["executable"]).name else name)
        # Flat PDBs stay in the archive; complete SDK subdirectories (including their symbols) are staged.
        if target.suffix.lower() != ".pdb" or Path(name).parts[0] in freeze["sdk_directories"]:
            Require(target.is_file() and Hash(target) == digest, "Staged binary differs from the single frozen build: " + name)
    if runtime_copy is not None:
        stage["runtime_input_links"] = dict(mode="cohort_private_frozen_hardlinks", frozen_binary_directory=str(Path(freeze["build"]["executable"]).parent),
                                            receipts=link_receipts, scope="New runtime files only; configs/assets/cache/loggers remain private copies")
    WriteJson(directory / "stage.json", stage)
    expected_size = options.expected_render_size or (options.render_size if options.offscreen else "768x384")
    run = dict(schema_version=1, case_id=case["fixture_case"], pair=pair, capacity=capacity, samples=options.sample_frames,
               warmup=options.warmup_frames, configuration=options.configuration, trace=options.trace, gpu_timing=options.gpu_timing,
               offscreen=options.offscreen, jobs=options.graphics_jobs == "on", vsync=options.vsync == "on",
               window_mode="offscreen" if options.offscreen else options.window_mode, requested_render_size=options.render_size,
               expected_render_size=Size(expected_size), expected_entities=entities, engine_config=config, editor_config=camera,
               workload=options.current_workload, source_commit=freeze["commit"], engine_sha256=freeze["build"]["engine_sha256"],
               executable_sha256=freeze["build"]["executable_sha256"], plugins=freeze["plugins"],
               asset_fingerprint=RenderCpuAssetFingerprint(stage["files"]), stage_sha256=Hash(directory / "stage.json"),
               process_monitor_scope="Known processes plus CPU idle preflight; only exact proved nodeReuse identities with unchanged CPU ticks exempt")
    return command, run


def Size(value):
    Require(re.fullmatch(r"[1-9][0-9]*x[1-9][0-9]*", value) is not None, "Render size must be WIDTHxHEIGHT")
    size = [int(part) for part in value.split("x")]
    Require(max(size) <= 16384, "Render size exceeds the bounded runner limit")
    return size


def PairSummary(runs):
    pairs = {}
    for run in runs:
        pairs.setdefault((run["case"], run["pair"]), {})[run["capacity"]] = run
    results = []
    for (case, pair), capacities in pairs.items():
        if set(capacities) != {1, 2}:
            continue
        baseline, candidate = (capacities[index]["summary"] for index in (1, 2))
        first, second = baseline["cpu_completed_frames_per_second"], candidate["cpu_completed_frames_per_second"]
        results.append(dict(case=case, pair=pair, capacity1_fps=first, capacity2_fps=second,
                            completed_throughput_delta_percent=(second / first - 1) * 100 if first and second else None,
                            scope="Paired CPU-completion throughput; no physical input-to-photon or GPU-busy claim"))
    return dict(pairs=results, cases={case: dict(delta_percent=Summary(row["completed_throughput_delta_percent"] for row in results
                    if row["case"] == case and row["completed_throughput_delta_percent"] is not None),
                    cap1_fps=Summary(row["capacity1_fps"] for row in results if row["case"] == case and row["capacity1_fps"] is not None),
                    cap2_fps=Summary(row["capacity2_fps"] for row in results if row["case"] == case and row["capacity2_fps"] is not None))
                    for case in sorted({row["case"] for row in results})},
                scope="All independent pairs retained; variation reported, no single-best selection or automatic gain claim")


def SharedControls(run):
    config = dict(run["engine_config"])
    config.pop("_enable_inter_frame_streaming")
    return dict(configuration=run["configuration"], engine=run["engine_sha256"], executable=run["executable_sha256"],
                config=config, camera=run["editor_config"], assets=run["asset_fingerprint"], samples=run["samples"], warmup=run["warmup"],
                jobs=run["jobs"], vsync=run["vsync"], trace=run["trace"], gpu=run["gpu_timing"], offscreen=run["offscreen"],
                window_mode=run["window_mode"], expected_render_size=run["expected_render_size"], requested_render_size=run["requested_render_size"],
                plugins=[(item["id"], item["manifest_sha256"], item["sha256"]) for item in run["plugins"]])


def Run(options):
    Require(os.name == "nt", "Native runner requires Windows; --analyze remains offline")
    output = Path(options.output_root).resolve()
    Require(output.is_relative_to(kArtifactRoot.resolve()) and output != kArtifactRoot.resolve(), "Use a unique F:/AiluEngine/TestArtifacts task directory")
    output.mkdir(parents=True, exist_ok=False)
    identity = dict(status="IN_PROGRESS", schema_version=1, configuration=options.configuration, runs=[],
                    requested_schedule="single-capacity diagnostic" if options.capacity else "paired 1,2 / 2,1 / 1,2 alternating by repeat",
                    performance_eligible=False,
                    scope="Same frozen real Application; no image oracle in sample; no build or new scene generation")
    WriteJson(output / "cohort.json", identity)
    try:
        with GpuLock():
            idle_proof = ProveIdleNodes(output / "idle-node-proof.json")
            freeze = Freeze(output, options)
            freeze["idle_node_proof"] = idle_proof
            identity["freeze"] = freeze
            tracy_flag = freeze["build"]["flags"].get("AILU_ENABLE_TRACY")
            identity["tracy"] = dict(build_flag=tracy_flag, collection_requested=False, tools_required=False,
                scope="Driver launches/connects no Tracy tools; Debug may retain existing ON instrumentation and is diagnostic correctness only")
            Require(tracy_flag in ("ON", "OFF"), "Missing actual Tracy build flag")
            Require(options.configuration == "Debug" or tracy_flag == "OFF", "Release requires Tracy instrumentation OFF")
            identity["controls"] = dict(graphics_jobs=options.graphics_jobs, vsync=options.vsync, window_mode=options.window_mode,
                                         render_size=options.render_size, offscreen=options.offscreen, trace=options.trace, gpu_timing=options.gpu_timing)
            WriteJson(output / "cohort.json", identity)
            cases = ReadJson(kRepo / "Test/E2eBenchmarkCases.json")["cases"]
            for name in options.case:
                Require(name in cases, "Unknown existing case: " + name)
                case = dict(copy.deepcopy(cases[name]), configuration=options.configuration, fixture_case=name)
                Require(case["host"] == "Editor" and not case.get("dynamic"), "First-version runner supports existing static Editor workloads only")
                original = Path(options.fixtures_root).resolve() / name
                if not (original / "RhiValidation.ailuproject").is_file():
                    original = Path(options.fixtures_root).resolve()
                Require((original / "RhiValidation.ailuproject").is_file(), "Missing reusable fixture: " + str(original))
                workload = LoadRenderCpuFixture(original, case)
                if workload:
                    Require(workload["dirty_percent"] == 0 and workload["view_count"] == 1,
                            "Dynamic/multiview fixture requires its own nonserialized production oracle; not silently approximated here")
                fixture = output / "frozen" / "fixtures" / name
                fixture.mkdir(parents=True)
                for directory in ("Assets", "Library", "Engine"):
                    shutil.copytree(original / directory, fixture / directory)
                shutil.copy2(original / "RhiValidation.ailuproject", fixture / "RhiValidation.ailuproject")
                if (original / "scene-fixture.json").is_file():
                    shutil.copy2(original / "scene-fixture.json", fixture / "scene-fixture.json")
                if workload:
                    frozen_workload = LoadRenderCpuFixture(fixture, case)
                    Require(frozen_workload["manifest_sha256"] == workload["manifest_sha256"] and
                            frozen_workload["scene_sha256"] == workload["scene_sha256"], "Fixture changed during one-time freeze")
                frozen_files = {str(path.relative_to(fixture)): Hash(path) for path in fixture.rglob("*") if path.is_file()}
                WriteJson(fixture / "frozen-inputs.json", dict(source=str(original), files=frozen_files, workload=workload))
                if workload:
                    workload["scene_draw_count_range"] = case["render_cpu"].get("scene_draw_count_range")
                options.current_workload = workload
                shared = None
                for repeat in range(options.repeats):
                    schedule = [options.capacity] if options.capacity else ([1, 2] if repeat % 2 == 0 else [2, 1])
                    for order, capacity in enumerate(schedule):
                        CheckFrozen(freeze)
                        directory = output / name / f"pair-{repeat + 1:02d}-{order + 1}-cap{capacity}"
                        directory.mkdir(parents=True)
                        command, run = StageRun(directory, options, case, fixture, freeze, capacity, repeat + 1)
                        controls = SharedControls(run)
                        if shared is None:
                            shared = controls
                        Require(controls == shared, "Capacity is not the only varying paired control")
                        Require(all(Hash(fixture / path) == digest for path, digest in frozen_files.items()), "Frozen fixture mutated")
                        Execute(directory, command, options, freeze, run)
                        run["fixture_unchanged"] = all((fixture / path).is_file() and Hash(fixture / path) == digest
                                                       for path, digest in frozen_files.items())
                        WriteJson(directory / "run.json", run)
                        Require(run["fixture_unchanged"], "Frozen fixture changed during native execution")
                        summary = AnalyzeRun(directory)
                        WriteJson(directory / "summary.json", summary)
                        entry = dict(case=name, pair=repeat + 1, order=order + 1, capacity=capacity, directory=str(directory), summary=summary)
                        identity["runs"].append(entry)
                        WriteJson(output / "cohort.json", identity)
                        print(json.dumps(dict(case=name, pair=repeat + 1, capacity=capacity, status="PASS", directory=str(directory))), flush=True)
            identity["paired"] = PairSummary(identity["runs"])
            identity["status"] = "PASS"
            identity["measurement_tier"] = "matched_release" if options.configuration == "Release" and options.capacity is None and not options.trace and \
                options.sample_frames >= 1000 and options.warmup_frames >= 120 and options.repeats >= 3 else "diagnostic_only"
            identity["performance_eligible"] = identity["measurement_tier"] == "matched_release"
            identity["limits"] = ["No scene/image acceptance, no physical motion-to-photon or global GPU-busy claim",
                                  "Primitive/view counters not exported by the base collector remain unavailable; static manifest/entity/draw oracle only",
                                  "Known-process polling cannot exclude every unknown background load; poll cost recorded",
                                  "Memory is sparse logical/backing/residency observation, not summed and not a leak-free certification"]
            WriteJson(output / "cohort.json", identity)
    except Exception as error:
        identity.update(status="FAIL", reason=str(error))
        WriteJson(output / "cohort.json", identity)
        WriteJson(output / "validation.json", dict(status="FAIL", reason=str(error)))
        raise


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--analyze", help="Offline strict reanalysis of one existing run directory")
    parser.add_argument("--executable", help="Existing Debug Editor.exe or Release EditorTestHarness.exe")
    parser.add_argument("--build-directory")
    parser.add_argument("--fixtures-root", help="Existing frozen fixture root or parent of case-named fixture directories")
    parser.add_argument("--output-root")
    parser.add_argument("--configuration", choices=("Debug", "Release"), default="Release")
    parser.add_argument("--case", action="append", help="Existing E2eBenchmarkCases key; repeat to select more cases")
    parser.add_argument("--capacity", type=int, choices=(1, 2), help="Single-mode diagnostic instead of matched pairs")
    parser.add_argument("--graphics-jobs", choices=("on", "off"), default="on")
    parser.add_argument("--vsync", choices=("on", "off"), default="off")
    parser.add_argument("--window-mode", choices=("hidden-compat", "foreground"), default="hidden-compat")
    parser.add_argument("--render-size", default="704x384")
    parser.add_argument("--expected-render-size", help="Actual profiled first target; default requested size offscreen, dock-derived768x384 otherwise")
    parser.add_argument("--offscreen", action="store_true")
    parser.add_argument("--link-runtime-inputs", action="store_true", help="Link new runtime inputs to this cohort private frozen/bin; strict hashes retained")
    parser.add_argument("--trace", action="store_true", help="Bounded semantic work trace; treat as diagnostic overhead, not primary throughput")
    parser.add_argument("--gpu-timing", action="store_true")
    parser.add_argument("--warmup-frames", type=int, default=180)
    parser.add_argument("--sample-frames", type=int, default=1000)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--timeout-seconds", type=int, default=1200)
    options = parser.parse_args()
    try:
        if options.analyze:
            directory = Path(options.analyze).resolve()
            Require(directory.is_relative_to(kArtifactRoot.resolve()), "Analyze only task artifact directories")
            summary = AnalyzeRun(directory)
            WriteJson(directory / "reanalysis.json", summary)
            print(json.dumps(summary))
            return 0
        Require(all((options.executable, options.build_directory, options.fixtures_root, options.output_root)),
                "Native mode requires --executable --build-directory --fixtures-root --output-root")
        Require(0 <= options.warmup_frames <= 100000 and 2 <= options.sample_frames <= 10000 and 1 <= options.repeats <= 10 and
                1 <= options.timeout_seconds <= 7200, "Invalid bounded warmup/sample/repeat/timeout")
        Size(options.render_size)
        if options.expected_render_size:
            Size(options.expected_render_size)
        options.case = options.case or ["render.cpu.submission.4k.mixed"]
        Require(len(set(options.case)) == len(options.case), "Duplicate case selection")
        Run(options)
        return 0
    except Exception as error:
        print("Inter-frame submission rejected: " + str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(Main())
