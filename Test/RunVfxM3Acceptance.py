#!/usr/bin/env python3
"""Isolated native Editor acceptance for the M3 VFX preview/capture loop.

The runner copies a supplied VFX fixture project, starts its own Editor, and drives the
registered Automation methods over the Editor RPC pipe. Every returned PNG is saved under
the unique TestArtifacts run directory and checked as an actual decoded image.
"""

from __future__ import annotations

import argparse
import base64
import ctypes
from ctypes import wintypes
from datetime import datetime, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback

sys.dont_write_bytecode = True
os.environ.setdefault("PYTHONDONTWRITEBYTECODE", "1")

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EDITOR = Path("E:/AiluEngineIsolated/vfx-m1/artifacts/out/editor/bin/x64/debug/Editor.exe")
DEFAULT_ENGINE_RES = REPO_ROOT / "Engine/Res"
DEFAULT_IPC_ROOT = REPO_ROOT / "Tools/MemoryDiagnostics"
TASK_ARTIFACT_ROOT = Path("F:/AiluEngine/TestArtifacts/VFX/M3-20261204")
SOURCE_FIXTURE_ROOT = Path("F:/AiluEngine/TestArtifacts/VFX/M2-20261203")
FIXTURE_SCENE_URI = "project://Scenes/VfxPipelineSmoke.almap"
class AcceptanceError(RuntimeError):
    pass


def require(condition: bool, message: str) -> None:
    if not condition:
        raise AcceptanceError(message)


def canonical(path: Path) -> Path:
    return path.expanduser().resolve(strict=False)


def is_within(path: Path, parent: Path) -> bool:
    try:
        canonical(path).relative_to(canonical(parent))
        return True
    except ValueError:
        return False


def write_json(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def append_jsonl(path: Path, value: object) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("a", encoding="utf-8", newline="\n") as stream:
        stream.write(json.dumps(value, ensure_ascii=False, separators=(",", ":")) + "\n")
        stream.flush()


def utc_now() -> str:
    return datetime.now(timezone.utc).isoformat()


def process_image_path(pid: int) -> Path:
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel32.OpenProcess.restype = wintypes.HANDLE
    kernel32.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR,
                                                    ctypes.POINTER(wintypes.DWORD)]
    kernel32.QueryFullProcessImageNameW.restype = wintypes.BOOL
    handle = kernel32.OpenProcess(0x1000, False, pid)
    if not handle:
        raise OSError(ctypes.get_last_error(), "OpenProcess failed")
    try:
        size = wintypes.DWORD(32768)
        buffer = ctypes.create_unicode_buffer(size.value)
        if not kernel32.QueryFullProcessImageNameW(handle, 0, buffer, ctypes.byref(size)):
            raise OSError(ctypes.get_last_error(), "QueryFullProcessImageNameW failed")
        return canonical(Path(buffer.value))
    finally:
        kernel32.CloseHandle(handle)


def start_hidden_process(command: list[str], cwd: Path, stdout, stderr) -> subprocess.Popen:
    kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel32.SetErrorMode.argtypes = [wintypes.UINT]
    kernel32.SetErrorMode.restype = wintypes.UINT
    kernel32.SetErrorMode(0x8003)
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 0
    return subprocess.Popen(command, cwd=cwd, stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr,
                            startupinfo=startup, creationflags=subprocess.CREATE_NO_WINDOW)


class RpcClient:
    def __init__(self, pipe_name: str, ipc_root: Path, log_path: Path):
        sys.path.insert(0, str(ipc_root))
        from capture.engine_ipc import InvokeAutomationPipe

        self._invoke = InvokeAutomationPipe
        self._pipe_name = pipe_name
        self._log_path = log_path

    def call(self, method: str, arguments: dict | None = None, timeout_ms: int = 30000,
             expect_success: bool = True) -> dict:
        arguments = arguments or {}
        response = self._invoke(self._pipe_name, method, arguments, timeout_ms)
        result = response.get("result")
        append_jsonl(self._log_path, {
            "utc": utc_now(), "method": method, "arguments": arguments,
            "connected": response.get("connected"), "reason": response.get("reason"),
            "result": self._without_images(result),
        })
        if not response.get("connected"):
            raise AcceptanceError(f"RPC transport failed for {method}: {response.get('reason')}")
        if response.get("reason") is not None and expect_success:
            raise AcceptanceError(f"RPC failed for {method}: {response['reason']}")
        require(isinstance(result, dict), f"RPC {method} returned no object")
        if expect_success:
            require(response.get("reason") is None, f"RPC failed for {method}: {response.get('reason')}")
            return result
        require(response.get("reason") is not None, f"{method} unexpectedly succeeded: {result}")
        return result

    @classmethod
    def _without_images(cls, value: object) -> object:
        if isinstance(value, dict):
            return {key: ("<base64 omitted; saved separately>" if key in {"image_base64", "data_base64", "base64"}
                          else cls._without_images(item)) for key, item in value.items()}
        if isinstance(value, list):
            return [cls._without_images(item) for item in value]
        return value


def validate_args(args: argparse.Namespace) -> tuple[Path, Path, Path]:
    require(os.name == "nt", "native Editor M3 acceptance requires Windows")
    try:
        from PIL import Image  # noqa: F401
    except ImportError as error:
        raise AcceptanceError("Pillow is required for real PNG decoding; install it before starting Editor") from error
    source_project_file = canonical(args.project)
    output_root = canonical(args.output)
    editor = canonical(args.editor)
    engine_res = canonical(args.engine_res)
    ipc_root = canonical(args.ipc_root)
    require(source_project_file.suffix.lower() == ".ailuproject" and source_project_file.is_file(),
            "--project must point to an existing .ailuproject fixture")
    require(is_within(source_project_file, SOURCE_FIXTURE_ROOT), f"source fixture must stay under {SOURCE_FIXTURE_ROOT}")
    require(is_within(output_root, TASK_ARTIFACT_ROOT) and output_root != canonical(TASK_ARTIFACT_ROOT),
            f"--output must be a unique run directory under {TASK_ARTIFACT_ROOT}")
    require(not output_root.exists(), f"--output must be a fresh unique run directory: {output_root}")
    require(300 <= args.exit_after_frames <= 36000, "--exit-after-frames must stay within [300,36000]")
    require(editor.is_file(), f"Editor executable is missing: {editor}")
    require(engine_res.is_dir(), f"engine resource root is missing: {engine_res}")
    require((ipc_root / "capture/engine_ipc.py").is_file(), "engine_ipc.py helper is missing")
    return source_project_file, output_root, editor


def copy_fixture(source_project: Path, output_root: Path) -> tuple[Path, Path]:
    output_root.mkdir(parents=True, exist_ok=False)
    source_root = source_project.parent
    for item in source_root.rglob("*"):
        require(not item.is_symlink(), f"fixture contains a symlink; refusing to copy outside its root: {item}")
    project_root = output_root / "project"
    shutil.copytree(source_root, project_root, ignore=shutil.ignore_patterns("Saved", "Build", "Intermediate", ".ailu"))
    copied_project = project_root / source_project.name
    require(copied_project.is_file(), "fixture project descriptor was not copied")
    saved_root = project_root / "Saved"
    saved_root.mkdir(parents=True, exist_ok=True)
    editor_user = output_root / "editor-user"
    editor_user.mkdir()
    return copied_project, editor_user


