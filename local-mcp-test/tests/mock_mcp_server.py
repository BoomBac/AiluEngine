from __future__ import annotations

import argparse
import json
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any

mock_token = "mock-secret-token-0123456789abcdef"
stats_lock = threading.Lock()
stats: dict[str, Any] = {
    "initialize": 0,
    "tools_list": 0,
    "tools_call": 0,
    "auth_failures": 0,
    "redirect_requests": 0,
    "tool_calls": {},
}


def resetStats() -> None:
    with stats_lock:
        stats["initialize"] = 0
        stats["tools_list"] = 0
        stats["tools_call"] = 0
        stats["auth_failures"] = 0
        stats["redirect_requests"] = 0
        stats["tool_calls"] = {}


def incrementStat(key: str) -> None:
    with stats_lock:
        stats[key] = int(stats.get(key, 0)) + 1


def incrementToolCall(tool_name: str) -> None:
    with stats_lock:
        tool_calls = stats.setdefault("tool_calls", {})
        tool_calls[tool_name] = int(tool_calls.get(tool_name, 0)) + 1


def toolDefinition(name: str, read_only: bool, description: str, properties: dict[str, Any], required: list[str]) -> dict[str, Any]:
    return {
        "name": name,
        "description": description,
        "inputSchema": {"type": "object", "properties": properties, "required": required},
        "outputSchema": {"type": "object", "properties": {"value": {"type": "string"}}, "additionalProperties": True},
        "annotations": {"readOnlyHint": read_only, "destructiveHint": False, "openWorldHint": False},
    }


page_one_tools = [
    toolDefinition("alpha", True, "Return the provided value", {"value": {"type": "string"}}, ["value"]),
    toolDefinition("fail", True, "Always return isError", {"message": {"type": "string"}}, []),
    toolDefinition("slow_tool", True, "Sleep then return", {"delay_ms": {"type": "number"}}, ["delay_ms"]),
]
page_two_tools = [
    toolDefinition("beta", True, "Return a number", {"x": {"type": "number"}}, ["x"]),
    toolDefinition("write_tool", False, "Not read-only", {"target": {"type": "string"}}, []),
]


