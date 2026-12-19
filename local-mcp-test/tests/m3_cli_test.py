from __future__ import annotations

import argparse
import asyncio
import json
import os
import platform
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
import uuid
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any

project_root = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(project_root))

import mcpctl  # noqa: E402
import mcp.types as types  # noqa: E402

default_reports_dir = project_root / "reports"
default_validation_out = default_reports_dir / "m3-cli-validation-local.json"
default_compare_out = default_reports_dir / "m3-cli-compare-local.json"
local_port = 8765
mock_port = 8791
capture_port = 8792
mock_token = "mock-secret-token-0123456789abcdef"

capture_lock = threading.Lock()
capture_records: list[dict[str, Any]] = []


class CaptureHandler(BaseHTTPRequestHandler):
    def log_message(self, format_string: str, *args: object) -> None:
        return None

    def recordRequest(self) -> None:
        headers = {key.lower(): value for key, value in self.headers.items()}
        with capture_lock:
            capture_records.append({"method": self.command, "path": self.path, "authorization": headers.get("authorization")})
        body = b'{"ok":true}'
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:
        self.recordRequest()

    def do_POST(self) -> None:
        length = int(self.headers.get("Content-Length") or "0")
        if length > 0:
            self.rfile.read(length)
        self.recordRequest()


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def isPortOpen(port: int) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=0.5):
            return True
    except OSError:
        return False