def wait_for_session(process: subprocess.Popen, session_path: Path) -> dict:
    deadline = time.monotonic() + 120.0
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise AcceptanceError(f"Editor exited before publishing its RPC session: {process.returncode}")
        if session_path.is_file():
            try:
                session = json.loads(session_path.read_text(encoding="utf-8-sig"))
            except (OSError, json.JSONDecodeError):
                time.sleep(0.2)
                continue
            if session.get("pipe_name") and session.get("pid"):
                return session
        time.sleep(0.2)
    raise TimeoutError("Editor RPC session did not become available")


def capture_read_png(rpc: RpcClient, capture_id: str, frame_index: int, output: Path) -> dict:
    payload = rpc.call("vfx.capture_read", {"capture_id": capture_id, "frame_index": frame_index})
    frame = payload.get("frame", payload)
    encoded = frame.get("image_base64", frame.get("data_base64", frame.get("base64")))
    require(isinstance(encoded, str) and encoded, f"capture frame {frame_index} has no readable base64 PNG")
    image_bytes = base64.b64decode(encoded, validate=True)
    require(len(image_bytes) >= 64 and image_bytes.startswith(b"\x89PNG\r\n\x1a\n"),
            f"capture frame {frame_index} is not a PNG")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(image_bytes)
    from PIL import Image, ImageStat

    with Image.open(output) as image:
        image.load()
        require(image.format == "PNG", f"capture frame {frame_index} did not decode as PNG")
        stats = ImageStat.Stat(image.convert("RGBA"))
        analysis = {
            "path": str(output), "sha256": hashlib.sha256(image_bytes).hexdigest(),
            "width": image.width, "height": image.height, "mode": image.mode,
            "channel_mean": stats.mean, "channel_stddev": stats.stddev,
            "mime_type": frame.get("mime_type"),
        }
    require(analysis["width"] > 0 and analysis["height"] > 0, "captured PNG dimensions are empty")
    frame_metadata = {key: value for key, value in frame.items()
                      if key not in {"image_base64", "data_base64", "base64", "png_base64"}}
    return {"frame": frame_metadata, "image": analysis}


def compare_png_pixels(first_path: Path, second_path: Path) -> dict:
    from PIL import Image, ImageChops

    first = Image.open(first_path).convert("RGBA")
    second = Image.open(second_path).convert("RGBA")
    require(first.size == second.size, f"image dimensions differ: {first.size} and {second.size}")
    difference = ImageChops.difference(first, second)
    changed_pixels = 0
    total_delta = 0
    for left, right in zip(first.getdata(), second.getdata()):
        delta = max(abs(left[channel] - right[channel]) for channel in range(3))
        if delta > 3:
            changed_pixels += 1
        total_delta += sum(abs(left[channel] - right[channel]) for channel in range(3))
    return {"max_channel_delta": max(channel[1] for channel in difference.getextrema()),
            "changed_pixels_over_3": changed_pixels, "mean_rgb_absolute_delta": total_delta / (first.width * first.height * 3)}


def wait_capture(rpc: RpcClient, capture_id: str, timeout_seconds: float = 120.0) -> dict:
    deadline = time.monotonic() + timeout_seconds
    history = []
    while time.monotonic() < deadline:
        status = rpc.call("vfx.capture_status", {"capture_id": capture_id})
        history.append(status)
        state = status.get("state")
        if state in {"completed", "failed", "cancelled"}:
            require(state == "completed", f"VFX capture {capture_id} ended in {state}: {status}")
            return {"status": status, "history": history}
        time.sleep(0.1)
    raise TimeoutError(f"VFX capture {capture_id} timed out; last status={history[-1] if history else None}")


def wait_seek(rpc: RpcClient, session_id: int, requested_time: float, fixed_step: float = 1.0 / 60.0,
              timeout_seconds: float = 30.0) -> tuple[dict, dict]:
    deadline = time.monotonic() + timeout_seconds
    last_status, last_snapshot = {}, {}
    target_tick = -1
    reported_fixed_step = fixed_step
    while time.monotonic() < deadline:
        last_status = rpc.call("vfx.preview_status", {"session_id": session_id})
        last_snapshot = rpc.call("vfx.inspect_runtime", {"session_id": session_id})
        step_value = last_snapshot.get("fixed_step", last_status.get("fixed_step", fixed_step))
        reported_fixed_step = float(step_value)
        require(math.isfinite(reported_fixed_step) and reported_fixed_step > 0.0,
                f"preview returned an invalid fixed_step: status={last_status}, snapshot={last_snapshot}")
        target_tick = int((requested_time / reported_fixed_step) + 1e-6)
        current_tick = int(last_snapshot.get("tick", -1))
        reported_requested_time = float(last_snapshot.get("requested_time", last_status.get("requested_time", float("nan"))))
        actual_time = float(last_snapshot.get("actual_time", last_status.get("actual_time", float("nan"))))
        time_tolerance = max(1e-6, reported_fixed_step * 1e-4)
        quantized_time_matches = math.isfinite(actual_time) and abs(actual_time - current_tick * reported_fixed_step) <= time_tolerance
        request_time_matches = math.isfinite(reported_requested_time) and abs(reported_requested_time - requested_time) <= 1e-6
        requested_time_quantizes = math.isfinite(actual_time) and actual_time <= requested_time + 1e-6 and \
            requested_time - actual_time < reported_fixed_step + 1e-5
        if current_tick == target_tick and quantized_time_matches and request_time_matches and requested_time_quantizes and \
                last_status.get("seek_state") in {None, "completed", "idle"}:
            return last_status, last_snapshot
        if last_status.get("state") in {"failed", "cancelled", "closed"}:
            break
        time.sleep(0.05)
    raise TimeoutError(f"preview seek did not settle at t={requested_time} fixed_step={reported_fixed_step} "
                       f"tick={target_tick}: status={last_status}, snapshot={last_snapshot}")


def error_code(result: dict) -> str:
    error = result.get("error", {})
    return str(error.get("code", "")) if isinstance(error, dict) else ""


def expect_error(rpc: RpcClient, method: str, arguments: dict, expected_code: str | None = None) -> dict:
    result = rpc.call(method, arguments, expect_success=False)
    code = error_code(result)
    require(result.get("success") is False and code, f"{method} did not return structured error data: {result}")
    if expected_code:
        require(code == expected_code, f"{method} error code was {code!r}, expected {expected_code!r}: {result}")
    return result


