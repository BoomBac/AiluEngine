from __future__ import annotations

import argparse
import asyncio
import importlib.metadata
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

project_root = Path(__file__).resolve().parent.parent
default_endpoint = "http://127.0.0.1:8765/mcp"
host = "127.0.0.1"
port = 8765
default_reports_dir = project_root / "reports"
default_json_out = default_reports_dir / "m2-local-security.json"


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def buildInitializeBody(request_id: int) -> dict[str, Any]:
    return {
        "jsonrpc": "2.0",
        "id": request_id,
        "method": "initialize",
        "params": {
            "protocolVersion": "2025-11-25",
            "capabilities": {},
            "clientInfo": {"name": "m2-security-test", "version": "0.1.0"},
        },
    }


def buildToolCallBody(request_id: int, tool_name: str, arguments: dict[str, Any]) -> dict[str, Any]:
    return {
        "jsonrpc": "2.0",
        "id": request_id,
        "method": "tools/call",
        "params": {"name": tool_name, "arguments": arguments},
    }


def getArtifactRoot() -> Path:
    preferred = Path(r"F:\AiluEngine\TestArtifacts\local-mcp-test\m2")
    if preferred.drive and Path(preferred.drive + "\\").exists():
        preferred.mkdir(parents=True, exist_ok=True)
        return preferred
    return Path(tempfile.mkdtemp(prefix="local-mcp-test-m2-"))


def runPowershell(script_name: str, *script_args: str, timeout: int = 180, capture_output: bool = True) -> subprocess.CompletedProcess[str]:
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
    return subprocess.run(command, cwd=project_root, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout)


def killProcessTree(process_id: int) -> None:
    subprocess.run(["taskkill", "/PID", str(process_id), "/T", "/F"], capture_output=True, text=True, check=False)


def isPortOpen(target_port: int) -> bool:
    try:
        with socket.create_connection((host, target_port), timeout=1.0):
            return True
    except OSError:
        return False


