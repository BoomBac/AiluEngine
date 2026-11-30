"""Memory diagnostics benchmark adapter reusing RunBenchmark infrastructure (T6.2-T6.4)."""

import argparse
import contextlib
import csv
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
from types import SimpleNamespace
import shutil
import statistics
import subprocess
import sys
import time
import uuid

kTestDir = Path(__file__).resolve().parent
kRepo = kTestDir.parent
kMemDiagDir = kRepo / "Tools/MemoryDiagnostics"
if str(kTestDir) not in sys.path:
    sys.path.insert(0, str(kTestDir))
if str(kMemDiagDir) not in sys.path:
    sys.path.insert(0, str(kMemDiagDir))

from BenchmarkData import Percentile, ReadJson, WriteJson, kExitCodes
from RunBenchmark import (
    BuildInfo,
    ClockObservation,
    Environment,
    FailureEvidence,
    GpuLock,
    Hash,
    ShaderHash,
    kHiddenProcessFlags,
    kProtected,
)
from analysis.baseline_store import CreateBaselineRecord, EvaluateRegression, LoadLatestBaseline, SaveBaseline
from analysis.compare import DiffRuns
from analysis.growth import AnalyzeGrowth
from analysis.reconcile import ReconcileRun
from analysis.run_loader import LoadRunBundle
from capture.engine_ipc import DiscoverSessionPipe, InvokeAutomationPipe
from process_info import ReadProcess

kMemDiagCli = kMemDiagDir / "memory_diag.py"
kDefaultCasesFile = kTestDir / "MemoryBenchmarkCases.json"


def _FindPidHwnd(pid):
    if os.name != "nt":
        return None
    user = ctypes.WinDLL("user32", use_last_error=True)
    found = {"hwnd": None, "area": -1}

    class RECT(ctypes.Structure):
        _fields_ = [("left", wintypes.LONG), ("top", wintypes.LONG), ("right", wintypes.LONG), ("bottom", wintypes.LONG)]

    cb_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.IsWindowVisible.argtypes = [wintypes.HWND]
    user.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(RECT)]

    @cb_type
    def _Enum(hwnd, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and user.IsWindowVisible(hwnd):
            rect = RECT()
            if user.GetWindowRect(hwnd, ctypes.byref(rect)):
                area = (rect.right - rect.left) * (rect.bottom - rect.top)
                if area > found["area"]:
                    found["area"] = area
                    found["hwnd"] = hwnd
        return True

    user.EnumWindows(_Enum, 0)
    return found["hwnd"]


def _ResizePidWindow(pid, width, height):
    hwnd = _FindPidHwnd(pid)
    if not hwnd:
        return False
    user = ctypes.WinDLL("user32", use_last_error=True)
    user.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wintypes.UINT]
    return bool(user.SetWindowPos(hwnd, None, 0, 0, int(width), int(height), 0x0002 | 0x0004 | 0x0010))


def _StopVerifiedProcess(proc, identity):
    if proc is None:
        return
    try:
        if proc.poll() is None:
            if identity:
                cur = ReadProcess(identity["pid"])
                if cur["creation_time_utc"] == identity["creation_time_utc"]:
                    proc.terminate()
                    proc.wait(timeout=10)
            else:
                proc.terminate()
                proc.wait(timeout=10)
    except (OSError, subprocess.SubprocessError):
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)


def _RequestGracefulExit(proc, identity):
    if proc is None or not identity:
        raise RuntimeError("No verified Editor identity for graceful exit")
    if proc.poll() is not None:
        return "already_exited"
    current = ReadProcess(proc.pid)
    if current["pid"] != identity["pid"] or current["creation_time_utc"] != identity["creation_time_utc"]:
        raise RuntimeError("Editor identity changed before graceful exit")
    hwnd = _FindPidHwnd(proc.pid)
    if not hwnd:
        raise RuntimeError("Verified Editor has no visible window for WM_CLOSE")
    user = ctypes.WinDLL("user32", use_last_error=True)
    user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    user.PostMessageW.restype = wintypes.BOOL
    if not user.PostMessageW(hwnd, 0x0010, 0, 0):
        raise ctypes.WinError(ctypes.get_last_error())
    proc.wait(timeout=30)
    return "wm_close"