def capture_times(rpc: RpcClient, session_id: int, times: list[float], image_dir: Path) -> dict:
    queued = rpc.call("vfx.capture", {"session_id": session_id, "times": times})
    capture_id = queued.get("capture_id")
    require(isinstance(capture_id, int) and capture_id > 0, f"vfx.capture returned no numeric capture_id: {queued}")
    status = wait_capture(rpc, capture_id)
    manifest = status["status"].get("manifest", queued.get("manifest", {}))
    require(isinstance(manifest, list) and len(manifest) == len(times),
            f"completed capture manifest does not map each requested sample to a frame: {manifest}")
    frames = manifest
    count = len(frames)
    images = [capture_read_png(rpc, capture_id, index, image_dir / f"{capture_id}-{index:02d}.png")
              for index in range(count)]
    for index, (requested_time, metadata, image) in enumerate(zip(times, frames, images)):
        read_metadata = image["frame"]
        require(int(metadata.get("tick", -1)) == int(read_metadata.get("tick", -2)) and
                int(metadata.get("frame_index", index)) == index,
                f"capture manifest/read frame identity mismatch at index {index}: {metadata}, {read_metadata}")
        require(abs(float(metadata.get("requested_time", -1.0)) - requested_time) <= 1e-6,
                f"capture manifest lost requested time ordering at index {index}: {metadata}")
        fixed_step = float(read_metadata.get("fixed_step", 1.0 / 60.0))
        expected_tick = int(requested_time / fixed_step + 1e-6)
        require(int(read_metadata.get("tick", -1)) == expected_tick,
                f"frame {index} tick does not match requested time: expected={expected_tick}, frame={read_metadata}")
        actual_time = float(read_metadata.get("actual_time", -2.0))
        require(abs(float(read_metadata.get("requested_time", -1.0)) - requested_time) <= 1e-6 and
                actual_time <= requested_time + 1e-6 and requested_time - actual_time < fixed_step + 1e-5,
                f"frame {index} time does not agree with its quantized tick: requested={requested_time}, frame={read_metadata}")
        diagnostics = read_metadata.get("diagnostics", {})
        require(int(diagnostics.get("tick", -1)) == expected_tick,
                f"frame {index} diagnostics are not aligned with its simulation tick: {diagnostics}")
    return {"queued": queued, "capture_id": capture_id, "status": status, "manifest": manifest, "images": images}


def stable_runtime_summary(snapshot: dict) -> dict:
    """Keep deterministic simulation fields and omit render-frame/timing observations."""
    keys = ("tick", "requested_time", "actual_time", "fixed_step", "asset_revision", "snapshot_revision")
    summary = {key: snapshot[key] for key in keys if key in snapshot}
    diagnostics = snapshot.get("diagnostics")
    if isinstance(diagnostics, dict):
        diagnostic_keys = ("available", "source", "state", "component_enabled", "simulation_time", "tick", "asset_guid",
                           "asset_revision", "snapshot_revision", "playback_speed", "alive", "spawn_requested", "spawn_scope",
                           "spawned", "died", "dropped_spawn", "peak_alive", "allocated_bytes", "particle_stride",
                           "invalid_particles", "invalid_inputs", "budget_dropped_steps", "dropped_time", "emitters")
        summary["diagnostics"] = {key: diagnostics[key] for key in diagnostic_keys if key in diagnostics}
    observation = snapshot.get("observation")
    if isinstance(observation, dict):
        observation_keys = ("available", "source", "sampled", "nonfinite_count", "bounds", "velocity_min", "velocity_max",
                            "size_min", "size_max", "color_min", "color_max", "alpha_min", "alpha_max", "age_min", "age_max",
                            "lifetime_min", "lifetime_max")
        summary["observation"] = {key: observation[key] for key in observation_keys if key in observation}
    return summary


def runtime_diagnostics(snapshot: dict) -> dict:
    diagnostics = snapshot.get("diagnostics")
    require(isinstance(diagnostics, dict), f"runtime response omitted diagnostics: {snapshot}")
    return diagnostics


def runtime_observation(snapshot: dict) -> dict:
    observation = snapshot.get("observation")
    require(isinstance(observation, dict), f"runtime response omitted observation: {snapshot}")
    return observation


def require_capture_asset_revisions(capture: dict, asset_state: dict, label: str) -> None:
    expected_asset_revision = int(asset_state.get("revision", -1))
    expected_snapshot_revision = int(asset_state.get("snapshot_revision", -1))
    require(expected_asset_revision >= 0 and expected_snapshot_revision >= 0,
            f"{label} asset.inspect omitted revision tokens: {asset_state}")
    manifest = capture.get("manifest", [])
    require(isinstance(manifest, list) and manifest, f"{label} capture has no per-frame manifest: {capture}")
    for index, metadata in enumerate(manifest):
        require(int(metadata.get("asset_revision", -1)) == expected_asset_revision and
                int(metadata.get("snapshot_revision", -1)) == expected_snapshot_revision,
                f"{label} manifest frame {index} is not pinned to its asset revisions: {metadata}, asset={asset_state}")
        frame = capture["images"][index]["frame"]
        require(int(frame.get("asset_revision", -1)) == expected_asset_revision and
                int(frame.get("snapshot_revision", -1)) == expected_snapshot_revision,
                f"{label} read frame {index} is not pinned to its asset revisions: {frame}, asset={asset_state}")


def scene_observation(rpc: RpcClient) -> dict:
    observed = rpc.call("editor.observe", {"max_entities": 128, "max_logs": 0})
    scene = observed.get("scene", {})
    camera = rpc.call("editor.get_scene_camera")
    camera.pop("frame", None)
    return {"scene": {key: scene.get(key) for key in ("guid", "structure_revision", "edit_revision", "entity_count")},
            "selection": observed.get("selection", []), "camera": camera,
            "editor_mode": observed.get("editor_mode"), "project_path": observed.get("project_path")}


def set_scene_camera_baseline(rpc: RpcClient) -> dict:
    camera_set = rpc.call("editor.set_scene_camera", {
        "position": [0.0, 1.0, -6.0],
        "pitch_degrees": 0.0,
        "yaw_degrees": 0.0,
        "fov_degrees": 45.0,
        "aa_mode": 0,
        "projection_type": 1,
        "physical_settings": {
            "lens_projection_mode": 0,
            "exposure_mode": 0,
            "exposure_compensation_ev": 0.0,
        },
        "snap": True,
    })
    set_frame = int(camera_set.get("frame", -1))
    require(set_frame >= 0, f"editor.set_scene_camera returned no frame index: {camera_set}")
    deadline = time.monotonic() + 10.0
    settled = {}
    while time.monotonic() < deadline:
        settled = rpc.call("editor.get_scene_camera")
        if int(settled.get("frame", -1)) >= set_frame + 2:
            break
        time.sleep(0.05)
    require(int(settled.get("frame", -1)) >= set_frame + 2,
            f"SceneView camera did not remain stable for two frames after snap: set={camera_set}, current={settled}")
    require(settled.get("position") == [0.0, 1.0, -6.0] and settled.get("target_position") == [0.0, 1.0, -6.0] and
            abs(float(settled.get("pitch_degrees", 999.0))) <= 1e-6 and
            abs(float(settled.get("yaw_degrees", 999.0))) <= 1e-6 and
            abs(float(settled.get("fov_degrees", 0.0)) - 45.0) <= 1e-5 and
            int(settled.get("aa_mode", -1)) == 0 and int(settled.get("projection_type", -1)) == 1,
            f"SceneView camera did not reach the deterministic axis-aligned baseline: {settled}")
    physical = settled.get("physical_settings", {})
    require(isinstance(physical, dict) and int(physical.get("lens_projection_mode", -1)) == 0 and
            int(physical.get("exposure_mode", -1)) == 0 and
            abs(float(physical.get("exposure_compensation_ev", float("nan")))) <= 1e-6,
            f"SceneView camera physical exposure is not Legacy EV 0: {physical}")
    return {"set_result": camera_set, "settled_after_two_frames": settled}


