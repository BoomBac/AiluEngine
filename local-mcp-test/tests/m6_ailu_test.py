from __future__ import annotations

import asyncio
import hashlib
import json
import os
import platform
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation

project_root = Path(__file__).resolve().parent.parent
repo_root = project_root.parent
reports_dir = project_root / "reports"
default_report_out = reports_dir / "m6-ailu-local.json"
endpoint = "http://127.0.0.1:8765/mcp"
base_tools = {"ping", "add", "get_server_info", "echo"}
read_tools = {
    "ailu_ping",
    "ailu_get_state",
    "ailu_list_methods",
    "ailu_get_type_schema",
    "ailu_query_entities",
    "ailu_inspect_entity",
    "ailu_asset_query",
    "ailu_asset_inspect",
    "ailu_preview_transaction",
    "ailu_recipe_preview",
}
write_tools = {
    "ailu_create_entity",
    "ailu_delete_entity",
    "ailu_rename_entity",
    "ailu_reparent_entity",
    "ailu_add_component",
    "ailu_remove_component",
    "ailu_set_property",
    "ailu_place_mesh",
    "ailu_instantiate_prefab",
    "ailu_apply_transaction",
    "ailu_undo",
    "ailu_redo",
    "ailu_recipe_apply",
}
ailu_tools = read_tools | write_tools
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
    preferred = Path(r"F:\AiluEngine\TestArtifacts\dot-mcp-m6\local")
    if preferred.drive and Path(preferred.drive + "\\").exists():
        preferred.mkdir(parents=True, exist_ok=True)
        return preferred
    return Path(tempfile.mkdtemp(prefix="dot-mcp-m6-local-"))


def resolveEditorExe() -> Path:
    candidates = [
        os.environ.get("MCP_AILU_EDITOR", "").strip(),
        os.environ.get("AILU_EDITOR_EXE", "").strip(),
        str(repo_root / "out" / "editor" / "bin" / "x64" / "debug" / "Editor.exe"),
        str(repo_root / "out" / "editor" / "bin" / "x64" / "Debug" / "Editor.exe"),
        str(repo_root / "build" / "Debug" / "Editor" / "Editor.exe"),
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


def sanitizeReportValue(value: Any, token: str, project_dir: Path) -> Any:
    replacements = [
        (token, "<redacted_token>"),
        (str(project_dir), "<project>"),
        (str(project_dir).replace("\\", "/"), "<project>"),
        (str(Path.home()), "<redacted_path>"),
        (str(Path.home()).replace("\\", "/"), "<redacted_path>"),
    ]
    if isinstance(value, str):
        result = value
        for old, new in replacements:
            if old:
                result = result.replace(old, new)
        return result
    if isinstance(value, dict):
        return {str(key): sanitizeReportValue(item, token, project_dir) for key, item in value.items()}
    if isinstance(value, list):
        return [sanitizeReportValue(item, token, project_dir) for item in value]
    return value


async def withSession(token: str, callback: Any) -> Any:
    headers = {"Authorization": f"Bearer {token}"}
    async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(90.0)) as client:
        async with streamable_http_client(endpoint, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="m6-ailu-test", version="0.1.0")) as session:
                return await callback(session)


async def callTool(session: ClientSession, name: str, arguments: dict[str, Any] | None = None) -> Any:
    return await session.call_tool(name, arguments or {})


def structured(result: Any, name: str) -> dict[str, Any]:
    expect(not result.is_error, f"{name} returned isError: {result.content!r}")
    payload = result.structured_content
    expect(isinstance(payload, dict), f"{name} did not return structuredContent")
    return payload


def errorPayload(result: Any, name: str) -> dict[str, Any]:
    expect(result.is_error, f"{name} should have failed")
    payload = result.structured_content
    return payload if isinstance(payload, dict) else {}


def startAiluServer(project_dir: Path, allow_write: bool) -> None:
    args = [str(project_root / "start.ps1"), "-NoTunnel", "-EnableAilu", "-AiluProject", str(project_dir), "-MaxBodyBytes", "524288"]
    if allow_write:
        args.append("-AllowAiluWrite")
    completed = runPowershell(args, capture=False)
    expect(completed.returncode == 0, "start.ps1 -EnableAilu failed; check logs/server.stderr.log")
    waitPort(8765, True)