def _StageMemoryEditorRun(directory, executable, fixture_root, case, build, extra_engine_cfg=None):
    fixture = Path(fixture_root).resolve(strict=True)
    runtime = directory / "runtime"
    project = directory / "project"
    runtime.mkdir(parents=True, exist_ok=True)
    project.mkdir(parents=True, exist_ok=True)

    exe = Path(executable).resolve(strict=True)
    shutil.copy2(exe, runtime / "Editor.exe")
    for dll in exe.parent.glob("*.dll"):
        shutil.copy2(dll, runtime / dll.name)
    engine_name = "Engine_d.dll" if case["configuration"] == "Debug" else "Engine.dll"
    if not (runtime / engine_name).is_file():
        raise FileNotFoundError(f"Missing {engine_name} next to executable {exe}")
    shader_cache = exe.parent / "cache"
    if shader_cache.is_dir():
        shutil.copytree(shader_cache, runtime / "cache", dirs_exist_ok=True)
    for dll in ("dxcompiler.dll", "dxil.dll"):
        shutil.copy2(kRepo / "Engine/Ext/Packages/dxc/bin/x64" / dll, runtime / dll)
    fbx_mode = "release" if case["configuration"] == "Release" else "debug"
    shutil.copy2(kRepo / f"Engine/Ext/Packages/fbxsdk/lib/vs2019/x64/{fbx_mode}/libfbxsdk.dll", runtime / "libfbxsdk.dll")

    if case.get("fixture_kind") == "surfel" and (fixture / "Assets/Surfel").is_dir():
        for folder in ("Surfel", "scene"):
            if (fixture / "Assets" / folder).is_dir():
                shutil.copytree(fixture / "Assets" / folder, project / "Assets" / folder, dirs_exist_ok=True)
        if (fixture / "Config").is_dir():
            shutil.copytree(fixture / "Config", project / "Config", dirs_exist_ok=True)
        adb_src = fixture / "Library/AssetDatabase.json"
        if adb_src.is_file():
            adb = ReadJson(adb_src)
            kept = []
            for entry in adb.get("assets", ()):
                p = entry.get("path") or ""
                if p.startswith("project://"):
                    rel = p[len("project://"):]
                    if (project / "Assets" / rel).is_file():
                        kept.append(entry)
                else:
                    kept.append(entry)
            (project / "Library").mkdir(parents=True, exist_ok=True)
            WriteJson(project / "Library/AssetDatabase.json", {"assets": kept})
    else:
        for sub in ("Assets", "Library", "Config"):
            src = fixture / sub
            if src.is_dir():
                shutil.copytree(src, project / sub, dirs_exist_ok=True)
    shutil.copytree(kRepo / "Engine/Res", project / "Engine/Res", dirs_exist_ok=True)
    (project / "Engine/Inc/Render").mkdir(parents=True, exist_ok=True)
    for inc in (kRepo / "Engine/Inc/Render").glob("*.h"):
        shutil.copy2(inc, project / "Engine/Inc/Render" / inc.name)

    proj_files = sorted(fixture.glob("*.ailuproject"))
    if not proj_files:
        raise FileNotFoundError(f"No .ailuproject found in fixture root {fixture}")
    proj_cfg = ReadJson(proj_files[0])
    scene_uri = f"project://{case['scene']}.almap" if "/" in case["scene"] else f"project://Assets/Scenes/{case['scene']}.almap"
    if (project / f"Assets/Scenes/{case['scene']}.almap").is_file():
        scene_uri = f"project://Scenes/{case['scene']}.almap"
    elif (project / f"Assets/{case['scene']}.almap").is_file():
        scene_uri = f"project://{case['scene']}.almap"
    proj_cfg["_startup_scene"] = scene_uri
    proj_file = project / "MemoryBenchmark.ailuproject"
    WriteJson(proj_file, proj_cfg)

    eng_cfg = ReadJson(kRepo / "Editor/EngineConfig.json")
    eng_cfg.update(
        isMultiThreadRender=False,
        enable_graphics_job=False,
        _enable_vsync=False,
        _enable_pix=False,
        _enable_rdc=False,
        _enable_d3d12_debug_layer=(case["configuration"] == "Debug"),
        _enable_async_pso_compilation=False,
        CaptureRecipe=False,
        PrewarmRecipe=False,
    )
    if extra_engine_cfg:
        eng_cfg.update(extra_engine_cfg)
    WriteJson(runtime / "EngineConfig.json", eng_cfg)

    ed_cfg = ReadJson(kRepo / "Editor/EditorConfig.json")
    ed_cfg.update(
        _window_size=[case.get("window_width", 1280), case.get("window_height", 720)],
        _position=[0.0, 3.0, -10.0],
        _rotation=[0.0, 0.0, 0.0, 1.0],
        _controller_rot=[0.0, 0.0],
        _scene_path=scene_uri,
    )
    WriteJson(runtime / "EditorConfig.json", ed_cfg)
    shutil.copy2(kRepo / "Editor/dock_layout.json", runtime / "dock_layout.json")

    return {
        "runtime": runtime,
        "project": project,
        "editor_exe": runtime / "Editor.exe",
        "project_file": proj_file,
        "engine_res_root": project / "Engine/Res",
        "session_file": project / ".ailu/editor_session.json",
        "scene_uri": scene_uri,
        "engine_config": eng_cfg,
    }


