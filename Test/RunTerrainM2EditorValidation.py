"""Real Terrain M2 Editor IPC/native-batch checks; every launch owns an isolated F-drive project and user profile.

This driver records view/lifecycle evidence and capture transport. It does not sign off terrain seam geometry,
GBuffer material numbers, shadow correctness, temporal image quality, or Player delivery.
"""

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import time

sys.dont_write_bytecode = True


def Write(path, value):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")


def Require(condition, message):
    if not condition:
        raise RuntimeError(message)


def Hash(path):
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def EngineBinary(editor):
    candidates = [editor.parent / name for name in ("Engine_d.dll", "Engine.dll") if (editor.parent / name).is_file()]
    Require(len(candidates) == 1, f"Expected exactly one Engine_d.dll or Engine.dll beside {editor}; found {candidates}")
    return candidates[0]


def Inputs(root):
    excluded = {".ailu", ".git", "Artifacts", "Build", "Saved"}
    return {str(path.relative_to(root)): Hash(path) for path in sorted(root.rglob("*"))
            if path.is_file() and not any(part in excluded for part in path.relative_to(root).parts)}


def RpcWorker():
    """One owned child bounds Win32 ReadFile as well as named-pipe connection timeouts."""
    request = json.load(sys.stdin)
    spec = importlib.util.spec_from_file_location("terrain_engine_ipc", Path(request["repo"]) / "Tools/MemoryDiagnostics/capture/engine_ipc.py")
    ipc = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(ipc)
    result = ipc.InvokeAutomationPipe(request["pipe"], request["method"], request["arguments"], timeout_ms=request["timeout_ms"])
    json.dump(result, sys.stdout)


class Rpc:
    def __init__(self, repo, pipe, run, timeout):
        self._repo, self._pipe, self._run, self._timeout = repo, pipe, run, timeout
        self._sequence = 0

    def Call(self, method, arguments=None, label=None, timeout=None):
        self._sequence += 1
        timeout = self._timeout if timeout is None else timeout
        request = dict(repo=str(self._repo), pipe=self._pipe, method=method, arguments=arguments or {}, timeout_ms=int(timeout * 1000))
        started = time.monotonic()
        try:
            child = subprocess.run([sys.executable, str(Path(__file__).resolve()), "--internal-rpc"], input=json.dumps(request),
                                   text=True, encoding="utf-8", capture_output=True, timeout=timeout + 3,
                                   creationflags=subprocess.CREATE_NO_WINDOW)
            Require(child.returncode == 0, f"RPC helper failed: {child.stderr}")
            response = json.loads(child.stdout)
        except subprocess.TimeoutExpired as error:
            response = dict(connected=False, reason="Owned RPC helper timed out during pipe IO", result=None)
            Write(self._run / f"rpc/{self._sequence:04d}-{label or method}.json", dict(request=request, response=response))
            raise TimeoutError(response["reason"]) from error
        Write(self._run / f"rpc/{self._sequence:04d}-{label or method}.json",
              dict(request=request, response=response, wall_ms=(time.monotonic() - started) * 1000))
        Require(response.get("connected") and response.get("reason") is None, f"{method}: {response.get('reason')}")
        return response["result"]


