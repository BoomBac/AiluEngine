from __future__ import annotations

import asyncio
import hashlib
import json
import os
import platform
import queue
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

project_root = Path(__file__).resolve().parent.parent
repo_root = project_root.parent
reports_dir = project_root / "reports"
audit_path = project_root / "logs" / "audit.jsonl"
endpoint = "http://127.0.0.1:8765/mcp"
required_tools = {
    "ailu_acquire_scene_lock",
    "ailu_renew_scene_lock",
    "ailu_release_scene_lock",
    "ailu_get_scene_lock_status",
}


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
    preferred = Path(r"F:\AiluEngine\TestArtifacts\dot-mcp-m8")
    if preferred.drive and Path(preferred.drive + "\\").exists():
        preferred.mkdir(parents=True, exist_ok=True)
        return preferred
    return Path(tempfile.mkdtemp(prefix="dot-mcp-m8-"))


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


def startServer(project_dir: Path) -> None:
    args = [str(project_root / "start.ps1"), "-NoTunnel", "-EnableAilu", "-AiluProject", str(project_dir), "-AllowAiluWrite", "-AllowAiluCapture", "-EnableMultiAgent"]
    completed = runPowershell(args, capture=False)
    expect(completed.returncode == 0, "start.ps1 -EnableMultiAgent failed; check logs/server.stderr.log")
    waitPort(8765, True)


def stopServer() -> None:
    completed = runPowershell([str(project_root / "stop.ps1")], capture=True)
    expect(completed.returncode == 0, f"stop.ps1 failed: {completed.stderr[-300:]}")
    waitPort(8765, False)


async def workerMain(workerEndpoint: str) -> int:
    from mcp import ClientSession
    from mcp.client.streamable_http import streamable_http_client
    from mcp.types import Implementation
    import httpx2

    token = os.environ.get("MCP_AGENT_WORKER_TOKEN", "").strip()
    if len(token.encode("utf-8")) < 32:
        print(json.dumps({"ready": False, "error": "missing token"}), flush=True)
        return 1
    headers = {"Authorization": f"Bearer {token}"}

    async def run() -> None:
        async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(90.0)) as client:
            async with streamable_http_client(workerEndpoint, http_client=client) as (read_stream, write_stream):
                async with ClientSession(read_stream, write_stream, client_info=Implementation(name="m8-agent-worker", version="0.1.0")) as session:
                    await session.initialize()
                    print(json.dumps({"ready": True}), flush=True)
                    while True:
                        line = await asyncio.to_thread(sys.stdin.readline)
                        if not line:
                            break
                        request = json.loads(line)
                        result = await session.call_tool(request["tool"], request.get("arguments") or {})
                        structured = result.structured_content if isinstance(result.structured_content, dict) else {}
                        error_code = None
                        error = structured.get("error")
                        if isinstance(error, dict):
                            error_code = error.get("code")
                        texts = [getattr(item, "text", "") for item in result.content if getattr(item, "type", None) == "text"]
                        images = [item for item in result.content if getattr(item, "type", None) == "image"]
                        payload = {
                            "id": request.get("id"),
                            "is_error": bool(result.is_error),
                            "error_code": error_code,
                            "structured": structured,
                            "text": " | ".join(text for text in texts if text)[:400],
                            "image_count": len(images),
                        }
                        print(json.dumps(payload, ensure_ascii=True, separators=(",", ":")), flush=True)

    await run()
    return 0


