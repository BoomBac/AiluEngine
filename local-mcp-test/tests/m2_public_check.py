from __future__ import annotations

import argparse
import asyncio
import json
import platform
import socket
import ssl
import subprocess
import sys
from datetime import datetime, timezone
from pathlib import Path
from typing import Any
from urllib.parse import urlparse

import httpx2

project_root = Path(__file__).resolve().parent.parent
default_token_file = project_root / "runtime" / "auth_token.txt"
default_json_out = project_root / "reports" / "m2-public-security.json"
host = "127.0.0.1"
port = 8765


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
            "clientInfo": {"name": "m2-public-check", "version": "0.1.0"},
        },
    }


def buildToolCallBody(request_id: int, tool_name: str, arguments: dict[str, Any]) -> dict[str, Any]:
    return {
        "jsonrpc": "2.0",
        "id": request_id,
        "method": "tools/call",
        "params": {"name": tool_name, "arguments": arguments},
    }


def readServerLogLines() -> list[str]:
    log_path = project_root / "logs" / "server.log"
    if not log_path.exists():
        return []
    return [line for line in log_path.read_text(encoding="utf-8", errors="replace").splitlines() if line.strip()]


def loadToken() -> str:
    token = default_token_file.read_text(encoding="utf-8").strip()
    expect(len(token.encode("utf-8")) >= 32, "token too short")
    return token


async def runChecks(endpoint: str, token: str) -> dict[str, Any]:
    results: dict[str, Any] = {}
    parsed = urlparse(endpoint)
    if parsed.hostname:
        try:
            addresses = sorted({info[4][0] for info in socket.getaddrinfo(parsed.hostname, parsed.port or 443, type=socket.SOCK_STREAM)})
        except OSError:
            addresses = []
        results["dns_addresses"] = addresses
        try:
            context = ssl.create_default_context()
            with socket.create_connection((parsed.hostname, parsed.port or 443), timeout=15) as raw_socket:
                with context.wrap_socket(raw_socket, server_hostname=parsed.hostname) as tls_socket:
                    certificate = tls_socket.getpeercert()
                    results["tls"] = {
                        "version": tls_socket.version(),
                        "subject": dict(value[0] for value in certificate.get("subject", [])),
                        "issuer": dict(value[0] for value in certificate.get("issuer", [])),
                        "not_after": certificate.get("notAfter"),
                    }
        except Exception as exc:
            results["tls"] = {"error": f"{type(exc).__name__}: {exc}"}

    base_headers = {"Accept": "application/json, text/event-stream", "Content-Type": "application/json"}
    wrong_headers = {**base_headers, "Authorization": "Bearer wrong-token-" + ("0" * 43)}
    valid_headers = {**base_headers, "Authorization": f"Bearer {token}"}
    unauthorized_call = buildToolCallBody(1, "ping", {"message": "PUBLIC_UNAUTH_SENTINEL"})
    timeout = httpx2.Timeout(30.0, read=120.0)
    async with httpx2.AsyncClient(timeout=timeout) as client:
        before_lines = readServerLogLines()
        method_results: dict[str, Any] = {}
        for method in ["POST", "GET", "DELETE"]:
            method_results[method] = {}
            for variant, headers in [("missing", base_headers), ("wrong", wrong_headers), ("malformed", {**base_headers, "Authorization": "Basic abc"})]:
                if method == "POST":
                    response = await client.post(endpoint, headers=headers, json=unauthorized_call)
                else:
                    response = await client.request(method, endpoint, headers=headers)
                expect(response.status_code == 401, f"public {method} {variant} expected 401, got {response.status_code}")
                expect(response.headers.get("www-authenticate") == "Bearer", f"public {method} {variant} missing WWW-Authenticate")
                expect(token not in response.text, f"public {method} {variant} leaked token")
                method_results[method][variant] = response.status_code
        after_lines = readServerLogLines()
        expect(len(after_lines) == len(before_lines), "public unauthorized requests executed tools or logged tool calls")
        expect("PUBLIC_UNAUTH_SENTINEL" not in "\n".join(after_lines), "public unauthorized payload entered server.log")
        results["unauthorized_methods"] = method_results
        results["unauthorized_no_tool_execution"] = len(after_lines) == len(before_lines)
        print("[PASS] public POST/GET/DELETE missing/wrong/malformed token -> 401 without tool execution")

        oversized = buildInitializeBody(2)
        oversized["padding"] = "a" * (70 * 1024)
        oversized_response = await client.post(endpoint, headers=valid_headers, json=oversized)
        expect(oversized_response.status_code == 413, f"public oversized request expected 413, got {oversized_response.status_code}")
        results["oversized_request_413"] = True
        print("[PASS] public oversized request -> 413")

        init_response = await client.post(endpoint, headers=valid_headers, json=buildInitializeBody(3))
        expect(init_response.status_code == 200, f"public valid initialize expected 200, got {init_response.status_code}")
        expect(init_response.headers.get("content-type", "").lower().startswith("application/json"), "public expected JSON response")
        expect("mcp-session-id" not in init_response.headers, "public stateless mode emitted mcp-session-id")
        payload = init_response.json()
        result = payload.get("result", {})
        protocol_version = result.get("protocolVersion")
        server_info = result.get("serverInfo", {})
        expect(server_info.get("name") == "Local MCP Test", "public unexpected serverInfo")
        results["valid_token_json_stateless"] = True
        results["protocol_version"] = protocol_version
        results["server_info"] = server_info
        print(f"[PASS] public valid token -> 200 JSON stateless initialize protocol={protocol_version}")

    sdk_test = subprocess.run(
        [sys.executable, str(project_root / "test_client.py"), "--url", endpoint],
        cwd=project_root,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=180,
        check=False,
    )
    expect(sdk_test.returncode == 0, f"public SDK test failed: {sdk_test.stdout[-300:]} {sdk_test.stderr[-300:]}")
    expect("[PASS] tools/list: 4 tools" in sdk_test.stdout, "public tools/list assertion missing")
    expect(sdk_test.stdout.count("[PASS] batch summary: success=10/10") == 1, "public 10/10 batch assertion missing")
    expect("[PASS] tools/call ping" in sdk_test.stdout and "[PASS] tools/call add" in sdk_test.stdout, "public ping/add missing")
    expect("[PASS] tools/call get_server_info" in sdk_test.stdout and "[PASS] tools/call echo" in sdk_test.stdout, "public info/echo missing")
    results["sdk_four_tools_positive"] = True
    results["sdk_batch_success"] = "10/10"
    print("[PASS] public official SDK four-tools positive and 10/10 batch passed")
    return results


def main() -> int:
    parser = argparse.ArgumentParser(description="M2 public endpoint security validation.")
    parser.add_argument("--url", required=True)
    parser.add_argument("--json-out", default=str(default_json_out))
    args = parser.parse_args()
    report: dict[str, Any] = {
        "test": "M2 public security validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {"os": platform.platform(), "python_version": platform.python_version(), "endpoint": args.url},
        "results": {},
        "status": "FAIL",
    }
    exit_code = 0
    try:
        token = loadToken()
        report["results"] = asyncio.run(runChecks(args.url, token))
        report["status"] = "PASS"
        print("[PASS] M2 public security validation")
    except Exception as exc:
        exit_code = 1
        report["error"] = f"{type(exc).__name__}: {exc}"
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
    out_path = Path(args.json_out)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"Report: {out_path}")
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