class MockMcpHandler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, format_string: str, *args: object) -> None:
        return None

    def sendJson(self, status_code: int, payload: dict[str, Any]) -> None:
        body = json.dumps(payload, ensure_ascii=True, separators=(",", ":")).encode("utf-8")
        try:
            self.send_response(status_code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        except OSError:
            pass

    def sendEmpty(self, status_code: int) -> None:
        try:
            self.send_response(status_code)
            self.send_header("Content-Length", "0")
            self.end_headers()
        except OSError:
            pass

    def checkAuthorization(self) -> bool:
        authorization = self.headers.get("Authorization", "")
        if authorization != f"Bearer {mock_token}":
            incrementStat("auth_failures")
            self.sendJson(401, {"error": "unauthorized"})
            return False
        return True

    def do_GET(self) -> None:
        if self.path == "/stats":
            with stats_lock:
                self.sendJson(200, dict(stats))
            return
        if self.path != "/mcp":
            self.sendEmpty(404)
            return
        if not self.checkAuthorization():
            return
        self.sendJson(405, {"error": "method_not_allowed"})

    def do_POST(self) -> None:
        length = int(self.headers.get("Content-Length") or "0")
        raw_body = self.rfile.read(length) if length > 0 else b"{}"
        if self.path == "/reset":
            resetStats()
            self.sendJson(200, {"ok": True})
            return
        if self.path == "/redirect/mcp":
            if not self.checkAuthorization():
                return
            incrementStat("redirect_requests")
            self.send_response(307)
            self.send_header("Location", "http://127.0.0.1:8792/leak")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.path != "/mcp":
            self.sendEmpty(404)
            return
        if not self.checkAuthorization():
            return
        try:
            message = json.loads(raw_body.decode("utf-8"))
        except json.JSONDecodeError:
            self.sendJson(400, {"error": "bad_json"})
            return
        method = message.get("method")
        request_id = message.get("id")
        params = message.get("params") or {}
        if method == "initialize":
            incrementStat("initialize")
            self.sendJson(
                200,
                {
                    "jsonrpc": "2.0",
                    "id": request_id,
                    "result": {
                        "protocolVersion": "2025-11-25",
                        "capabilities": {"tools": {"listChanged": True}},
                        "serverInfo": {"name": "Mock MCP", "version": "1.0.0"},
                    },
                },
            )
            return
        if method and str(method).startswith("notifications/"):
            self.sendEmpty(202)
            return
        if method == "tools/list":
            incrementStat("tools_list")
            cursor = params.get("cursor")
            if cursor is None:
                self.sendJson(200, {"jsonrpc": "2.0", "id": request_id, "result": {"tools": page_one_tools, "nextCursor": "cursor-2"}})
            elif cursor == "cursor-2":
                self.sendJson(200, {"jsonrpc": "2.0", "id": request_id, "result": {"tools": page_two_tools}})
            else:
                self.sendJson(200, {"jsonrpc": "2.0", "id": request_id, "result": {"tools": []}})
            return
        if method == "tools/call":
            incrementStat("tools_call")
            tool_name = params.get("name")
            arguments = params.get("arguments") or {}
            incrementToolCall(str(tool_name))
            if tool_name == "alpha":
                value = arguments.get("value")
                self.sendJson(
                    200,
                    {
                        "jsonrpc": "2.0",
                        "id": request_id,
                        "result": {
                            "content": [{"type": "text", "text": json.dumps({"value": value})}],
                            "structuredContent": {"value": value},
                            "isError": False,
                        },
                    },
                )
                return
            if tool_name == "beta":
                value = arguments.get("x")
                self.sendJson(
                    200,
                    {
                        "jsonrpc": "2.0",
                        "id": request_id,
                        "result": {
                            "content": [{"type": "text", "text": json.dumps({"x": value})}],
                            "structuredContent": {"x": value},
                            "isError": False,
                        },
                    },
                )
                return
            if tool_name == "fail":
                self.sendJson(
                    200,
                    {
                        "jsonrpc": "2.0",
                        "id": request_id,
                        "result": {"content": [{"type": "text", "text": "intentional failure"}], "isError": True},
                    },
                )
                return
            if tool_name == "slow_tool":
                delay_ms = float(arguments.get("delay_ms") or 0)
                time.sleep(max(0.0, min(delay_ms, 5000.0)) / 1000.0)
                self.sendJson(
                    200,
                    {
                        "jsonrpc": "2.0",
                        "id": request_id,
                        "result": {
                            "content": [{"type": "text", "text": json.dumps({"slept_ms": delay_ms})}],
                            "structuredContent": {"slept_ms": delay_ms},
                            "isError": False,
                        },
                    },
                )
                return
            if tool_name == "write_tool":
                self.sendJson(
                    200,
                    {
                        "jsonrpc": "2.0",
                        "id": request_id,
                        "result": {
                            "content": [{"type": "text", "text": json.dumps({"written": True})}],
                            "structuredContent": {"written": True},
                            "isError": False,
                        },
                    },
                )
                return
            self.sendJson(200, {"jsonrpc": "2.0", "id": request_id, "error": {"code": -32602, "message": f"Unknown tool: {tool_name}"}})
            return
        self.sendJson(200, {"jsonrpc": "2.0", "id": request_id, "error": {"code": -32601, "message": f"Method not found: {method}"}})


class QuietThreadingHTTPServer(ThreadingHTTPServer):
    def handle_error(self, request: Any, client_address: Any) -> None:
        return None


def main() -> None:
    parser = argparse.ArgumentParser(description="Mock MCP Streamable HTTP server for mcpctl tests.")
    parser.add_argument("--port", type=int, default=8791)
    args = parser.parse_args()
    server = QuietThreadingHTTPServer(("127.0.0.1", args.port), MockMcpHandler)
    server.daemon_threads = True
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
