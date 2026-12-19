from __future__ import annotations

import argparse
import asyncio
import base64
import hashlib
import importlib.metadata
import json
import os
import platform
import sys
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation

kPngSignature = b"\x89PNG\r\n\x1a\n"
required_tools = {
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


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def loadToken() -> str:
    token = os.environ.get("MCP_BEARER_TOKEN", "").strip()
    if len(token.encode("utf-8")) < 32:
        raise RuntimeError("MCP_BEARER_TOKEN must be injected at runtime with at least 32 bytes.")
    return token


def sanitizeValue(value: Any, token: str) -> Any:
    if isinstance(value, str):
        return value.replace(token, "<redacted>")
    if isinstance(value, dict):
        return {str(key): sanitizeValue(item, token) for key, item in value.items()}
    if isinstance(value, list):
        return [sanitizeValue(item, token) for item in value]
    return value


def extractImage(result: Any) -> tuple[bytes, dict[str, Any], float]:
    expect(not result.is_error, f"capture failed: {result.content!r}")
    image_blocks = [block for block in result.content if getattr(block, "type", None) == "image"]
    expect(len(image_blocks) == 1, f"expected one image content block, got {len(image_blocks)}")
    block = image_blocks[0]
    expect(getattr(block, "mime_type", None) == "image/png", "image MIME type is not image/png")
    image_bytes = base64.b64decode(block.data, validate=True)
    expect(image_bytes.startswith(kPngSignature), "image content is not a PNG")
    text_blocks = [item for item in result.content if getattr(item, "type", None) == "text"]
    expect(len(text_blocks) >= 1, "missing sanitized metadata text block")
    text = text_blocks[0].text
    expect(block.data not in text and "image_base64" not in text, "text block duplicated image base64")
    meta = json.loads(text)
    expect(isinstance(meta, dict), "metadata text block is not JSON object")
    expect("output_directory" not in meta and "files" not in meta, "metadata leaked local capture paths")
    for key in ("capture_id", "view_kind", "width", "height", "byte_size", "png_sha256"):
        expect(key in meta, f"metadata missing {key}")
    expect(meta["byte_size"] == len(image_bytes), "metadata byte_size mismatch")
    expect(meta["png_sha256"] == hashlib.sha256(image_bytes).hexdigest(), "metadata png_sha256 mismatch")
    return image_bytes, meta, 0.0


async def callTimed(session: ClientSession, name: str, arguments: dict[str, Any] | None = None) -> tuple[Any, float]:
    started = time.perf_counter()
    result = await session.call_tool(name, arguments or {})
    return result, round((time.perf_counter() - started) * 1000.0, 3)


async def runTest(endpoint: str, token: str) -> dict[str, Any]:
    report: dict[str, Any] = {
        "test": "M7 AiluEngine spatial awareness and visual feedback Dot validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {
            "os": platform.platform(),
            "python_version": platform.python_version(),
            "mcp_sdk_version": importlib.metadata.version("mcp"),
        },
        "endpoint": endpoint,
        "results": {},
        "status": "FAIL",
    }
    headers = {"Authorization": f"Bearer {token}"}
    started_at = time.perf_counter()
    async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(90.0)) as client:
        async with streamable_http_client(endpoint, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="dot-m7-visual-test", version="0.1.0")) as session:
                init_result = await session.initialize()
                expect(init_result.server_info.name == "Local MCP Test", "unexpected server name")
                tools_result = await session.list_tools()
                names = {tool.name for tool in tools_result.tools}
                expect(required_tools.issubset(names), f"missing M7 tools: {sorted(required_tools - names)}")
                report["results"]["tools"] = {"total": len(names), "m7_tools": sorted(required_tools)}
                print("[PASS] initialize + tools/list", file=sys.stderr)

                camera, camera_ms = await callTimed(session, "ailu_get_scene_camera")
                expect(not camera.is_error and isinstance(camera.structured_content, dict), f"get_scene_camera failed: {camera.content}")
                camera_data = camera.structured_content
                for key in ("position", "pitch_degrees", "yaw_degrees", "fov_degrees"):
                    expect(key in camera_data, f"camera state missing {key}")
                report["results"]["scene_camera"] = {"elapsed_ms": camera_ms, "position": camera_data.get("position")}
                print("[PASS] ailu_get_scene_camera", file=sys.stderr)
                camera_restore = {
                    "position": camera_data.get("position"),
                    "pitch_degrees": camera_data.get("pitch_degrees"),
                    "yaw_degrees": camera_data.get("yaw_degrees"),
                    "fov_degrees": camera_data.get("fov_degrees"),
                    "projection_type": camera_data.get("projection_type"),
                    "orthographic_size": camera_data.get("orthographic_size"),
                    "snap": True,
                }
                camera_restore = {key: value for key, value in camera_restore.items() if value is not None}
                set_camera, set_camera_ms = await callTimed(
                    session,
                    "ailu_set_scene_camera",
                    {"position": [0.0, 1.5, -6.0], "pitch_degrees": 0.0, "yaw_degrees": 0.0, "fov_degrees": 60.0, "snap": True},
                )
                expect(not set_camera.is_error, f"set_scene_camera failed: {set_camera.content}")
                report["results"]["camera_framing"] = {"elapsed_ms": set_camera_ms}
                print("[PASS] ailu_set_scene_camera framing", file=sys.stderr)

                observe, observe_ms = await callTimed(session, "ailu_observe", {"max_entities": 8, "max_logs": 4})
                expect(not observe.is_error and isinstance(observe.structured_content, dict), f"observe failed: {observe.content}")
                expect(observe.structured_content.get("editor_mode") in ("edit", "simulate", "play"), "observe missing editor_mode")
                stats, stats_ms = await callTimed(session, "ailu_render_stats")
                expect(not stats.is_error and isinstance(stats.structured_content, dict), f"render_stats failed: {stats.content}")
                report["results"]["observe_and_stats"] = {"observe_ms": observe_ms, "render_stats_ms": stats_ms}
                print("[PASS] ailu_observe + ailu_render_stats", file=sys.stderr)

                state_result, _ = await callTimed(session, "ailu_get_state")
                state = state_result.structured_content if isinstance(state_result.structured_content, dict) else {}
                scene_guid = str(state.get("scene_guid", ""))
                scene_revision = int(state.get("scene_revision", 0))

                before_result, before_ms = await callTimed(
                    session,
                    "ailu_capture_snapshot",
                    {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576},
                )
                before_bytes, before_meta, _ = extractImage(before_result)
                print(f"[PASS] capture before bytes={len(before_bytes)} ms={before_ms}", file=sys.stderr)

                run_id = uuid.uuid4().hex[:8]
                place_arguments = {
                    "scene_guid": scene_guid,
                    "expected_scene_revision": scene_revision,
                    "mesh_path": "engine://Meshs/src_res/sphere.alasset",
                    "name": f"DotM7Sphere_{run_id}",
                    "position": [0.0, 1.0, 0.0],
                    "select_created": False,
                }
                for attempt in range(20):
                    created = await session.call_tool("ailu_place_mesh", place_arguments)
                    if not created.is_error:
                        break
                    created_payload = created.structured_content if isinstance(created.structured_content, dict) else {}
                    if created_payload.get("error", {}).get("code") != "editor_not_ready" or attempt == 19:
                        break
                    await asyncio.sleep(0.5)
                expect(not created.is_error, f"ailu_place_mesh failed: {created.content}")
                print("[PASS] ailu_place_mesh before/after target", file=sys.stderr)

                stale = await session.call_tool(
                    "ailu_apply_transaction",
                    {
                        "expected_scene_guid": scene_guid,
                        "expected_scene_revision": scene_revision - 1 if scene_revision > 0 else scene_revision + 1,
                        "operations": [{"operation": "scene.create_entity", "arguments": {"name": f"DotM7Stale_{run_id}"}}],
                    },
                )
                expect(stale.is_error is True, "stale transaction should fail")
                stale_payload = stale.structured_content if isinstance(stale.structured_content, dict) else {}
                expect(stale_payload.get("error", {}).get("code") == "scene_revision_conflict", f"unexpected stale error: {stale_payload}")
                report["results"]["stale_revision_rejected"] = True
                print("[PASS] stale revision rejected before capture", file=sys.stderr)

                after_result, after_ms = await callTimed(
                    session,
                    "ailu_capture_snapshot",
                    {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576},
                )
                after_bytes, after_meta, _ = extractImage(after_result)
                expect(before_meta["png_sha256"] != after_meta["png_sha256"], "before/after PNG hashes are identical")
                undo_result, _ = await callTimed(session, "ailu_undo")
                expect(not undo_result.is_error, f"undo failed: {undo_result.content}")
                report["results"]["before_after"] = {
                    "before_ms": before_ms,
                    "after_ms": after_ms,
                    "before_bytes": len(before_bytes),
                    "after_bytes": len(after_bytes),
                    "before_sha256": before_meta["png_sha256"],
                    "after_sha256": after_meta["png_sha256"],
                    "undo_ok": True,
                }
                print("[PASS] before/after capture hash changed and mesh undone", file=sys.stderr)

                step_request, request_ms = await callTimed(session, "ailu_capture_view", {"view_kind": "scene", "width": 320, "height": 180})
                expect(not step_request.is_error, f"capture_view failed: {step_request.content}")
                capture_id = int(step_request.structured_content.get("capture_id", 0))
                expect(capture_id > 0, "capture_view did not return capture_id")
                status_payload: dict[str, Any] = {}
                deadline = time.monotonic() + 15.0
                while time.monotonic() < deadline:
                    status_result, _ = await callTimed(session, "ailu_capture_view_status", {"capture_id": capture_id})
                    expect(not status_result.is_error, f"capture status failed: {status_result.content}")
                    status_payload = status_result.structured_content if isinstance(status_result.structured_content, dict) else {}
                    if status_payload.get("state") == "completed":
                        break
                    expect(status_payload.get("state") not in ("failed", "cancelled"), f"capture ended as {status_payload.get('state')}")
                    await asyncio.sleep(0.15)
                expect(status_payload.get("state") == "completed", "capture did not complete in time")
                read_result, read_ms = await callTimed(session, "ailu_capture_view_read", {"capture_id": capture_id, "max_bytes": 1048576})
                step_bytes, step_meta, _ = extractImage(read_result)
                expect(step_meta["capture_id"] == capture_id and len(step_bytes) > 0, "step capture metadata mismatch")
                report["results"]["step_capture"] = {
                    "request_ms": request_ms,
                    "read_ms": read_ms,
                    "capture_id": capture_id,
                    "byte_size": len(step_bytes),
                    "png_sha256": step_meta["png_sha256"],
                    "render_frame": step_meta.get("render_frame"),
                }
                print("[PASS] capture_view -> status -> read image content", file=sys.stderr)

                restored_camera, restore_ms = await callTimed(session, "ailu_set_scene_camera", camera_restore)
                expect(not restored_camera.is_error, f"restore scene camera failed: {restored_camera.content}")
                restored_result, _ = await callTimed(session, "ailu_get_scene_camera")
                expect(not restored_result.is_error and isinstance(restored_result.structured_content, dict), f"get restored camera failed: {restored_result.content}")
                restored_data = restored_result.structured_content
                for key in ("position", "fov_degrees", "pitch_degrees", "yaw_degrees"):
                    original_value = camera_data.get(key)
                    restored_value = restored_data.get(key)
                    if isinstance(original_value, (list, tuple)):
                        matches = (
                            isinstance(restored_value, (list, tuple))
                            and len(restored_value) == len(original_value)
                            and all(abs(float(a) - float(b)) <= 1e-3 for a, b in zip(restored_value, original_value))
                        )
                    else:
                        matches = abs(float(restored_value) - float(original_value)) <= 1e-3
                    expect(matches, f"camera field {key} was not restored: {restored_value} vs {original_value}")
                report["results"]["camera_restored"] = {"elapsed_ms": restore_ms}
                print("[PASS] SceneView camera restored", file=sys.stderr)

                outputs = [camera_data, observe.structured_content, stats.structured_content, before_meta]
                report_text = json.dumps(sanitizeValue(outputs, token), ensure_ascii=True)
                expect(token not in report_text and "C:\\\\Users" not in report_text and "\\\\\\\\.\\\\pipe\\\\" not in report_text, "sensitive data leaked into output")
                report["results"]["no_credential_or_path_leak"] = True
                report["results"]["evidence_layers"] = {
                    "capture_transport": "completed",
                    "visual_acceptance": "not_claimed_by_dot_transport_only",
                }

    report["elapsed_ms"] = round((time.perf_counter() - started_at) * 1000.0, 3)
    report["status"] = "PASS"
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description="M7 Dot-side AiluEngine spatial and visual validation.")
    parser.add_argument("--url", default=os.environ.get("MCP_ENDPOINT", ""))
    args = parser.parse_args()
    try:
        token = loadToken()
        endpoint = args.url or os.environ.get("MCP_ENDPOINT", "").strip()
        if not endpoint:
            raise RuntimeError("Missing --url or MCP_ENDPOINT")
        report = asyncio.run(runTest(endpoint, token))
        print(json.dumps(report, ensure_ascii=True, separators=(",", ":")))
        return 0
    except Exception as exc:
        message = str(exc)
        try:
            token = os.environ.get("MCP_BEARER_TOKEN", "").strip()
            if token:
                message = message.replace(token, "<redacted>")
        except Exception:
            pass
        print(json.dumps({"test": "M7 AiluEngine spatial and visual Dot validation", "status": "FAIL", "error": f"{type(exc).__name__}: {message}"}, ensure_ascii=True), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
