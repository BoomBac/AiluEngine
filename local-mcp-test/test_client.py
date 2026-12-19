from __future__ import annotations

import argparse
import asyncio
import json
import os
import sys
import time
import traceback
from datetime import datetime
from pathlib import Path
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import CallToolResult, Implementation

default_url = "http://127.0.0.1:8765/mcp"
client_info = Implementation(name="local-mcp-test-client", version="0.1.0")
expected_tools = {"ping", "add", "get_server_info", "echo"}
project_root = Path(__file__).resolve().parent
default_token_file = project_root / "runtime" / "auth_token.txt"


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def loadBearerToken(token_file: str | None) -> str:
    path = Path(token_file) if token_file else default_token_file
    if path.exists():
        token = path.read_text(encoding="utf-8").strip()
    else:
        token = os.environ.get("MCP_BEARER_TOKEN", "").strip()
        if not token:
            raise RuntimeError(f"Bearer token file not found: {path}. Run start.ps1 first or pass --token-file.")
    if len(token.encode("utf-8")) < 32:
        raise RuntimeError("Bearer token is missing or shorter than 32 bytes.")
    return token


def buildHttpTimeout(timeout: float | None) -> httpx2.Timeout:
    if timeout is not None:
        return httpx2.Timeout(timeout, read=max(timeout, 60.0))
    return httpx2.Timeout(30.0, read=60.0)


def buildInitializeRequest(request_id: int) -> dict[str, Any]:
    return {
        "jsonrpc": "2.0",
        "id": request_id,
        "method": "initialize",
        "params": {
            "protocolVersion": "2025-11-25",
            "capabilities": {},
            "clientInfo": {"name": "local-mcp-transport-check", "version": "0.1.0"},
        },
    }


def extractText(result: CallToolResult) -> str:
    parts: list[str] = []
    for item in result.content:
        text = getattr(item, "text", None)
        if isinstance(text, str):
            parts.append(text)
    return " | ".join(parts)


async def verifyAuthAndTransport(endpoint: str, timeout: float | None, token: str) -> None:
    base_headers = {"Accept": "application/json, text/event-stream", "Content-Type": "application/json"}
    wrong_token_headers = dict(base_headers)
    wrong_token_headers["Authorization"] = "Bearer wrong-token-" + ("0" * 43)
    valid_token_headers = dict(base_headers)
    valid_token_headers["Authorization"] = f"Bearer {token}"

    async with httpx2.AsyncClient(timeout=buildHttpTimeout(timeout)) as client:
        no_token_response = await client.post(endpoint, headers=base_headers, json=buildInitializeRequest(1))
        expect(no_token_response.status_code == 401, f"missing token must return 401, got {no_token_response.status_code}")
        expect(no_token_response.headers.get("www-authenticate") == "Bearer", "401 response missing WWW-Authenticate: Bearer")
        expect(token not in no_token_response.text, "401 response must not contain the token")
        print("[PASS] auth no token: POST -> HTTP 401")

        no_token_get_response = await client.get(endpoint)
        expect(no_token_get_response.status_code == 401, f"missing token GET must return 401, got {no_token_get_response.status_code}")
        print("[PASS] auth no token: GET -> HTTP 401")

        wrong_token_response = await client.post(endpoint, headers=wrong_token_headers, json=buildInitializeRequest(2))
        expect(wrong_token_response.status_code == 401, f"wrong token must return 401, got {wrong_token_response.status_code}")
        expect(token not in wrong_token_response.text, "401 response must not contain the token")
        print("[PASS] auth wrong token: POST -> HTTP 401")

        valid_token_response = await client.post(endpoint, headers=valid_token_headers, json=buildInitializeRequest(3))
        expect(valid_token_response.status_code == 200, f"valid token must return 200, got {valid_token_response.status_code}")
        content_type = valid_token_response.headers.get("content-type", "")
        expect(content_type.lower().startswith("application/json"), f"expected JSON response, got Content-Type={content_type!r}")
        expect("mcp-session-id" not in valid_token_response.headers, "stateless mode must not issue an mcp-session-id")
        response_payload = valid_token_response.json()
        expect(isinstance(response_payload, dict), "initialize response is not a JSON object")
        result = response_payload.get("result")
        expect(isinstance(result, dict), f"initialize response missing result: {response_payload!r}")
        server_info = result.get("serverInfo", {})
        expect(server_info.get("name") == "Local MCP Test", f"unexpected serverInfo: {server_info!r}")
        print(
            f"[PASS] auth valid token: POST -> HTTP 200, Content-Type={content_type}, "
            "JSON-RPC initialize ok, stateless"
        )

        oversized_request = buildInitializeRequest(4)
        oversized_request["padding"] = "a" * (70 * 1024)
        oversized_response = await client.post(endpoint, headers=valid_token_headers, json=oversized_request)
        expect(oversized_response.status_code == 413, f"oversized request must return 413, got {oversized_response.status_code}")
        print("[PASS] body limit: 70 KiB request -> HTTP 413")