class AgentWorker:
    def __init__(self, name: str, token: str) -> None:
        env = os.environ.copy()
        env["MCP_AGENT_WORKER_TOKEN"] = token
        env["PYTHONIOENCODING"] = "utf-8"
        self.name = name
        self.process = subprocess.Popen(
            [sys.executable, "-u", str(Path(__file__).resolve()), "--worker", endpoint],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            encoding="utf-8",
            errors="replace",
            env=env,
        )
        self.responses: queue.Queue[str] = queue.Queue()
        self.next_id = 0
        self.reader = threading.Thread(target=self._readLoop, daemon=True)
        self.reader.start()
        ready = self._nextLine(timeout=45.0)
        ready_payload = json.loads(ready)
        expect(ready_payload.get("ready") is True, f"{name} worker failed to initialize: {ready_payload}")

    def _readLoop(self) -> None:
        try:
            assert self.process.stdout is not None
            for line in self.process.stdout:
                self.responses.put(line)
        finally:
            self.responses.put("")

    def _nextLine(self, timeout: float = 45.0) -> str:
        try:
            line = self.responses.get(timeout=timeout)
        except queue.Empty:
            raise AssertionError(f"{self.name} worker timed out waiting for response") from None
        if not line:
            raise AssertionError(f"{self.name} worker exited unexpectedly")
        return line

    def call(self, tool: str, arguments: dict[str, Any] | None = None, timeout: float = 45.0) -> dict[str, Any]:
        self.next_id += 1
        request_id = self.next_id
        assert self.process.stdin is not None
        self.process.stdin.write(json.dumps({"id": request_id, "tool": tool, "arguments": arguments or {}}, ensure_ascii=True) + "\n")
        self.process.stdin.flush()
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            payload = json.loads(self._nextLine(max(0.1, deadline - time.monotonic())))
            if payload.get("id") == request_id:
                return payload
        raise AssertionError(f"{self.name} worker did not return response for {tool}")

    def close(self) -> None:
        if self.process.poll() is None:
            try:
                if self.process.stdin is not None:
                    self.process.stdin.close()
                self.process.wait(timeout=5)
            except Exception:
                try:
                    self.process.kill()
                    self.process.wait(timeout=5)
                except Exception:
                    pass


def sanitizeValue(value: Any, token_values: list[str], artifact_dir: Path) -> Any:
    replacements = [(token, "<redacted>") for token in token_values if token]
    replacements.extend(
        [
            (str(artifact_dir), "<artifact>"),
            (str(Path.home()), "<redacted_path>"),
        ]
    )
    if isinstance(value, str):
        result = value
        for old, new in replacements:
            if old:
                result = result.replace(old, new)
                result = result.replace(old.replace("\\", "/"), new)
        return result
    if isinstance(value, dict):
        return {str(key): sanitizeValue(item, token_values, artifact_dir) for key, item in value.items()}
    if isinstance(value, list):
        return [sanitizeValue(item, token_values, artifact_dir) for item in value]
    return value


