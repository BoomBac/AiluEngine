from __future__ import annotations

import asyncio
import base64
import hashlib
import json
import os
import platform
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import uuid
import zlib
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import ImageContent, Implementation

project_root = Path(__file__).resolve().parent.parent
repo_root = project_root.parent
reports_dir = project_root / "reports"
default_report_out = reports_dir / "m7-visual-local.json"
endpoint = "http://127.0.0.1:8765/mcp"
m7_tools = {
    "ailu_get_scene_camera",
    "ailu_set_scene_camera",
    "ailu_scene_raycast",
    "ailu_physics_query",
    "ailu_observe",
    "ailu_render_stats",
    "ailu_capture_view",
    "ailu_capture_view_status",
    "ailu_capture_view_read",
    "ailu_capture_view_cancel",
    "ailu_capture_snapshot",
}
kPngSignature = b"\x89PNG\r\n\x1a\n"


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def sha256File(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as input_file:
        while True:
            chunk = input_file.read(65536)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def getArtifactRoot() -> Path:
    preferred = Path(r"F:\AiluEngine\TestArtifacts\dot-mcp-m7")
    if preferred.drive and Path(preferred.drive + "\\").exists():
        preferred.mkdir(parents=True, exist_ok=True)
        return preferred
    return Path(tempfile.mkdtemp(prefix="dot-mcp-m7-"))


def resolveEditorExe() -> Path:
    candidates = [
        os.environ.get("MCP_AILU_EDITOR", "").strip(),
        os.environ.get("AILU_EDITOR_EXE", "").strip(),
        str(repo_root / "out" / "editor" / "bin" / "x64" / "debug" / "Editor.exe"),
        str(repo_root / "out" / "editor" / "bin" / "x64" / "Debug" / "Editor.exe"),
    ]
    for candidate in candidates:
        if candidate and Path(candidate).exists():
            return Path(candidate).resolve()
    raise RuntimeError("Editor.exe not found; pass MCP_AILU_EDITOR or build Editor debug first")


def resolveProjectTemplate() -> Path:
    configured = os.environ.get("MCP_AILU_PROJECT_TEMPLATE", "").strip()
    candidate = Path(configured) if configured else repo_root / "Engine" / "Res" / "ProjTemplate" / "empty"
    expect(candidate.is_dir(), f"project template not found: {candidate}")
    return candidate.resolve()


def runPowershell(args: list[str], capture: bool = True, timeout: int = 240) -> subprocess.CompletedProcess[str]:
    command = ["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", *args]
    if not capture:
        completed = subprocess.run(command, cwd=project_root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout, check=False)
        return subprocess.CompletedProcess(command, completed.returncode, "", "")
    return subprocess.run(command, cwd=project_root, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, check=False)


def isPortOpen(port: int) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=0.5):
            return True
    except OSError:
        return False