def waitPort(port: int, should_open: bool, timeout: float = 10.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if isPortOpen(port) == should_open:
            return
        time.sleep(0.15)
    raise AssertionError(f"port {port} did not become {'open' if should_open else 'closed'}")


def getArtifactRoot() -> Path:
    preferred = Path(r"F:\AiluEngine\TestArtifacts\local-mcp-test\m3")
    if preferred.drive and Path(preferred.drive + "\\").exists():
        preferred.mkdir(parents=True, exist_ok=True)
        return preferred
    return Path(tempfile.mkdtemp(prefix="local-mcp-test-m3-"))


def runPowershell(script_name: str, *script_args: str, capture_output: bool = True, timeout: int = 180) -> subprocess.CompletedProcess[str]:
    command = [
        "powershell.exe",
        "-NoProfile",
        "-NonInteractive",
        "-ExecutionPolicy",
        "Bypass",
        "-File",
        str(project_root / script_name),
        *script_args,
    ]
    if not capture_output:
        completed = subprocess.run(command, cwd=project_root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout, check=False)
        return subprocess.CompletedProcess(command, completed.returncode, "", "")
    return subprocess.run(command, cwd=project_root, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, check=False)


def killProcessTree(process_id: int) -> None:
    subprocess.run(["taskkill", "/PID", str(process_id), "/T", "/F"], capture_output=True, text=True, check=False)


def httpRequestJson(url: str, method: str = "GET") -> dict[str, Any]:
    request = urllib.request.Request(url, method=method)
    with urllib.request.urlopen(request, timeout=10) as response:
        return json.loads(response.read().decode("utf-8"))


class CliRunner:
    def __init__(self, config_path: Path, cache_path: Path, base_env: dict[str, str]) -> None:
        self.config_path = config_path
        self.base_env = dict(base_env)
        self.base_env["MCPCTL_CACHE_FILE"] = str(cache_path)
        self.outputs: list[str] = []

    def run(self, args: list[str], env_overrides: dict[str, str | None] | None = None, config_path: Path | None = None, timeout: int = 90) -> tuple[int, dict[str, Any] | None, str, str]:
        environment = dict(self.base_env)
        if env_overrides:
            for key, value in env_overrides.items():
                if value is None:
                    environment.pop(key, None)
                else:
                    environment[key] = value
        command = [sys.executable, str(project_root / "mcpctl.py")]
        if config_path is not None:
            command.extend(["--config", str(config_path)])
        else:
            environment["MCPCTL_CONFIG"] = str(self.config_path)
        command.extend(args)
        process = subprocess.run(
            command,
            cwd=project_root,
            env=environment,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
            check=False,
        )
        self.outputs.extend([process.stdout, process.stderr])
        try:
            payload = json.loads(process.stdout)
        except json.JSONDecodeError:
            payload = None
        return process.returncode, payload, process.stdout, process.stderr

    def command(self, args: list[str], env_overrides: dict[str, str | None] | None = None, config_path: Path | None = None, timeout: int = 90) -> tuple[int, dict[str, Any], str, str]:
        code, payload, stdout, stderr = self.run(args, env_overrides, config_path, timeout)
        expect(isinstance(payload, dict), f"CLI did not emit JSON for {args!r}: stdout={stdout[:200]!r} stderr={stderr[:200]!r}")
        return code, payload, stdout, stderr


def writeJson(path: Path, payload: Any) -> None:
    path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def assertNoSecrets(texts: list[str], secrets: list[str]) -> None:
    for text in texts:
        for secret in secrets:
            expect(secret not in text, "credential value leaked into CLI output")


async def runTests(args: argparse.Namespace) -> dict[str, Any]:
    report: dict[str, Any] = {
        "test": "M3 generic MCP CLI local validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {
            "os": platform.platform(),
            "python_version": platform.python_version(),
            "mcp_sdk_version": __import__("importlib.metadata").metadata.version("mcp"),
        },
        "results": {},
        "status": "FAIL",
    }
    artifact_dir = getArtifactRoot() / f"m3-cli-test-{uuid.uuid4().hex[:8]}"
    artifact_dir.mkdir(parents=True, exist_ok=True)
    mock_process: subprocess.Popen[Any] | None = None
    capture_server: ThreadingHTTPServer | None = None
    local_started = False
    try:
        expect(not (project_root / "runtime" / "state.json").exists(), "service is already running; run stop.ps1 before tests")
        expect(not isPortOpen(local_port), "port 8765 is already in use")
        expect(not isPortOpen(mock_port), "port 8791 is already in use")
        expect(not isPortOpen(capture_port), "port 8792 is already in use")

        capture_server = ThreadingHTTPServer(("127.0.0.1", capture_port), CaptureHandler)
        capture_server.daemon_threads = True
        threading.Thread(target=capture_server.serve_forever, daemon=True).start()

        mock_process = subprocess.Popen([sys.executable, str(project_root / "tests" / "mock_mcp_server.py"), "--port", str(mock_port)], cwd=project_root)
        waitPort(mock_port, True)
        print("[SETUP] mock MCP server started on 127.0.0.1:8791")

        local_start = runPowershell("start.ps1", "-NoTunnel", capture_output=False)
        expect(local_start.returncode == 0, "start.ps1 -NoTunnel failed; check logs/server.stderr.log")
        local_started = True
        local_token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
        print("[SETUP] local MCP server started on 127.0.0.1:8765")

        config_path = artifact_dir / "servers.test.json"
        config = {
            "servers": {
                "local": {
                    "endpoint": "http://127.0.0.1:8765/mcp",
                    "token_env": "MCP_BEARER_TOKEN",
                    "timeout_seconds": 30,
                    "allow_localhost_http": True,
                    "cache_ttl_seconds": 300,
                },
                "local_short_ttl": {
                    "endpoint": "http://127.0.0.1:8765/mcp",
                    "token_env": "MCP_BEARER_TOKEN",
                    "timeout_seconds": 30,
                    "allow_localhost_http": True,
                    "cache_ttl_seconds": 3,
                },
                "missing_token": {
                    "endpoint": "http://127.0.0.1:8765/mcp",
                    "token_env": "MCPCTL_MISSING_TOKEN",
                    "timeout_seconds": 30,
                    "allow_localhost_http": True,
                },
                "mock": {
                    "endpoint": "http://127.0.0.1:8791/mcp",
                    "token_env": "MOCK_TOKEN",
                    "timeout_seconds": 10,
                    "allow_localhost_http": True,
                    "cache_ttl_seconds": 300,
                },
                "mock_timeout": {
                    "endpoint": "http://127.0.0.1:8791/mcp",
                    "token_env": "MOCK_TOKEN",
                    "timeout_seconds": 0.5,
                    "allow_localhost_http": True,
                },
                "mock_redirect": {
                    "endpoint": "http://127.0.0.1:8791/redirect/mcp",
                    "token_env": "MOCK_TOKEN",
                    "timeout_seconds": 5,
                    "allow_localhost_http": True,
                },
            }
        }
        writeJson(config_path, config)
        cache_path = artifact_dir / "cache.json"
        base_env = os.environ.copy()
        base_env["MCP_BEARER_TOKEN"] = local_token
        base_env["MOCK_TOKEN"] = mock_token
        runner = CliRunner(config_path, cache_path, base_env)
        secrets_to_check = [local_token, mock_token]
        all_cli_outputs: list[str] = []

        code, payload, stdout, stderr = runner.command(["servers"])
        expect(code == 0 and payload["ok"] is True, "servers command failed")
        servers_payload = payload["servers"]
        expect(any(item["alias"] == "local" and item["token_configured"] is True for item in servers_payload), "servers output missing local config")
        expect(all("token" not in item or item.get("token") is None for item in servers_payload), "servers output contains token value")
        all_cli_outputs.extend([stdout, stderr])
        report["results"]["servers_non_sensitive"] = True
        print("[PASS] servers outputs non-sensitive configuration")

        code, payload, stdout, stderr = runner.command(["health", "local"])
        expect(code == 0 and payload["ok"] is True, "health local failed")
        expect(payload["protocol_version"] == "2025-11-25", "unexpected protocol version")
        expect(payload["server_info"]["name"] == "Local MCP Test", "unexpected server info")
        expect(payload["tool_count"] == 4 and payload["tool_names"] == ["add", "echo", "get_server_info", "ping"], "unexpected tools from health")
        expect(payload["handshake_count"] == 1 and payload["list_calls"] >= 1, "health did not perform real initialize/list")
        report["results"]["health_real_initialize_list"] = True
        print("[PASS] health performs real initialize + tools/list")

        code, payload, stdout, stderr = runner.command(["tools", "local"])
        expect(code == 0 and payload["ok"] is True and payload["source"] == "live" and payload["list_calls"] == 1, "tools live failed")
        expect(len(payload["tools"]) == 4, "tools list count mismatch")
        for tool in payload["tools"]:
            expect(isinstance(tool.get("inputSchema"), dict), "tool missing inputSchema")
            expect(isinstance(tool.get("outputSchema"), dict), "tool missing outputSchema")
        cache_key = payload["cache_key"]
        expect(cache_key["endpoint"] == "http://127.0.0.1:8765/mcp", "cache key endpoint mismatch")
        expect(cache_key["server_name"] == "Local MCP Test" and cache_key["server_version"] == "0.1.0", "cache key identity mismatch")
        expect(cache_key["protocol_version"] == "2025-11-25", "cache key protocol mismatch")
        code, payload2, _, _ = runner.command(["tools", "local"])
        expect(code == 0 and payload2["source"] == "cache" and payload2["list_calls"] == 0, "tools cache hit failed")
        code, payload3, _, _ = runner.command(["tools", "local", "--refresh"])
        expect(code == 0 and payload3["source"] == "live" and payload3["list_calls"] == 1, "tools --refresh failed")
        report["results"]["tools_cache_and_refresh"] = True
        print("[PASS] tools cache hit/key isolation/--refresh")

        code, payload, stdout, stderr = runner.command(["schema", "local", "ping"])
        expect(code == 0 and payload["ok"] is True, "schema ping failed")
        expect(payload["inputSchema"]["properties"]["message"]["type"] == "string", "schema inputSchema invalid")
        expect(payload["outputSchema"]["required"] == ["message", "server", "current_time"], "schema outputSchema invalid")
        expect(payload["source"] == "cache", "schema did not use cache")
        code, payload, _, _ = runner.command(["schema", "local", "ping", "--refresh"])
        expect(code == 0 and payload["source"] == "live", "schema --refresh failed")
        code, payload, _, _ = runner.command(["schema", "local", "unknown_tool"])
        expect(code == 4 and payload["error"]["type"] == "unknown_tool", "schema unknown tool classification failed")
        report["results"]["schema_and_unknown_tool"] = True
        print("[PASS] schema preserves input/output schemas and refresh")

        code, payload, _, _ = runner.command(["tools", "local_short_ttl", "--refresh"])
        expect(code == 0 and payload["source"] == "live", "short TTL first call should be live")
        code, payload, _, _ = runner.command(["tools", "local_short_ttl"])
        expect(code == 0 and payload["source"] == "cache", "short TTL second call should be cache")
        time.sleep(3.3)
        code, payload, _, _ = runner.command(["tools", "local_short_ttl"])
        expect(code == 0 and payload["source"] == "live", "short TTL expiration should force live")
        report["results"]["cache_ttl_expiry"] = True
        print("[PASS] cache TTL expiry")

        invalidation_cache_path = artifact_dir / "invalidation_cache.json"
        invalidation_cache = mcpctl.ToolCache(invalidation_cache_path)
        invalidation_key = {"endpoint": "http://127.0.0.1:8765/mcp", "server_name": "Local MCP Test", "server_version": "0.1.0", "protocol_version": "2025-11-25"}
        invalidation_cache.put(invalidation_key, [{"name": "ping"}], 300)
        notification_state = mcpctl.NotificationState(invalidation_cache)
        notification_state.setCacheKey(invalidation_key)
        await notification_state.handle(types.ToolListChangedNotification())
        expect(notification_state.invalidated is True, "list_changed did not set invalidated")
        expect(invalidation_cache.get(invalidation_key, 300) is None, "list_changed did not invalidate cache entry")
        report["results"]["list_changed_cache_invalidation"] = True
        print("[PASS] tools/list_changed invalidates cache")

        code, payload, _, _ = runner.command(["tools", "mock"])
        expect(code == 0 and payload["source"] == "live" and payload["pages"] == 2 and payload["list_calls"] == 2, "paginated tools/list failed")
        mock_tool_names = sorted(tool["name"] for tool in payload["tools"])
        expect(mock_tool_names == ["alpha", "beta", "fail", "slow_tool", "write_tool"], f"unexpected paginated tool names: {mock_tool_names}")
        code, payload, _, _ = runner.command(["health", "mock"])
        expect(code == 0 and payload["tool_count"] == 5 and payload["list_calls"] == 2, "mock health pagination failed")
        report["results"]["pagination"] = {"pages": 2, "tools": mock_tool_names}
        print("[PASS] tools/list pagination across 2 pages")

        code, payload, _, _ = runner.command(["call", "local", "ping", "--args", json.dumps({"message": "hello mcpctl"})])
        expect(code == 0 and payload["ok"] is True, "call ping failed")
        ping_data = payload["result"]["structuredContent"]
        expect(ping_data["message"] == "hello mcpctl" and ping_data["server"] == "Local MCP Test", "ping result mismatch")
        expect(payload["result"]["isError"] is False and isinstance(payload["result"]["content"], list), "ping result shape mismatch")
        code, payload, _, _ = runner.command(["call", "local", "add", "--args", json.dumps({"a": 1.5, "b": 2.25})])
        expect(code == 0 and abs(payload["result"]["structuredContent"]["result"] - 3.75) < 1e-9, "add result mismatch")
        echo_payload = {"nested": {"items": [1, True, None, {"deep": "ok"}]}, "unicode": "hello"}
        code, payload, _, _ = runner.command(["call", "local", "echo", "--args", json.dumps({"payload": echo_payload})])
        expect(code == 0 and payload["result"]["structuredContent"] == echo_payload, "echo result mismatch")
        code, payload, _, _ = runner.command(["call", "local", "get_server_info"])
        expect(code == 0 and payload["result"]["structuredContent"]["mcp_sdk_version"] == "2.3.0", "get_server_info result mismatch")
        args_file = artifact_dir / "args.json"
        writeJson(args_file, {"message": "args-file"})
        code, payload, _, _ = runner.command(["call", "local", "ping", "--args-file", str(args_file)])
        expect(code == 0 and payload["result"]["structuredContent"]["message"] == "args-file", "--args-file failed")
        report["results"]["four_tools_via_call"] = True
        print("[PASS] call ping/add/echo/get_server_info and --args-file")

        code, payload, _, _ = runner.command(["call", "local", "ping", "--args", json.dumps({})])
        expect(code == 4 and payload["error"]["type"] == "tool_validation_error", "schema validation error classification failed")
        code, payload, _, _ = runner.command(["call", "local", "ping", "--args", "{bad"])
        expect(code == 2 and payload["error"]["type"] == "invalid_arguments", "invalid JSON args error classification failed")
        code, payload, _, _ = runner.command(["call", "local", "ping", "--args", "[]"])
        expect(code == 2 and payload["error"]["type"] == "invalid_arguments", "non-object args error classification failed")
        code, payload, _, _ = runner.command(["call", "local", "nope"])
        expect(code == 4 and payload["error"]["type"] == "unknown_tool", "unknown tool error classification failed")
        report["results"]["call_error_classification"] = True
        print("[PASS] call schema validation/unknown tool/invalid args classification")

        code, payload, stdout, stderr = runner.command(["call", "local", "ping"], env_overrides={"MCP_BEARER_TOKEN": "wrong-token-000000000000000000000000"})
        expect(code == 3 and payload["error"]["type"] == "http_error" and payload["error"]["details"]["status_code"] == 401, "wrong token classification failed")
        all_cli_outputs.extend([stdout, stderr])
        report["results"]["wrong_token_http_401"] = True
        print("[PASS] wrong token classified as HTTP 401 error")

        code, payload, _, _ = runner.command(["call", "mock", "fail", "--args", json.dumps({"message": "x"})], env_overrides={"MOCK_TOKEN": mock_token})
        expect(code == 4 and payload["error"]["type"] == "tool_error", "tool isError classification failed")
        expect(payload["result"]["isError"] is True and payload["result"]["content"][0]["text"] == "intentional failure", "tool isError result not preserved")
        report["results"]["tool_is_error_preserved"] = True
        print("[PASS] tool isError classified and result preserved")

        code, payload, _, _ = runner.command(["call", "mock_timeout", "slow_tool", "--args", json.dumps({"delay_ms": 1500})])
        expect(code == 3 and payload["error"]["type"] == "timeout", f"timeout classification failed: {payload}")
        report["results"]["timeout_classification"] = True
        print("[PASS] timeout classified as timeout")

        with capture_lock:
            capture_records.clear()
        code, payload, stdout, stderr = runner.command(["health", "mock_redirect"])
        expect(code == 3, f"redirect endpoint should fail with connection exit code, got {code}")
        with capture_lock:
            captured = list(capture_records)
        expect(len(captured) == 0, f"cross-origin redirect target received {len(captured)} requests")
        stats_payload = httpRequestJson(f"http://127.0.0.1:{mock_port}/stats")
        expect(stats_payload.get("redirect_requests") == 1, f"redirect endpoint was not reached as expected: {stats_payload!r}")
        report["results"]["cross_origin_redirect_not_followed"] = True
        print("[PASS] cross-origin redirect not followed; credentials not forwarded")

        missing_config = artifact_dir / "does-not-exist.json"
        code, payload, _, _ = runner.command(["servers"], config_path=missing_config)
        expect(code == 2 and payload["error"]["type"] == "config_missing", "missing config classification failed")
        invalid_json_path = artifact_dir / "invalid.json"
        invalid_json_path.write_text("{not json", encoding="utf-8")
        code, payload, _, _ = runner.command(["servers"], config_path=invalid_json_path)
        expect(code == 2 and payload["error"]["type"] == "config_invalid_json", "invalid config JSON classification failed")
        credential_config_path = artifact_dir / "credential.json"
        writeJson(
            credential_config_path,
            {"servers": {"bad": {"endpoint": "https://example.com/mcp", "token_env": "X", "token": "should-not-be-here"}}},
        )
        code, payload, _, _ = runner.command(["servers"], config_path=credential_config_path)
        expect(code == 2 and payload["error"]["type"] == "credential_in_config", "credential in config not rejected")
        insecure_remote_path = artifact_dir / "insecure-remote.json"
        writeJson(insecure_remote_path, {"servers": {"bad": {"endpoint": "http://example.com/mcp", "token_env": "X", "allow_localhost_http": True}}})
        code, payload, _, _ = runner.command(["servers"], config_path=insecure_remote_path)
        expect(code == 2 and payload["error"]["type"] == "insecure_endpoint", "non-local HTTP endpoint not rejected")
        insecure_local_path = artifact_dir / "insecure-local.json"
        writeJson(insecure_local_path, {"servers": {"bad": {"endpoint": "http://127.0.0.1:8765/mcp", "token_env": "X"}}})
        code, payload, _, _ = runner.command(["servers"], config_path=insecure_local_path)
        expect(code == 2 and payload["error"]["type"] == "insecure_endpoint", "implicit localhost HTTP not rejected")
        code, payload, _, _ = runner.command(["health", "does_not_exist"])
        expect(code == 2 and payload["error"]["type"] == "unknown_server", "unknown server classification failed")
        code, payload, _, _ = runner.command(["health", "missing_token"], env_overrides={"MCPCTL_MISSING_TOKEN": None})
        expect(code == 2 and payload["error"]["type"] == "missing_token", "missing token classification failed")
        report["results"]["config_error_classifications"] = True
        print("[PASS] config/auth error classifications")

        batch_ok_path = artifact_dir / "batch-ok.json"
        writeJson(
            batch_ok_path,
            [
                {"tool": "ping", "arguments": {"message": "batch-1"}},
                {"tool": "add", "arguments": {"a": 2, "b": 3}},
                {"tool": "echo", "arguments": {"payload": {"index": 2}}},
            ],
        )
        code, payload, _, _ = runner.command(["batch", "local", str(batch_ok_path)])
        expect(code == 0 and payload["ok"] is True and payload["total"] == 3 and payload["executed"] == 3, "serial batch failed")
        expect(payload["handshake_count"] == 1 and payload["stopped_on_error"] is False, "serial batch session/stop semantics mismatch")
        expect([item["index"] for item in payload["results"]] == [0, 1, 2], "batch result order mismatch")
        expect(payload["results"][0]["result"]["structuredContent"]["message"] == "batch-1", "batch item 0 mismatch")
        expect(abs(payload["results"][1]["result"]["structuredContent"]["result"] - 5.0) < 1e-9, "batch item 1 mismatch")
        expect(payload["results"][2]["result"]["structuredContent"] == {"index": 2}, "batch item 2 mismatch")
        report["results"]["batch_serial_order"] = True
        print("[PASS] serial batch preserves order and reuses one session")

        batch_fail_path = artifact_dir / "batch-fail.json"
        writeJson(
            batch_fail_path,
            [
                {"tool": "ping", "arguments": {"message": "first"}},
                {"tool": "ping", "arguments": {}},
                {"tool": "add", "arguments": {"a": 1, "b": 2}},
            ],
        )
        code, payload, _, _ = runner.command(["batch", "local", str(batch_fail_path)])
        expect(code == 4 and payload["ok"] is False, "batch failure exit code mismatch")
        expect(payload["executed"] == 2 and payload["stopped_on_error"] is True, "batch should stop after failing item")
        expect(payload["results"][0]["ok"] is True, "batch first item should pass")
        expect(payload["results"][1]["ok"] is False and payload["results"][1]["error"]["type"] == "tool_validation_error", "batch second item error mismatch")
        expect(payload["results"][2].get("skipped") is True, "batch third item should be skipped")
        report["results"]["batch_stops_on_error"] = True
        print("[PASS] batch stops on error and marks remaining items skipped")

        httpRequestJson(f"http://127.0.0.1:{mock_port}/reset", method="POST")
        batch_tool_error_path = artifact_dir / "batch-tool-error.json"
        writeJson(
            batch_tool_error_path,
            [
                {"tool": "alpha", "arguments": {"value": "a"}},
                {"tool": "fail", "arguments": {"message": "boom"}},
                {"tool": "beta", "arguments": {"x": 2}},
            ],
        )
        code, payload, _, _ = runner.command(["batch", "mock", str(batch_tool_error_path)])
        expect(code == 4 and payload["results"][1]["error"]["type"] == "tool_error", "batch tool isError classification failed")
        expect(payload["results"][1]["result"]["isError"] is True and payload["results"][2].get("skipped") is True, "batch tool error result/stop mismatch")
        stats_payload = httpRequestJson(f"http://127.0.0.1:{mock_port}/stats")
        expect(stats_payload["tool_calls"].get("alpha") == 1 and stats_payload["tool_calls"].get("fail") == 1 and stats_payload["tool_calls"].get("beta", 0) == 0, "batch failure executed skipped tool")
        report["results"]["batch_tool_error_stop"] = True
        print("[PASS] batch tool isError stops and preserves result")

        code, payload, _, _ = runner.command(["batch", "local", str(batch_ok_path), "--concurrency", "3"])
        expect(code == 0 and payload["ok"] is True and payload["concurrency"] == 3 and payload["executed"] == 3, "read-only concurrent batch failed")
        expect([item["index"] for item in payload["results"]] == [0, 1, 2], "concurrent batch result order mismatch")
        code, payload, _, _ = runner.command(["batch", "mock", str(batch_ok_path), "--concurrency", "2"], env_overrides={"MOCK_TOKEN": mock_token})
        expect(code == 4 and payload["error"]["type"] == "unknown_tool", "concurrent batch against mock unknown tool should fail before execution")
        write_tool_batch = artifact_dir / "batch-write.json"
        writeJson(write_tool_batch, [{"tool": "write_tool", "arguments": {"target": "x"}}, {"tool": "alpha", "arguments": {"value": "a"}}])
        code, payload, _, _ = runner.command(["batch", "mock", str(write_tool_batch), "--concurrency", "2"])
        expect(code == 4 and payload["error"]["type"] == "concurrency_not_allowed", "non-read-only concurrent batch not rejected")
        code, payload, _, _ = runner.command(["batch", "local", str(batch_ok_path), "--concurrency", "9"])
        expect(code == 2 and payload["error"]["type"] == "invalid_arguments", "batch concurrency upper bound not enforced")
        report["results"]["batch_read_only_concurrency"] = True
        print("[PASS] batch read-only concurrency and non-read-only rejection")

        batch_too_many_path = artifact_dir / "batch-too-many.json"
        writeJson(batch_too_many_path, [{"tool": "ping", "arguments": {"message": str(index)}} for index in range(33)])
        code, payload, _, _ = runner.command(["batch", "local", str(batch_too_many_path)])
        expect(code == 2 and payload["error"]["type"] == "config_invalid", "batch >32 items not rejected")
        code, payload, _, _ = runner.command(["batch", "local", str(artifact_dir / "missing-batch.json")])
        expect(code == 2 and payload["error"]["type"] == "batch_file_missing", "missing batch file classification failed")
        report["results"]["batch_limits_and_missing_file"] = True
        print("[PASS] batch max 32 and missing file handling")

        compare_trials = 3
        operation_count = 8
        independent_trials: list[dict[str, Any]] = []
        batch_trials: list[dict[str, Any]] = []
        operations_path = artifact_dir / "compare-batch.json"
        writeJson(operations_path, [{"tool": "ping", "arguments": {"message": f"compare-{index}"}} for index in range(operation_count)])
        for trial in range(compare_trials):
            started_at = time.perf_counter()
            handshakes = 0
            for index in range(operation_count):
                code, payload, _, _ = runner.command(["call", "local", "ping", "--args", json.dumps({"message": f"compare-{index}"})])
                expect(code == 0 and payload["ok"] is True, "independent CLI call failed in comparison")
                handshakes += int(payload["handshake_count"])
            independent_ms = round((time.perf_counter() - started_at) * 1000.0, 2)
            started_at = time.perf_counter()
            code, payload, _, _ = runner.command(["batch", "local", str(operations_path)])
            batch_ms = round((time.perf_counter() - started_at) * 1000.0, 2)
            expect(code == 0 and payload["ok"] is True, "batch CLI failed in comparison")
            independent_trials.append({"trial": trial + 1, "total_ms": independent_ms, "handshakes": handshakes, "processes": operation_count})
            batch_trials.append({"trial": trial + 1, "total_ms": batch_ms, "handshakes": int(payload["handshake_count"]), "processes": 1})
        independent_mean = round(sum(item["total_ms"] for item in independent_trials) / compare_trials, 2)
        batch_mean = round(sum(item["total_ms"] for item in batch_trials) / compare_trials, 2)
        compare_report = {
            "test": "M3 independent CLI calls vs batch comparison",
            "timestamp_utc": datetime.now(timezone.utc).isoformat(),
            "environment": report["environment"],
            "endpoint": "http://127.0.0.1:8765/mcp",
            "operation_count": operation_count,
            "trials": compare_trials,
            "warmup": 0,
            "cache_warm": True,
            "independent": {"trials": independent_trials, "mean_total_ms": independent_mean, "handshake_total": sum(item["handshakes"] for item in independent_trials)},
            "batch": {"trials": batch_trials, "mean_total_ms": batch_mean, "handshake_total": sum(item["handshakes"] for item in batch_trials)},
            "mean_speedup_ratio": round(independent_mean / batch_mean, 2) if batch_mean > 0 else None,
            "notes": [
                "Independent invocations include Python CLI process startup plus one MCP initialize handshake per call.",
                "Batch uses one CLI process, one HTTP client, one session and one initialize handshake for all operations.",
                "Tool schema cache is warm for both modes; this is localhost measurement, not Dot/public network.",
            ],
            "status": "PASS",
        }
        writeJson(Path(args.compare_out), compare_report)
        report["results"]["cli_vs_batch_comparison"] = {
            "operation_count": operation_count,
            "independent_mean_ms": independent_mean,
            "batch_mean_ms": batch_mean,
            "speedup_ratio": compare_report["mean_speedup_ratio"],
            "independent_handshakes_per_trial": operation_count,
            "batch_handshakes_per_trial": 1,
        }
        print(f"[PASS] independent CLI vs batch: {operation_count} ops, independent {independent_mean} ms vs batch {batch_mean} ms")

        assertNoSecrets(runner.outputs + [json.dumps(report, ensure_ascii=False)], secrets_to_check)
        expect(local_token not in (artifact_dir / "cache.json").read_text(encoding="utf-8"), "token leaked into cache file")
        report["results"]["no_credential_leak"] = True
        print("[PASS] no credential leaked into CLI output or cache")

        report["status"] = "PASS"
        return report
    except Exception as exc:
        report["error"] = f"{type(exc).__name__}: {exc}"
        raise
    finally:
        if local_started:
            runPowershell("stop.ps1", capture_output=False)
        if mock_process is not None and mock_process.poll() is None:
            killProcessTree(mock_process.pid)
        if capture_server is not None:
            capture_server.shutdown()
            capture_server.server_close()
        shutil.rmtree(artifact_dir, ignore_errors=True)


def parseArguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="M3 generic MCP CLI local test suite.")
    parser.add_argument("--json-out", default=str(default_validation_out))
    parser.add_argument("--compare-out", default=str(default_compare_out))
    return parser.parse_args()


def main() -> int:
    args = parseArguments()
    report: dict[str, Any] = {}
    exit_code = 0
    try:
        report = asyncio.run(runTests(args))
    except Exception as exc:
        exit_code = 1
        report = {
            "test": "M3 generic MCP CLI local validation",
            "timestamp_utc": datetime.now(timezone.utc).isoformat(),
            "status": "FAIL",
            "error": f"{type(exc).__name__}: {exc}",
        }
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
    validation_path = Path(args.json_out)
    validation_path.parent.mkdir(parents=True, exist_ok=True)
    validation_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Report: {validation_path}")
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
