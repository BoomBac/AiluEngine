"""Run real, bounded M0 Editor scenarios; output remains in a fresh F-drive directory."""
import argparse
import importlib.util
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time


def Write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--editor", type=Path, required=True)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--debugger", type=Path)
    parser.add_argument("--repetitions", type=int, default=3)
    parser.add_argument("--capture-recipe", action="store_true", help="Capture native PSO Recipe evidence; disabled by default")
    args = parser.parse_args()
    root = args.output.resolve()
    if root.exists() or not root.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use a fresh task directory under F:/AiluEngine/TestArtifacts")
    root.mkdir(parents=True)
    repo = args.repo.resolve()
    spec = importlib.util.spec_from_file_location("engine_ipc", repo / "Tools/MemoryDiagnostics/capture/engine_ipc.py")
    ipc = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(ipc)
    records = []
    for repetition in range(args.repetitions):
        project = root / f"project-{repetition + 1}"
        shutil.copytree(args.fixture, project)
        for temperature in ("cold", "hot"):
            # Restore authored inputs while preserving this isolated project's Artifacts cache.
            for name in ("Assets", "Config"):
                shutil.copytree(args.fixture / name, project / name, dirs_exist_ok=True)
            for relative in ("Sample.ailuproject", "Library/AssetDatabase.json"):
                shutil.copy2(args.fixture / relative, project / relative)
            run = root / f"run-{repetition + 1}-{temperature}"
            run.mkdir()
            (run / "temp").mkdir()
            user = run / "user"
            user.mkdir()
            engine_config = json.loads((repo / "Editor/EngineConfig.json").read_text(encoding="utf-8-sig"))
            engine_config.update(_enable_vsync=False, _enable_async_pso_compilation=False, CaptureRecipe=args.capture_recipe, PrewarmRecipe=False)
            editor_config = json.loads((repo / "Editor/EditorConfig.json").read_text(encoding="utf-8-sig"))
            editor_config.update(_window_size=[960, 540], _position=[0, 3, -10], _rotation=[0, 0, 0, 1],
                                 _controller_rot=[0, 0], _scene_path="project://Scenes/Main.almap")
            Write(user / "EngineConfig.json", engine_config)
            Write(user / "EditorConfig.json", editor_config)
            shutil.copy2(repo / "Editor/dock_layout.json", user / "dock_layout.json")
            command = [str(args.editor.resolve()), str(project / "Sample.ailuproject"), "--graphics", "offscreen",
                       "--scene", "project://Scenes/Main.almap", "--exit-after-frames", "600", "--fixed-delta", "0.016666667",
                       "--editor-user-dir", str(user), "--engine-res-root", str(repo / "Engine/Res"), "--automation-grant=all",
                       "--dock-layout", str(user / "dock_layout.json")]
            environment = dict(os.environ, TEMP=str(run / "temp"), TMP=str(run / "temp"), PYTHONDONTWRITEBYTECODE="1")
            record = {"repetition": repetition + 1, "temperature": temperature, "command": command, "steps": []}
            record["configuration_sha256"] = {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in user.iterdir()}
            artifact_directory = project / "Library/Artifacts"
            record["ddc_files_before"] = sum(path.is_file() for path in artifact_directory.rglob("*"))
            expected_inputs = json.loads((args.fixture / "FixtureManifest.json").read_text(encoding="utf-8-sig"))["inputs_sha256"]
            observed_inputs = {relative: hashlib.sha256((project / relative).read_bytes()).hexdigest() for relative in expected_inputs}
            Write(run / "authored-input-hashes.json", observed_inputs)
            if observed_inputs != expected_inputs:
                raise RuntimeError("Authored fixture inputs differ from the frozen manifest")
            started = time.perf_counter()
            session_file = project / ".ailu/editor_session.json"
            with (run / "stdout.log").open("w", encoding="utf-8") as stdout, (run / "stderr.log").open("w", encoding="utf-8") as stderr:
                process = subprocess.Popen(command, cwd=run, env=environment, stdout=stdout, stderr=stderr,
                                           creationflags=subprocess.CREATE_NO_WINDOW)
                debugger = None
                debug_log = None
                if args.debugger:
                    debug_log = (run / "debugger-stdout.log").open("w", encoding="utf-8")
                    debugger = subprocess.Popen([sys.executable, str(args.debugger), str(process.pid), str(run / "debugger")],
                                                stdout=debug_log, stderr=subprocess.STDOUT, env=environment,
                                                creationflags=subprocess.CREATE_NO_WINDOW)
                print(f"started {repetition + 1} {temperature} pid={process.pid}", flush=True)
                try:
                    pipe = None
                    deadline = time.monotonic() + 75
                    while time.monotonic() < deadline and process.poll() is None:
                        if session_file.exists():
                            session = json.loads(session_file.read_text(encoding="utf-8-sig"))
                            if session.get("pid") == process.pid:
                                pipe = session.get("pipe_name")
                                break
                        time.sleep(0.1)
                    if not pipe:
                        raise RuntimeError("Editor session was not published for this process")
                    record["session_published_wall_ms"] = (time.perf_counter() - started) * 1000

                    def Invoke(label, method, arguments=None):
                        before = time.perf_counter()
                        response = ipc.InvokeAutomationPipe(pipe, method, arguments or {}, timeout_ms=10000)
                        elapsed = (time.perf_counter() - before) * 1000
                        Write(run / (label + ".json"), response)
                        step = {"label": label, "method": method, "arguments": arguments or {}, "wall_ms": elapsed,
                                "success": response.get("connected") and response.get("reason") is None}
                        record["steps"].append(step)
                        if not step["success"]:
                            raise RuntimeError(f"{label}: {response.get('reason')}")
                        print(f"{repetition + 1} {temperature} {label}: {elapsed:.2f}ms", flush=True)
                        return response["result"]

                    def Settle(label, startup=False):
                        observations = []
                        deadline = time.monotonic() + 20
                        target_frame = None
                        while time.monotonic() < deadline:
                            response = ipc.InvokeAutomationPipe(pipe, "memory.stats", {"include_gpu": True}, timeout_ms=10000)
                            if not response.get("connected") or response.get("reason") is not None:
                                raise RuntimeError(f"{label}: settling telemetry failed: {response.get('reason')}")
                            stats = response["result"]
                            frame = int(stats["frame"])
                            if target_frame is None:
                                target_frame = max(10, frame + 10)
                            observations.append({"frame": frame, "cpu_assets": stats["cpu_assets"], "gpu_memory": stats["gpu_memory"]})
                            markers = [marker.get("category") for marker in stats.get("recent_markers", [])]
                            if frame >= target_frame and (not startup or "engine_ready" in markers):
                                Write(run / (label + "-settle.json"), observations)
                                return stats
                            time.sleep(0.025)
                        raise TimeoutError(f"{label}: did not reach stable frame target")

                    Settle("startup", startup=True)
                    state = Invoke("startup-state", "editor.get_state")
                    if state["entity_count"] != 180:
                        raise RuntimeError(f"Main entity count {state['entity_count']} != fixture 180")
                    Invoke("memory-startup", "memory.stats", {"include_gpu": True})
                    play = Invoke("play", "editor.play_mode", {"action": "play"})
                    if play.get("editor_mode") != "play":
                        raise RuntimeError("Play did not enter runtime mode")
                    Settle("play")
                    play_state = Invoke("play-state", "editor.get_state")
                    if play_state.get("physics3d_failed") or play_state.get("physics3d_steps", 0) < 1:
                        raise RuntimeError("Play did not advance the representative Physics3D scene")
                    Invoke("memory-play", "memory.stats", {"include_gpu": True})
                    stop = Invoke("stop", "editor.play_mode", {"action": "stop"})
                    if stop.get("editor_mode") != "edit":
                        raise RuntimeError("Stop did not return to edit mode")
                    Settle("stop")
                    Invoke("memory-after-stop", "memory.stats", {"include_gpu": True})
                    Invoke("open-streaming", "scene.open", {"scene_path": "project://Scenes/Streaming.almap"})
                    Settle("streaming")
                    streaming_state = Invoke("streaming-state", "editor.get_state")
                    if streaming_state["entity_count"] != 2008:
                        raise RuntimeError(f"Streaming entity count {streaming_state['entity_count']} != fixture 2008")
                    snapshot = Invoke("memory-streaming", "memory.snapshot", {"include_gpu": True, "ttl_sec": 120})
                    inventory = Invoke("gpu-inventory", "memory.inventory", {"snapshot_id": snapshot["snapshot_id"], "domain": "gpu_resource",
                           "include_retiring": True, "offset": 0, "max_entries": 1024})
                    if inventory["summary"].get("truncated") or inventory["pagination"].get("has_more"):
                        raise RuntimeError("GPU inventory is truncated; complete pagination before using it as baseline")
                    Invoke("open-main", "scene.open", {"scene_path": "project://Scenes/Main.almap"})
                    Settle("reopen")
                    Invoke("memory-after-reopen", "memory.stats", {"include_gpu": True})
                    capture_directory = run / "capture"
                    Invoke("capture-request", "render.capture_pass", {"pass_name": "FinalBlit", "pass_ordinal": 0,
                           "access_index": 0, "capture_output": True, "camera_ordinal": 0, "frame_count": 3,
                           "file_prefix": "m0", "output_directory": str(capture_directory), "output_format": "png"})
                    capture_deadline = time.monotonic() + 20
                    capture = None
                    while time.monotonic() < capture_deadline:
                        capture = Invoke("capture-status", "render.capture_status")
                        if capture.get("state") in ("completed", "failed", "cancelled"):
                            break
                        time.sleep(0.1)
                    if not capture or capture.get("state") != "completed" or capture.get("completed_frames") != 3:
                        raise RuntimeError(f"Capture did not produce 3 frames: {capture}")
                    record["scenario_success"] = True
                    process.wait(timeout=75)
                    log = user / "FileAppender_log.txt"
                    native_lines = log.read_text(encoding="utf-8-sig", errors="replace").splitlines() if log.exists() else []
                    errors = [line for line in native_lines if "[ERROR]" in line or "[FATAL]" in line]
                    if not native_lines:
                        errors.append("Missing native lifecycle log")
                    record["script_lifecycle_counts"] = {name: sum(f"[AssetStreamingM0] Observe:{name}" in line for line in native_lines)
                                                         for name in ("on_create", "on_destroy")}
                    if any(count != 1 for count in record["script_lifecycle_counts"].values()):
                        errors.append("Expected one script on_create and one on_destroy for the Play instance")
                    record["startup_stage_wall_ms"] = [
                        {"owner": match[0], "stage": match[1], "wall_ms": float(match[2])}
                        for line in native_lines
                        for match in re.findall(r"\[StartupTiming\] (ResourceMgr|EngineRuntime) stage=([A-Za-z_]+) ms=([0-9.]+)", line)]
                    record["native_log_errors"] = errors
                    if errors:
                        raise RuntimeError(f"Native log contains {len(errors)} ERROR/FATAL entries")
                except Exception as error:
                    record["scenario_success"] = False
                    record["error"] = repr(error)
                    print(f"scenario failure {repetition + 1} {temperature}: {error}", flush=True)
                    if process.poll() is None:
                        try:
                            process.wait(timeout=30)
                        except subprocess.TimeoutExpired:
                            process.kill()
                            process.wait()
                            record["forced_termination"] = True
                if debugger:
                    debugger.wait(timeout=10)
                    debug_log.close()
                record["ddc_files_after"] = sum(path.is_file() for path in artifact_directory.rglob("*"))
                record["exit_code"] = process.returncode
                record["process_wall_ms"] = (time.perf_counter() - started) * 1000
                Write(run / "result.json", record)
                records.append(record)
                Write(root / "results.json", records)
                print(f"finished {repetition + 1} {temperature} exit={process.returncode}", flush=True)
                if not record.get("scenario_success") or process.returncode != 0:
                    return 1
    summary = {temperature: {"runs": sum(r["temperature"] == temperature for r in records),
               "median_session_published_wall_ms": statistics.median(r["session_published_wall_ms"] for r in records if r["temperature"] == temperature),
               "max_session_published_wall_ms": max(r["session_published_wall_ms"] for r in records if r["temperature"] == temperature)}
               for temperature in ("cold", "hot")}
    summary["limitations"] = ["Session publication is startup wall time, not asset-load CPU time.",
        "Cold means fresh project Library/Artifacts; OS and Engine-domain caches are not globally flushed.",
        "Memory samples are point observations, not true payload peaks.", "No visual or pixel acceptance is asserted."]
    Write(root / "summary.json", summary)
    return 0


if __name__ == "__main__":
    raise SystemExit(Main())