async def withSession(endpoint: str, timeout: float | None, token: str, callback: Any) -> Any:
    headers = {"Authorization": f"Bearer {token}"}
    async with httpx2.AsyncClient(headers=headers, timeout=buildHttpTimeout(timeout)) as http_client:
        async with streamable_http_client(endpoint, http_client=http_client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=client_info) as session:
                return await callback(session)


async def probeEndpoint(endpoint: str, timeout: float | None, token: str) -> None:
    async def runProbe(session: ClientSession) -> None:
        init_result = await session.initialize()
        print(
            f"[PASS] initialize: server={init_result.server_info.name!r}, "
            f"server_version={init_result.server_info.version!r}, protocol={init_result.protocol_version!r}"
        )

    await withSession(endpoint, timeout, token, runProbe)


async def callToolChecked(session: ClientSession, name: str, arguments: dict[str, Any] | None = None) -> CallToolResult:
    result = await session.call_tool(name, arguments or {})
    if result.is_error:
        raise AssertionError(f"tool {name!r} failed: {extractText(result)}")
    return result


def structuredResult(result: CallToolResult, tool_name: str) -> dict[str, Any]:
    payload = result.structured_content
    expect(isinstance(payload, dict), f"{tool_name} did not return a structured object: {payload!r}")
    return payload


def validateServerInfo(data: dict[str, Any]) -> None:
    expect(isinstance(data.get("os_type"), str) and bool(data["os_type"]), f"invalid os_type: {data!r}")
    expect(isinstance(data.get("python_version"), str) and data["python_version"].startswith("3."), f"invalid python_version: {data!r}")
    expect(isinstance(data.get("mcp_sdk_version"), str) and bool(data["mcp_sdk_version"]), f"invalid mcp_sdk_version: {data!r}")
    uptime = data.get("uptime_seconds")
    expect(isinstance(uptime, (int, float)) and uptime >= 0, f"invalid uptime_seconds: {data!r}")


def validateTools(tools_result: Any) -> None:
    tools_by_name = {tool.name: tool for tool in tools_result.tools}
    expect(set(tools_by_name) == expected_tools, f"unexpected tool set: {sorted(tools_by_name)}")
    for name in sorted(tools_by_name):
        tool = tools_by_name[name]
        expect(isinstance(tool.input_schema, dict) and bool(tool.input_schema), f"{name} missing inputSchema")
        expect(isinstance(tool.output_schema, dict) and bool(tool.output_schema), f"{name} missing outputSchema")
        expect(tool.annotations is not None and tool.annotations.read_only_hint is True, f"{name} missing readOnlyHint annotation")
        payload = tool.model_dump(by_alias=True, exclude_none=True, mode="json")
        print(f"[PASS] tools/list schema: {json.dumps(payload, ensure_ascii=True, separators=(',', ':'))}")

    ping_props = tools_by_name["ping"].input_schema.get("properties", {})
    expect(ping_props.get("message", {}).get("type") == "string", "ping.message schema must be string")
    add_props = tools_by_name["add"].input_schema.get("properties", {})
    expect(add_props.get("a", {}).get("type") == "number", "add.a schema must be number")
    expect(add_props.get("b", {}).get("type") == "number", "add.b schema must be number")
    echo_props = tools_by_name["echo"].input_schema.get("properties", {})
    expect(echo_props.get("payload", {}).get("type") == "object", "echo.payload schema must be object")
    info_props = tools_by_name["get_server_info"].input_schema.get("properties", {})
    expect(info_props == {}, f"get_server_info must not require input properties: {info_props!r}")


async def runBatch(session: ClientSession, count: int = 10) -> None:
    durations: list[float] = []
    successes = 0
    for index in range(count):
        kind = index % 4
        started_at = time.perf_counter()
        tool_name = "unknown"
        error_text: str | None = None
        try:
            if kind == 0:
                tool_name = "ping"
                message = f"batch-message-{index}"
                result = await callToolChecked(session, tool_name, {"message": message})
                data = structuredResult(result, tool_name)
                expect(data.get("message") == message, f"ping echo mismatch in batch: {data!r}")
                expect(data.get("server") == "Local MCP Test", f"ping server mismatch in batch: {data!r}")
            elif kind == 1:
                tool_name = "add"
                a = index + 0.25
                b = 1.5
                result = await callToolChecked(session, tool_name, {"a": a, "b": b})
                data = structuredResult(result, tool_name)
                expect(abs(float(data.get("result")) - (a + b)) < 1e-9, f"add mismatch in batch: {data!r}")
            elif kind == 2:
                tool_name = "echo"
                payload = {"index": index, "nested": {"values": [index, index + 1], "ok": True}}
                result = await callToolChecked(session, tool_name, {"payload": payload})
                data = structuredResult(result, tool_name)
                expect(data == payload, f"echo mismatch in batch: {data!r}")
            else:
                tool_name = "get_server_info"
                result = await callToolChecked(session, tool_name)
                data = structuredResult(result, tool_name)
                validateServerInfo(data)
            successes += 1
        except Exception as exc:
            error_text = f"{type(exc).__name__}: {exc}"
        duration_ms = (time.perf_counter() - started_at) * 1000.0
        durations.append(duration_ms)
        status_text = "OK" if error_text is None else "FAIL"
        suffix = f" error={error_text}" if error_text else ""
        print(f"[batch {index + 1:02d}/{count}] {tool_name} {status_text} {duration_ms:.2f} ms{suffix}")

    success_rate = successes / count * 100.0
    average_ms = sum(durations) / len(durations)
    print(
        f"[PASS] batch summary: success={successes}/{count} ({success_rate:.1f}%), "
        f"avg={average_ms:.2f} ms, min={min(durations):.2f} ms, max={max(durations):.2f} ms"
    )
    expect(successes == count, f"batch success rate below 100%: {successes}/{count}")