def _WaitForEditorReady(session_file, expected_pid, min_frame=10, timeout_sec=90.0, proc=None):
    deadline = time.monotonic() + timeout_sec
    pipe_name = None
    last_stats = None
    while time.monotonic() < deadline:
        if proc is not None and proc.poll() is not None:
            raise RuntimeError(f"Editor PID {expected_pid} exited early with code {proc.returncode}")
        if session_file.is_file():
            try:
                sess = ReadJson(session_file)
                if sess.get("pid") == expected_pid and sess.get("pipe_name"):
                    pipe_name = sess["pipe_name"]
            except (OSError, json.JSONDecodeError):
                pass
        if pipe_name:
            resp = InvokeAutomationPipe(pipe_name, "memory.stats", {"include_gpu": True}, timeout_ms=2000)
            if resp["connected"] and isinstance(resp.get("result"), dict):
                last_stats = resp["result"]
                markers = [m.get("category") for m in last_stats.get("recent_markers", ())]
                frame = int(last_stats.get("frame") or 0)
                if "engine_ready" in markers and frame >= min_frame:
                    return pipe_name, last_stats
        time.sleep(0.25)
    raise TimeoutError(f"Editor PID {expected_pid} did not reach ready frame {min_frame} within {timeout_sec}s")


def _EnrichCaptureManifest(capture_dir, case, build, git_sha, dirty, scene_uri, engine_cfg, label=None):
    manifest_path = capture_dir / "manifest.json"
    if not manifest_path.is_file():
        return
    manifest = ReadJson(manifest_path)
    manifest["build"] = {
        "git_sha": git_sha,
        "dirty": bool(dirty),
        "configuration": build["configuration"],
        "executable_sha256": build["executable_sha256"],
        "engine_sha256": build["engine_sha256"],
    }
    manifest["workload"] = {
        "case_id": case.get("id", "unknown"),
        "case_version": str(case.get("version", 1)),
        "scene_fingerprint": scene_uri,
    }
    manifest["configuration"] = {
        "resolution": f"{case.get('window_width', 1280)}x{case.get('window_height', 720)}",
        "debug_layer": bool(engine_cfg.get("_enable_d3d12_debug_layer", False)),
        "pix": bool(engine_cfg.get("_enable_pix", False)),
        "renderdoc": bool(engine_cfg.get("_enable_rdc", False)),
        "vsync": bool(engine_cfg.get("_enable_vsync", False)),
        "tracy_on_demand": True,
    }
    if label:
        manifest["label"] = label
    WriteJson(manifest_path, manifest)


def _InvokeMemoryDiagCapture(pid, level, out_dir, session_file=None, vmmap_path=None, label=None, interval_ms=None, duration_sec=None, timeout=120):
    t0 = time.monotonic()
    cmd = [
        sys.executable, "-B", str(kMemDiagCli), "capture",
        "--pid", str(pid), "--level", str(level), "--out", str(out_dir), "--timeout", str(timeout),
    ]
    if session_file:
        cmd.extend(["--session-file", str(session_file)])
    if vmmap_path:
        cmd.extend(["--vmmap", str(vmmap_path)])
    if label:
        cmd.extend(["--label", label])
    if interval_ms is not None and duration_sec is not None:
        cmd.extend(["--interval-ms", str(interval_ms), "--duration-sec", str(duration_sec)])
    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", check=False)
    elapsed = round(time.monotonic() - t0, 3)
    raw_bytes = sum(p.stat().st_size for p in Path(out_dir).rglob("*") if p.is_file()) if Path(out_dir).is_dir() else 0
    return {
        "exit_code": res.returncode,
        "elapsed_sec": elapsed,
        "raw_total_bytes": raw_bytes,
        "stdout": res.stdout.strip(),
        "stderr": res.stderr.strip(),
    }


def _VerifyEditorFunctionalOracle(capture_dir, work_dir):
    stats_path = capture_dir / "raw/engine_stats.json"
    failures = []
    stats = ReadJson(stats_path) if stats_path.is_file() else {}
    gs = stats.get("gpu_summary") or {}
    if not gs.get("available") or int(gs.get("alive_count") or 0) <= 0:
        failures.append("GPU resource registry reported 0 alive resources")
    log_path = work_dir / "FileAppender_log.txt"
    if log_path.is_file():
        txt = log_path.read_text(encoding="utf-8-sig", errors="replace")
        if "[ERROR]" in txt or "[FATAL]" in txt:
            failures.append("FileAppender_log.txt contains ERROR/FATAL lines")
    return {"passed": len(failures) == 0, "failures": failures, "frame": stats.get("frame"), "gpu_alive_count": gs.get("alive_count")}


