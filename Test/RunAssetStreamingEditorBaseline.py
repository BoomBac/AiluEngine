"""Run real, bounded M0 Editor scenarios; output remains in a fresh F-drive directory."""
import argparse
import ctypes
import ctypes.wintypes
import importlib.util
import hashlib
import json
import os
import re
import struct
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import time
import zlib

EnumWindowsProc = ctypes.WINFUNCTYPE(ctypes.wintypes.BOOL, ctypes.wintypes.HWND, ctypes.wintypes.LPARAM)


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
    parser.add_argument("--current-main-regression", action="store_true",
                        help="Keep current render/job/async-PSO settings and exercise asset inspect/save/reimport plus FileWatch source reload in a hidden Editor")
    parser.add_argument("--gbv", choices=("on", "off"), default="on", help="Native GPU validation for the current-main diagnostic run")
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

    def User32():
        user32 = ctypes.windll.user32
        user32.GetWindowThreadProcessId.argtypes = [ctypes.wintypes.HWND, ctypes.POINTER(ctypes.wintypes.DWORD)]
        user32.GetWindowThreadProcessId.restype = ctypes.wintypes.DWORD
        user32.IsWindowVisible.argtypes = [ctypes.wintypes.HWND]
        user32.IsWindowVisible.restype = ctypes.wintypes.BOOL
        user32.GetForegroundWindow.restype = ctypes.wintypes.HWND
        user32.PostMessageW.argtypes = [ctypes.wintypes.HWND, ctypes.wintypes.UINT,
                                        ctypes.wintypes.WPARAM, ctypes.wintypes.LPARAM]
        user32.PostMessageW.restype = ctypes.wintypes.BOOL
        user32.EnumWindows.argtypes = [EnumWindowsProc, ctypes.wintypes.LPARAM]
        user32.EnumWindows.restype = ctypes.wintypes.BOOL
        return user32

    def HwndValue(hwnd):
        return int(hwnd.value or 0) if hasattr(hwnd, "value") else int(hwnd or 0)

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
            if args.current_main_regression:
                engine_config.update(_enable_vsync=False, CaptureRecipe=args.capture_recipe, PrewarmRecipe=False,
                                     _enable_d3d12_debug_layer=True, _enable_rdc=False, _enable_pix=False)
            else:
                engine_config.update(_enable_vsync=False, CaptureRecipe=args.capture_recipe,
                                     _enable_async_pso_compilation=False, PrewarmRecipe=False)
            if args.current_main_regression:
                required_features = ("isMultiThreadRender", "enable_graphics_job", "_enable_async_pso_compilation")
                disabled_features = [name for name in required_features if engine_config.get(name) is not True]
                if disabled_features:
                    raise RuntimeError(f"Current-main regression requires enabled normal render features: {disabled_features}")
            editor_config = json.loads((repo / "Editor/EditorConfig.json").read_text(encoding="utf-8-sig"))
            editor_config.update(_window_size=[960, 540], _position=[0, 3, -10], _rotation=[0, 0, 0, 1],
                                 _controller_rot=[0, 0], _scene_path="project://Scenes/Main.almap")
            Write(user / "EngineConfig.json", engine_config)
            Write(user / "EditorConfig.json", editor_config)
            shutil.copy2(repo / "Editor/dock_layout.json", user / "dock_layout.json")
            graphics_mode = "hidden-compat" if args.current_main_regression else "offscreen"
            command = [str(args.editor.resolve()), str(project / "Sample.ailuproject"), "--graphics", graphics_mode,
                       "--scene", "project://Scenes/Main.almap", "--exit-after-frames", "600", "--fixed-delta", "0.016666667",
                       "--editor-user-dir", str(user), "--engine-res-root", str(repo / "Engine/Res"), "--automation-grant=all",
                       "--dock-layout", str(user / "dock_layout.json")]
            environment = dict(os.environ, TEMP=str(run / "temp"), TMP=str(run / "temp"), PYTHONDONTWRITEBYTECODE="1")
            if args.current_main_regression:
                environment["AILU_D3D12_GBV"] = "1" if args.gbv == "on" else "0"
                environment["AILU_D3D12_VALIDATION_REPORT"] = str(run / "native-validation.json")
            record = {"repetition": repetition + 1, "temperature": temperature, "command": command, "steps": []}
            record["current_main_regression"] = args.current_main_regression
            record["gbv_requested"] = args.gbv == "on" if args.current_main_regression else None
            record["graphics_mode"] = graphics_mode
            record["process_wait_timeout_seconds"] = 240 if args.current_main_regression else 75
            record["render_configuration"] = {key: engine_config.get(key) for key in (
                "isMultiThreadRender", "enable_graphics_job", "_enable_async_pso_compilation",
                "_enable_d3d12_debug_layer", "_enable_rdc", "_enable_pix")}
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

                    def VerifyHiddenWindows():
                        user32 = User32()
                        process_id = process.pid
                        handles = []
                        main_handles = []
                        user32.GetClassNameW.argtypes = [ctypes.wintypes.HWND, ctypes.wintypes.LPWSTR, ctypes.c_int]
                        user32.GetClassNameW.restype = ctypes.c_int
                        user32.GetWindowTextW.argtypes = [ctypes.wintypes.HWND, ctypes.wintypes.LPWSTR, ctypes.c_int]
                        user32.GetWindowTextW.restype = ctypes.c_int

                        @EnumWindowsProc
                        def EnumWindow(hwnd, _):
                            owner_pid = ctypes.wintypes.DWORD()
                            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner_pid))
                            if owner_pid.value == process_id:
                                hwnd_value = HwndValue(hwnd)
                                visible = bool(user32.IsWindowVisible(hwnd))
                                class_name = ctypes.create_unicode_buffer(256)
                                title = ctypes.create_unicode_buffer(256)
                                user32.GetClassNameW(hwnd, class_name, len(class_name))
                                user32.GetWindowTextW(hwnd, title, len(title))
                                window = {"hwnd": hwnd_value, "visible": visible,
                                          "class_name": class_name.value, "title": title.value}
                                handles.append(window)
                                if class_name.value == "AiluEngineClass":
                                    main_handles.append(window)
                            return True

                        user32.EnumWindows(EnumWindow, 0)
                        visible = [window["hwnd"] for window in handles if window["visible"]]
                        if visible:
                            raise RuntimeError(f"Editor process has visible HWNDs: {visible}")
                        if len(main_handles) != 1:
                            raise RuntimeError(f"Expected one hidden AiluEngineClass Editor HWND, got {main_handles}")
                        return {"windows": handles, "main_hwnd": main_handles[0]["hwnd"]}

                    def PostHiddenFocus(main_hwnd, user32):
                        if not user32.PostMessageW(ctypes.wintypes.HWND(main_hwnd), 0x0007, 0, 0):
                            raise RuntimeError("PostMessage(WM_SETFOCUS) failed for hidden AiluEngineClass HWND")

                    def ForegroundProcessId(user32):
                        foreground = user32.GetForegroundWindow()
                        if not foreground:
                            return 0
                        owner_pid = ctypes.wintypes.DWORD()
                        user32.GetWindowThreadProcessId(foreground, ctypes.byref(owner_pid))
                        return int(owner_pid.value)

                    def ExerciseAssetAuthoringAndFileWatch():
                        user32 = User32()
                        foreground_before = HwndValue(user32.GetForegroundWindow())
                        foreground_pid_before = ForegroundProcessId(user32)
                        if foreground_pid_before == process.pid:
                            raise RuntimeError("Hidden Editor unexpectedly owns the foreground window")
                        query = Invoke("asset-texture-query", "asset.query", {
                            "path_prefix": "project://Fixture/Textures", "domain": "project", "limit": 16})
                        textures = [item for item in query["items"] if item.get("type") == "Ailu.Render.Texture2D"]
                        if len(textures) != 1:
                            raise RuntimeError(f"Expected one fixture Texture2D, got {len(textures)}")
                        guid = textures[0]["asset_guid"]
                        session_id = f"current-main-{repetition + 1}-{temperature}"
                        before = Invoke("asset-inspect-before", "asset.inspect", {"asset_guid": guid})
                        load = Invoke("asset-load", "asset.load", {"asset_guid": guid, "session_id": session_id})
                        request_id = load.get("request_id")
                        if not request_id:
                            raise RuntimeError(f"asset.load did not return an owned request: {load}")
                        load_state = None
                        load_deadline = time.monotonic() + 45
                        poll_index = 0
                        while time.monotonic() < load_deadline:
                            poll_index += 1
                            load_state = Invoke(f"asset-await-ready-{poll_index}", "asset.await_ready", {
                                "request_id": request_id, "session_id": session_id, "timeout_ms": 45000})
                            if load_state.get("state") == "ready":
                                break
                            if load_state.get("state") in ("failed", "cancelled", "timeout"):
                                raise RuntimeError(f"Texture load failed: {load_state}")
                            time.sleep(0.25)
                        else:
                            raise TimeoutError(f"Texture load did not become ready: {load_state}")
                        before = Invoke("asset-inspect-loaded", "asset.inspect", {"asset_guid": guid})
                        expected_revision = before["revision"]
                        save_result = Invoke("asset-save", "asset.save", {
                            "asset_guid": guid, "expected_revision": expected_revision})
                        if not save_result.get("saved"):
                            raise RuntimeError("asset.save did not report a durable save")
                        before = Invoke("asset-inspect-after-save", "asset.inspect", {"asset_guid": guid})
                        window_handles = VerifyHiddenWindows()
                        PostHiddenFocus(window_handles["main_hwnd"], user32)
                        # ConfigureResourceReloading snapshots watched files on its first focus-poll.
                        Settle("watcher-snapshot")
                        Invoke("watcher-snapshot-confirmed", "editor.get_state")
                        window_handles = VerifyHiddenWindows()
                        if ForegroundProcessId(user32) == process.pid:
                            raise RuntimeError("Hidden Editor unexpectedly owns the foreground window after watcher snapshot")
                        texture_source = project / "Assets/Fixture/Textures/T.png"
                        source_before = hashlib.sha256(texture_source.read_bytes()).hexdigest()
                        seed = hashlib.sha256(str(run.resolve()).encode("utf-8")).digest()
                        self_contained_png = MakeChangedFixtureTexture(seed)
                        texture_source.write_bytes(self_contained_png)
                        source_stat = texture_source.stat()
                        os.utime(texture_source, (source_stat.st_atime, time.time() + 2.0))
                        source_after = hashlib.sha256(texture_source.read_bytes()).hexdigest()
                        if source_before == source_after:
                            raise RuntimeError("Texture source mutation did not change file content")
                        PostHiddenFocus(window_handles["main_hwnd"], user32)
                        deadline = time.monotonic() + 45
                        source_changed = None
                        while time.monotonic() < deadline:
                            source_changed = Invoke("asset-inspect-source-changed", "asset.inspect", {"asset_guid": guid})
                            if (source_changed.get("last_load_reason") == "source_changed" and
                                    source_changed.get("published_revision", 0) > before.get("published_revision", 0) and
                                    source_changed.get("state") == "ready"):
                                break
                            time.sleep(0.25)
                        else:
                            raise TimeoutError(f"FileWatch source reload did not publish: {source_changed}")
                        if (source_changed.get("artifact_miss_count") or 0) <= (before.get("artifact_miss_count") or 0):
                            raise RuntimeError("Texture source change did not record a DDC miss for the new source fingerprint")
                        reimport = Invoke("asset-reimport", "asset.reimport", {"asset_guid": guid})
                        deadline = time.monotonic() + 45
                        reimported = None
                        while time.monotonic() < deadline:
                            reimported = Invoke("asset-inspect-reimported", "asset.inspect", {"asset_guid": guid})
                            if (reimported.get("last_load_reason") == "manual_reimport" and
                                    reimported.get("published_revision", 0) > source_changed.get("published_revision", 0) and
                                    reimported.get("state") == "ready"):
                                break
                            time.sleep(0.25)
                        else:
                            raise TimeoutError(f"Authoring reimport did not publish: {reimported}")
                        Invoke("asset-release", "asset.release", {"session_id": session_id})
                        after_handles = VerifyHiddenWindows()
                        foreground_pid_after = ForegroundProcessId(user32)
                        if foreground_pid_after == process.pid:
                            raise RuntimeError("Hidden Editor unexpectedly owns the foreground window after asset regression")
                        return {"asset_guid": guid, "save": save_result, "source_before_sha256": source_before,
                                "source_after_sha256": source_after, "filewatch_trigger": "PostMessage(WM_SETFOCUS) to hidden Editor HWND",
                                "published_after_source_change": source_changed, "reimport": reimport,
                                "published_after_reimport": reimported, "hidden_hwnds_before": window_handles,
                                "hidden_hwnds_after": after_handles, "foreground_hwnd_before": foreground_before,
                                "foreground_hwnd_after": HwndValue(user32.GetForegroundWindow()),
                                "foreground_pid_before": foreground_pid_before, "foreground_pid_after": foreground_pid_after}

                    def MakeChangedFixtureTexture(seed):
                        def Chunk(kind, data):
                            return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)

                        row = bytearray([255, 32, 32, 255] * 2 + [32, 64, 255, 255] * 2)
                        row[-4:] = seed[:3] + bytes([255])
                        pixels = b"\0" + bytes(row) + b"\0" + bytes(row)
                        return (b"\x89PNG\r\n\x1a\n" + Chunk(b"IHDR", struct.pack(">2I5B", 4, 2, 8, 6, 0, 0, 0)) +
                                Chunk(b"IDAT", zlib.compress(pixels, 9)) + Chunk(b"IEND", b""))

                    Settle("startup", startup=True)
                    if args.current_main_regression:
                        record["window_handles_at_start"] = VerifyHiddenWindows()
                        record["asset_authoring_and_source_watch"] = ExerciseAssetAuthoringAndFileWatch()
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
                    process.wait(timeout=record["process_wait_timeout_seconds"])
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
                        for match in re.findall(r"\[StartupTiming\] (AssetSystem|ResourceMgr|EngineRuntime) stage=([A-Za-z_]+) ms=([0-9.]+)", line)]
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