def OwnedWindowClose(pid):
    """Use the production WM_CLOSE path only for the main native window belonging to this launch."""
    user = ctypes.WinDLL("user32", use_last_error=True)
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    candidates = []

    def Collect(window, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(window, ctypes.byref(owner))
        rect = wintypes.RECT()
        if owner.value == pid and user.GetClientRect(window, ctypes.byref(rect)):
            area = rect.right * rect.bottom
            if area > 10000:
                candidates.append((area, window))
        return True

    user.EnumWindows(callback_type(Collect), 0)
    if not candidates:
        return dict(sent=False, reason="No owned native window; waiting for configured normal frame-limit exit")
    _, window = max(candidates)
    return dict(sent=bool(user.PostMessageW(window, 0x0010, 0, 0)), hwnd=int(window))


def ImageMetadata(path):
    with path.open("rb") as source:
        header = source.read(148)
    result = dict(path=str(path), bytes=path.stat().st_size, sha256=Hash(path))
    if header.startswith(b"\x89PNG\r\n\x1a\n"):
        result.update(format="png", width=struct.unpack(">I", header[16:20])[0], height=struct.unpack(">I", header[20:24])[0])
        try:
            from PIL import Image
            with Image.open(path) as image:
                image.load()
                result.update(pixel_decode="passed", channel_extrema=image.convert("RGBA").getextrema())
        except ImportError:
            result["pixel_decode"] = "not_run: Pillow is unavailable"
    elif header.startswith(b"DDS "):
        result.update(format="dds_native", height=struct.unpack("<I", header[12:16])[0], width=struct.unpack("<I", header[16:20])[0],
                      pixel_decode="not_run: retained native floating-point file for independent numerical analysis")
    else:
        raise RuntimeError(f"Unexpected capture file header: {path}")
    Require(result["width"] > 0 and result["height"] > 0, f"Capture has invalid dimensions: {path}")
    return result


def CaptureEvidence(directory, expected_frames):
    manifests = list(directory.rglob("capture.json"))
    Require(len(manifests) == 1, f"Expected one capture manifest below {directory}, got {len(manifests)}")
    manifest = json.loads(manifests[0].read_text(encoding="utf-8-sig"))
    frames = sorted(manifest.get("frames", []), key=lambda frame: frame["capture_index"])
    Require(manifest.get("state") == "completed" and len(frames) == expected_frames, f"Capture manifest did not complete: {manifest}")
    Require([frame["capture_index"] for frame in frames] == list(range(expected_frames)), "Capture indices are incomplete or duplicated")
    engine_frames = [int(frame["engine_frame"]) for frame in frames]
    Require(all(b == a + 1 for a, b in zip(engine_frames, engine_frames[1:])), f"Capture engine frames are not contiguous: {engine_frames}")
    images = []
    for frame in frames:
        path = Path(frame["file"])
        if not path.is_absolute():
            path = manifests[0].parent / path
        Require(path.resolve().is_relative_to(directory.resolve()) and path.is_file(), f"Capture file escaped its evidence directory or is missing: {path}")
        images.append(ImageMetadata(path))
    return dict(manifest=str(manifests[0]), manifest_sha256=Hash(manifests[0]), engine_frames=engine_frames, images=images,
                transport="passed", continuity="passed", numeric_surface_acceptance="not_run", visual_acceptance="not_run")


def CapturePass(rpc, run, label, pass_name, resource_name="", access=0, frames=3, output_format="png", camera_ordinal=0):
    directory = run / "captures" / label
    arguments = dict(pass_name=pass_name, capture_output=True, access_index=access, pass_ordinal=0, camera_ordinal=camera_ordinal,
                     frame_count=frames, file_prefix=label, output_directory=str(directory), output_format=output_format)
    if resource_name:
        arguments["resource_name"] = resource_name
    rpc.Call("render.capture_pass", arguments, label + "-arm")
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        status = rpc.Call("render.capture_status", label=label + "-status")
        if status.get("state") in {"completed", "failed", "cancelled"}:
            Require(status.get("state") == "completed" and status.get("completed_frames") == frames, f"{label} capture failed: {status}")
            evidence = CaptureEvidence(directory, frames)
            evidence.update(selector=arguments, status=status)
            return evidence
        time.sleep(0.1)
    raise TimeoutError(f"{label} capture did not finish within its bounded deadline")


def CaptureView(rpc, run, view_kind):
    started = rpc.Call("render.capture_view", dict(view_kind=view_kind, width=960, height=540, format="png", include_ui=False,
                                                 run_id="terrain-m2-" + view_kind), view_kind + "-capture-arm")
    capture_id = started["capture_id"]
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        status = rpc.Call("render.capture_view_status", dict(capture_id=capture_id), view_kind + "-capture-status")
        if status.get("state") in {"completed", "failed", "cancelled"}:
            Require(status.get("state") == "completed", f"{view_kind} view capture failed: {status}")
            directory = Path(status["output_directory"]).resolve()
            Require(directory.is_relative_to(run.resolve()), "View capture was not confined to this isolated F-drive run")
            files = [Path(value).resolve() for value in status.get("files", [])]
            Require(len(files) == 1 and files[0].is_relative_to(directory) and files[0].is_file(),
                    f"View capture did not report exactly one confined output image: {status}")
            image = ImageMetadata(files[0])
            Require(image["width"] == status["width"] and image["height"] == status["height"], "View image dimensions differ from native status")
            Require(status["frame_index"] >= status["request_frame"], "View capture predates its native request frame")
            return dict(status=status, evidence=dict(images=[image], engine_frames=[status["frame_index"]], transport="passed",
                        continuity="not_applicable: one ViewCapture frame", numeric_surface_acceptance="not_run", visual_acceptance="not_run"))
        time.sleep(0.1)
    raise TimeoutError(f"{view_kind} view capture timed out")


def Settle(rpc, frames=15):
    initial = rpc.Call("editor.get_scene_camera", label="settle-start")
    target = int(initial["frame"]) + frames
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        camera = rpc.Call("editor.get_scene_camera", label="settle-camera")
        if int(camera["frame"]) >= target:
            return camera
        time.sleep(0.1)
    raise TimeoutError(f"Editor did not advance to actual frame {target}")


def TerrainReady(rpc, minimum, collision=False):
    deadline = time.monotonic() + 60
    last = {}
    while time.monotonic() < deadline:
        last = rpc.Call("render.terrain_status")
        render = [row for row in last.get("render_instances", []) if row.get("state") == "ready" and row.get("patches", 0) > 0 and
                  row.get("ready_revision") == row.get("asset_revision") == row.get("recorded_revision") and
                  row.get("cpu_hash") not in {None, "0000000000000000"}]
        if len(render) >= minimum:
            if not collision:
                return last
            keyed = {(row["scene_identity"], row["entity"]): row for row in render}
            physics = [row for row in last.get("collision_instances", []) if row.get("state") == "ready" and
                       row.get("applied_revision") == row.get("asset_revision") and row.get("applied_epoch") == row.get("instance_epoch") and
                       (row["scene_identity"], row["entity"]) in keyed and
                       keyed[(row["scene_identity"], row["entity"])]["cpu_hash"] == row.get("cpu_hash")]
            if len(physics) >= minimum:
                return last
        time.sleep(0.2)
    raise TimeoutError(f"Terrain domains did not reach matching published/recorded readiness: {last}")


def SetupRun(args, root, name, expected_inputs):
    run = root / name
    run.mkdir()
    project = run / "project"
    shutil.copytree(args.fixture, project, ignore=shutil.ignore_patterns(".ailu", ".git", "Artifacts", "Build", "Saved"))
    Require(Inputs(project) == expected_inputs, "Clone authored inputs differ from the frozen source fixture")
    candidates = list(project.glob("*.ailuproject"))
    Require(len(candidates) == 1, "Fixture must contain exactly one .ailuproject file")
    user = run / "user"
    user.mkdir()
    engine = json.loads((args.repo / "Editor/EngineConfig.json").read_text(encoding="utf-8-sig"))
    engine.update(isMultiThreadRender=True, enable_graphics_job=True, _enable_async_pso_compilation=True,
                  _enable_d3d12_debug_layer=True, _enable_rdc=False, _enable_pix=False, _enable_vsync=False,
                  CaptureRecipe=False, PrewarmRecipe=False)
    editor = json.loads((args.repo / "Editor/EditorConfig.json").read_text(encoding="utf-8-sig"))
    editor.update(_window_size=[960, 540], _position=args.camera_position, _rotation=[0, 0, 0, 1],
                  _controller_rot=[args.pitch, args.yaw], _scene_path=args.scene)
    Write(user / "EngineConfig.json", engine)
    Write(user / "EditorConfig.json", editor)
    shutil.copy2(args.repo / "Editor/dock_layout.json", user / "dock_layout.json")
    (run / "temp").mkdir()
    environment = dict(os.environ, TEMP=str(run / "temp"), TMP=str(run / "temp"), PYTHONDONTWRITEBYTECODE="1",
                       AILU_D3D12_VALIDATION_REPORT=str(run / "native-validation.json"), AILU_D3D12_GBV="1")
    command = [str(args.editor), str(candidates[0]), "--engine-res-root", str(args.engine_res), "--editor-user-dir", str(user),
               "--scene", args.scene, "--dock-layout", str(user / "dock_layout.json"), "--automation-grant=all", "--fixed-delta", "0.016666667"]
    record = dict(command=command, source_fixture=str(args.fixture), source_hashes=expected_inputs, config=engine,
                  configuration_sha256={path.name: Hash(path) for path in user.iterdir()},
                  editor_sha256=Hash(args.editor), engine_path=str(EngineBinary(args.editor)), engine_sha256=Hash(EngineBinary(args.editor)),
                  configured_mt_jobs_async_pso=True, runtime_threading_introspection="not_exposed_by_IPC")
    return run, project, user, environment, command, record


def FinishProcess(process, record, run, user, timeout):
    if process.poll() is None:
        record["close_request"] = OwnedWindowClose(process.pid)
        try:
            process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()
            record["forced_termination"] = True
    record["exit_code"] = process.returncode
    log = user / "FileAppender_log.txt"
    lines = log.read_text(encoding="utf-8-sig", errors="replace").splitlines() if log.exists() else []
    record["native_log_errors"] = [line for line in lines if "[ERROR]" in line or "[FATAL]" in line]
    record["native_log_warning_count"] = sum("[WARNING]" in line or "[WARN]" in line for line in lines)
    validation_path = run / "native-validation.json"
    record["native_validation"] = json.loads(validation_path.read_text(encoding="utf-8-sig")) if validation_path.exists() else None
    valid = record["native_validation"] or {}
    editor_path = Path(record["command"][0])
    engine_path = EngineBinary(editor_path)
    record["binary_files_unchanged"] = (Hash(editor_path) == record["editor_sha256"] and str(engine_path) == record["engine_path"] and
                                         Hash(engine_path) == record["engine_sha256"])
    Require(process.returncode == 0 and not record.get("forced_termination"), "Editor did not exit normally with code zero")
    Require(record["binary_files_unchanged"], "Editor/Engine binary files changed during the acceptance run")
    Require(lines and not record["native_log_errors"], f"Editor native log is missing or contains ERROR/FATAL: {record['native_log_errors']}")
    Require(valid.get("completed") is True and valid.get("gbv") is True and valid.get("frames", 0) > 0 and valid.get("errors") == 0,
            f"Native GBV/debug-layer validation failed or is incomplete: {valid}")


def RunBatch(args, root, test_name, graphics, expected_inputs):
    run, project, user, environment, command, record = SetupRun(args, root, "batch-" + test_name.replace(".", "-"), expected_inputs)
    report = run / "batch-report.json"
    command += ["--batch", "--graphics", graphics, "--run-tests", test_name, "--report", str(report), "--timeout-seconds", "180"]
    record["scope"] = "Actual registered native batch test"
    process = None
    try:
        with (run / "stdout.log").open("wb") as stdout, (run / "stderr.log").open("wb") as stderr:
            process = subprocess.Popen(command, cwd=run, env=environment, stdout=stdout, stderr=stderr,
                                       creationflags=subprocess.CREATE_NO_WINDOW)
            record["pid"] = process.pid
            process.wait(timeout=args.process_timeout)
        Require(report.is_file(), "Native batch report is missing")
        result = json.loads(report.read_text(encoding="utf-8-sig"))
        record["batch_report"] = result
        matching = [test for test in result.get("tests", []) if test.get("name") == test_name]
        Require(result.get("status") == "passed" and len(matching) == 1 and matching[0].get("status") == "passed",
                f"Native batch test did not pass: {result}")
        if test_name == "Rendering.LitWireframeSceneCapture":
            record["limitation"] = "Existing native test captures WireFramePass before TerrainWireframe; it proves the ordinary LitWireframe pipeline only."
            record["terrain_wireframe_visual_acceptance"] = "not_run: use the independent Terrain GPU harness/capture"
        record["scenario_completed"] = True
    except Exception as error:
        record["error"] = repr(error)
    finally:
        if process:
            try:
                FinishProcess(process, record, run, user, args.exit_timeout)
            except Exception as error:
                record["shutdown_error"] = repr(error)
        record["passed"] = record.get("scenario_completed", False) and "error" not in record and "shutdown_error" not in record
        Write(run / "result.json", record)
    return record


def RunEditor(args, root, expected_inputs):
    run, project, user, environment, command, record = SetupRun(args, root, "editor-ipc", expected_inputs)
    command += ["--graphics", "hidden-compat", "--exit-after-frames", str(args.exit_after_frames)]
    process = rpc = None
    original_camera = None
    entered_play = False
    record["captures"] = {}
    try:
        with (run / "stdout.log").open("wb") as stdout, (run / "stderr.log").open("wb") as stderr:
            process = subprocess.Popen(command, cwd=run, env=environment, stdout=stdout, stderr=stderr,
                                       creationflags=subprocess.CREATE_NO_WINDOW)
            record["pid"] = process.pid
            deadline = time.monotonic() + args.startup_timeout
            session_file = project / ".ailu/editor_session.json"
            session = None
            while time.monotonic() < deadline and process.poll() is None:
                try:
                    current = json.loads(session_file.read_text(encoding="utf-8-sig"))
                    if int(current.get("pid", 0)) == process.pid:
                        session = current
                        break
                except (FileNotFoundError, json.JSONDecodeError):
                    pass
                time.sleep(0.1)
            Require(session is not None, "Editor did not publish a session belonging to the owned PID")
            record["session"] = session
            rpc = Rpc(args.repo, session["pipe_name"], run, args.rpc_timeout)
            record["startup_rpc_timeout"] = args.startup_rpc_timeout
            inventory = rpc.Call("automation.list_methods", label="startup-readiness-inventory", timeout=args.startup_rpc_timeout)
            names = {item["name"] for item in inventory.get("methods", [])}
            required = {"editor.get_state", "editor.get_scene_camera", "editor.set_scene_camera", "editor.play_mode", "editor.main_camera",
                        "render.terrain_status", "render.capture_pass", "render.capture_status", "render.capture_view", "render.capture_view_status",
                        "scene.open"}
            Require(required <= names, f"Editor is missing required real IPC methods: {sorted(required - names)}")
            original_camera = rpc.Call("editor.get_scene_camera")
            rpc.Call("editor.set_scene_camera", dict(position=args.camera_position, pitch_degrees=args.pitch, yaw_degrees=args.yaw,
                                                     aa_mode=2, sr_mode=0, snap=True, reset_history=True))
            Settle(rpc, 30)
            record["initial_editor_state"] = rpc.Call("editor.get_state")
            record["initial_terrain_status"] = TerrainReady(rpc, args.minimum_ready_terrains)
            record["captures"]["scene"] = CaptureView(rpc, run, "scene")
            record["captures"]["final"] = CapturePass(rpc, run, "final", "FinalBlit", camera_ordinal=args.camera_ordinal)
            record["captures"]["albedo"] = CapturePass(rpc, run, "albedo", "TerrainGBuffer", "_GBuffer1", 1,
                                                         output_format="dds_native", camera_ordinal=args.camera_ordinal)
            record["captures"]["depth"] = dict(transport="not_run", numeric_surface_acceptance="not_run",
                reason="Native depth attachment PNG/DDS encoders do not support this format; use the independent GPU raw-readback oracle.")
            motion = []
            for offset in (0.0, 6.0, 12.0):
                rpc.Call("editor.set_scene_camera", dict(position=[args.camera_position[0] + offset, args.camera_position[1], args.camera_position[2]],
                                                         pitch_degrees=args.pitch, yaw_degrees=args.yaw + offset / 12.0, aa_mode=2, sr_mode=0, snap=False))
                camera = Settle(rpc, 8)
                motion.append(dict(camera=camera, terrain=rpc.Call("render.terrain_status"), capture=CaptureView(rpc, run, "scene")))
            record["camera_motion_observations"] = motion
            Require(all(int(row["camera"].get("aa_mode", -1)) == 2 for row in motion), "Scene camera motion did not preserve TAA mode")
            record["captures"]["motion"] = CapturePass(rpc, run, "motion", "TerrainMotion", "_CameraMotionVector", 0,
                                                         output_format="dds_native", camera_ordinal=args.camera_ordinal)
            play = rpc.Call("editor.play_mode", dict(action="play"))
            entered_play = play.get("editor_mode") == "play"
            Require(entered_play, "Editor did not enter actual Play mode")
            Settle(rpc, 20)
            record["play_camera"] = rpc.Call("editor.main_camera", dict(aa_mode=2, sr_mode=0))
            Require(record["play_camera"]["camera_id"] != original_camera["camera_id"], "Play Game view does not have an independent Main Camera")
            record["play_terrain_status"] = TerrainReady(rpc, args.minimum_ready_terrains, collision=True)
            record["captures"]["game"] = CaptureView(rpc, run, "game")
            Require(rpc.Call("editor.play_mode", dict(action="stop")).get("editor_mode") == "edit", "Stop did not restore edit mode")
            entered_play = False
            Settle(rpc, 20)
            record["after_stop_status"] = TerrainReady(rpc, args.minimum_ready_terrains)
            if args.secondary_scene:
                rpc.Call("scene.open", dict(scene_path=args.secondary_scene))
                rpc.Call("editor.set_scene_camera", dict(position=[200.0, 180.0, -170.0], pitch_degrees=26.565, yaw_degrees=0.0,
                                                         aa_mode=2, sr_mode=0, snap=True, reset_history=True))
                Settle(rpc, 20)
                record["secondary_terrain_status"] = TerrainReady(rpc, args.secondary_ready_terrains)
                rpc.Call("scene.open", dict(scene_path=args.scene))
                rpc.Call("editor.set_scene_camera", dict(position=args.camera_position, pitch_degrees=args.pitch, yaw_degrees=args.yaw,
                                                         aa_mode=2, sr_mode=0, snap=True, reset_history=True))
                Settle(rpc, 20)
                record["reopened_terrain_status"] = TerrainReady(rpc, args.minimum_ready_terrains)
            record["scenario_completed"] = True
    except Exception as error:
        record["error"] = repr(error)
    finally:
        if rpc and process and process.poll() is None:
            try:
                if entered_play:
                    rpc.Call("editor.play_mode", dict(action="stop"), "cleanup-stop")
                rpc.Call("scene.open", dict(scene_path=args.scene), "cleanup-reopen-original-scene")
                if original_camera:
                    restore = {key: original_camera[key] for key in ("position", "pitch_degrees", "yaw_degrees", "fov_degrees", "aa_mode",
                               "sr_mode", "sr_quality", "render_scale", "projection_type", "orthographic_size", "physical_settings") if key in original_camera}
                    restore.update(snap=True, reset_history=True)
                    rpc.Call("editor.set_scene_camera", restore, "cleanup-restore-camera")
                record["cleanup_restored_runtime_state"] = True
            except Exception as error:
                record["cleanup_error"] = repr(error)
        if process:
            try:
                FinishProcess(process, record, run, user, args.exit_timeout)
            except Exception as error:
                record["shutdown_error"] = repr(error)
        record["passed"] = record.get("scenario_completed", False) and not any(key in record for key in ("error", "cleanup_error", "shutdown_error"))
        record["limits"] = ["Configured MT/jobs/asyncPSO remain enabled; IPC does not expose direct runtime thread-policy introspection.",
                            "Depth attachment transport is unavailable through native PNG/DDS encoders; independent raw GPU readback is required.",
                            "Capture transport/continuity and readable pixels are separate from geometric, material, shadow and temporal visual acceptance.",
                            "No terrain authoring mutation is applied by this driver; native GPU harness owns publication/failure/lifetime cycles.",
                            "No Player execution or pixel-level motion-vector oracle is claimed."]
        Write(run / "result.json", record)
    return record


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--editor", type=Path, required=True)
    parser.add_argument("--engine-res", type=Path)
    parser.add_argument("--fixture", type=Path, required=True)
    parser.add_argument("--scene", default="project://Scenes/Main.almap")
    parser.add_argument("--secondary-scene", default="project://Scenes/Variants.almap", help="Empty string skips the explicitly reported second-scene case")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--mode", choices=("all", "editor", "picking", "lit-wireframe"), default="all")
    parser.add_argument("--camera-position", nargs=3, type=float, default=[512.0, 350.0, -380.0])
    parser.add_argument("--pitch", type=float, default=19.29)
    parser.add_argument("--yaw", type=float, default=0.0)
    parser.add_argument("--camera-ordinal", type=int, default=0)
    parser.add_argument("--minimum-ready-terrains", type=int, default=2)
    parser.add_argument("--secondary-ready-terrains", type=int, default=3)
    parser.add_argument("--startup-timeout", type=float, default=120)
    parser.add_argument("--startup-rpc-timeout", type=float, default=60,
                        help="Read-only method inventory readiness budget after the owned pipe session is published")
    parser.add_argument("--process-timeout", type=float, default=240)
    parser.add_argument("--rpc-timeout", type=float, default=10)
    parser.add_argument("--exit-timeout", type=float, default=90)
    parser.add_argument("--exit-after-frames", type=int, default=6000)
    args = parser.parse_args()
    Require(os.name == "nt", "Editor native IPC acceptance requires Windows")
    args.repo, args.editor, args.fixture, args.output = (path.resolve() for path in (args.repo, args.editor, args.fixture, args.output))
    args.engine_res = (args.engine_res or args.repo / "Engine/Res").resolve()
    Require(args.output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()) and not args.output.exists(),
            "Use a fresh unique directory under F:/AiluEngine/TestArtifacts")
    Require(args.editor.is_file(), "Selected Editor executable is missing")
    EngineBinary(args.editor)
    args.output.mkdir(parents=True)
    source = Inputs(args.fixture)
    Write(args.output / "fixture-input-hashes.json", source)
    records = []
    if args.mode in {"all", "picking"}:
        records.append(RunBatch(args, args.output, "Rendering.TerrainPicking", "hidden-compat", source))
        Write(args.output / "results.json", records)
    if args.mode in {"all", "lit-wireframe"}:
        records.append(RunBatch(args, args.output, "Rendering.LitWireframeSceneCapture", "offscreen", source))
        Write(args.output / "results.json", records)
    if args.mode in {"all", "editor"}:
        records.append(RunEditor(args, args.output, source))
        Write(args.output / "results.json", records)
    unchanged = Inputs(args.fixture) == source
    passed = bool(records) and all(record["passed"] for record in records) and unchanged
    Write(args.output / "summary.json", dict(passed=passed, source_fixture_unchanged=unchanged, runs=len(records),
          mode=args.mode, scope="Actual selected native batch or Editor IPC view/lifecycle/transport checks; inspect each run for executed cases",
          terrain_visual_acceptance="not_run", player_runtime="not_run", artifact_root=str(args.output)))
    return 0 if passed else 1


if __name__ == "__main__":
    if sys.argv[1:] == ["--internal-rpc"]:
        RpcWorker()
    else:
        raise SystemExit(Main())