def _MeasureOverhead(options, case, suite_dir, build, env_info, git_sha, dirty):
    modes = case.get("modes", ["off", "l0", "l1", "l2"])
    repeats = options.repeats or case.get("repeats", 3)
    warmup = options.warmup_frames or case.get("warmup_frames", 45)
    samples = options.sample_frames or case.get("sample_frames", 90)
    results_by_mode = {}
    tool_proc_self = ReadProcess(os.getpid())

    for mode in modes:
        mode_runs = []
        for rep in range(1, repeats + 1):
            rep_dir = suite_dir / mode / f"{rep:02d}"
            rep_dir.mkdir(parents=True, exist_ok=True)
            staged = _StageMemoryEditorRun(rep_dir, options.executable, options.fixture_root, case, build)
            csv_path = rep_dir / "benchmark-frames.csv"
            cap_dir = rep_dir / "diag_capture"

            if mode == "l2":
                # Independent L2 run (high disturbance, explicitly labeled, NOT production baseline).
                t0 = time.monotonic()
                cmd = [
                    sys.executable, "-B", str(kMemDiagCli), "run",
                    "--exe", str(staged["editor_exe"]),
                    "--args", str(staged["project_file"]),
                    f"--target-arg=--scene", f"--target-arg={staged['scene_uri']}",
                    f"--target-arg=--engine-res-root", f"--target-arg={staged['engine_res_root']}",
                    "--level", "2", "--target", "heap", "--ready-delay-sec", "4.0",
                    "--timeout", "180", "--out", str(cap_dir),
                ]
                proc = subprocess.run(cmd, cwd=rep_dir, capture_output=True, text=True, encoding="utf-8", check=False)
                elapsed = round(time.monotonic() - t0, 3)
                _EnrichCaptureManifest(cap_dir, case, build, git_sha, dirty, staged["scene_uri"], staged["engine_config"], label="l2_heap")
                mem_doc = ReadJson(cap_dir / "memory.json") if (cap_dir / "memory.json").is_file() else {}
                proc_m = {m["metric"]: m.get("value") for m in mem_doc.get("metrics", ()) if m.get("domain") == "os_process"}
                raw_bytes = sum(p.stat().st_size for p in cap_dir.rglob("*") if p.is_file()) if cap_dir.is_dir() else 0
                mode_runs.append({
                    "repeat": rep, "mode": mode, "exit_code": proc.returncode, "disturbance": "high_ust_debugger",
                    "cpu_frame_p50_ms": None, "cpu_frame_p95_ms": None,
                    "target_working_set_bytes": proc_m.get("working_set"), "target_private_commit_bytes": proc_m.get("private_commit"),
                    "capture_elapsed_sec": elapsed, "raw_bytes": str(raw_bytes), "capture_dir": str(cap_dir),
                })
                shutil.rmtree(staged["runtime"], ignore_errors=True)
                shutil.rmtree(staged["project"], ignore_errors=True)
                continue

            cmd = [
                str(staged["editor_exe"]), str(staged["project_file"]),
                    "--editor-user-dir", str(staged["runtime"]),
                    "--dock-layout", str(staged["runtime"] / "dock_layout.json"),
                "--scene", staged["scene_uri"],
                "--engine-res-root", str(staged["engine_res_root"]),
                "--benchmark-frame-capture", str(warmup), str(samples), str(csv_path),
            ]
            ed_proc = None
            ed_identity = None
            cap_info = {"exit_code": 0, "elapsed_sec": 0.0, "raw_total_bytes": 0}
            tool_child_mem = None
            target_counters = None
            try:
                with (rep_dir / "editor.stdout.log").open("wb") as sout, (rep_dir / "editor.stderr.log").open("wb") as serr:
                    ed_proc = subprocess.Popen(cmd, cwd=rep_dir, stdout=sout, stderr=serr, creationflags=kHiddenProcessFlags)
                    ed_identity = ReadProcess(ed_proc.pid)
                    if mode in ("l0", "l1"):
                        pipe, _ = _WaitForEditorReady(staged["session_file"], ed_proc.pid, min_frame=5, timeout_sec=90.0, proc=ed_proc)
                        if mode == "l0":
                            # 1Hz L0 polling during benchmark capture window.
                            cap_info = _InvokeMemoryDiagCapture(
                                ed_proc.pid, 0, cap_dir, session_file=staged["session_file"],
                                label="l0_1hz", interval_ms=1000, duration_sec=3.0, timeout=60,
                            )
                        else:
                            cap_info = _InvokeMemoryDiagCapture(
                                ed_proc.pid, 1, cap_dir, session_file=staged["session_file"],
                                vmmap_path=options.vmmap, label="l1_ondemand", timeout=90,
                            )
                        target_counters = ReadProcess(ed_proc.pid)
                        _EnrichCaptureManifest(cap_dir, case, build, git_sha, dirty, staged["scene_uri"], staged["engine_config"], label=mode)
                    else:
                        time.sleep(1.5)
                        if ed_proc.poll() is None:
                            target_counters = ReadProcess(ed_proc.pid)
                    ed_proc.wait(timeout=180)
                    tool_child_mem = ReadProcess(os.getpid())
            finally:
                _StopVerifiedProcess(ed_proc, ed_identity)
                shutil.rmtree(staged["runtime"], ignore_errors=True)
                shutil.rmtree(staged["project"], ignore_errors=True)

            frame_times = []
            if csv_path.is_file():
                with csv_path.open(encoding="utf-8-sig", newline="") as f:
                    for row in csv.DictReader(f):
                        if row.get("warmup") == "0":
                            frame_times.append(float(row["cpu_frame_wall_ms"]))
            p50 = Percentile(frame_times, 0.50) if frame_times else None
            p95 = Percentile(frame_times, 0.95) if frame_times else None
            t_bytes = (target_counters or {}).get("bytes") or {}
            mode_runs.append({
                "repeat": rep,
                "mode": mode,
                "exit_code": ed_proc.returncode if ed_proc else -1,
                "capture_exit_code": cap_info["exit_code"],
                "disturbance": "none" if mode == "off" else ("low_1hz" if mode == "l0" else "on_demand_vmmap"),
                "sample_frames": len(frame_times),
                "cpu_frame_p50_ms": round(p50, 4) if p50 is not None else None,
                "cpu_frame_p95_ms": round(p95, 4) if p95 is not None else None,
                "target_working_set_bytes": t_bytes.get("working_set"),
                "target_private_commit_bytes": t_bytes.get("private_commit"),
                "tool_process_working_set_bytes": (tool_child_mem or tool_proc_self)["bytes"]["working_set"],
                "capture_elapsed_sec": cap_info["elapsed_sec"],
                "raw_bytes": str(cap_info["raw_total_bytes"]),
                "capture_dir": str(cap_dir) if cap_dir.is_dir() else None,
            })

        p50_vals = [r["cpu_frame_p50_ms"] for r in mode_runs if r["cpu_frame_p50_ms"] is not None]
        ws_vals = [int(r["target_working_set_bytes"]) for r in mode_runs if r["target_working_set_bytes"] is not None]
        priv_vals = [int(r["target_private_commit_bytes"]) for r in mode_runs if r["target_private_commit_bytes"] is not None]
        results_by_mode[mode] = {
            "runs": mode_runs,
            "median_cpu_frame_p50_ms": round(statistics.median(p50_vals), 4) if p50_vals else None,
            "median_working_set_bytes": str(int(statistics.median(ws_vals))) if ws_vals else None,
            "median_private_commit_bytes": str(int(statistics.median(priv_vals))) if priv_vals else None,
        }

    off_p50 = results_by_mode.get("off", {}).get("median_cpu_frame_p50_ms")
    l0_p50 = results_by_mode.get("l0", {}).get("median_cpu_frame_p50_ms")
    l0_delta_ms = round(l0_p50 - off_p50, 4) if (off_p50 is not None and l0_p50 is not None) else None
    soft_limit_ms = round(max(0.1, off_p50 * 0.01), 4) if off_p50 is not None else None
    off_spread = (
        round(max(r["cpu_frame_p50_ms"] for r in results_by_mode["off"]["runs"] if r["cpu_frame_p50_ms"] is not None)
              - min(r["cpu_frame_p50_ms"] for r in results_by_mode["off"]["runs"] if r["cpu_frame_p50_ms"] is not None), 4)
        if results_by_mode.get("off", {}).get("runs") else None
    )
    if l0_delta_ms is None or soft_limit_ms is None:
        l0_verdict = "insufficient_data"
    elif l0_delta_ms <= soft_limit_ms:
        l0_verdict = "within_soft_target"
    elif off_spread is not None and off_spread > soft_limit_ms:
        l0_verdict = "uncertain_noise_exceeds_target"
    else:
        l0_verdict = "exceeds_soft_target"

    report = {
        "schema_version": 1,
        "case_id": case["id"],
        "status": "PASS" if all(
            all(r["exit_code"] == 0 for r in m["runs"]) for m in results_by_mode.values()
        ) else "FAIL",
        "tool_process_separated": True,
        "l0_overhead_evaluation": {
            "off_median_p50_ms": off_p50,
            "l0_median_p50_ms": l0_p50,
            "l0_delta_ms": l0_delta_ms,
            "soft_target_ms": soft_limit_ms,
            "off_repeat_spread_ms": off_spread,
            "verdict": l0_verdict,
        },
        "modes": results_by_mode,
    }
    WriteJson(suite_dir / "overhead_report.json", report)
    return (0 if report["status"] == "PASS" else 2), report