def waitPort(port: int, should_open: bool, timeout: float = 15.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if isPortOpen(port) == should_open:
            return
        time.sleep(0.15)
    raise AssertionError(f"port {port} did not become {'open' if should_open else 'closed'}")


def sanitizeValue(value: Any, token: str, project_dir: Path) -> Any:
    replacements = [(token, "<redacted>"), (str(project_dir), "<project>"), (str(Path.home()), "<redacted_path>")]
    if isinstance(value, str):
        result = value
        for old, new in replacements:
            if old:
                result = result.replace(old, new)
                result = result.replace(old.replace("\\", "/"), new)
        return result
    if isinstance(value, dict):
        return {str(key): sanitizeValue(item, token, project_dir) for key, item in value.items()}
    if isinstance(value, list):
        return [sanitizeValue(item, token, project_dir) for item in value]
    return value


def startAiluServer(project_dir: Path, allow_write: bool, allow_capture: bool) -> None:
    args = [str(project_root / "start.ps1"), "-NoTunnel", "-EnableAilu", "-AiluProject", str(project_dir)]
    if allow_write:
        args.append("-AllowAiluWrite")
    if allow_capture:
        args.append("-AllowAiluCapture")
    completed = runPowershell(args, capture=False)
    expect(completed.returncode == 0, "start.ps1 -EnableAilu failed; check logs/server.stderr.log")
    waitPort(8765, True)


def stopServer() -> None:
    completed = runPowershell([str(project_root / "stop.ps1")], capture=True)
    expect(completed.returncode == 0, f"stop.ps1 failed: {completed.stderr[-300:]}")
    waitPort(8765, False)


def launchEditor(editor_exe: Path, project_dir: Path, artifact_dir: Path) -> subprocess.Popen[bytes]:
    project_file = next(project_dir.glob("*.ailuproject"))
    session_file = project_dir / ".ailu" / "editor_session.json"
    if session_file.exists():
        session_file.unlink()
    process = subprocess.Popen(
        [str(editor_exe), str(project_file), "--automation-grant=read_only,safe_write,external_effect", "--exit-after-frames", "100000"],
        cwd=str(project_dir),
        stdout=(artifact_dir / "editor.log").open("wb"),
        stderr=(artifact_dir / "editor.err.log").open("wb"),
    )
    deadline = time.monotonic() + 90.0
    while time.monotonic() < deadline:
        if session_file.exists():
            try:
                session = json.loads(session_file.read_text(encoding="utf-8"))
                if os.path.normcase(str(Path(session.get("project_path", "")).resolve())) == os.path.normcase(str(project_dir.resolve())):
                    time.sleep(0.75)
                    return process
            except (OSError, json.JSONDecodeError):
                pass
        if process.poll() is not None:
            raise AssertionError(f"Editor exited before creating a session (code {process.returncode})")
        time.sleep(0.2)
    raise AssertionError("timed out waiting for Editor automation session")


def cleanupEditor(process: subprocess.Popen[bytes] | None) -> None:
    if process is None or process.poll() is not None:
        return
    try:
        process.terminate()
        process.wait(timeout=8)
    except Exception:
        try:
            process.kill()
            process.wait(timeout=5)
        except Exception:
            pass


def decodePngSize(data: bytes) -> tuple[int, int]:
    expect(data.startswith(kPngSignature) and data[12:16] == b"IHDR", "invalid PNG header")
    width, height = struct.unpack(">II", data[16:24])
    return int(width), int(height)


def decodePngRgb(data: bytes) -> tuple[int, int, bytes]:
    expect(data.startswith(kPngSignature), "invalid PNG signature")
    position = 8
    width = height = bit_depth = color_type = 0
    idat = bytearray()
    while position + 8 <= len(data):
        length, chunk_type = struct.unpack(">I4s", data[position : position + 8])
        chunk_data = data[position + 8 : position + 8 + length]
        position += 12 + length
        if chunk_type == b"IHDR":
            width, height, bit_depth, color_type = struct.unpack(">IIBB", chunk_data[:10])
        elif chunk_type == b"IDAT":
            idat.extend(chunk_data)
        elif chunk_type == b"IEND":
            break
    expect(bit_depth == 8 and color_type in (0, 2, 6), f"unsupported PNG format bit_depth={bit_depth} color_type={color_type}")
    channels = 1 if color_type == 0 else 4 if color_type == 6 else 3
    raw = zlib.decompress(bytes(idat))
    stride = width * channels
    rows: list[bytearray] = []
    offset = 0
    previous = bytearray(stride)
    for _ in range(height):
        filter_type = raw[offset]
        offset += 1
        row = bytearray(raw[offset : offset + stride])
        offset += stride
        for index in range(stride):
            left = row[index - channels] if index >= channels else 0
            up = previous[index]
            up_left = previous[index - channels] if index >= channels else 0
            if filter_type == 1:
                row[index] = (row[index] + left) & 0xFF
            elif filter_type == 2:
                row[index] = (row[index] + up) & 0xFF
            elif filter_type == 3:
                row[index] = (row[index] + ((left + up) >> 1)) & 0xFF
            elif filter_type == 4:
                p = left + up - up_left
                pa, pb, pc = abs(p - left), abs(p - up), abs(p - up_left)
                predictor = left if pa <= pb and pa <= pc else up if pb <= pc else up_left
                row[index] = (row[index] + predictor) & 0xFF
        rows.append(row)
        previous = row
    rgb = bytearray()
    for row in rows:
        if channels == 1:
            for value in row:
                rgb.extend((value, value, value))
        elif channels == 4:
            for index in range(0, len(row), 4):
                rgb.extend(row[index : index + 3])
        else:
            rgb.extend(row)
    return int(width), int(height), bytes(rgb)


def pixelDifference(first: bytes, second: bytes) -> float:
    width1, height1, rgb1 = decodePngRgb(first)
    width2, height2, rgb2 = decodePngRgb(second)
    expect((width1, height1) == (width2, height2), "before/after image size mismatch")
    total = 0
    for a, b in zip(rgb1, rgb2):
        total += abs(a - b)
    return total / max(1, len(rgb1))


async def withSession(token: str, callback: Any) -> Any:
    headers = {"Authorization": f"Bearer {token}"}
    async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(90.0)) as client:
        async with streamable_http_client(endpoint, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="m7-visual-test", version="0.1.0")) as session:
                return await callback(session)


