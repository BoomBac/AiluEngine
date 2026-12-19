from __future__ import annotations

import argparse
import asyncio
import importlib.metadata
import json
import os
import platform
import sys
import time
import uuid
from pathlib import Path
from datetime import datetime, timezone
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation

base_tools = {"ping", "add", "get_server_info", "echo"}
ailu_tools = {
    "ailu_ping",
    "ailu_get_state",
    "ailu_list_methods",
    "ailu_get_type_schema",
    "ailu_query_entities",
    "ailu_inspect_entity",
    "ailu_asset_query",
    "ailu_asset_inspect",
    "ailu_create_entity",
    "ailu_delete_entity",
    "ailu_rename_entity",
    "ailu_reparent_entity",
    "ailu_add_component",
    "ailu_remove_component",
    "ailu_set_property",
    "ailu_place_mesh",
    "ailu_instantiate_prefab",
    "ailu_preview_transaction",
    "ailu_apply_transaction",
    "ailu_undo",
    "ailu_redo",
    "ailu_recipe_preview",
    "ailu_recipe_apply",
}
m7_extra_tools = {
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
m8_lock_tools = {
    "ailu_acquire_scene_lock",
    "ailu_renew_scene_lock",
    "ailu_release_scene_lock",
    "ailu_get_scene_lock_status",
}
registered_ailu_tools = ailu_tools | m7_extra_tools | m8_lock_tools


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


async def callToolTimed(session: ClientSession, name: str, arguments: dict[str, Any] | None = None) -> tuple[Any, float]:
    started = time.perf_counter()
    result = await session.call_tool(name, arguments or {})
    return result, round((time.perf_counter() - started) * 1000.0, 3)


async def runTest(endpoint: str, token: str) -> dict[str, Any]:
    report: dict[str, Any] = {
        "test": "M6 AiluEngine tools and undo Dot validation",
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
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="dot-m6-ailu-test", version="0.1.0")) as session:
                init_result = await session.initialize()
                expect(init_result.server_info.name == "Local MCP Test", "unexpected server name")
                tools_result = await session.list_tools()
                tools_by_name = {tool.name: tool for tool in tools_result.tools}
                expect(base_tools | registered_ailu_tools == set(tools_by_name), f"unexpected tool set: {sorted(set(tools_by_name))}")
                report["results"]["initialize_tools"] = {"protocol_version": init_result.protocol_version, "total_tools": len(tools_by_name), "ailu_tool_count": len(ailu_tools)}
                print("[PASS] initialize + tools/list", file=sys.stderr)

                state_result, state_ms = await callToolTimed(session, "ailu_get_state")
                expect(not state_result.is_error, f"ailu_get_state failed: {state_result.content}")
                state = state_result.structured_content
                expect(isinstance(state, dict) and isinstance(state.get("scene_guid"), str) and isinstance(state.get("scene_revision"), int), f"unexpected state: {state}")
                scene_guid = state["scene_guid"]
                revision = state["scene_revision"]
                state_text = json.dumps(state, ensure_ascii=True)
                expect(str(Path.home()) not in state_text and "C:\\\\Users" not in state_text and "\\\\.\\pipe\\" not in state_text, "state leaked local path")
                report["results"]["get_state"] = {"elapsed_ms": state_ms, "scene_revision": revision, "editor_mode": state.get("editor_mode")}
                print(f"[PASS] ailu_get_state revision={revision}", file=sys.stderr)

                run_id = uuid.uuid4().hex[:8]
                root_name = f"DotM6Root_{run_id}"
                child_name = f"DotM6Child_{run_id}"
                operations = [
                    {"operation": "scene.create_entity", "temporary_id": "root", "arguments": {"name": root_name}},
                    {"operation": "scene.create_entity", "temporary_id": "child", "arguments": {"name": child_name}},
                    {"operation": "scene.add_component", "arguments": {"entity_guid": "$root", "component_type": "Ailu.ECS.CCamera"}},
                    {
                        "operation": "scene.set_property",
                        "arguments": {
                            "target": {"entity_guid": "$root", "component_type": "Ailu.ECS.CCamera"},
                            "property_path": "_camera._fov_h",
                            "value": 60.0,
                        },
                    },
                ]
                preview_result, preview_ms = await callToolTimed(session, "ailu_preview_transaction", {"operations": operations})
                expect(not preview_result.is_error and isinstance(preview_result.structured_content, dict) and preview_result.structured_content.get("apply_required") is True, f"preview failed: {preview_result.content}")
                report["results"]["preview_transaction"] = {"elapsed_ms": preview_ms, "operations": len(preview_result.structured_content.get("operations", []))}
                print("[PASS] ailu_preview_transaction", file=sys.stderr)

                apply_result, apply_ms = await callToolTimed(
                    session,
                    "ailu_apply_transaction",
                    {"expected_scene_guid": scene_guid, "expected_scene_revision": revision, "operations": operations},
                )
                expect(not apply_result.is_error, f"apply_transaction failed: {apply_result.content}")
                applied = apply_result.structured_content
                expect(isinstance(applied, dict) and isinstance(applied.get("scene_revision"), int), f"unexpected apply payload: {applied}")
                new_revision = applied["scene_revision"]
                report["results"]["apply_transaction"] = {"elapsed_ms": apply_ms, "scene_revision": new_revision}
                print(f"[PASS] ailu_apply_transaction revision={new_revision}", file=sys.stderr)

                query_result, query_ms = await callToolTimed(session, "ailu_query_entities", {"name": root_name, "name_match": "exact", "limit": 5})
                expect(not query_result.is_error, f"query_entities failed: {query_result.content}")
                query = query_result.structured_content
                expect(isinstance(query, dict) and len(query.get("items", [])) == 1, f"created root entity missing: {query}")
                root_guid = query["items"][0]["entity_guid"]
                inspect_result, inspect_ms = await callToolTimed(session, "ailu_inspect_entity", {"entity_guid": root_guid, "include_properties": True})
                expect(not inspect_result.is_error, f"inspect_entity failed: {inspect_result.content}")
                inspected = inspect_result.structured_content
                component_types = {entry.get("type") for entry in inspected.get("components", [])}
                expect("Ailu.ECS.CCamera" in component_types, f"CCamera missing after transaction: {component_types}")
                report["results"]["query_and_inspect"] = {"query_ms": query_ms, "inspect_ms": inspect_ms, "root_guid": root_guid, "component_types": sorted(str(item) for item in component_types)}
                print("[PASS] $temp_id transaction + query + inspect", file=sys.stderr)

                stale_revision = max(0, new_revision - 1) if new_revision > 0 else new_revision + 1
                if stale_revision == new_revision:
                    stale_revision = new_revision + 1
                stale_result, stale_ms = await callToolTimed(
                    session,
                    "ailu_apply_transaction",
                    {
                        "expected_scene_guid": scene_guid,
                        "expected_scene_revision": stale_revision,
                        "operations": [{"operation": "scene.create_entity", "arguments": {"name": f"DotM6Stale_{run_id}"}}],
                    },
                )
                expect(stale_result.is_error is True, "stale revision should be rejected")
                stale_payload = stale_result.structured_content if isinstance(stale_result.structured_content, dict) else {}
                expect(stale_payload.get("error", {}).get("code") == "scene_revision_conflict", f"unexpected stale error: {stale_payload}")
                report["results"]["stale_revision_rejected"] = {"elapsed_ms": stale_ms, "code": "scene_revision_conflict"}
                print("[PASS] stale revision rejected", file=sys.stderr)

                undo_result, undo_ms = await callToolTimed(session, "ailu_undo")
                expect(not undo_result.is_error, f"ailu_undo failed: {undo_result.content}")
                undone = undo_result.structured_content
                expect(isinstance(undone, dict) and isinstance(undone.get("scene_revision"), int), f"undo missing revision: {undone}")
                query_after_result, query_after_ms = await callToolTimed(session, "ailu_query_entities", {"name": root_name, "name_match": "exact", "limit": 5})
                expect(not query_after_result.is_error and isinstance(query_after_result.structured_content, dict) and not query_after_result.structured_content.get("items"), "undo did not remove transaction entities")
                report["results"]["undo"] = {"elapsed_ms": undo_ms, "scene_revision": undone["scene_revision"], "query_ms": query_after_ms, "entities_removed": True}
                print("[PASS] ailu_undo removed entire transaction", file=sys.stderr)

                outputs = [state, applied, query, inspected, stale_payload, undone]
                report_text = json.dumps(sanitizeValue(outputs, token), ensure_ascii=True)
                expect(token not in report_text and "\\\\.\\pipe\\" not in report_text and "C:\\\\Users" not in report_text, "sensitive data leaked into tool output")
                report["results"]["no_credential_or_path_leak"] = True

    report["elapsed_ms"] = round((time.perf_counter() - started_at) * 1000.0, 3)
    report["status"] = "PASS"
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description="M6 Dot-side AiluEngine tools and undo validation.")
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
        print(json.dumps({"test": "M6 AiluEngine tools and undo Dot validation", "status": "FAIL", "error": f"{type(exc).__name__}: {message}"}, ensure_ascii=True), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