def RunMemoryBenchmark(options, case):
    output_root = Path(options.output_root).resolve()
    output_root.mkdir(parents=True, exist_ok=True)
    run_id = time.strftime("%Y%m%d-%H%M%S") + "-" + uuid.uuid4().hex[:8]
    suite_dir = output_root / run_id / case["id"]
    suite_dir.mkdir(parents=True, exist_ok=False)
    pwsh = shutil.which("pwsh")
    if not pwsh:
        raise ValueError("PowerShell 7 (pwsh) required for Benchmark environment capture")
    WriteJson(suite_dir / "invocation.json", {k: (str(v) if isinstance(v, Path) else v) for k, v in vars(options).items()})

    with FailureEvidence(suite_dir), GpuLock():
        build = BuildInfo(options.build_directory, options.executable, case)
        environment = Environment(pwsh)
        git_sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=kRepo, text=True, creationflags=kHiddenProcessFlags).strip()
        dirty = subprocess.check_output(["git", "status", "--short"], cwd=kRepo, text=True, creationflags=kHiddenProcessFlags).splitlines()
        protected_backups = {kRepo / p: ((kRepo / p).read_bytes() if (kRepo / p).is_file() else None) for p in kProtected}
        try:
            if case["id"] == "memory.overhead":
                code, report = _MeasureOverhead(options, case, suite_dir, build, environment, git_sha, dirty)
                WriteJson(suite_dir / "summary.json", report)
                return code, suite_dir

            repeats = options.repeats or case.get("repeats", 1)
            repeat_bundles = []
            repeat_records = []
            for rep in range(1, repeats + 1):
                rep_dir = suite_dir / f"{rep:02d}"
                rep_dir.mkdir(parents=True, exist_ok=True)
                staged = _StageMemoryEditorRun(rep_dir, options.executable, options.fixture_root, case, build)
                ed_args = [
                    str(staged["editor_exe"]), str(staged["project_file"]),
                    "--editor-user-dir", str(staged["runtime"]),
                    "--dock-layout", str(staged["runtime"] / "dock_layout.json"),
                    "--scene", staged["scene_uri"],
                    "--engine-res-root", str(staged["engine_res_root"]),
                ]
                if case["id"] == "memory.scene_reload":
                    ed_args.append("--automation-grant=safe_write")

                ed_proc = None
                ed_identity = None
                oracle = {"passed": False, "failures": ["Capture did not complete"]}
                try:
                    with (rep_dir / "editor.stdout.log").open("wb") as sout, (rep_dir / "editor.stderr.log").open("wb") as serr:
                        ed_proc = subprocess.Popen(ed_args, cwd=rep_dir, stdout=sout, stderr=serr, creationflags=kHiddenProcessFlags)
                        ed_identity = ReadProcess(ed_proc.pid)
                        pipe, ready_stats = _WaitForEditorReady(staged["session_file"], ed_proc.pid, min_frame=15, timeout_sec=90.0, proc=ed_proc)
                        target_frame = int(ready_stats["frame"]) + case.get("settle_frames", 30)
                        while int(ready_stats.get("frame", 0)) < target_frame:
                            time.sleep(0.2)
                            resp = InvokeAutomationPipe(pipe, "memory.stats", {"include_gpu": True})
                            if resp["connected"] and isinstance(resp.get("result"), dict):
                                ready_stats = resp["result"]

                        phase_dirs = []
                        if case["id"] == "memory.scene_reload":
                            cycles = options.cycles or case.get("cycles", 5)
                            unload_uri = f"project://{case['unload_scene']}.almap"
                            settle_s = case.get("settle_sec", 1.0)
                            for c in range(cycles):
                                InvokeAutomationPipe(pipe, "scene.open", {"scene_path": staged["scene_uri"]})
                                InvokeAutomationPipe(pipe, "editor.play_mode", {"action": "play"})
                                time.sleep(settle_s)
                                c_loaded = rep_dir / f"cycle_{c:02d}_loaded"
                                _InvokeMemoryDiagCapture(ed_proc.pid, 0, c_loaded, session_file=staged["session_file"], label="scene_loaded")
                                _EnrichCaptureManifest(c_loaded, case, build, git_sha, dirty, staged["scene_uri"], staged["engine_config"], label="scene_loaded")

                                InvokeAutomationPipe(pipe, "editor.play_mode", {"action": "stop"})
                                InvokeAutomationPipe(pipe, "scene.open", {"scene_path": unload_uri})
                                time.sleep(settle_s)
                                c_unloaded = rep_dir / f"cycle_{c:02d}_unloaded"
                                _InvokeMemoryDiagCapture(ed_proc.pid, 0, c_unloaded, session_file=staged["session_file"], label="unloaded")
                                _EnrichCaptureManifest(c_unloaded, case, build, git_sha, dirty, staged["scene_uri"], staged["engine_config"], label="unloaded")
                                phase_dirs.append(c_unloaded)
                            growth = AnalyzeGrowth(phase_dirs, metric="os_process.counter_sample.private_commit", phase="unloaded")
                            WriteJson(rep_dir / "growth_unloaded.json", growth)
                            cap_dir = phase_dirs[-1]
                            oracle = _VerifyEditorFunctionalOracle(cap_dir, rep_dir)
                        elif case["id"] == "memory.resize":
                            seq = case["resize_sequence"]
                            settle_s = case.get("settle_sec", 1.0)
                            for idx, (w, h) in enumerate(seq):
                                _ResizePidWindow(ed_proc.pid, w, h)
                                time.sleep(settle_s)
                                sub = rep_dir / f"resize_{idx:02d}_{w}x{h}"
                                _InvokeMemoryDiagCapture(ed_proc.pid, 0, sub, session_file=staged["session_file"], label="resize" if idx < len(seq) - 1 else "restored")
                                _EnrichCaptureManifest(sub, case, build, git_sha, dirty, staged["scene_uri"], staged["engine_config"], label="resize" if idx < len(seq) - 1 else "restored")
                                phase_dirs.append(sub)
                            cap_dir = rep_dir / "final_l1"
                            cap_info = _InvokeMemoryDiagCapture(ed_proc.pid, 1, cap_dir, session_file=staged["session_file"], vmmap_path=options.vmmap, label="restored")
                            _EnrichCaptureManifest(cap_dir, case, build, git_sha, dirty, staged["scene_uri"], staged["engine_config"], label="restored")
                            inv_doc = ReadJson(cap_dir / "raw/engine_inventory.json") if (cap_dir / "raw/engine_inventory.json").is_file() else {}
                            markers = (ReadJson(cap_dir / "raw/engine_stats.json").get("recent_markers") or []) if (cap_dir / "raw/engine_stats.json").is_file() else []
                            oracle = _VerifyEditorFunctionalOracle(cap_dir, rep_dir)
                            oracle["saw_resize_marker"] = any(m.get("category") == "resize" for m in markers)
                            if not oracle["saw_resize_marker"]:
                                oracle["passed"] = False
                                oracle["failures"].append("No resize lifecycle marker recorded")
                            bb = next((r for r in (inv_doc.get("gpu_resources") or ()) if r.get("name") == "BackBuffer"), None)
                            oracle["final_backbuffer"] = {"width": bb.get("width"), "height": bb.get("height")} if bb else None
                        elif case["id"] == "memory.idle_long":
                            dur = options.duration_sec or case.get("duration_sec", 300)
                            interval_ms = int(max(1000, case.get("sample_interval_sec", 5.0) * 1000))
                            cap_dir = rep_dir / "idle_l0"
                            cap_info = _InvokeMemoryDiagCapture(
                                ed_proc.pid, 0, cap_dir, session_file=staged["session_file"],
                                label="steady", interval_ms=interval_ms, duration_sec=float(dur), timeout=int(dur + 60),
                            )
                            _EnrichCaptureManifest(cap_dir, case, build, git_sha, dirty, staged["scene_uri"], staged["engine_config"], label="steady")
                            growth = AnalyzeGrowth([cap_dir], metric="process.private_commit")
                            WriteJson(rep_dir / "growth_idle.json", growth)
                            stats_doc = ReadJson(cap_dir / "raw/engine_stats.json") if (cap_dir / "raw/engine_stats.json").is_file() else {}
                            alloc_doc = stats_doc.get("allocator") or {}
                            oracle = _VerifyEditorFunctionalOracle(cap_dir, rep_dir)
                            oracle["bounded_saved_snapshots_ok"] = int(alloc_doc.get("saved_snapshot_count") or 0) <= int(alloc_doc.get("saved_snapshot_capacity") or 32)
                            oracle["growth_classification"] = growth["classification"]
                        else:
                            level = case.get("collection_level", 1)
                            cap_dir = rep_dir / f"l{level}_capture"
                            cap_info = _InvokeMemoryDiagCapture(ed_proc.pid, level, cap_dir, session_file=staged["session_file"], vmmap_path=options.vmmap, label="steady")
                            _EnrichCaptureManifest(cap_dir, case, build, git_sha, dirty, staged["scene_uri"], staged["engine_config"], label="steady")
                            oracle = _VerifyEditorFunctionalOracle(cap_dir, rep_dir)
                            if case.get("capture_engine_inventory", False):
                                from memory_diag import _AttachEngineTelemetry
                                inventory_run = rep_dir / "engine_inventory_capture"
                                (inventory_run / "raw").mkdir(parents=True)
                                inventory_manifest = {"evidence": []}
                                # Existing helper/server pin every page to one frozen snapshot; validate the assembled export here.
                                telemetry = _AttachEngineTelemetry(SimpleNamespace(pipe_name=pipe, session_file=staged["session_file"]),
                                                                   inventory_run, inventory_manifest, export_inventory=True)
                                WriteJson(inventory_run / "manifest.json", inventory_manifest)
                                inventory_path = inventory_run / "raw/engine_inventory.json"
                                inventory = ReadJson(inventory_path) if inventory_path.is_file() else {}
                                inv_summary = inventory.get("summary") or {}
                                complete = bool(telemetry.get("inventory_export") and inventory.get("snapshot_id") and inv_summary.get("available")
                                                and inv_summary.get("truncated") is False and inv_summary.get("returned_count") ==
                                                len(inventory.get("gpu_resources") or []) == inv_summary.get("total_count"))
                                oracle["engine_inventory"] = {"path": str(inventory_path), "summary": inv_summary, "complete": complete}
                                if not complete:
                                    oracle["passed"] = False
                                    oracle["failures"].append("Engine inventory export unavailable, incomplete or truncated")

                        bundle = LoadRunBundle(cap_dir)
                        rec = ReconcileRun(bundle, domain="all")
                        WriteJson(cap_dir / "reconcile.json", rec)
                        repeat_bundles.append(bundle)
                        repeat_records.append({
                            "repeat": rep,
                            "editor_pid": ed_proc.pid,
                            "capture_dir": str(cap_dir),
                            "functional_oracle": oracle,
                            "reconcile_process_status": rec["domains"]["process"]["status"],
                            "tool_process_working_set_bytes": ReadProcess(os.getpid())["bytes"]["working_set"],
                        })
                finally:
                    if case.get("graceful_exit", False):
                        stop = {"mode": "graceful", "timeout": False}
                        try:
                            stop["mode"] = _RequestGracefulExit(ed_proc, ed_identity)
                        except (OSError, RuntimeError, subprocess.SubprocessError) as error:
                            stop.update(mode="forced_fallback", timeout=isinstance(error, subprocess.TimeoutExpired), error=str(error))
                        _StopVerifiedProcess(ed_proc, ed_identity)
                        stop["exit_code"] = ed_proc.poll() if ed_proc else None
                        if stop["mode"] == "forced_fallback" or stop["exit_code"] != 0:
                            oracle["passed"] = False
                            oracle["failures"].append(f"Editor natural teardown failed: {stop}")
                        WriteJson(rep_dir / "editor-stop.json", stop)
                    else:
                        _StopVerifiedProcess(ed_proc, ed_identity)
                    if case.get("preserve_runtime_logs", False) and (staged["runtime"] / "FileAppender_log.txt").is_file():
                        shutil.copy2(staged["runtime"] / "FileAppender_log.txt", rep_dir / "runtime-FileAppender_log.txt")
                    shutil.rmtree(staged["runtime"], ignore_errors=True)
                    shutil.rmtree(staged["project"], ignore_errors=True)

            # Baseline save or regression check
            regression = {"status": "not_requested"}
            if options.save_baseline and options.baseline_dir:
                rec_obj = CreateBaselineRecord(case["id"], case["version"], repeat_bundles)
                b_path = SaveBaseline(options.baseline_dir, rec_obj)
                regression = {"status": "baseline_saved", "baseline_path": str(b_path)}
            elif options.baseline_dir:
                b_doc, b_path = LoadLatestBaseline(options.baseline_dir, case["id"], build_configuration=build["configuration"])
                regression = EvaluateRegression(b_doc, repeat_bundles, mode="build_regression")
                if b_path:
                    regression["baseline_path"] = str(b_path)

            all_oracles_ok = all(r["functional_oracle"]["passed"] for r in repeat_records)
            gpus = environment.get("GPU") or []
            primary_gpu = next(
                (g for g in gpus if not any(v in (g.get("Name") or "").lower() for v in ("oray", "mumu", "basic render", "virtual"))),
                gpus[0] if gpus else {},
            )
            summary = {
                "schema_version": 1,
                "case_id": case["id"],
                "case_version": case["version"],
                "status": "PASS" if (all_oracles_ok and regression.get("status") not in ("regressed", "incomparable")) else ("FAIL" if not all_oracles_ok else regression["status"].upper()),
                "git_sha": git_sha,
                "dirty": dirty,
                "build": build,
                "hardware": {"gpu_name": primary_gpu.get("Name"), "driver": primary_gpu.get("DriverVersion")},
                "repeats": repeat_records,
                "regression": regression,
                "tool_process_separated": True,
            }
            WriteJson(suite_dir / "summary.json", summary)
            return (0 if summary["status"] == "PASS" else 2), suite_dir
        finally:
            for p, orig in protected_backups.items():
                cur = p.read_bytes() if p.is_file() else None
                if cur != orig:
                    if orig is None:
                        p.unlink(missing_ok=True)
                    else:
                        p.write_bytes(orig)