async def callTool(session: ClientSession, name: str, arguments: dict[str, Any] | None = None) -> Any:
    return await session.call_tool(name, arguments or {})


def structured(result: Any, name: str) -> dict[str, Any]:
    expect(not result.is_error, f"{name} returned isError: {result.content!r}")
    expect(isinstance(result.structured_content, dict), f"{name} did not return structuredContent")
    return result.structured_content


def readImage(result: Any, name: str) -> tuple[bytes, dict[str, Any]]:
    expect(not result.is_error, f"{name} failed: {result.content!r}")
    images = [item for item in result.content if isinstance(item, ImageContent) or getattr(item, "type", None) == "image"]
    expect(len(images) == 1, f"{name} should return exactly one image block")
    image = images[0]
    expect(image.type == "image" and image.mime_type == "image/png", "unexpected image content MIME")
    image_bytes = base64.b64decode(image.data, validate=True)
    expect(image_bytes.startswith(kPngSignature), "image content is not PNG")
    texts = [item for item in result.content if getattr(item, "type", None) == "text"]
    expect(len(texts) == 1, f"{name} should return one metadata text block")
    text = texts[0].text
    expect(image.data not in text and "image_base64" not in text, "text duplicated image base64")
    metadata = json.loads(text)
    expect(isinstance(metadata, dict), "metadata text is not a JSON object")
    expect("output_directory" not in metadata and "files" not in metadata, "capture metadata leaked local paths")
    expect(metadata.get("byte_size") == len(image_bytes), "byte_size mismatch")
    expect(metadata.get("png_sha256") == hashlib.sha256(image_bytes).hexdigest(), "png_sha256 mismatch")
    return image_bytes, metadata


async def testCaptureGateSession() -> dict[str, Any]:
    async def runTests(session: ClientSession) -> dict[str, Any]:
        await session.initialize()
        tools = {tool.name for tool in (await session.list_tools()).tools}
        expect(m7_tools.issubset(tools), f"missing M7 tools: {sorted(m7_tools - tools)}")
        denied_view = await callTool(session, "ailu_capture_view", {"view_kind": "scene"})
        expect(denied_view.is_error is True and "Capture access is disabled (MCP_AILU_ALLOW_CAPTURE!=1)" in str(denied_view.content), "capture_view should be capture-gated")
        denied_snapshot = await callTool(session, "ailu_capture_snapshot", {"view_kind": "scene"})
        expect(denied_snapshot.is_error is True and "Capture access is disabled (MCP_AILU_ALLOW_CAPTURE!=1)" in str(denied_snapshot.content), "capture_snapshot should be capture-gated")
        print("[PASS] MCP_AILU_ALLOW_CAPTURE=0 rejects capture_view and capture_snapshot")
        return {"capture_view_denied": True, "capture_snapshot_denied": True}

    token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
    return await withSession(token, runTests)