def run_read_only_probe(copied_project: Path, editor_user: Path, editor_exe: Path, engine_res: Path,
                        ipc_root: Path, asset_guid: str, output_root: Path) -> dict:
    session_path = copied_project.parent / ".ailu/editor_session.json"
    if session_path.exists():
        session_path.unlink()
    stdout_path, stderr_path = output_root / "readonly-editor.stdout.log", output_root / "readonly-editor.stderr.log"
    command = [str(editor_exe), str(copied_project), "--graphics", "offscreen", "--scene", FIXTURE_SCENE_URI,
               "--engine-res-root", str(engine_res), "--editor-user-dir", str(editor_user), "--automation-grant", "read_only",
               "--exit-after-frames", "360"]
    report: dict = {"command": command}
    process = None
    try:
        with stdout_path.open("wb") as stdout, stderr_path.open("wb") as stderr:
            process = start_hidden_process(command, editor_user, stdout, stderr)
            session = wait_for_session(process, session_path)
            require(int(session["pid"]) == process.pid and process_image_path(process.pid) == canonical(editor_exe),
                    "read-only Editor session does not belong to the executable started by this runner")
            require(canonical(Path(session.get("project_path", ""))) == canonical(copied_project.parent),
                    "read-only Editor RPC session opened a different project")
            rpc = RpcClient(str(session["pipe_name"]), ipc_root, output_root / "readonly-rpc.jsonl")
            methods = methods_by_name(rpc)
            required = {"vfx.preview", "vfx.patch", "asset.inspect"}
            require(required <= methods.keys(), f"read-only Editor omitted required VFX tools: {sorted(required - methods.keys())}")
            report["asset_inspect"] = rpc.call("asset.inspect", {"asset_guid": asset_guid})
            report["preview_create_denied"] = expect_error(
                rpc, "vfx.preview", {"action": "create", "asset_guid": asset_guid, "seed": 41,
                                      "resolution": [256, 256], "camera": "auto_fit"}, "permission_denied")
            state = report["asset_inspect"]
            snapshot_revision_loaded = "snapshot_revision" in state
            expected_snapshot_revision = int(state.get("snapshot_revision", 0))
            report["asset_snapshot_revision"] = {
                "loaded": snapshot_revision_loaded,
                "value": expected_snapshot_revision,
                "lazy_metadata_only": not snapshot_revision_loaded,
            }
            report["patch_denied"] = expect_error(
                rpc, "vfx.patch", {"asset_guid": asset_guid, "expected_revision": int(state["revision"]),
                                    "expected_snapshot_revision": expected_snapshot_revision, "operations": []},
                "permission_denied")
            report["status"] = "PASS_READ_ONLY_DENIAL"
    except Exception as error:
        report["status"] = "FAIL"
        report["error"] = f"{type(error).__name__}: {error}"
        report["traceback"] = traceback.format_exc()
    finally:
        if process is not None and process.poll() is None:
            try:
                process.wait(timeout=600.0)
            except subprocess.TimeoutExpired:
                report["exit_after_frames_timeout"] = True
                if process_image_path(process.pid) == canonical(editor_exe):
                    process.terminate()
                    process.wait(timeout=5.0)
                    report["forced_termination_owned_pid_only"] = True
        report["exit_code"] = process.poll() if process is not None else None
        report["stdout"] = str(stdout_path)
        report["stderr"] = str(stderr_path)
        write_json(output_root / "readonly-permission-probe.json", report)
    return report


def methods_by_name(rpc: RpcClient) -> dict[str, dict]:
    result = rpc.call("automation.list_methods")
    methods = result.get("methods", [])
    require(isinstance(methods, list), f"automation.list_methods returned no method inventory: {result}")
    return {entry.get("name"): entry for entry in methods if isinstance(entry, dict)}


def check_schema(methods: dict[str, dict], report: dict) -> None:
    required = {"asset.create", "asset.inspect", "vfx.describe", "vfx.validate", "vfx.patch", "vfx.preview", "vfx.preview_status",
                "vfx.capture", "vfx.capture_status", "vfx.capture_read", "vfx.capture_cancel", "vfx.inspect_runtime",
                "vfx.sample"}
    missing = sorted(required - methods.keys())
    require(not missing, f"Editor did not register the complete M3 method set: {missing}")
    report["tool_schemas"] = {name: methods[name] for name in sorted(required)}