async def runFullTests(endpoint: str, timeout: float | None, token: str) -> None:
    await verifyAuthAndTransport(endpoint, timeout, token)

    async def runTests(session: ClientSession) -> None:
        init_result = await session.initialize()
        expect(init_result.server_info.name == "Local MCP Test", f"unexpected server name: {init_result.server_info.name!r}")
        print(
            f"[PASS] initialize: server={init_result.server_info.name!r}, "
            f"server_version={init_result.server_info.version!r}, protocol={init_result.protocol_version!r}"
        )

        tools_result = await session.list_tools()
        validateTools(tools_result)
        print(f"[PASS] tools/list: {len(tools_result.tools)} tools with input/output schemas and readOnlyHint")

        ping_message = "hello local MCP test"
        ping_result = await callToolChecked(session, "ping", {"message": ping_message})
        ping_data = structuredResult(ping_result, "ping")
        expect(ping_data.get("message") == ping_message, f"ping message mismatch: {ping_data!r}")
        expect(ping_data.get("server") == "Local MCP Test", f"ping server mismatch: {ping_data!r}")
        current_time = ping_data.get("current_time")
        expect(isinstance(current_time, str) and current_time.endswith("Z"), f"ping current_time invalid: {ping_data!r}")
        parsed_time = datetime.fromisoformat(current_time.replace("Z", "+00:00"))
        expect(parsed_time.tzinfo is not None, f"ping current_time missing timezone: {ping_data!r}")
        print(f"[PASS] tools/call ping -> {json.dumps(ping_data, ensure_ascii=True, separators=(',', ':'))}")

        add_result = await callToolChecked(session, "add", {"a": 1.5, "b": 2.25})
        add_data = structuredResult(add_result, "add")
        expect(abs(float(add_data.get("result")) - 3.75) < 1e-9, f"add result mismatch: {add_data!r}")
        print(f"[PASS] tools/call add -> {json.dumps(add_data, ensure_ascii=True, separators=(',', ':'))}")

        info_result = await callToolChecked(session, "get_server_info")
        info_data = structuredResult(info_result, "get_server_info")
        validateServerInfo(info_data)
        print(f"[PASS] tools/call get_server_info -> {json.dumps(info_data, ensure_ascii=True, separators=(',', ':'))}")

        echo_payload = {
            "string": "hello MCP",
            "unicode": "\u4f60\u597d MCP \u2713 \U0001f680",
            "integer": 42,
            "float": 3.5,
            "bool_true": True,
            "bool_false": False,
            "null_value": None,
            "nested": {
                "level": 2,
                "items": [1, 2.5, "three", {"deep": ["a", None, False]}],
                "empty_object": {},
                "empty_list": [],
            },
        }
        echo_result = await callToolChecked(session, "echo", {"payload": echo_payload})
        echo_data = structuredResult(echo_result, "echo")
        expect(echo_data == echo_payload, f"echo payload mismatch: {echo_data!r}")
        content_text = extractText(echo_result)
        expect(json.loads(content_text) == echo_payload, "echo text content does not contain the original JSON payload")
        print("[PASS] tools/call echo -> nested JSON object returned unchanged")

        await runBatch(session, 10)

    await withSession(endpoint, timeout, token, runTests)


def parseArguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="MCP Streamable HTTP protocol test client for Local MCP Test.")
    parser.add_argument("--url", default=default_url, help=f"MCP endpoint URL (default: {default_url})")
    parser.add_argument("--token-file", default=None, help=f"Bearer token file (default: {default_token_file})")
    parser.add_argument("--probe", action="store_true", help="Run authenticated MCP initialize handshake only.")
    parser.add_argument("--timeout", type=float, default=None, help="Optional HTTP timeout in seconds for short probes.")
    return parser.parse_args()


async def mainAsync(args: argparse.Namespace) -> None:
    token = loadBearerToken(args.token_file)
    print(f"MCP endpoint: {args.url}")
    if args.probe:
        await probeEndpoint(args.url, args.timeout, token)
    else:
        await runFullTests(args.url, args.timeout, token)


def main() -> int:
    args = parseArguments()
    try:
        asyncio.run(mainAsync(args))
        return 0
    except Exception:
        traceback.print_exc()
        return 1


if __name__ == "__main__":
    sys.exit(main())