def stopServer() -> None:
    completed = runPowershell([str(project_root / "stop.ps1")], capture=True)
    expect(completed.returncode == 0, f"stop.ps1 failed: {completed.stderr[-300:]}")
    waitPort(8765, False)
    expect(not (project_root / "runtime" / "state.json").exists(), "runtime state not removed after stop")
    expect(not (project_root / "runtime" / "auth_token.txt").exists(), "token file not removed after stop")


def launchEditor(editor_exe: Path, project_dir: Path, artifact_dir: Path) -> subprocess.Popen[bytes]:
    project_file = next(project_dir.glob("*.ailuproject"))
    session_file = project_dir / ".ailu" / "editor_session.json"
    if session_file.exists():
        session_file.unlink()
    editor_log = artifact_dir / "editor.log"
    editor_err = artifact_dir / "editor.err.log"
    process = subprocess.Popen(
        [str(editor_exe), str(project_file), "--automation-grant=read_only,safe_write", "--exit-after-frames", "100000"],
        cwd=str(project_dir),
        stdout=editor_log.open("wb"),
        stderr=editor_err.open("wb"),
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


async def testReadOnlySession() -> dict[str, Any]:
    results: dict[str, Any] = {}

    async def runTests(session: ClientSession) -> None:
        init_result = await session.initialize()
        expect(init_result.server_info.name == "Local MCP Test", "unexpected server identity")
        tools_result = await session.list_tools()
        tools_by_name = {tool.name: tool for tool in tools_result.tools}
        expect(base_tools | registered_ailu_tools == set(tools_by_name), f"unexpected tool set: {sorted(set(tools_by_name))}")
        for name in sorted(ailu_tools):
            tool = tools_by_name[name]
            expect(isinstance(tool.input_schema, dict) and bool(tool.input_schema), f"{name} missing inputSchema")
            expect(isinstance(tool.output_schema, dict) and bool(tool.output_schema), f"{name} missing outputSchema")
            expect(tool.annotations is not None, f"{name} missing annotations")
            expect(tool.annotations.open_world_hint is False, f"{name} openWorldHint should be false")
            if name in read_tools:
                expect(tool.annotations.read_only_hint is True, f"{name} should be readOnly")
                expect(tool.annotations.destructive_hint is False, f"{name} destructiveHint should be false")
            else:
                expect(tool.annotations.read_only_hint is False, f"{name} should not be readOnly")
                expect(tool.annotations.destructive_hint is False, f"{name} destructiveHint should be false")
            if name in ("ailu_apply_transaction", "ailu_recipe_apply"):
                required = set(tool.input_schema.get("required", []))
                expect({"expected_scene_guid", "expected_scene_revision"}.issubset(required), f"{name} missing mandatory scene guards")
        results["tools"] = {"total": len(tools_by_name), "ailu_tools": sorted(registered_ailu_tools)}
        print("[PASS] initialize + tools/list with 23 Ailu tools and annotations")

        state = structured(await callTool(session, "ailu_get_state"), "ailu_get_state")
        expect(isinstance(state.get("scene_guid"), str) and state["scene_guid"], "missing scene_guid")
        expect(isinstance(state.get("scene_revision"), int), "missing scene_revision alias")
        scene_guid = state["scene_guid"]
        revision_before = state["scene_revision"]
        results["state"] = state
        print("[PASS] ailu_get_state")

        listed = structured(await callTool(session, "ailu_query_entities", {"offset": 0, "limit": 5}), "ailu_query_entities")
        expect(listed.get("scene_guid") == scene_guid and isinstance(listed.get("items"), list), "unexpected query_entities payload")
        results["query_entities"] = {"count": len(listed["items"]), "has_more": listed.get("has_more")}
        print("[PASS] ailu_query_entities")

        schema = structured(await callTool(session, "ailu_get_type_schema", {"type_name": "Ailu.ECS.TransformComponent"}), "ailu_get_type_schema")
        expect(isinstance(schema, dict) and bool(schema), "empty type schema")
        methods = structured(await callTool(session, "ailu_list_methods", {"prefix": "scene."}), "ailu_list_methods")
        expect(all(str(item.get("name", "")).startswith("scene.") for item in methods.get("methods", [])), "prefix filter failed")
        assets = structured(await callTool(session, "ailu_asset_query", {"limit": 5}), "ailu_asset_query")
        expect(isinstance(assets.get("items"), list), "unexpected asset query payload")
        results["schema_and_assets"] = {"method_count": len(methods.get("methods", [])), "asset_count": len(assets["items"])}
        print("[PASS] ailu_get_type_schema + ailu_list_methods + ailu_asset_query")

        denied_create = await callTool(session, "ailu_create_entity", {"name": "M6_ReadOnly_Denied"})
        expect(denied_create.is_error is True and "Write access is disabled (MCP_AILU_ALLOW_WRITE!=1)" in str(denied_create.content), "create_entity should be write-gated")
        denied_tx = await callTool(
            session,
            "ailu_apply_transaction",
            {
                "expected_scene_guid": scene_guid,
                "expected_scene_revision": revision_before,
                "operations": [{"operation": "scene.create_entity", "arguments": {"name": "M6_ReadOnly_Tx"}}],
            },
        )
        expect(denied_tx.is_error is True and "Write access is disabled (MCP_AILU_ALLOW_WRITE!=1)" in str(denied_tx.content), "apply_transaction should be write-gated")
        state_after = structured(await callTool(session, "ailu_get_state"), "ailu_get_state after denied writes")
        expect(state_after["scene_revision"] == revision_before and state_after["scene_guid"] == scene_guid, "scene changed while write-disabled")
        results["write_gate"] = {"create_denied": True, "apply_denied": True, "revision_unchanged": True}
        print("[PASS] write-disabled gate blocks L0/L1 and leaves revision unchanged")

    token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
    await withSession(token, runTests)
    return results


async def testWriteSession() -> dict[str, Any]:
    results: dict[str, Any] = {}

    async def runTests(session: ClientSession) -> None:
        await session.initialize()

        async def currentState() -> dict[str, Any]:
            return structured(await callTool(session, "ailu_get_state"), "ailu_get_state")

        state = await currentState()
        scene_guid = state["scene_guid"]
        revision = state["scene_revision"]

        created = structured(await callTool(session, "ailu_create_entity", {"name": "M6_L0"}), "ailu_create_entity")
        entity_guid = created["entity_guid"]
        structured(await callTool(session, "ailu_rename_entity", {"entity_guid": entity_guid, "new_name": "M6_L0_Renamed"}), "ailu_rename_entity")
        revision = (await currentState())["scene_revision"]
        structured(
            await callTool(
                session,
                "ailu_set_property",
                {
                    "entity_guid": entity_guid,
                    "component_type": "Ailu.ECS.TransformComponent",
                    "property_path": "_local_transform._position",
                    "value": [1.0, 2.0, 3.0],
                    "expected_scene_revision": revision,
                },
            ),
            "ailu_set_property",
        )
        inspected = structured(await callTool(session, "ailu_inspect_entity", {"entity_guid": entity_guid, "include_properties": True}), "ailu_inspect_entity")
        expect(inspected.get("name") == "M6_L0_Renamed", f"unexpected renamed entity: {inspected}")
        expect("_local_transform._position" in json.dumps(inspected), "missing property values")
        for _ in range(3):
            undo_result = structured(await callTool(session, "ailu_undo"), "ailu_undo")
            expect(isinstance(undo_result.get("scene_revision"), int), "undo did not return scene_revision")
        query_after_undo = structured(await callTool(session, "ailu_query_entities", {"name": "M6_L0_Renamed", "name_match": "exact", "limit": 5}), "query after undo")
        expect(not query_after_undo.get("items"), "entity remained after three undos")
        redo_result = structured(await callTool(session, "ailu_redo"), "ailu_redo")
        expect(isinstance(redo_result.get("scene_revision"), int), "redo did not return scene_revision")
        query_after_redo = structured(await callTool(session, "ailu_query_entities", {"name": "M6_L0", "name_match": "exact", "limit": 5}), "query after redo")
        expect(len(query_after_redo.get("items", [])) == 1, "redo did not recreate original entity")
        results["l0_undo_redo"] = {"entity_guid": entity_guid, "undo_count": 3, "redo_ok": True}
        print("[PASS] L0 create/rename/set_property/inspect + undo x3 + redo")

        state = await currentState()
        scene_guid = state["scene_guid"]
        revision = state["scene_revision"]
        transaction = {
            "expected_scene_guid": scene_guid,
            "expected_scene_revision": revision,
            "operations": [
                {"operation": "scene.create_entity", "temporary_id": "root", "arguments": {"name": "M6_TxRoot"}},
                {"operation": "scene.create_entity", "temporary_id": "child", "arguments": {"name": "M6_TxChild"}},
                {"operation": "scene.add_component", "arguments": {"entity_guid": "$root", "component_type": "Ailu.ECS.CCamera"}},
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$root", "component_type": "Ailu.ECS.CCamera"},
                        "property_path": "_camera._fov_h",
                        "value": 60.0,
                    },
                },
            ],
        }
        preview = structured(await callTool(session, "ailu_preview_transaction", {"operations": transaction["operations"]}), "ailu_preview_transaction")
        expect(preview.get("apply_required") is True and len(preview.get("operations", [])) == 4, "preview did not summarize operations")
        applied = structured(await callTool(session, "ailu_apply_transaction", transaction), "ailu_apply_transaction")
        expect(isinstance(applied.get("scene_revision"), int), "apply_transaction did not return revision")
        root_items = structured(await callTool(session, "ailu_query_entities", {"name": "M6_TxRoot", "name_match": "exact", "limit": 5}), "query tx root")["items"]
        child_items = structured(await callTool(session, "ailu_query_entities", {"name": "M6_TxChild", "name_match": "exact", "limit": 5}), "query tx child")["items"]
        expect(len(root_items) == 1 and len(child_items) == 1, "transaction entities missing")
        undone = structured(await callTool(session, "ailu_undo"), "undo transaction")
        expect(isinstance(undone.get("scene_revision"), int), "transaction undo did not return revision")
        expect(not structured(await callTool(session, "ailu_query_entities", {"name": "M6_TxRoot", "name_match": "exact"}), "query tx root after undo")["items"], "transaction undo left root")
        expect(not structured(await callTool(session, "ailu_query_entities", {"name": "M6_TxChild", "name_match": "exact"}), "query tx child after undo")["items"], "transaction undo left child")
        results["l1_positive"] = {"operations": 4, "single_undo_restored": True}
        print("[PASS] L1 transaction $temp_id + single-step undo")

        state = await currentState()
        revision_before_failure = state["scene_revision"]
        failed = await callTool(
            session,
            "ailu_apply_transaction",
            {
                "expected_scene_guid": scene_guid,
                "expected_scene_revision": revision_before_failure,
                "operations": [
                    {"operation": "scene.create_entity", "arguments": {"name": "M6_TxRollback"}},
                    {"operation": "scene.add_component", "arguments": {"entity_guid": "$missing", "component_type": "Ailu.ECS.DoesNotExist"}},
                ],
            },
        )
        failed_payload = errorPayload(failed, "rollback transaction")
        details = failed_payload.get("error", {}).get("details", {})
        expect(details.get("failed_operation_index") == 1, f"unexpected failed_operation_index: {details}")
        expect(details.get("state_restored") is True, f"rollback did not report state_restored: {details}")
        state_after_failure = await currentState()
        expect(state_after_failure["scene_revision"] == revision_before_failure, "revision changed after failed transaction")
        expect(not structured(await callTool(session, "ailu_query_entities", {"name": "M6_TxRollback", "name_match": "exact"}), "query rollback")["items"], "failed transaction left entity")
        results["l1_negative"] = {"failed_operation_index": 1, "state_restored": True, "revision_unchanged": True}
        print("[PASS] L1 mid-transaction failure rolls back and restores revision")

        stale_revision = max(0, revision_before_failure - 1) if revision_before_failure > 0 else 0
        if stale_revision == revision_before_failure:
            stale_revision = revision_before_failure + 1
        stale_tx = await callTool(
            session,
            "ailu_apply_transaction",
            {
                "expected_scene_guid": scene_guid,
                "expected_scene_revision": stale_revision,
                "operations": [{"operation": "scene.create_entity", "arguments": {"name": "M6_Stale"}}],
            },
        )
        expect(errorPayload(stale_tx, "stale transaction").get("error", {}).get("code") == "scene_revision_conflict", "stale transaction should fail with scene_revision_conflict")
        stale_property = await callTool(
            session,
            "ailu_set_property",
            {
                "entity_guid": entity_guid,
                "component_type": "Ailu.ECS.TransformComponent",
                "property_path": "_local_transform._position",
                "value": [4.0, 5.0, 6.0],
                "expected_scene_revision": stale_revision,
            },
        )
        expect(errorPayload(stale_property, "stale set_property").get("error", {}).get("code") == "scene_revision_conflict", "stale set_property should fail with scene_revision_conflict")
        wrong_guid_tx = await callTool(
            session,
            "ailu_apply_transaction",
            {
                "expected_scene_guid": "00000000-0000-0000-0000-000000000001",
                "expected_scene_revision": revision_before_failure,
                "operations": [{"operation": "scene.create_entity", "arguments": {"name": "M6_WrongScene"}}],
            },
        )
        expect(errorPayload(wrong_guid_tx, "wrong scene guid").get("error", {}).get("code") == "scene_revision_conflict", "wrong scene guid should fail")
        results["optimistic_conflicts"] = {"stale_transaction": True, "stale_set_property": True, "wrong_scene_guid": True}
        print("[PASS] stale revision and wrong scene GUID are rejected")

        recipe = {
            "id": "m6_minimal",
            "version": 1,
            "entities": [{"id": "marker", "name": "M6_RecipeEntity", "position": [0.0, 0.0, 0.0]}],
        }
        recipe_preview = structured(await callTool(session, "ailu_recipe_preview", {"recipe": recipe}), "ailu_recipe_preview")
        expect(recipe_preview.get("valid") is True and recipe_preview.get("dry_run") is True, f"recipe preview failed: {recipe_preview}")
        state = await currentState()
        recipe_apply = structured(
            await callTool(
                session,
                "ailu_recipe_apply",
                {
                    "expected_scene_guid": state["scene_guid"],
                    "expected_scene_revision": state["scene_revision"],
                    "recipe": recipe,
                },
            ),
            "ailu_recipe_apply",
        )
        expect(recipe_apply.get("recipe_id") == "m6_minimal", "recipe apply response mismatch")
        expect(len(structured(await callTool(session, "ailu_query_entities", {"name": "M6_RecipeEntity", "name_match": "exact"}), "query recipe entity")["items"]) == 1, "recipe entity missing")
        structured(await callTool(session, "ailu_undo"), "undo recipe")
        expect(not structured(await callTool(session, "ailu_query_entities", {"name": "M6_RecipeEntity", "name_match": "exact"}), "query recipe entity after undo")["items"], "recipe entity remained after undo")
        results["l2_recipe"] = {"preview_valid": True, "apply_and_undo": True}
        print("[PASS] L2 recipe preview + minimal apply + undo")

    token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
    await withSession(token, runTests)
    return results