def waitPortClosed(target_port: int, timeout: float = 8.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if not isPortOpen(target_port):
            return True
        time.sleep(0.2)
    return not isPortOpen(target_port)


def waitPortOpen(target_port: int, timeout: float = 8.0) -> bool:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if isPortOpen(target_port):
            return True
        time.sleep(0.2)
    return isPortOpen(target_port)


def readToken() -> str:
    token_path = project_root / "runtime" / "auth_token.txt"
    expect(token_path.exists(), "runtime/auth_token.txt missing")
    token = token_path.read_text(encoding="utf-8").strip()
    expect(len(token.encode("utf-8")) >= 32, "token shorter than 32 bytes")
    return token


def readServerLogLines() -> list[str]:
    log_path = project_root / "logs" / "server.log"
    if not log_path.exists():
        return []
    return [line for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines() if line.strip()]


def writeJsonReport(path: Path, report: dict[str, Any]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def checkTokenAcl() -> bool:
    token_path = str(project_root / "runtime" / "auth_token.txt")
    escaped = token_path.replace("'", "''")
    command = (
        "$acl = Get-Acl -LiteralPath '" + escaped + "'; "
        "$current = [System.Security.Principal.WindowsIdentity]::GetCurrent().Name; "
        "$entries = @($acl.Access | ForEach-Object { [pscustomobject]@{ identity = $_.IdentityReference.Value; inherited = $_.IsInherited } }); "
        "[pscustomobject]@{ current = $current; entries = $entries } | ConvertTo-Json -Depth 4 -Compress"
    )
    completed = subprocess.run(
        ["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", command],
        cwd=project_root,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
        check=False,
    )
    expect(completed.returncode == 0, f"Get-Acl failed: {completed.stderr[:200]}")
    data = json.loads(completed.stdout.strip())
    entries = data.get("entries", [])
    if isinstance(entries, dict):
        entries = [entries]
    return len(entries) == 1 and entries[0].get("identity") == data.get("current") and entries[0].get("inherited") is False


def searchTokenLeak(tokens: list[str]) -> list[str]:
    leaks: list[str] = []
    files: list[Path] = []
    for name in [
        "README.md",
        "requirements.txt",
        "server.py",
        "test_client.py",
        "benchmark.py",
        "setup.ps1",
        "start.ps1",
        "stop.ps1",
        "test.ps1",
        "auto-stop.ps1",
        "tunnel_proxy.py",
    ]:
        path = project_root / name
        if path.exists():
            files.append(path)
    logs_dir = project_root / "logs"
    if logs_dir.exists():
        files.extend(path for path in logs_dir.glob("*") if path.is_file())
    state_path = project_root / "runtime" / "state.json"
    if state_path.exists():
        files.append(state_path)
    for token in tokens:
        token_bytes = token.encode("utf-8")
        for path in files:
            try:
                if token_bytes in path.read_bytes():
                    leaks.append(str(path.relative_to(project_root)))
            except OSError:
                pass
    return sorted(set(leaks))


async def testHttpNegativesAndLimits(endpoint: str, token: str, include_timeout_live: bool) -> dict[str, Any]:
    results: dict[str, Any] = {}
    timeout = httpx2.Timeout(30.0, read=60.0)
    base_headers = {"Accept": "application/json, text/event-stream", "Content-Type": "application/json"}
    wrong_authorization = "Bearer wrong-token-" + ("0" * 43)
    valid_headers = {**base_headers, "Authorization": f"Bearer {token}"}
    unauthorized_tool_call = buildToolCallBody(1, "ping", {"message": "UNAUTHORIZED_SENTINEL_9f8e7d"})

    async with httpx2.AsyncClient(timeout=timeout) as client:
        before_lines = readServerLogLines()
        method_results: dict[str, Any] = {}
        auth_variants = [
            ("missing", {}),
            ("wrong", {"Authorization": wrong_authorization}),
            ("malformed", {"Authorization": "Basic abc"}),
        ]
        for method in ["POST", "GET", "DELETE"]:
            method_results[method] = {}
            for variant, auth_headers in auth_variants:
                headers = {**base_headers, **auth_headers}
                if method == "POST":
                    response = await client.post(endpoint, headers=headers, json=unauthorized_tool_call)
                else:
                    response = await client.request(method, endpoint, headers=headers)
                expect(response.status_code == 401, f"{method} {variant} expected 401, got {response.status_code}")
                expect(response.headers.get("www-authenticate") == "Bearer", f"{method} {variant} missing WWW-Authenticate")
                expect(token not in response.text, f"{method} {variant} response leaked token")
                method_results[method][variant] = response.status_code
        after_lines = readServerLogLines()
        expect(len(after_lines) == len(before_lines), "unauthorized requests produced tool call log entries")
        combined_log = "\n".join(after_lines)
        expect("UNAUTHORIZED_SENTINEL_9f8e7d" not in combined_log, "unauthorized request payload appeared in server.log")
        results["unauthorized_methods"] = method_results
        results["unauthorized_no_tool_execution"] = len(after_lines) == len(before_lines)
        print("[PASS] POST/GET/DELETE missing/wrong/malformed token -> 401 and no tool log entry")

        oversized = buildInitializeBody(2)
        oversized["padding"] = "a" * (70 * 1024)
        oversized_response = await client.post(endpoint, headers=valid_headers, json=oversized)
        expect(oversized_response.status_code == 413, f"oversized body expected 413, got {oversized_response.status_code}")
        results["oversized_request_413"] = True
        print("[PASS] oversized request (70 KiB) -> 413")

        init_response = await client.post(endpoint, headers=valid_headers, json=buildInitializeBody(3))
        expect(init_response.status_code == 200, f"valid initialize expected 200, got {init_response.status_code}")
        expect(init_response.headers.get("content-type", "").lower().startswith("application/json"), "expected JSON response")
        expect("mcp-session-id" not in init_response.headers, "stateless mode should not emit mcp-session-id")
        init_payload = init_response.json()
        expect(init_payload.get("result", {}).get("serverInfo", {}).get("name") == "Local MCP Test", "unexpected serverInfo")
        results["valid_token_json_stateless"] = True
        print("[PASS] valid token -> 200 application/json stateless initialize")

        before_invalid = readServerLogLines()
        invalid_response = await client.post(
            endpoint,
            headers=valid_headers,
            json=buildToolCallBody(4, "echo", {"payload": "SENTINEL_PAYLOAD_SHOULD_NOT_BE_LOGGED"}),
        )
        expect(invalid_response.status_code == 200, f"invalid tool args expected 200 JSON-RPC error result, got {invalid_response.status_code}")
        invalid_payload = invalid_response.json()
        expect(invalid_payload.get("result", {}).get("isError") is True, "invalid echo payload should return MCP isError result")
        after_invalid = readServerLogLines()
        new_lines = after_invalid[len(before_invalid) :]
        expect(len(new_lines) >= 1, "invalid tool call error was not logged")
        combined_new = "\n".join(new_lines)
        expect("SENTINEL_PAYLOAD_SHOULD_NOT_BE_LOGGED" not in combined_new, "invalid tool payload leaked into server.log")
        expect(token not in combined_new, "token leaked into server.log")
        results["invalid_payload_not_logged"] = True
        print("[PASS] invalid tool payload not logged")

        slow_writers: list[asyncio.StreamWriter] = []
        try:
            for _ in range(8):
                reader, writer = await asyncio.open_connection(host, port)
                slow_headers = (
                    "POST /mcp HTTP/1.1\r\n"
                    f"Host: {host}:{port}\r\n"
                    f"Authorization: Bearer {token}\r\n"
                    "Content-Type: application/json\r\n"
                    "Accept: application/json, text/event-stream\r\n"
                    "Content-Length: 60000\r\n"
                    "Connection: keep-alive\r\n\r\n"
                ).encode("ascii")
                writer.write(slow_headers + b"{")
                await writer.drain()
                slow_writers.append(writer)
            await asyncio.sleep(0.6)
            ninth_response = await client.post(endpoint, headers=valid_headers, json=buildInitializeBody(5))
            expect(ninth_response.status_code == 503, f"9th concurrent request expected 503, got {ninth_response.status_code}")
            print("[PASS] live concurrency limit: 8 occupied, 9th -> 503")
            results["concurrency_limit_live"] = True
        finally:
            for writer in slow_writers:
                writer.close()
                try:
                    await writer.wait_closed()
                except Exception:
                    pass
            await asyncio.sleep(0.8)

        recovered_response = await client.post(endpoint, headers=valid_headers, json=buildInitializeBody(6))
        expect(recovered_response.status_code == 200, f"request after releasing concurrency slots expected 200, got {recovered_response.status_code}")

        if include_timeout_live:
            timeout_reader, timeout_writer = await asyncio.open_connection(host, port)
            try:
                timeout_headers = (
                    "POST /mcp HTTP/1.1\r\n"
                    f"Host: {host}:{port}\r\n"
                    f"Authorization: Bearer {token}\r\n"
                    "Content-Type: application/json\r\n"
                    "Accept: application/json, text/event-stream\r\n"
                    "Content-Length: 60000\r\n"
                    "Connection: keep-alive\r\n\r\n"
                ).encode("ascii")
                timeout_writer.write(timeout_headers + b"{")
                await timeout_writer.drain()
                started_at = time.perf_counter()
                response_bytes = await asyncio.wait_for(timeout_reader.read(4096), timeout=40.0)
                elapsed_seconds = time.perf_counter() - started_at
                status_line = response_bytes.split(b"\r\n", 1)[0].decode("latin-1", errors="replace")
                expect(" 504 " in status_line, f"slow request expected HTTP 504, got {status_line!r}")
                expect(elapsed_seconds >= 28.0, f"timeout fired too early: {elapsed_seconds:.2f} seconds")
                results["request_timeout_live"] = {"status": 504, "elapsed_seconds": round(elapsed_seconds, 2)}
                print(f"[PASS] live request timeout -> HTTP 504 after {elapsed_seconds:.2f}s")
            finally:
                timeout_writer.close()
                try:
                    await timeout_writer.wait_closed()
                except Exception:
                    pass
            await asyncio.sleep(0.5)
        else:
            results["request_timeout_live"] = "skipped"

    return results


async def runMain(args: argparse.Namespace) -> dict[str, Any]:
    report: dict[str, Any] = {
        "test": "M2 local security validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {
            "os": platform.platform(),
            "python_version": platform.python_version(),
            "mcp_sdk_version": importlib.metadata.version("mcp"),
            "endpoint": default_endpoint,
            "live_timeout_included": args.live_timeout,
        },
        "results": {},
        "notes": [],
    }
    artifact_dir = getArtifactRoot() / f"security-test-{uuid.uuid4().hex[:8]}"
    artifact_dir.mkdir(parents=True, exist_ok=True)
    decoy_processes: list[subprocess.Popen[Any]] = []
    tokens: list[str] = []
    try:
        expect(not (project_root / "runtime" / "state.json").exists(), "service is already running; run stop.ps1 before tests")
        expect(not isPortOpen(port), "port 8765 must be free before tests")

        listener_script = artifact_dir / "decoy_listener.py"
        listener_script.write_text(
            "import socket, threading, time\n"
            "sock = socket.socket()\n"
            "sock.bind(('127.0.0.1', 8765))\n"
            "sock.listen(16)\n"
            "def acceptor():\n"
            "    while True:\n"
            "        conn, _ = sock.accept()\n"
            "        conn.close()\n"
            "threading.Thread(target=acceptor, daemon=True).start()\n"
            "time.sleep(60)\n",
            encoding="utf-8",
        )
        listener_process = subprocess.Popen([sys.executable, str(listener_script)], cwd=artifact_dir)
        decoy_processes.append(listener_process)
        expect(waitPortOpen(port), "decoy listener did not bind port 8765")
        occupied_start = runPowershell("start.ps1", "-NoTunnel", capture_output=False)
        expect(occupied_start.returncode != 0, "start.ps1 should refuse when port 8765 is occupied")
        expect(listener_process.poll() is None, "start.ps1 killed the unrelated process")
        expect(isPortOpen(port), "decoy listener no longer listening after start.ps1 refusal")
        killProcessTree(listener_process.pid)
        decoy_processes.remove(listener_process)
        listener_process.wait(timeout=5)
        expect(waitPortClosed(port), "decoy listener port did not close")
        report["results"]["start_refuses_occupied_port_without_killing"] = True
        print("[PASS] start.ps1 refuses occupied port and leaves unrelated process alive")

        first_start = runPowershell("start.ps1", "-NoTunnel", capture_output=False)
        expect(first_start.returncode == 0, "start.ps1 -NoTunnel failed; check logs/server.stderr.log")
        token_one = readToken()
        tokens.append(token_one)
        expect(checkTokenAcl(), "token file ACL is not restricted to current user only")
        report["results"]["token_acl_current_user_only"] = True
        print("[PASS] token file ACL restricted to current user only")

        http_results = await testHttpNegativesAndLimits(default_endpoint, token_one, args.live_timeout)
        report["results"].update(http_results)

        sdk_test = subprocess.run(
            [sys.executable, str(project_root / "test_client.py"), "--url", default_endpoint],
            cwd=project_root,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=120,
            check=False,
        )
        expect(sdk_test.returncode == 0, f"official SDK test_client.py failed: {sdk_test.stdout[-500:]} {sdk_test.stderr[-500:]}")
        expect(sdk_test.stdout.count("[PASS] batch summary: success=10/10") == 1, "SDK test did not report 10/10 batch success")
        report["results"]["sdk_full_protocol_test"] = True
        report["results"]["sdk_batch_success"] = "10/10"
        print("[PASS] official SDK full protocol test and 10/10 batch passed")

        decoy_sleep_script = artifact_dir / "decoy_sleep.py"
        decoy_sleep_script.write_text("import time\ntime.sleep(120)\n", encoding="utf-8")
        sleep_decoy = subprocess.Popen([sys.executable, str(decoy_sleep_script)], cwd=artifact_dir)
        decoy_processes.append(sleep_decoy)

        state_path = project_root / "runtime" / "state.json"
        state = json.loads(state_path.read_text(encoding="utf-8-sig"))
        state["watchdog_pid"] = sleep_decoy.pid
        state_path.write_text(json.dumps(state, indent=2), encoding="utf-8")

        first_stop = runPowershell("stop.ps1")
        expect(first_stop.returncode == 0, f"stop.ps1 failed: {first_stop.stderr[-500:]}")
        expect(sleep_decoy.poll() is None, "stop.ps1 killed an unrelated process with a mismatched PID")
        expect("leaving it untouched" in first_stop.stdout, "stop.ps1 did not report skipping mismatched PID")
        expect(not state_path.exists(), "state.json not removed after stop")
        expect(not (project_root / "runtime" / "auth_token.txt").exists(), "token file not removed after stop")
        expect(waitPortClosed(port), "port still open after stop.ps1")
        report["results"]["stop_process_isolation"] = True
        report["results"]["stop_removes_state_and_token"] = True
        print("[PASS] stop.ps1 skips unrelated PID and removes state/token, port closed")

        second_start = runPowershell("start.ps1", "-NoTunnel", capture_output=False)
        expect(second_start.returncode == 0, "second start.ps1 -NoTunnel failed; check logs/server.stderr.log")
        token_two = readToken()
        tokens.append(token_two)
        expect(token_two != token_one, "token was not rotated on fresh start")
        expect(len(token_two.encode("utf-8")) >= 32, "rotated token too short")

        async with httpx2.AsyncClient(timeout=httpx2.Timeout(10.0)) as client:
            old_headers = {"Authorization": f"Bearer {token_one}", "Content-Type": "application/json"}
            new_headers = {"Authorization": f"Bearer {token_two}", "Content-Type": "application/json"}
            before_old = readServerLogLines()
            old_init = await client.post(default_endpoint, headers=old_headers, json=buildInitializeBody(10))
            old_call = await client.post(
                default_endpoint,
                headers=old_headers,
                json=buildToolCallBody(11, "ping", {"message": "OLD_TOKEN_SENTINEL"}),
            )
            expect(old_init.status_code == 401, f"old token initialize expected 401, got {old_init.status_code}")
            expect(old_call.status_code == 401, f"old token tools/call expected 401, got {old_call.status_code}")
            after_old = readServerLogLines()
            expect(len(after_old) == len(before_old), "old token request reached tool execution")
            expect("OLD_TOKEN_SENTINEL" not in "\n".join(after_old), "old token payload logged")
            new_init = await client.post(default_endpoint, headers=new_headers, json=buildInitializeBody(12))
            expect(new_init.status_code == 200, f"new token initialize expected 200, got {new_init.status_code}")
        report["results"]["token_rotation_old_token_rejected"] = True
        report["results"]["token_rotation_new_token_accepted"] = True
        print("[PASS] token rotation: old token -> 401 and no tool execution, new token -> 200")

        second_stop = runPowershell("stop.ps1")
        expect(second_stop.returncode == 0, f"second stop.ps1 failed: {second_stop.stderr[-500:]}")
        expect(not state_path.exists(), "state.json not removed after second stop")
        expect(not (project_root / "runtime" / "auth_token.txt").exists(), "token file not removed after second stop")
        expect(waitPortClosed(port), "port still open after second stop")
        reject_stop = runPowershell("stop.ps1")
        expect(reject_stop.returncode == 0 and "No running" in reject_stop.stdout, "repeated stop.ps1 was not a safe no-op")
        report["results"]["repeated_stop_noop"] = True
        print("[PASS] repeated stop.ps1 is a safe no-op")

        leaks = searchTokenLeak(tokens)
        expect(not leaks, f"token leaked into: {leaks}")
        report["results"]["token_not_in_logs_or_source"] = True
        print("[PASS] rotated tokens not found in logs, source files, or runtime state")

        auto_stop_dir = artifact_dir / "auto-stop-project"
        (auto_stop_dir / "runtime").mkdir(parents=True, exist_ok=True)
        (auto_stop_dir / "stop.ps1").write_text(
            "Set-Content -Path (Join-Path $PSScriptRoot 'stopped.txt') -Value 'stopped'\n",
            encoding="utf-8",
        )
        state_file = auto_stop_dir / "runtime" / "state.json"
        state_file.write_text('{"run_id":"m2-match-run"}', encoding="utf-8")
        match_process = subprocess.Popen(
            [
                "powershell.exe",
                "-NoProfile",
                "-NonInteractive",
                "-ExecutionPolicy",
                "Bypass",
                "-File",
                str(project_root / "auto-stop.ps1"),
                "-ProjectRoot",
                str(auto_stop_dir),
                "-RunId",
                "m2-match-run",
                "-DelaySeconds",
                "1",
            ],
            cwd=project_root,
        )
        match_process.wait(timeout=15)
        expect((auto_stop_dir / "stopped.txt").exists(), "auto-stop did not call stop.ps1 for matching run_id")
        (auto_stop_dir / "stopped.txt").unlink()
        state_file.write_text('{"run_id":"m2-other-run"}', encoding="utf-8")
        mismatch_process = subprocess.Popen(
            [
                "powershell.exe",
                "-NoProfile",
                "-NonInteractive",
                "-ExecutionPolicy",
                "Bypass",
                "-File",
                str(project_root / "auto-stop.ps1"),
                "-ProjectRoot",
                str(auto_stop_dir),
                "-RunId",
                "m2-match-run",
                "-DelaySeconds",
                "1",
            ],
            cwd=project_root,
        )
        mismatch_process.wait(timeout=15)
        expect(not (auto_stop_dir / "stopped.txt").exists(), "auto-stop ran for mismatched run_id")
        report["results"]["auto_stop_matching_run_id"] = True
        report["results"]["auto_stop_mismatched_run_id_skipped"] = True
        print("[PASS] auto-stop runs only for matching run_id")

        report["status"] = "PASS"
        return report
    except Exception as exc:
        report["status"] = "FAIL"
        report["error"] = f"{type(exc).__name__}: {exc}"
        raise
    finally:
        if (project_root / "runtime" / "state.json").exists():
            runPowershell("stop.ps1")
        for process in decoy_processes:
            if process.poll() is None:
                killProcessTree(process.pid)
        shutil.rmtree(artifact_dir, ignore_errors=True)


def parseArguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="M2 local security validation for Local MCP Test.")
    parser.add_argument("--json-out", default=str(default_json_out), help="Path for the sanitized JSON report.")
    parser.add_argument("--live-timeout", action="store_true", help="Include the 30-second live request timeout test.")
    return parser.parse_args()


def main() -> int:
    args = parseArguments()
    report: dict[str, Any] = {}
    exit_code = 0
    try:
        report = asyncio.run(runMain(args))
    except Exception as exc:
        exit_code = 1
        report = {
            "test": "M2 local security validation",
            "timestamp_utc": datetime.now(timezone.utc).isoformat(),
            "status": "FAIL",
            "error": f"{type(exc).__name__}: {exc}",
        }
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
    writeJsonReport(Path(args.json_out), report)
    print(f"Report: {args.json_out}")
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