def run(args: argparse.Namespace) -> dict:
    source_project, output_root, editor_exe = validate_args(args)
    copied_project, editor_user = copy_fixture(source_project, output_root)
    capture_root = output_root / "captures"
    capture_root.mkdir()
    rpc_log = output_root / "rpc.jsonl"
    stdout_path, stderr_path = output_root / "editor.stdout.log", output_root / "editor.stderr.log"
    command = [str(editor_exe), str(copied_project), "--graphics", "offscreen", "--scene", FIXTURE_SCENE_URI,
               "--engine-res-root", str(canonical(args.engine_res)), "--editor-user-dir", str(editor_user),
               "--automation-grant", "safe_write,external_effect", "--exit-after-frames", str(args.exit_after_frames)]
    result: dict = {"status": "RUNNING", "started_utc": utc_now(), "project": str(copied_project),
                    "output_root": str(output_root), "editor": str(editor_exe), "command": command,
                    "rpc_log": str(rpc_log), "images": [], "cleanup": {}}
    process = None
    rpc = None
    failure = None
    try:
        with stdout_path.open("wb") as stdout, stderr_path.open("wb") as stderr:
            process = start_hidden_process(command, editor_user, stdout, stderr)
            result["pid"] = process.pid
            session_path = copied_project.parent / ".ailu/editor_session.json"
            session = wait_for_session(process, session_path)
            require(int(session["pid"]) == process.pid, "Editor session PID does not match our launched process")
            require(canonical(Path(session["project_path"])) == canonical(copied_project.parent),
                    "Editor RPC session opened a different project")
            require(process_image_path(process.pid) == canonical(editor_exe), "Editor process image differs from selected executable")
            result["session"] = {key: session.get(key) for key in ("pid", "session_id", "pipe_name", "project_path", "editor_version")}
            rpc = RpcClient(str(session["pipe_name"]), canonical(args.ipc_root), rpc_log)

            methods = methods_by_name(rpc)
            check_schema(methods, result)
            result["scene_camera_baseline"] = set_scene_camera_baseline(rpc)
            state_before = rpc.call("editor.get_state")
            require(state_before.get("editor_mode") == "edit", f"Editor did not start in Edit mode: {state_before}")
            result["editor_state_before"] = state_before
            observation_before = scene_observation(rpc)
            result["editor_observation_before"] = observation_before
            undo_empty_before = expect_error(rpc, "editor.undo", {})
            require("nothing to undo" in str(undo_empty_before.get("error", {}).get("message", "")).lower(),
                    f"isolated fixture unexpectedly has an undo entry before preview: {undo_empty_before}")
            scene = rpc.call("scene.query_entities", {"offset": 0, "limit": 100})
            scene_membership = sorted((str(item.get("entity_guid", "")), str(item.get("name", "")))
                                      for item in scene.get("items", []))
            result["scene_before"] = {"scene_guid": scene.get("scene_guid"), "membership": scene_membership}
            fixture_assets = canonical(args.fixture_assets) if args.fixture_assets else source_project.parent / "Assets/Vfx"
            source_asset_path = fixture_assets / "Fountain.alasset"
            require(source_asset_path.is_file(), f"Fountain VFX fixture is missing: {source_asset_path}")
            fixture_doc = json.loads(source_asset_path.read_text(encoding="utf-8-sig"))
            body = json.loads(fixture_doc["_body"])
            body["emitters"][0]["initialize"]["size"] = [0.45, 0.45]
            source_uri = "project://VfxM3/Smoke.alasset"
            created = rpc.call("asset.create", {"kind": "vfx", "asset_path": source_uri, "vfx": body})
            asset_guid = str(created.get("asset_guid", ""))
            require(asset_guid, f"asset.create did not return an asset GUID: {created}")
            asset_state = rpc.call("asset.inspect", {"asset_guid": asset_guid})
            report: dict = {"asset_create": created, "asset_initial": asset_state}
            result["workflow"] = report
            revision = int(asset_state.get("revision", -1))
            snapshot_revision = int(asset_state.get("snapshot_revision", -1))
            require(revision >= 0 and snapshot_revision >= 0, f"asset.inspect omitted revision tokens: {asset_state}")

            resolution = [256, 256]
            fixed_camera = {"camera": "fixed", "camera_position": [0.0, 1.0, -6.0],
                            "camera_target": [0.0, 1.0, 0.0], "camera_fov": 45.0}
            session_args = {"action": "create", "asset_guid": asset_guid, "seed": 41, "resolution": resolution,
                            "background": "dark", "fixed_step": 1.0 / 60.0, "playback_speed": 1.0, **fixed_camera}
            preview = rpc.call("vfx.preview", session_args)
            session_id = preview.get("session_id")
            require(isinstance(session_id, int) and session_id > 0,
                    f"vfx.preview create returned no numeric session_id: {preview}")
            report["preview_create"] = preview
            report["invalid_preview_arguments"] = {
                "unknown_field": expect_error(rpc, "vfx.preview", {"action": "seek", "session_id": session_id,
                                                                     "time": 0.0, "unknown_field": 1}),
                "negative_time": expect_error(rpc, "vfx.preview", {"action": "seek", "session_id": session_id, "time": -0.1}),
                "time_over_budget": expect_error(rpc, "vfx.preview", {"action": "seek", "session_id": session_id, "time": 30.1}),
                "resolution_over_budget": expect_error(rpc, "vfx.preview", {"action": "create", "asset_guid": asset_guid,
                                                                              "seed": 41, "resolution": [8192, 8192],
                                                                              "camera": "auto_fit", "background": "dark"}),
                "playback_speed_over_budget": expect_error(rpc, "vfx.preview",
                                                             {**session_args, "playback_speed": 64.1}, "invalid_argument"),
            }
            second_preview = rpc.call("vfx.preview", session_args)
            second_session_id = second_preview.get("session_id")
            require(isinstance(second_session_id, int) and second_session_id > 0,
                    f"second preview session failed below the documented session cap: {second_preview}")
            cap_error = expect_error(rpc, "vfx.preview", session_args)
            report["session_limit"] = {"active_session_ids": [session_id, second_session_id], "third_create_rejected": cap_error}
            rpc.call("vfx.preview", {"action": "close", "session_id": second_session_id})
            initial_inspect = rpc.call("vfx.inspect_runtime", {"session_id": session_id})
            require(runtime_diagnostics(initial_inspect).get("available") is True,
                    f"preview diagnostics unavailable: {initial_inspect}")
            report["inspect_initial"] = initial_inspect

            first_seek = rpc.call("vfx.preview", {"action": "seek", "session_id": session_id, "time": 0.3})
            report["seek_direct"] = first_seek
            first_seek_status, direct_stats = wait_seek(rpc, session_id, 0.3)
            report["seek_direct_settled"] = first_seek_status
            direct_samples = rpc.call("vfx.sample", {"session_id": session_id, "emitter_id": body["emitters"][0]["id"],
                                                       "max_samples": 32,
                                                       "attributes": ["position", "velocity", "age", "lifetime", "size", "color"]})
            direct_capture = capture_times(rpc, session_id, [0.3], capture_root / "determinism/direct")
            report["capture_direct"] = direct_capture
            report["inspect_direct"] = direct_stats
            report["sample_direct"] = direct_samples
            forward_seek = rpc.call("vfx.preview", {"action": "seek", "session_id": session_id, "time": 2.0})
            forward_status, _ = wait_seek(rpc, session_id, 2.0)
            backward_seek = rpc.call("vfx.preview", {"action": "seek", "session_id": session_id, "time": 0.3})
            backward_status, _ = wait_seek(rpc, session_id, 0.3)
            report["seek_forward_then_backward"] = {"forward": forward_seek, "backward": backward_seek}
            report["seek_settled"] = {"forward": forward_status, "backward": backward_status}
            repeated_stats = rpc.call("vfx.inspect_runtime", {"session_id": session_id})
            repeated_samples = rpc.call("vfx.sample", {"session_id": session_id, "emitter_id": body["emitters"][0]["id"],
                                                         "max_samples": 32,
                                                         "attributes": ["position", "velocity", "age", "lifetime", "size", "color"]})
            first_again = capture_times(rpc, session_id, [0.3], capture_root / "determinism/repeated")
            report["capture_repeat"] = first_again
            report["inspect_repeat"] = repeated_stats
            report["sample_repeat"] = repeated_samples
            direct_frame_tick = direct_capture["images"][0]["frame"].get("tick", direct_stats.get("tick"))
            repeated_frame_tick = first_again["images"][0]["frame"].get("tick", repeated_stats.get("tick"))
            direct_stats_tick = runtime_diagnostics(direct_stats).get("tick")
            repeated_stats_tick = runtime_diagnostics(repeated_stats).get("tick")
            require(direct_frame_tick == repeated_frame_tick == direct_stats_tick == repeated_stats_tick,
                    f"direct and replay seek ticks differ: direct={direct_frame_tick}, repeated={repeated_frame_tick}, "
                    f"stats=({direct_stats_tick},{repeated_stats_tick})")
            for label, snapshot in (("direct", direct_stats), ("repeated", repeated_stats)):
                observation = runtime_observation(snapshot)
                require(observation.get("available") is True and isinstance(observation.get("bounds"), dict) and
                        int(observation.get("nonfinite_count", -1)) == 0,
                        f"{label} deterministic summary lacks finite observed bounds: {observation}")
            require(stable_runtime_summary(direct_stats) == stable_runtime_summary(repeated_stats),
                    "same revision/seed/tick simulation summaries changed after seeking back from t=2.0")
            require(direct_samples == repeated_samples, "same revision/seed/tick particle samples changed after replay")
            report_diff = compare_png_pixels(direct_capture["images"][0]["image"]["path"],
                                             first_again["images"][0]["image"]["path"])
            require(report_diff["max_channel_delta"] <= 3,
                    f"same-seed/tick image exceeds 3/255 tolerance: {report_diff}")
            report["determinism"] = {"same_seed_revision_tick": True,
                                      "first_sha256": direct_capture["images"][0]["image"]["sha256"],
                                      "repeat_sha256": first_again["images"][0]["image"]["sha256"],
                                      "pixel_comparison": report_diff}
            undo_empty_after_preview = expect_error(rpc, "editor.undo", {})
            require("nothing to undo" in str(undo_empty_after_preview.get("error", {}).get("message", "")).lower(),
                    f"preview controls or captures added an undo entry: {undo_empty_after_preview}")
            report["undo_history_isolation"] = {"before_preview": undo_empty_before, "after_preview": undo_empty_after_preview,
                                                "no_entry_before_or_after": True}
            observation_after_preview = scene_observation(rpc)
            require(observation_after_preview == observation_before,
                    f"preview changed scene revisions, selection, active camera, mode, or project: before={observation_before}, "
                    f"after={observation_after_preview}")
            report["editor_observation_after_preview"] = observation_after_preview

            sequence_a = capture_times(rpc, session_id, [0.8], capture_root / "baseline")
            report["capture_baseline"] = sequence_a

            emitter = body["emitters"][0]
            emitter_id = emitter["id"]
            bad_colors = [{"t": 0.0, "color": [0.25, 0.7, 1.0, 0.0]},
                          {"t": 1.0, "color": [0.1, 0.3, 1.0, 0.0]}]
            operations = [{"op": "set", "emitter_id": emitter_id, "path": "update.color_over_lifetime", "value": bad_colors}]
            patched_bad = rpc.call("vfx.patch", {"asset_guid": asset_guid, "expected_revision": revision,
                                                   "expected_snapshot_revision": snapshot_revision, "operations": operations})
            report["patch_defect"] = patched_bad
            new_revision = int(patched_bad.get("new_revision", patched_bad.get("revision", -1)))
            new_snapshot = int(patched_bad.get("new_snapshot_revision", patched_bad.get("snapshot_revision", -1)))
            require(new_revision > revision and new_snapshot > snapshot_revision, f"patch did not publish a new asset revision: {patched_bad}")
            stale = rpc.call("vfx.preview_status", {"session_id": session_id})
            report["old_session_after_patch"] = stale
            require(stale.get("stale") is True or stale.get("state") == "stale",
                    f"asset publication did not mark the pinned preview session stale: {stale}")
            rpc.call("vfx.preview", {"action": "close", "session_id": session_id})

            bad_preview = rpc.call("vfx.preview", {"action": "create", "asset_guid": asset_guid, "seed": 41,
                                                     "resolution": resolution, "background": "dark",
                                                     "fixed_step": 1.0 / 60.0, **fixed_camera})
            bad_session = bad_preview.get("session_id")
            require(isinstance(bad_session, int) and bad_session > 0,
                    f"could not create preview for patched asset: {bad_preview}")
            bad_seek = rpc.call("vfx.preview", {"action": "seek", "session_id": bad_session, "time": 0.8})
            bad_seek_status, _ = wait_seek(rpc, bad_session, 0.8)
            bad_inspect = rpc.call("vfx.inspect_runtime", {"session_id": bad_session})
            bad_asset_inspect = rpc.call("asset.inspect", {"asset_guid": asset_guid})
            report["inspect_defect"] = bad_inspect
            report["asset_inspect_defect"] = bad_asset_inspect
            report["seek_defect"] = {"result": bad_seek, "status": bad_seek_status}
            bad_diagnostics = runtime_diagnostics(bad_inspect)
            bad_observation = runtime_observation(bad_inspect)
            require(bad_diagnostics.get("available") is True and int(bad_diagnostics.get("alive", 0)) > 0,
                    f"defect inspection cannot distinguish invisible live particles from no simulation: {bad_inspect}")
            require(bad_observation.get("available") is True and float(bad_observation.get("alpha_max", -1.0)) == 0.0,
                    f"runtime observation failed to identify the alpha-zero defect: {bad_observation}")
            bad_capture = capture_times(rpc, bad_session, [0.8], capture_root / "defect")
            report["capture_defect"] = bad_capture
            require_capture_asset_revisions(bad_capture, bad_asset_inspect, "defect")
            rpc.call("vfx.preview", {"action": "close", "session_id": bad_session})
            closed_status = expect_error(rpc, "vfx.preview_status", {"session_id": bad_session}, "preview_session_not_found")
            report["close_invalidation"] = closed_status

            current_asset = rpc.call("asset.inspect", {"asset_guid": asset_guid})
            valid_body = body["emitters"][0]["update"]["color_over_lifetime"]
            repaired = rpc.call("vfx.patch", {"asset_guid": asset_guid,
                                                "expected_revision": int(current_asset["revision"]),
                                                "expected_snapshot_revision": int(current_asset["snapshot_revision"]),
                                                "operations": [{"op": "set", "emitter_id": emitter_id,
                                                                "path": "update.color_over_lifetime", "value": valid_body}]})
            report["patch_repair"] = repaired
            repaired_preview = rpc.call("vfx.preview", {"action": "create", "asset_guid": asset_guid, "seed": 41,
                                                          "resolution": resolution, "background": "dark",
                                                          "fixed_step": 1.0 / 60.0, **fixed_camera})
            repaired_session = repaired_preview.get("session_id")
            require(isinstance(repaired_session, int) and repaired_session > 0,
                    f"could not create repaired preview: {repaired_preview}")
            repaired_seek = rpc.call("vfx.preview", {"action": "seek", "session_id": repaired_session, "time": 0.8})
            repaired_seek_status, _ = wait_seek(rpc, repaired_session, 0.8)
            repaired_inspect = rpc.call("vfx.inspect_runtime", {"session_id": repaired_session})
            repaired_capture = capture_times(rpc, repaired_session, [0.8], capture_root / "repaired")
            report["inspect_repaired"] = repaired_inspect
            report["seek_repaired"] = {"result": repaired_seek, "status": repaired_seek_status}
            repaired_observation = runtime_observation(repaired_inspect)
            require(repaired_observation.get("available") is True and float(repaired_observation.get("alpha_max", -1.0)) > 0.0,
                    f"runtime observation failed to confirm repaired alpha: {repaired_observation}")
            report["capture_repaired"] = repaired_capture
            repair_delta = compare_png_pixels(bad_capture["images"][0]["image"]["path"],
                                              repaired_capture["images"][0]["image"]["path"])
            baseline_defect_delta = compare_png_pixels(sequence_a["images"][0]["image"]["path"],
                                                        bad_capture["images"][0]["image"]["path"])
            baseline_repair_delta = compare_png_pixels(sequence_a["images"][0]["image"]["path"],
                                                        repaired_capture["images"][0]["image"]["path"])
            report["defect_repair_pixel_comparison"] = {"baseline_to_defect": baseline_defect_delta,
                                                        "defect_to_repaired": repair_delta,
                                                        "baseline_to_repaired": baseline_repair_delta}
            require(repair_delta["changed_pixels_over_3"] >= 5,
                    f"repair did not change at least five pixels in actual captures: {repair_delta}")
            require(baseline_defect_delta["changed_pixels_over_3"] >= 5,
                    f"alpha-zero patch did not change at least five actual pixels: {baseline_defect_delta}")
            require(baseline_repair_delta["max_channel_delta"] <= 3,
                    f"repair capture differs from same-time valid baseline: {baseline_repair_delta}")
            repaired_asset = rpc.call("asset.inspect", {"asset_guid": asset_guid})
            require_capture_asset_revisions(repaired_capture, repaired_asset, "repaired")
            report["asset_persistence"] = {
                "initial_fixture_persisted_by_asset_create": True,
                "repaired_patch_persisted": False,
                "repair_capture_uses_published_in_memory_revision": int(repaired_asset["revision"]),
                "reason": "asset.save requires DestructiveWrite; M3 capture acceptance does not request that grant.",
            }

            sample = rpc.call("vfx.sample", {"session_id": repaired_session, "emitter_id": emitter_id,
                                              "max_samples": 32, "attributes": ["position", "velocity", "age", "lifetime", "size", "color"]})
            report["sample"] = sample
            samples = sample.get("samples", [])
            require(isinstance(samples, list) and len(samples) <= 32, f"vfx.sample exceeded requested bound: {sample}")
            require(sample.get("source") == "cpu" and "tick" in sample, f"vfx.sample omitted source/tick metadata: {sample}")

            before_restart = rpc.call("vfx.inspect_runtime", {"session_id": repaired_session})
            restart_result = rpc.call("vfx.preview", {"action": "restart", "session_id": repaired_session})
            restart_status, restarted_snapshot = wait_seek(rpc, repaired_session, 0.0)
            require(int(restarted_snapshot.get("tick", -1)) == 0,
                    f"restart did not reset the preview tick: {restarted_snapshot}")
            report["restart_invalidation"] = {"before": before_restart, "result": restart_result,
                                               "status": restart_status, "after": restarted_snapshot}

            limits = rpc.call("vfx.capture", {"session_id": repaired_session, "times": [float(index) for index in range(17)],
                                                }, expect_success=False)
            report["capture_limit_rejection"] = limits
            require("error" in limits or limits.get("success") is False, f"capture sample limit was not rejected: {limits}")

            cancel_request = rpc.call("vfx.capture", {"session_id": repaired_session,
                                                       "times": [float(index) for index in range(16)]})
            cancel_id = cancel_request.get("capture_id")
            require(isinstance(cancel_id, int) and cancel_id > 0,
                    f"bounded capture did not return a numeric cancellation target: {cancel_request}")
            cancel_result = rpc.call("vfx.capture_cancel", {"capture_id": cancel_id})
            cancel_status = rpc.call("vfx.capture_status", {"capture_id": cancel_id})
            report["capture_cancel"] = {"queued": cancel_request, "cancel": cancel_result, "status": cancel_status}
            require(cancel_status.get("state") == "cancelled",
                    f"cancelled VFX capture did not reach cancelled terminal state: {cancel_status}")
            rpc.call("vfx.preview", {"action": "close", "session_id": repaired_session})

            burst_body = json.loads(json.dumps(body))
            burst_emitter = burst_body["emitters"][0]
            burst_emitter["emission"] = {"rate": 0.0, "bursts": [{"time": 0.0, "count": 3}]}
            burst_asset = rpc.call("asset.create", {"kind": "vfx", "asset_path": "project://VfxM3/ZeroTimeBurst.alasset",
                                                     "vfx": burst_body})
            burst_guid = str(burst_asset.get("asset_guid", ""))
            require(burst_guid, f"zero-time burst fixture asset was not created: {burst_asset}")
            burst_args = {"action": "create", "asset_guid": burst_guid, "seed": 41, "resolution": resolution,
                          "camera": "auto_fit", "background": "dark", "fixed_step": 1.0 / 60.0}
            burst_created = rpc.call("vfx.preview", burst_args)
            burst_session_id = burst_created.get("session_id")
            require(isinstance(burst_session_id, int) and burst_session_id > 0,
                    f"zero-time burst session failed to create: {burst_created}")
            rpc.call("vfx.preview", {"action": "play", "session_id": burst_session_id})
            burst_deadline = time.monotonic() + 10.0
            burst_snapshot = {}
            while time.monotonic() < burst_deadline:
                burst_snapshot = rpc.call("vfx.inspect_runtime", {"session_id": burst_session_id})
                burst_diagnostics = runtime_diagnostics(burst_snapshot)
                if int(burst_diagnostics.get("spawned", 0)) >= 3 or any(
                        int(item.get("spawned", 0)) >= 3 for item in burst_diagnostics.get("emitters", [])):
                    break
                time.sleep(0.05)
            burst_diagnostics = runtime_diagnostics(burst_snapshot)
            require(int(burst_diagnostics.get("spawned", 0)) >= 3 or any(
                int(item.get("spawned", 0)) >= 3 for item in burst_diagnostics.get("emitters", [])),
                f"zero-time burst did not spawn on initial preview playback: {burst_snapshot}")
            pause_result = rpc.call("vfx.preview", {"action": "pause", "session_id": burst_session_id})
            paused_snapshot = rpc.call("vfx.inspect_runtime", {"session_id": burst_session_id})
            time.sleep(0.15)
            paused_again = rpc.call("vfx.inspect_runtime", {"session_id": burst_session_id})
            require(paused_snapshot.get("tick") == paused_again.get("tick"),
                    f"paused preview advanced without an explicit step: before={paused_snapshot}, after={paused_again}")
            step_result = rpc.call("vfx.preview", {"action": "step", "session_id": burst_session_id})
            step_status = rpc.call("vfx.preview_status", {"session_id": burst_session_id})
            stepped_snapshot = rpc.call("vfx.inspect_runtime", {"session_id": burst_session_id})
            step_count = 1
            before_tick = int(paused_snapshot.get("tick", -1))
            after_tick = int(stepped_snapshot.get("tick", -1))
            before_actual_time = float(paused_snapshot.get("actual_time", float("nan")))
            after_actual_time = float(stepped_snapshot.get("actual_time", float("nan")))
            step_fixed = float(stepped_snapshot.get("fixed_step", float("nan")))
            step_time_tolerance = max(1e-6, step_fixed * 1e-4)
            require(before_tick >= 0 and after_tick == before_tick + step_count and
                    step_status.get("state") == "paused" and stepped_snapshot.get("state") == "paused" and
                    math.isfinite(before_actual_time) and math.isfinite(after_actual_time) and
                    math.isfinite(step_fixed) and step_fixed > 0.0 and
                    abs(after_actual_time - (before_actual_time + step_fixed * step_count)) <= step_time_tolerance,
                    f"paused preview step did not advance exactly {step_count} tick(s) while remaining paused: "
                    f"before={paused_snapshot}, result={step_result}, status={step_status}, after={stepped_snapshot}")
            report["zero_time_burst_pause_step"] = {"initial": burst_snapshot, "pause": pause_result,
                                                    "paused": paused_snapshot, "paused_after_wait": paused_again,
                                                    "step": step_result, "step_status": step_status, "after_step": stepped_snapshot}

            multi_created = rpc.call("vfx.preview", burst_args)
            multi_session_id = multi_created.get("session_id")
            require(isinstance(multi_session_id, int) and multi_session_id > 0,
                    f"multi-sample preview session failed to create: {multi_created}")
            multi_capture = capture_times(rpc, multi_session_id, [0.0, 0.05, 0.1], capture_root / "multisample")
            report["capture_multisample"] = multi_capture
            require(len(multi_capture["images"]) == 3,
                    f"multi-sample capture did not return three real images: {multi_capture}")
            frames = multi_capture["manifest"].get("frames", []) if isinstance(multi_capture["manifest"], dict) else []
            if frames:
                require(len(frames) == 3 and all("tick" in frame and ("actual_time" in frame or "time" in frame) for frame in frames),
                        f"multi-sample manifest lacks per-frame times/ticks: {frames}")
                ticks = [int(frame["tick"]) for frame in frames]
                require(ticks == sorted(set(ticks)), f"multi-sample manifest ticks are duplicated or out of order: {ticks}")
            rpc.call("vfx.preview", {"action": "close", "session_id": multi_session_id})
            rpc.call("vfx.preview", {"action": "close", "session_id": burst_session_id})

            result["active_scene_after"] = rpc.call("scene.query_entities", {"offset": 0, "limit": 100})
            state_after = rpc.call("editor.get_state")
            result["editor_state_after"] = state_after
            require(state_after.get("scene_guid") == state_before.get("scene_guid") and
                    state_after.get("editor_mode") == state_before.get("editor_mode"),
                    "preview changed the active Editor scene or mode")
            scene_after_membership = sorted((str(item.get("entity_guid", "")), str(item.get("name", "")))
                                            for item in result["active_scene_after"].get("items", []))
            require(result["active_scene_after"].get("scene_guid") == scene.get("scene_guid") and
                    scene_after_membership == scene_membership,
                    "preview modified active scene entity membership")
            observation_after_workflow = scene_observation(rpc)
            require(observation_after_workflow == observation_before,
                    f"complete VFX preview workflow changed scene revisions, selection, camera, mode, or project: "
                    f"before={observation_before}, after={observation_after_workflow}")
            result["editor_observation_after_workflow"] = observation_after_workflow
            result["not_tested_gates"] = [
                "live project switch while capture readback is pending (no project-switch Automation method exists)",
                "PSO-pending cancellation and shutdown during native GPU readback",
                "external MCP client tool bridge; this driver validates registry discovery and direct Editor RPC",
            ]
            result["status"] = "PASS_RPC_AND_REAL_IMAGES"
    except Exception as error:
        failure = f"{type(error).__name__}: {error}"
        result["status"] = "FAIL"
        result["error"] = failure
        result["traceback"] = traceback.format_exc()
    finally:
        if process is not None:
            if process.poll() is None:
                try:
                    process.wait(timeout=600.0)
                except subprocess.TimeoutExpired:
                    result["cleanup"]["exit_after_frames_timeout"] = True
                    if process_image_path(process.pid) == canonical(editor_exe):
                        process.terminate()
                        process.wait(timeout=5.0)
                        result["cleanup"]["forced_termination_owned_pid_only"] = True
            result["cleanup"]["exit_code"] = process.poll()
            if result.get("status") == "PASS_RPC_AND_REAL_IMAGES" and process.poll() != 0:
                result["status"] = "FAIL_EDITOR_EXIT"
        if result.get("status") == "PASS_RPC_AND_REAL_IMAGES" and process is not None and process.poll() == 0:
            try:
                read_only = run_read_only_probe(copied_project, editor_user, editor_exe, canonical(args.engine_res),
                                                canonical(args.ipc_root), asset_guid, output_root)
                result["read_only_permission_probe"] = read_only
                if read_only.get("status") != "PASS_READ_ONLY_DENIAL" or read_only.get("exit_code") != 0:
                    result["status"] = "FAIL_READ_ONLY_PERMISSION_PROBE"
            except Exception as error:
                result["status"] = "FAIL_READ_ONLY_PERMISSION_PROBE"
                result["read_only_permission_error"] = repr(error)
        result["finished_utc"] = utc_now()
        result["editor_stdout"] = str(stdout_path)
        result["editor_stderr"] = str(stderr_path)
        write_json(output_root / "native-editor-m3-summary.json", result)
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project", type=Path, required=True, help="isolated VFX fixture .ailuproject")
    parser.add_argument("--output", type=Path, required=True, help="fresh F:/AiluEngine/TestArtifacts/VFX/M3-20261204/run-XX directory")
    parser.add_argument("--editor", type=Path, default=DEFAULT_EDITOR)
    parser.add_argument("--engine-res", type=Path, default=DEFAULT_ENGINE_RES)
    parser.add_argument("--ipc-root", type=Path, default=DEFAULT_IPC_ROOT)
    parser.add_argument("--fixture-assets", type=Path, help="fixture Assets/Vfx directory; defaults beside --project")
    parser.add_argument("--exit-after-frames", type=int, default=3600,
                        help="bounded normal-exit frame count; must exceed the expected workflow duration")
    args = parser.parse_args()
    try:
        result = run(args)
    except Exception as error:
        print(f"VFX_M3_SETUP_FAIL: {type(error).__name__}: {error}", file=sys.stderr)
        return 2
    print(json.dumps({"status": result.get("status"), "output_root": str(args.output), "error": result.get("error"),
                      "image_count": sum(len(capture.get("images", [])) for capture in result.get("workflow", {}).values()
                                          if isinstance(capture, dict))}, ensure_ascii=False, indent=2))
    return 0 if result.get("status") == "PASS_RPC_AND_REAL_IMAGES" and result.get("cleanup", {}).get("exit_code") == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
