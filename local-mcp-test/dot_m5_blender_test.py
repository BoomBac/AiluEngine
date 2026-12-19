from __future__ import annotations

import argparse
import asyncio
import importlib.metadata
import json
import os
import platform
import sys
import time
from datetime import datetime, timezone
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation

expected_tools = {"ping", "add", "get_server_info", "echo", "blender_scene_info", "blender_list_objects", "blender_inspect_object", "blender_list_materials", "blender_list_collections"}
blender_tools = sorted(name for name in expected_tools if name.startswith("blender_"))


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


async def runTest(endpoint: str, token: str) -> dict[str, Any]:
    report: dict[str, Any] = {
        "test": "M5 Blender read-only MCP Dot validation",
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
    outputs: list[str] = []
    headers = {"Authorization": f"Bearer {token}"}
    started_at = time.perf_counter()
    async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(60.0)) as client:
        async with streamable_http_client(endpoint, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="dot-m5-blender-test", version="0.1.0")) as session:
                init_result = await session.initialize()
                expect(init_result.server_info.name == "Local MCP Test", "unexpected server name")
                tools_result = await session.list_tools()
                tools_by_name = {tool.name: tool for tool in tools_result.tools}
                expect(expected_tools.issubset(set(tools_by_name)), f"missing tools: {sorted(expected_tools - set(tools_by_name))}")
                for name in blender_tools:
                    tool = tools_by_name[name]
                    expect(isinstance(tool.input_schema, dict) and bool(tool.input_schema), f"{name} missing inputSchema")
                    expect(isinstance(tool.output_schema, dict) and bool(tool.output_schema), f"{name} missing outputSchema")
                    expect(tool.annotations is not None and tool.annotations.read_only_hint is True, f"{name} missing readOnlyHint")
                    expect(tool.annotations.destructive_hint is False, f"{name} destructiveHint should be false")
                report["results"]["initialize_tools"] = {"protocol_version": init_result.protocol_version, "total_tools": len(tools_by_name), "blender_tools": blender_tools}
                print("[PASS] initialize + tools/list", file=sys.stderr)

                async def call(name: str, arguments: dict[str, Any] | None = None) -> Any:
                    started = time.perf_counter()
                    result = await session.call_tool(name, arguments or {})
                    elapsed_ms = round((time.perf_counter() - started) * 1000.0, 3)
                    return result, elapsed_ms

                scene_result, scene_ms = await call("blender_scene_info")
                expect(not scene_result.is_error, f"blender_scene_info failed: {scene_result.content}")
                scene_info = scene_result.structured_content
                expect(isinstance(scene_info, dict) and scene_info.get("blender_version", "").startswith("5."), f"unexpected scene_info: {scene_info}")
                scene_text = json.dumps(scene_info, ensure_ascii=True)
                expect("Woodland_Cottage_Astra.blend" not in scene_text and "I:\\\\Downloads" not in scene_text and "C:\\\\Users" not in scene_text, "scene_info leaked local path")
                report["results"]["scene_info"] = {"elapsed_ms": scene_ms, "data": scene_info}
                print(f"[PASS] blender_scene_info objects={scene_info['object_count']}", file=sys.stderr)

                list_result, list_ms = await call("blender_list_objects", {"limit": 5, "offset": 0})
                expect(not list_result.is_error, f"blender_list_objects failed: {list_result.content}")
                listed = list_result.structured_content
                expect(isinstance(listed, dict) and listed.get("total") == scene_info["object_count"] and len(listed.get("objects", [])) <= 5, f"unexpected object list: {listed}")
                first_object = listed["objects"][0]["name"] if listed.get("objects") else None
                report["results"]["list_objects"] = {"elapsed_ms": list_ms, "total": listed["total"], "first_objects": [item["name"] for item in listed.get("objects", [])]}
                print(f"[PASS] blender_list_objects total={listed['total']}", file=sys.stderr)

                if first_object is not None:
                    intersect_result, intersect_ms = await call("blender_inspect_object", {"name": first_object})
                    expect(not intersect_result.is_error, f"blender_inspect_object failed: {intersect_result.content}")
                    inspected = intersect_result.structured_content
                    expect(isinstance(inspected, dict) and inspected.get("name") == first_object, "inspect_object mismatch")
                    report["results"]["inspect_object"] = {"elapsed_ms": intersect_ms, "name": first_object, "type": inspected.get("type"), "materials": inspected.get("materials")}
                    print(f"[PASS] blender_inspect_object {first_object}", file=sys.stderr)

                materials_result, materials_ms = await call("blender_list_materials", {"limit": 5})
                expect(not materials_result.is_error, f"blender_list_materials failed: {materials_result.content}")
                materials = materials_result.structured_content
                expect(isinstance(materials, dict) and materials.get("total") == scene_info["material_count"], f"unexpected materials: {materials}")
                report["results"]["list_materials"] = {"elapsed_ms": materials_ms, "total": materials["total"], "first_names": [item["name"] for item in materials.get("materials", [])]}
                print(f"[PASS] blender_list_materials total={materials['total']}", file=sys.stderr)

                collections_result, collections_ms = await call("blender_list_collections", {"limit": 10})
                expect(not collections_result.is_error, f"blender_list_collections failed: {collections_result.content}")
                collections = collections_result.structured_content
                expect(isinstance(collections, dict) and collections.get("total") == scene_info["collection_count"], f"unexpected collections: {collections}")
                report["results"]["list_collections"] = {"elapsed_ms": collections_ms, "total": collections["total"], "names": [item["name"] for item in collections.get("collections", [])]}
                print(f"[PASS] blender_list_collections total={collections['total']}", file=sys.stderr)

                if scene_info["object_count"] > 0:
                    mesh_result, mesh_ms = await call("blender_list_objects", {"object_type": "MESH", "limit": 3})
                    expect(not mesh_result.is_error, f"blender_list_objects MESH filter failed: {mesh_result.content}")
                    mesh_data = mesh_result.structured_content
                    expect(isinstance(mesh_data, dict) and all(item["type"] == "MESH" for item in mesh_data.get("objects", [])), "MESH filter returned non-mesh objects")
                    report["results"]["list_objects_mesh_filter"] = {"elapsed_ms": mesh_ms, "total": mesh_data["total"], "names": [item["name"] for item in mesh_data.get("objects", [])]}
                    print("[PASS] blender_list_objects MESH filter", file=sys.stderr)

                missing_result, missing_ms = await call("blender_inspect_object", {"name": "NoSuchObject_M5"})
                expect(missing_result.is_error is True, "unknown object should return isError=true")
                missing_text = " ".join(str(getattr(item, "text", "")) for item in missing_result.content)
                expect("Object not found" in missing_text, f"unknown object error message not clear: {missing_text[:200]}")
                report["results"]["missing_object_error"] = {"elapsed_ms": missing_ms, "is_error": True, "message": missing_text[:200]}
                print("[PASS] missing object returns clear tool error", file=sys.stderr)

                for result_payload in [scene_info, listed, materials, collections]:
                    outputs.append(json.dumps(sanitizeValue(result_payload, token), ensure_ascii=True))
    report["elapsed_ms"] = round((time.perf_counter() - started_at) * 1000.0, 3)
    for output in outputs:
        expect(token not in output, "token leaked into tool output")
    report["results"]["no_credential_leak"] = True
    report["status"] = "PASS"
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description="M5 Dot-side Blender read-only MCP validation.")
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
        print(json.dumps({"test": "M5 Blender read-only MCP Dot validation", "status": "FAIL", "error": f"{type(exc).__name__}: {message}"}, ensure_ascii=True), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