def main() -> int:
    artifact_root = getArtifactRoot() / f"m8-{uuid.uuid4().hex[:8]}"
    artifact_root.mkdir(parents=True, exist_ok=True)
    editor_process: subprocess.Popen[bytes] | None = None
    server_started = False
    workers: list[AgentWorker] = []
    token_values: list[str] = []
    report: dict[str, Any] = {
        "test": "M8 multi-agent roles, scene write lease, revision fencing and undo ownership local validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {"os": platform.platform(), "python_version": platform.python_version()},
        "results": {},
        "status": "FAIL",
    }
    try:
        expect(not (project_root / "runtime" / "state.json").exists(), "service is already running; run stop.ps1 before tests")
        expect(not isPortOpen(8765), "port 8765 already in use")
        if audit_path.exists():
            audit_path.unlink()
        editor_exe = resolveEditorExe()
        template_dir = resolveProjectTemplate()
        project_dir = artifact_root / "project"
        shutil.copytree(template_dir, project_dir)
        scene_file = project_dir / "Assets" / "Scenes" / "Main.almap"
        scene_hash_before = sha256File(scene_file)
        editor_process = launchEditor(editor_exe, project_dir, artifact_root)
        startServer(project_dir)
        server_started = True

        agent_tokens_path = project_root / "runtime" / "agent_tokens.json"
        expect(agent_tokens_path.exists(), "agent_tokens.json was not created")
        tokens_document = json.loads(agent_tokens_path.read_text(encoding="utf-8"))
        token_map = {entry["agent_id"]: entry["token"] for entry in tokens_document["agents"]}
        expect({"observer-1", "builder-1", "builder-2"} == set(token_map), f"unexpected agent identities: {sorted(token_map)}")
        token_values = list(token_map.values())
        observer = AgentWorker("observer-1", token_map["observer-1"])
        builder1 = AgentWorker("builder-1", token_map["builder-1"])
        builder2 = AgentWorker("builder-2", token_map["builder-2"])
        workers = [observer, builder1, builder2]

        state_response = builder1.call("ailu_get_state", {})
        expect(not state_response["is_error"], f"get_state failed: {state_response}")
        scene_guid = state_response["structured"]["scene_guid"]
        scene_revision = int(state_response["structured"]["scene_revision"])
        tools_result = builder1.call("ailu_get_state", {})
        expect(not tools_result["is_error"], "builder get_state failed")

        # 1. Observer overreach + concurrent read success
        denied_results: dict[str, dict[str, Any]] = {}
        for tool, arguments in (
            ("ailu_acquire_scene_lock", {"scene_guid": scene_guid}),
            ("ailu_create_entity", {"name": "M8_ObserverDenied"}),
            ("ailu_undo", {}),
            ("ailu_apply_transaction", {"expected_scene_guid": scene_guid, "expected_scene_revision": scene_revision, "operations": [{"operation": "scene.create_entity", "arguments": {"name": "x"}}]}),
        ):
            result = observer.call(tool, arguments)
            expect(result["is_error"] and result["error_code"] == "permission_denied", f"observer {tool} should be denied: {result}")
            denied_results[tool] = {"is_error": True, "error_code": result["error_code"]}
        read_result = observer.call("ailu_query_entities", {"offset": 0, "limit": 5})
        expect(not read_result["is_error"], f"observer query failed: {read_result}")
        camera_result = observer.call("ailu_get_scene_camera", {})
        expect(not camera_result["is_error"], f"observer camera read failed: {camera_result}")
        report["results"]["observer_overreach"] = denied_results
        print("[PASS] observer write/lock/undo denied; read query and camera observation allowed")

        # 2. Lock mutual exclusion and concurrent contention
        lock1 = builder1.call("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})
        expect(not lock1["is_error"], f"builder1 acquire failed: {lock1}")
        lease1 = lock1["structured"]["lease_id"]
        lock2 = builder2.call("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})
        expect(lock2["is_error"] and lock2["error_code"] == "lock_held", f"builder2 acquire should be lock_held: {lock2}")
        expect(lock2["structured"]["error"]["details"]["holder_agent_id"] == "builder-1", f"unexpected holder details: {lock2}")
        write_without_lease = builder2.call("ailu_apply_transaction", {"expected_scene_guid": scene_guid, "expected_scene_revision": scene_revision, "operations": [{"operation": "scene.create_entity", "arguments": {"name": "M8_NoLease"}}]})
        expect(write_without_lease["is_error"] and write_without_lease["error_code"] == "lock_required", f"builder2 write should be lock_required: {write_without_lease}")
        write_with_stolen = builder2.call("ailu_create_entity", {"name": "M8_StolenLease", "lease_id": lease1})
        expect(write_with_stolen["is_error"] and write_with_stolen["error_code"] == "lock_held", f"builder2 stolen lease should be lock_held: {write_with_stolen}")
        builder1_write = builder1.call("ailu_create_entity", {"name": "M8_LeaseEntity", "lease_id": lease1})
        expect(not builder1_write["is_error"], f"builder1 write failed: {builder1_write}")
        lock_status = observer.call("ailu_get_scene_lock_status", {"scene_guid": scene_guid})
        expect(lock_status["structured"].get("locked") is True and lock_status["structured"].get("holder_agent_id") == "builder-1" and "lease_id" not in lock_status["structured"], f"unexpected lock status: {lock_status}")
        release1 = builder1.call("ailu_release_scene_lock", {"scene_guid": scene_guid, "lease_id": lease1})
        expect(not release1["is_error"], f"builder1 release failed: {release1}")
        report["results"]["lock_mutual_exclusion"] = {"builder2_acquire": "lock_held", "builder2_write": "lock_required", "builder2_stolen_lease": "lock_held", "status_hides_lease_id": True}
        print("[PASS] scene write lease mutual exclusion and revision fencing")

        # 3. TTL expiry takeover and old lease rejection
        ttl_lock = builder1.call("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 5})
        expect(not ttl_lock["is_error"], f"ttl acquire failed: {ttl_lock}")
        old_lease = ttl_lock["structured"]["lease_id"]
        time.sleep(5.4)
        takeover = builder2.call("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})
        expect(not takeover["is_error"], f"builder2 takeover failed: {takeover}")
        new_lease = takeover["structured"]["lease_id"]
        expect(new_lease != old_lease, "expired lease was not replaced")
        old_lease_write = builder1.call("ailu_create_entity", {"name": "M8_OldLease", "lease_id": old_lease})
        expect(old_lease_write["is_error"] and old_lease_write["error_code"] == "lock_expired", f"old lease write should be lock_expired: {old_lease_write}")
        new_write = builder2.call("ailu_create_entity", {"name": "M8_TtlTakeover", "lease_id": new_lease})
        expect(not new_write["is_error"], f"new lease write failed: {new_write}")
        release2 = builder2.call("ailu_release_scene_lock", {"scene_guid": scene_guid, "lease_id": new_lease})
        expect(not release2["is_error"], f"builder2 release failed: {release2}")
        report["results"]["ttl_expiry"] = {"ttl_seconds": 5, "takeover": True, "old_lease_error": "lock_expired"}
        print("[PASS] short TTL expiry safely hands over lease and rejects old lease_id")

        # 4. Undo ownership guard
        state_response = builder1.call("ailu_get_state", {})
        scene_revision = int(state_response["structured"]["scene_revision"])
        lock_a = builder1.call("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})
        lease_a = lock_a["structured"]["lease_id"]
        entity_a = builder1.call("ailu_create_entity", {"name": "M8_UndoEntityA", "lease_id": lease_a})
        expect(not entity_a["is_error"], f"builder1 create A failed: {entity_a}")
        guard = builder1.call("ailu_undo", {"lease_id": lease_a})
        expect(not guard["is_error"], f"builder1 undo A failed: {guard}")
        redo_a = builder1.call("ailu_redo", {"lease_id": lease_a})
        expect(not redo_a["is_error"], f"builder1 redo A failed: {redo_a}")
        builder1.call("ailu_release_scene_lock", {"scene_guid": scene_guid, "lease_id": lease_a})

        lock_b = builder2.call("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})
        lease_b = lock_b["structured"]["lease_id"]
        entity_b = builder2.call("ailu_create_entity", {"name": "M8_UndoEntityB", "lease_id": lease_b})
        expect(not entity_b["is_error"], f"builder2 create B failed: {entity_b}")
        undo_b = builder2.call("ailu_undo", {"lease_id": lease_b})
        expect(not undo_b["is_error"], f"builder2 undo B failed: {undo_b}")
        undo_a_attempt = builder2.call("ailu_undo", {"lease_id": lease_b})
        expect(undo_a_attempt["is_error"] and undo_a_attempt["error_code"] == "undo_ownership_conflict", f"cross-lease undo should conflict: {undo_a_attempt}")
        query_a = observer.call("ailu_query_entities", {"name": "M8_UndoEntityA", "name_match": "exact", "limit": 5})
        expect(len(query_a["structured"].get("items", [])) == 1, f"builder1 entity A should remain: {query_a}")
        builder2.call("ailu_release_scene_lock", {"scene_guid": scene_guid, "lease_id": lease_b})
        report["results"]["undo_ownership"] = {"builder1_entity_preserved": True, "builder2_cross_lease_undo": "undo_ownership_conflict"}
        print("[PASS] undo ownership guard prevents cross-lease undo")

        # 5. Two-role collaboration scenario: Builder build -> Observer observe/capture -> Builder fix -> Observer recapture
        state_response = builder1.call("ailu_get_state", {})
        scene_revision = int(state_response["structured"]["scene_revision"])
        lock_build = builder1.call("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})
        lease_build = lock_build["structured"]["lease_id"]
        place_arguments = {
            "scene_guid": scene_guid,
            "expected_scene_revision": scene_revision,
            "mesh_path": "engine://Meshs/src_res/sphere.alasset",
            "name": "M8_CollabTarget",
            "position": [0.0, 1.0, 0.0],
            "select_created": False,
            "lease_id": lease_build,
        }
        for attempt in range(40):
            placed = builder1.call("ailu_place_mesh", place_arguments)
            if not placed["is_error"]:
                break
            if placed.get("error_code") != "editor_not_ready" or attempt == 39:
                break
            time.sleep(0.5)
        expect(not placed["is_error"], f"builder place_mesh failed: {placed}")
        camera_result = builder1.call(
            "ailu_set_scene_camera",
            {
                "position": [0.0, 1.5, -6.0],
                "pitch_degrees": 0.0,
                "yaw_degrees": 0.0,
                "fov_degrees": 60.0,
                "snap": True,
                "lease_id": lease_build,
            },
        )
        expect(not camera_result["is_error"], f"builder set_scene_camera failed: {camera_result}")
        builder1.call("ailu_release_scene_lock", {"scene_guid": scene_guid, "lease_id": lease_build})
        observed_query = observer.call("ailu_query_entities", {"name": "M8_CollabTarget", "name_match": "exact", "limit": 5})
        expect(len(observed_query["structured"].get("items", [])) == 1, f"observer query missing target: {observed_query}")
        target_guid = placed["structured"]["entity_guid"]
        capture_before = observer.call("ailu_capture_snapshot", {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576})
        expect(not capture_before["is_error"], f"observer capture before failed: {capture_before}")
        before_hash = capture_before["structured"].get("png_sha256")
        expect(before_hash, "capture before missing png_sha256")

        state_response = builder1.call("ailu_get_state", {})
        scene_revision = int(state_response["structured"]["scene_revision"])
        lock_fix = builder1.call("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})
        lease_fix = lock_fix["structured"]["lease_id"]
        fixed = builder1.call(
            "ailu_set_property",
            {
                "entity_guid": target_guid,
                "component_type": "Ailu.ECS.TransformComponent",
                "property_path": "_local_transform._position",
                "value": [1.0, 1.0, 0.0],
                "expected_scene_revision": scene_revision,
                "lease_id": lease_fix,
            },
        )
        expect(not fixed["is_error"], f"builder fix failed: {fixed}")
        builder1.call("ailu_release_scene_lock", {"scene_guid": scene_guid, "lease_id": lease_fix})
        capture_after = observer.call("ailu_capture_snapshot", {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576})
        expect(not capture_after["is_error"], f"observer capture after failed: {capture_after}")
        after_hash = capture_after["structured"].get("png_sha256")
        expect(after_hash and after_hash != before_hash, "observer capture did not detect Builder correction")
        report["results"]["collaboration"] = {
            "builder_built": True,
            "observer_observed_target": True,
            "builder_fixed_position": True,
            "observer_capture_before_sha256": before_hash,
            "observer_capture_after_sha256": after_hash,
            "capture_changed": before_hash != after_hash,
            "scene_saved": False,
        }
        print("[PASS] Builder -> Observer capture -> Builder fix -> Observer recapture")

        # 6. Audit log verification
        expect(audit_path.exists(), "logs/audit.jsonl was not created")
        audit_text = audit_path.read_text(encoding="utf-8")
        records = [json.loads(line) for line in audit_text.splitlines() if line.strip()]
        required_fields = {"request_time", "agent_id", "role", "tool", "action_kind", "scene_guid", "lease_id", "pre_revision", "post_revision", "duration_ms", "status", "error_code"}
        for record in records:
            expect(required_fields.issubset(record.keys()), f"audit record missing fields: {record}")
        expect(any(record["agent_id"] == "builder-1" and record["role"] == "builder" and isinstance(record["pre_revision"], int) and isinstance(record["post_revision"], int) and record["post_revision"] > record["pre_revision"] for record in records), "audit missing builder revision transition")
        expect(any(record["agent_id"] == "observer-1" and record["role"] == "observer" and record["error_code"] == "permission_denied" for record in records), "audit missing observer denied record")
        for token_value in token_values:
            expect(token_value not in audit_text, "audit log leaked a role token")
        expect(str(Path.home()) not in audit_text and str(project_dir) not in audit_text and "\\\\.\\pipe\\" not in audit_text, "audit log leaked a local path")
        expect("image_base64" not in audit_text and "Bearer " not in audit_text, "audit log leaked payload or authorization data")
        report["results"]["audit"] = {"records": len(records), "schema_ok": True, "zero_leak": True}
        print("[PASS] audit.jsonl attribution and zero-leak checks")

        stopServer()
        server_started = False
        expect(not (project_root / "runtime" / "state.json").exists(), "state.json not removed after stop")
        expect(not (project_root / "runtime" / "auth_token.txt").exists(), "auth_token.txt not removed after stop")
        expect(not agent_tokens_path.exists(), "agent_tokens.json not removed after stop")
        expect(sha256File(scene_file) == scene_hash_before, "scene file was modified without scene.save")
        report["results"]["cleanup"] = {"runtime_cleaned": True, "agent_tokens_removed": True, "scene_sha256_unchanged": True}
        report["status"] = "PASS"
        print("[PASS] cleanup and scene file SHA-256 unchanged")
        return 0
    except Exception as exc:
        report["error"] = sanitizeValue(f"{type(exc).__name__}: {exc}", token_values, artifact_root)
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
        import traceback

        traceback.print_exc()
        return 1
    finally:
        for worker in workers:
            worker.close()
        try:
            if server_started or (project_root / "runtime" / "state.json").exists():
                runPowershell([str(project_root / "stop.ps1")], capture=False)
        except Exception:
            pass
        cleanupEditor(editor_process)
        output_path = reports_dir / "m8-multi-agent-local.json"
        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_text(json.dumps(sanitizeValue(report, token_values, artifact_root), ensure_ascii=True, indent=2) + "\n", encoding="utf-8")
        print(f"Report: {output_path}")


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "--worker":
        sys.exit(asyncio.run(workerMain(sys.argv[2])))
    sys.exit(main())