def Main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--case", required=True)
    parser.add_argument("--cases-file", type=Path, default=kDefaultCasesFile)
    parser.add_argument("--executable", required=True)
    parser.add_argument("--build-directory", required=True)
    parser.add_argument("--output-root", required=True)
    parser.add_argument("--fixture-root", required=True)
    parser.add_argument("--vmmap", type=Path)
    parser.add_argument("--baseline-dir", type=Path)
    parser.add_argument("--save-baseline", action="store_true")
    parser.add_argument("--repeats", type=int)
    parser.add_argument("--cycles", type=int)
    parser.add_argument("--duration-sec", type=float)
    parser.add_argument("--warmup-frames", type=int)
    parser.add_argument("--sample-frames", type=int)
    options = parser.parse_args(argv)

    cases = ReadJson(options.cases_file).get("cases", {})
    if options.case not in cases:
        raise ValueError(f"Unknown memory benchmark case {options.case!r}")
    case_cfg = dict(cases[options.case], id=options.case)
    code, suite_dir = RunMemoryBenchmark(options, case_cfg)
    print(json.dumps({"case": options.case, "exit_code": code, "suite_dir": str(suite_dir)}))
    return code


if __name__ == "__main__":
    try:
        raise SystemExit(Main())
    except (OSError, ValueError, KeyError, TimeoutError, subprocess.SubprocessError) as exc:
        print(f"MemoryBenchmark BLOCKED/ERROR: {exc}", file=sys.stderr)
        raise SystemExit(kExitCodes["BLOCKED"])