async def testVisualSession(artifact_dir: Path) -> dict[str, Any]:
    results: dict[str, Any] = {}

    async def runTests(session: ClientSession) -> None:
        await session.initialize()
        state = structured(await callTool(session, "ailu_get_state"), "ailu_get_state")
        scene_guid = state["scene_guid"]
        revision = state["scene_revision"]
        original_camera = structured(await callTool(session, "ailu_get_scene_camera"), "ailu_get_scene_camera")
        restore_result: dict[str, Any] = {}
        try:
            structured(
                await callTool(
                    session,
                    "ailu_set_scene_camera",
                    {"position": [0.0, 1.5, -6.0], "pitch_degrees": 0.0, "yaw_degrees": 0.0, "fov_degrees": 60.0, "snap": True},
                ),
                "ailu_set_scene_camera",
            )
            frustum = structured(
                await callTool(session, "ailu_get_scene_camera", {"test_boxes": [{"min": [-1.0, 0.0, -1.0], "max": [1.0, 2.0, 1.0]}]}),
                "ailu_get_scene_camera(test_boxes)",
            )
            expect(isinstance(frustum.get("box_visibility"), list) and len(frustum["box_visibility"]) == 1, "missing box_visibility")
            results["frustum"] = {"box_visibility": frustum["box_visibility"][0]}

            observe = structured(await callTool(session, "ailu_observe", {"max_entities": 8, "max_logs": 4}), "ailu_observe")
            expect("editor_mode" in observe and "scene" in observe, "observe missing fields")
            stats = structured(await callTool(session, "ailu_render_stats"), "ailu_render_stats")
            expect("submission_stats" in stats and "gpu_timings" in stats, "render_stats missing sections")
            print("[PASS] observe + render_stats")

            denied_width = await callTool(session, "ailu_capture_view", {"view_kind": "scene", "width": 2560})
            expect(denied_width.is_error is True and "width must be 0 or between 8 and 1280" in str(denied_width.content), "width limit not enforced")
            denied_bytes = await callTool(session, "ailu_capture_view_read", {"capture_id": 1, "max_bytes": 2097153})
            expect(denied_bytes.is_error is True and "max_bytes must not exceed 2097152" in str(denied_bytes.content), "max_bytes limit not enforced")
            denied_camera = await callTool(session, "ailu_capture_view", {"view_kind": "camera"})
            expect(denied_camera.is_error is True and "camera_guid is required" in str(denied_camera.content), "camera_guid validation missing")
            print("[PASS] resolution/max_bytes/camera_guid bridge guards")

            before_result = await callTool(session, "ailu_capture_snapshot", {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576})
            before_bytes, before_meta = readImage(before_result, "ailu_capture_snapshot before")
            expect(decodePngSize(before_bytes) == (640, 360), "before snapshot dimensions mismatch")
            expect(len(before_bytes) <= 1048576, "before snapshot exceeds budget")
            before_path = artifact_dir / "before.png"
            before_path.write_bytes(before_bytes)
            print(f"[PASS] baseline snapshot {len(before_bytes)}B")

            state = structured(await callTool(session, "ailu_get_state"), "ailu_get_state before modify")
            revision = state["scene_revision"]
            place_arguments = {
                "scene_guid": scene_guid,
                "expected_scene_revision": revision,
                "mesh_path": "engine://Meshs/src_res/sphere.alasset",
                "name": "M7_VisibleSphere",
                "position": [0.0, 1.0, 0.0],
                "select_created": False,
            }
            for attempt in range(40):
                placed = await callTool(session, "ailu_place_mesh", place_arguments)
                if not placed.is_error:
                    break
                placed_payload = placed.structured_content if isinstance(placed.structured_content, dict) else {}
                placed_code = placed_payload.get("error", {}).get("code")
                if placed_code != "editor_not_ready" or attempt == 39:
                    break
                await asyncio.sleep(0.5)
            expect(not placed.is_error, f"ailu_place_mesh failed: {placed.content}")
            after_result = await callTool(session, "ailu_capture_snapshot", {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576})
            after_bytes, after_meta = readImage(after_result, "ailu_capture_snapshot after")
            after_path = artifact_dir / "after.png"
            after_path.write_bytes(after_bytes)
            expect(before_meta["png_sha256"] != after_meta["png_sha256"], "before/after SHA-256 did not change")
            mean_diff = pixelDifference(before_bytes, after_bytes)
            results["before_after"] = {
                "before_sha256": before_meta["png_sha256"],
                "after_sha256": after_meta["png_sha256"],
                "before_bytes": len(before_bytes),
                "after_bytes": len(after_bytes),
                "pixel_mean_abs_diff": round(mean_diff, 4),
            }
            expect(mean_diff > 0.01, f"before/after pixel difference was zero or negligible: {mean_diff}")
            undo_result = structured(await callTool(session, "ailu_undo"), "ailu_undo")
            expect(isinstance(undo_result.get("scene_revision"), int), "undo missing revision")
            print(f"[PASS] before/after visual change pixel_diff={mean_diff:.4f} and undo")

            requested = structured(await callTool(session, "ailu_capture_view", {"view_kind": "scene", "width": 320, "height": 180}), "ailu_capture_view")
            capture_id = int(requested["capture_id"])
            cancelled = structured(await callTool(session, "ailu_capture_view_cancel", {"capture_id": capture_id}), "ailu_capture_view_cancel")
            expect(cancelled.get("state") in ("cancelled", "completed"), f"unexpected cancel state: {cancelled}")
            results["cancel"] = {"capture_id": capture_id, "state": cancelled.get("state")}
            print("[PASS] capture_view + immediate cancel")

            requested = structured(await callTool(session, "ailu_capture_view", {"view_kind": "scene", "width": 320, "height": 180}), "ailu_capture_view step")
            capture_id = int(requested["capture_id"])
            status: dict[str, Any] = {}
            deadline = time.monotonic() + 15.0
            while time.monotonic() < deadline:
                status = structured(await callTool(session, "ailu_capture_view_status", {"capture_id": capture_id}), "ailu_capture_view_status")
                if status.get("state") == "completed":
                    break
                expect(status.get("state") not in ("failed", "cancelled"), f"step capture failed: {status}")
                await asyncio.sleep(0.15)
            expect(status.get("state") == "completed", "step capture did not complete")
            step_result = await callTool(session, "ailu_capture_view_read", {"capture_id": capture_id, "max_bytes": 1048576})
            step_bytes, step_meta = readImage(step_result, "ailu_capture_view_read")
            expect(decodePngSize(step_bytes) == (320, 180), "step capture dimensions mismatch")
            results["step_capture"] = {"capture_id": capture_id, "byte_size": len(step_bytes), "png_sha256": step_meta["png_sha256"]}
            print("[PASS] capture_view -> status -> read")

            requested = structured(await callTool(session, "ailu_capture_view", {"view_kind": "scene", "width": 320, "height": 180}), "ailu_capture_view too large")
            capture_id = int(requested["capture_id"])
            deadline = time.monotonic() + 15.0
            while time.monotonic() < deadline:
                status = structured(await callTool(session, "ailu_capture_view_status", {"capture_id": capture_id}), "ailu_capture_view_status")
                if status.get("state") == "completed":
                    break
                await asyncio.sleep(0.15)
            too_large = await callTool(session, "ailu_capture_view_read", {"capture_id": capture_id, "max_bytes": 1})
            expect(too_large.is_error is True and "capture_too_large" in str(too_large.content), "expected capture_too_large for tiny max_bytes")
            results["capture_too_large"] = True
            print("[PASS] capture_too_large is explicit when PNG exceeds max_bytes")

            state = structured(await callTool(session, "ailu_get_state"), "ailu_get_state before raycast")
            ray = await callTool(
                session,
                "ailu_scene_raycast",
                {
                    "scene_guid": state["scene_guid"],
                    "expected_scene_revision": state["scene_revision"],
                    "ground_entity_guid": state["selection"][0] if state.get("selection") else scene_guid,
                    "origin": [0.0, 5.0, 0.0],
                    "direction": [0.0, -1.0, 0.0],
                    "max_distance": 100.0,
                },
            )
            expect(ray.is_error is True and ray.structured_content is not None, "raycast tool did not return structured error for invalid ground")
            results["raycast_reachable"] = True
            print("[PASS] scene_raycast tool callable with structured validation")
        finally:
            restore_camera = {
                "position": original_camera.get("position"),
                "pitch_degrees": original_camera.get("pitch_degrees"),
                "yaw_degrees": original_camera.get("yaw_degrees"),
                "fov_degrees": original_camera.get("fov_degrees"),
                "projection_type": original_camera.get("projection_type"),
                "orthographic_size": original_camera.get("orthographic_size"),
                "snap": True,
            }
            restore_args = {key: value for key, value in restore_camera.items() if value is not None}
            restore_result = structured(await callTool(session, "ailu_set_scene_camera", restore_args), "restore SceneView camera")
            restored_camera = structured(await callTool(session, "ailu_get_scene_camera"), "ailu_get_scene_camera after restore")
            for key in ("position", "fov_degrees", "pitch_degrees", "yaw_degrees"):
                restored_value = restored_camera.get(key)
                original_value = original_camera.get(key)
                if isinstance(original_value, (list, tuple)):
                    matches = (
                        isinstance(restored_value, (list, tuple))
                        and len(restored_value) == len(original_value)
                        and all(abs(float(a) - float(b)) <= 1e-3 for a, b in zip(restored_value, original_value))
                    )
                else:
                    matches = abs(float(restored_value) - float(original_value)) <= 1e-3
                expect(matches, f"camera field {key} was not restored: {restored_value} vs {original_value}")
            results["camera_restored"] = True
            print("[PASS] SceneView camera restored")

    token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
    await withSession(token, runTests)
    return results