def main() -> int:
    artifact_root = getArtifactRoot() / f"m6-{uuid.uuid4().hex[:8]}"
    artifact_root.mkdir(parents=True, exist_ok=True)
    editor_process: subprocess.Popen[bytes] | None = None
    server_started = False
    token = ""
    report: dict[str, Any] = {
        "test": "M6 AiluEngine tools and undo local validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {"os": platform.platform(), "python_version": platform.python_version()},
        "results": {},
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

        startAiluServer(project_dir, allow_write=False)
        server_started = True
        token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
        report["results"]["read_only"] = asyncio.run(testReadOnlySession())
        stopServer()
        server_started = False

        startAiluServer(project_dir, allow_write=True)
        server_started = True
        token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
        report["results"]["write"] = asyncio.run(testWriteSession())
        stopServer()
        server_started = False

        expect(sha256File(scene_file) == scene_hash_before, "scene file was modified without scene.save")
        expect(not (project_root / "runtime" / "state.json").exists(), "runtime state not removed")
        expect(not (project_root / "runtime" / "auth_token.txt").exists(), "token file not removed")
        server_log = (project_root / "logs" / "server.log").read_text(encoding="utf-8", errors="replace") if (project_root / "logs" / "server.log").exists() else ""
        report_text = json.dumps(report, ensure_ascii=True)
        expect("\\\\.\\pipe\\" not in server_log and "Authorization" not in server_log and "Bearer " not in server_log, "server log leaked sensitive transport data")
        expect(token not in server_log, "server log leaked bearer token")
        expect("\\\\.\\pipe\\" not in report_text and token not in report_text and "Bearer " not in report_text, "report leaked sensitive transport data")
        expect(str(Path.home()) not in report_text and str(project_dir) not in report_text, "report leaked local paths")
        report["results"]["integrity"] = {"scene_sha256_before": scene_hash_before, "scene_sha256_after": sha256File(scene_file), "unchanged": True}
        report["status"] = "PASS"
        print("[PASS] M6 local validation")
        return 0
    except Exception as exc:
        report["error"] = sanitizeReportValue(f"{type(exc).__name__}: {exc}", token, artifact_root)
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
        output_path.write_text(json.dumps(sanitizeReportValue(report, token, artifact_root), ensure_ascii=True, indent=2) + "\n", encoding="utf-8")
        print(f"Report: {output_path}")


if __name__ == "__main__":
    sys.exit(main())