def main() -> int:
    artifact_root = getArtifactRoot() / f"m7-{uuid.uuid4().hex[:8]}"
    artifact_root.mkdir(parents=True, exist_ok=True)
    editor_process: subprocess.Popen[bytes] | None = None
    server_started = False
    token = ""
    report: dict[str, Any] = {
        "test": "M7 AiluEngine spatial awareness and visual feedback local validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {"os": platform.platform(), "python_version": platform.python_version()},
        "results": {},
        "evidence_layers": {
            "capture_transport": "verified when status/read/metadata checks pass",
            "visual_acceptance": "not_claimed_by_transport_only; requires human or visual review of saved before.png/after.png",
        },
        "status": "FAIL",
    }
    try:
        expect(not (project_root / "runtime" / "state.json").exists(), "service is already running; run stop.ps1 before tests")
        expect(not isPortOpen(8765), "port 8765 already in use")
        editor_exe = resolveEditorExe()
        template_dir = resolveProjectTemplate()
        project_dir = artifact_root / "project"
        shutil.copytree(template_dir, project_dir)
        scene_file = project_dir / "Assets" / "Scenes" / "Main.almap"
        scene_hash_before = sha256File(scene_file)
        editor_process = launchEditor(editor_exe, project_dir, artifact_root)

        startAiluServer(project_dir, allow_write=True, allow_capture=False)
        server_started = True
        report["results"]["capture_gate"] = asyncio.run(testCaptureGateSession())
        stopServer()
        server_started = False

        startAiluServer(project_dir, allow_write=True, allow_capture=True)
        server_started = True
        token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
        report["results"]["visual"] = asyncio.run(testVisualSession(artifact_root))
        stopServer()
        server_started = False

        expect(sha256File(scene_file) == scene_hash_before, "scene file was modified without scene.save")
        server_log = (project_root / "logs" / "server.log").read_text(encoding="utf-8", errors="replace") if (project_root / "logs" / "server.log").exists() else ""
        expect(token not in server_log and "\\\\.\\pipe\\" not in server_log, "server log leaked credential or pipe path")
        report["results"]["integrity"] = {
            "scene_sha256_before": scene_hash_before,
            "scene_sha256_after": sha256File(scene_file),
            "unchanged": True,
            "artifacts": {"before": "before.png", "after": "after.png"},
        }
        report["status"] = "PASS"
        print("[PASS] M7 local validation")
        return 0
    except Exception as exc:
        report["error"] = sanitizeValue(f"{type(exc).__name__}: {exc}", token, artifact_root)
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
        import traceback

        traceback.print_exc()
        return 1
    finally:
        try:
            if server_started or (project_root / "runtime" / "state.json").exists():
                runPowershell([str(project_root / "stop.ps1")], capture=False)
        except Exception:
            pass
        cleanupEditor(editor_process)
        output_path = reports_dir / default_report_out.name
        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_text(json.dumps(sanitizeValue(report, token, artifact_root), ensure_ascii=True, indent=2) + "\n", encoding="utf-8")
        print(f"Report: {output_path}")


if __name__ == "__main__":
    sys.exit(main())
