from __future__ import annotations

import asyncio
import ctypes
import hmac
import importlib.metadata
import json
import logging
import os
import platform
import time
from collections.abc import Mapping
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import uvicorn
from mcp.server.context import CallNext, HandlerResult, ServerRequestContext
from mcp.server.mcpserver import MCPServer
from mcp.server.transport_security import TransportSecuritySettings
from mcp.types import ToolAnnotations
from pydantic import BaseModel
from starlette.types import ASGIApp, Message, Receive, Scope, Send

from lease_manager import AgentContext, AgentIdentity, current_agent_context

project_root = Path(__file__).resolve().parent
logs_dir = project_root / "logs"
server_name = "Local MCP Test"
server_version = "0.1.0"
host = "127.0.0.1"
port = 8765
mcp_path = "/mcp"
default_max_request_body_size = 64 * 1024
hard_max_request_body_size = 512 * 1024
max_concurrent_requests = 8
request_timeout_seconds = 30.0

process_start_monotonic = time.monotonic()

logger = logging.getLogger("local_mcp_test.tool_calls")
logger.setLevel(logging.INFO)
logger.propagate = False


class PingOutput(BaseModel):
    message: str
    server: str
    current_time: str


class AddOutput(BaseModel):
    result: float


class ServerInfoOutput(BaseModel):
    os_type: str
    python_version: str
    mcp_sdk_version: str
    uptime_seconds: float


def configureLogging() -> None:
    logs_dir.mkdir(parents=True, exist_ok=True)
    handler = logging.FileHandler(logs_dir / "server.log", encoding="utf-8")
    handler.setFormatter(logging.Formatter("%(message)s"))
    logger.handlers.clear()
    logger.addHandler(handler)


def ensureNormalUser() -> None:
    if os.name != "nt":
        return
    try:
        is_admin = bool(ctypes.windll.shell32.IsUserAnAdmin())
    except Exception:
        return
    if is_admin:
        raise RuntimeError("Refusing to run with administrator privileges. Start the server from a normal user terminal.")


def readBearerToken() -> str:
    token = os.environ.get("MCP_BEARER_TOKEN", "").strip()
    if len(token.encode("utf-8")) < 32:
        raise RuntimeError("MCP_BEARER_TOKEN must be set to a random value of at least 32 bytes (256 bits).")
    return token


def isMultiAgentEnabled() -> bool:
    return os.environ.get("MCP_ENABLE_MULTI_AGENT", "").strip() == "1"


def parseAgentIdentities(payload: Any) -> list[AgentIdentity]:
    entries = payload.get("agents") if isinstance(payload, dict) else payload
    if not isinstance(entries, list) or not entries:
        raise RuntimeError("Multi-agent token configuration must contain a non-empty agents list.")
    identities: list[AgentIdentity] = []
    seen_agents: set[str] = set()
    seen_tokens: set[str] = set()
    for entry in entries:
        if not isinstance(entry, dict):
            raise RuntimeError("Each multi-agent identity must be a JSON object.")
        agent_id = entry.get("agent_id")
        role = entry.get("role")
        token = entry.get("token")
        if not isinstance(agent_id, str) or not agent_id.strip() or len(agent_id) > 128:
            raise RuntimeError("Multi-agent identity agent_id must be a non-empty bounded string.")
        if not isinstance(role, str) or role not in ("observer", "builder"):
            raise RuntimeError("Multi-agent identity role must be observer or builder.")
        if not isinstance(token, str) or len(token.encode("utf-8")) < 32:
            raise RuntimeError("Multi-agent identity token must be at least 32 bytes.")
        if agent_id in seen_agents or token in seen_tokens:
            raise RuntimeError("Multi-agent identities must have unique agent_id and token values.")
        seen_agents.add(agent_id)
        seen_tokens.add(token)
        identities.append(AgentIdentity(agent_id=agent_id, role=role, token=token))
    return identities


def loadAgentIdentities() -> list[AgentIdentity]:
    inline_json = os.environ.get("MCP_AGENT_TOKENS_JSON", "").strip()
    if inline_json:
        try:
            return parseAgentIdentities(json.loads(inline_json))
        except json.JSONDecodeError:
            raise RuntimeError("MCP_AGENT_TOKENS_JSON is not valid JSON.") from None
    configured_path = os.environ.get("MCP_AGENT_TOKENS_FILE", "").strip()
    token_file = Path(configured_path) if configured_path else project_root / "runtime" / "agent_tokens.json"
    try:
        if token_file.stat().st_size > 64 * 1024:
            raise RuntimeError("Multi-agent token file is too large.")
        payload = json.loads(token_file.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError):
        raise RuntimeError("Multi-agent token file is missing or unreadable.") from None
    return parseAgentIdentities(payload)


def resolveMaxRequestBodySize() -> int:
    raw_value = os.environ.get("MCP_MAX_BODY_BYTES", "").strip()
    if not raw_value:
        return default_max_request_body_size
    try:
        value = int(raw_value)
    except ValueError:
        raise RuntimeError(f"MCP_MAX_BODY_BYTES must be an integer between 1 and {hard_max_request_body_size}.") from None
    if value <= 0 or value > hard_max_request_body_size:
        raise RuntimeError(f"MCP_MAX_BODY_BYTES must be an integer between 1 and {hard_max_request_body_size}.")
    return value


def uniqueStrings(values: list[str]) -> list[str]:
    result: list[str] = []
    seen: set[str] = set()
    for value in values:
        if value and value not in seen:
            seen.add(value)
            result.append(value)
    return result


def parseEnvList(name: str) -> list[str]:
    raw_value = os.environ.get(name, "")
    return [item.strip() for item in raw_value.split(",") if item.strip()]


def buildTransportSecurity() -> TransportSecuritySettings:
    allowed_hosts = ["127.0.0.1:*", "localhost:*", "[::1]:*", "127.0.0.1", "localhost", "[::1]"]
    allowed_origins = ["http://127.0.0.1:*", "http://localhost:*", "http://[::1]:*"]
    allowed_hosts.extend(parseEnvList("MCP_ALLOWED_HOSTS"))
    allowed_origins.extend(parseEnvList("MCP_ALLOWED_ORIGINS"))
    return TransportSecuritySettings(
        enable_dns_rebinding_protection=True,
        allowed_hosts=uniqueStrings(allowed_hosts),
        allowed_origins=uniqueStrings(allowed_origins),
    )


def getHeaderValue(scope: Scope, name: bytes) -> str | None:
    for key, value in scope.get("headers", []):
        if key == name:
            return value.decode("latin-1")
    return None


async def sendJsonResponse(
    send: Send,
    status_code: int,
    payload: dict[str, Any],
    extra_headers: list[tuple[bytes, bytes]] | None = None,
) -> None:
    body = json.dumps(payload, ensure_ascii=True, separators=(",", ":")).encode("utf-8")
    headers: list[tuple[bytes, bytes]] = [
        (b"content-type", b"application/json"),
        (b"content-length", str(len(body)).encode("ascii")),
    ]
    if extra_headers:
        headers.extend(extra_headers)
    await send({"type": "http.response.start", "status": status_code, "headers": headers})
    await send({"type": "http.response.body", "body": body})


class BearerAuthMiddleware:
    def __init__(
        self,
        app: ASGIApp,
        token: str | None = None,
        agent_identities: list[AgentIdentity] | None = None,
    ) -> None:
        self._app = app
        self._expected_token = token.encode("utf-8") if token else b""
        self._agent_identities = (
            [(identity, identity.token.encode("utf-8")) for identity in agent_identities]
            if agent_identities is not None
            else None
        )

    async def __call__(self, scope: Scope, receive: Receive, send: Send) -> None:
        if scope["type"] != "http":
            await self._app(scope, receive, send)
            return
        authorization = getHeaderValue(scope, b"authorization")
        if not authorization:
            await self.reject(send)
            return
        scheme, _, credentials = authorization.partition(" ")
        provided_token = credentials.strip().encode("utf-8")
        if scheme.lower() != "bearer" or not provided_token:
            await self.reject(send)
            return
        if self._agent_identities is not None:
            matched: AgentIdentity | None = None
            for identity, expected_token in self._agent_identities:
                if hmac.compare_digest(provided_token, expected_token):
                    matched = identity
            if matched is None:
                await self.reject(send)
                return
            token = current_agent_context.set(AgentContext(agent_id=matched.agent_id, role=matched.role))
            try:
                await self._app(scope, receive, send)
            finally:
                current_agent_context.reset(token)
            return
        if not self._expected_token or not hmac.compare_digest(provided_token, self._expected_token):
            await self.reject(send)
            return
        token = current_agent_context.set(AgentContext(agent_id="local", role="single"))
        try:
            await self._app(scope, receive, send)
        finally:
            current_agent_context.reset(token)

    async def reject(self, send: Send) -> None:
        await sendJsonResponse(
            send,
            401,
            {"error": "unauthorized"},
            extra_headers=[(b"www-authenticate", b"Bearer")],
        )


class ConcurrencyLimitMiddleware:
    def __init__(self, app: ASGIApp, limit: int) -> None:
        self._app = app
        self._limit = limit
        self._active = 0
        self._lock = asyncio.Lock()

    async def __call__(self, scope: Scope, receive: Receive, send: Send) -> None:
        if scope["type"] != "http":
            await self._app(scope, receive, send)
            return
        async with self._lock:
            if self._active >= self._limit:
                await sendJsonResponse(
                    send,
                    503,
                    {"error": "too_many_requests"},
                    extra_headers=[(b"retry-after", b"1")],
                )
                return
            self._active += 1
        try:
            await self._app(scope, receive, send)
        finally:
            async with self._lock:
                self._active -= 1


class RequestTimeoutMiddleware:
    def __init__(self, app: ASGIApp, timeout_seconds: float) -> None:
        self._app = app
        self._timeout_seconds = timeout_seconds

    async def __call__(self, scope: Scope, receive: Receive, send: Send) -> None:
        if scope["type"] != "http":
            await self._app(scope, receive, send)
            return
        response_started = False

        async def sendWithFlag(message: Message) -> None:
            nonlocal response_started
            if message["type"] == "http.response.start":
                response_started = True
            await send(message)

        try:
            await asyncio.wait_for(self._app(scope, receive, sendWithFlag), timeout=self._timeout_seconds)
        except TimeoutError:
            if not response_started:
                await sendJsonResponse(send, 504, {"error": "request_timeout"})


def sanitizeToolErrorMessage(message: str) -> str:
    lines = [line.strip() for line in message.splitlines() if line.strip()]
    if not lines:
        return "tool returned an error result"
    first_line = lines[0]
    if first_line.startswith("Error executing tool "):
        return first_line[:200]
    return "tool returned an error result"


def inspectToolResult(result: Any) -> tuple[bool, str | None]:
    if isinstance(result, dict):
        is_error = bool(result.get("isError", result.get("is_error", False)))
        content = result.get("content", [])
    else:
        is_error = bool(getattr(result, "is_error", False))
        content = getattr(result, "content", None) or []
    if not is_error:
        return False, None
    messages: list[str] = []
    for item in content:
        if isinstance(item, dict):
            text = item.get("text")
        else:
            text = getattr(item, "text", None)
        if isinstance(text, str) and text:
            messages.append(text)
    message = " | ".join(messages) or "tool returned an error result"
    return True, sanitizeToolErrorMessage(message)


def writeToolCallLog(request_time: str, tool_name: str, duration_ms: float, status: str, error: str | None) -> None:
    record: dict[str, Any] = {
        "request_time": request_time,
        "tool": tool_name,
        "duration_ms": duration_ms,
        "status": status,
    }
    if error:
        record["error"] = error
    logger.info(json.dumps(record, ensure_ascii=False))


async def toolCallLoggingMiddleware(ctx: ServerRequestContext[Any, Any], call_next: CallNext) -> HandlerResult:
    if ctx.method != "tools/call":
        return await call_next(ctx)

    request_time = datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")
    started_at = time.perf_counter()
    tool_name = "unknown"
    if isinstance(ctx.params, Mapping):
        raw_name = ctx.params.get("name")
        if isinstance(raw_name, str) and raw_name:
            tool_name = raw_name

    try:
        result = await call_next(ctx)
    except Exception as exc:
        duration_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        writeToolCallLog(request_time, tool_name, duration_ms, "error", type(exc).__name__)
        raise

    duration_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
    is_error, error_message = inspectToolResult(result)
    writeToolCallLog(request_time, tool_name, duration_ms, "error" if is_error else "success", error_message)
    return result


server = MCPServer(
    name=server_name,
    version=server_version,
    instructions="Minimal side-effect-free MCP test server for connectivity validation. Available tools: ping, add, get_server_info, echo.",
    middleware=[toolCallLoggingMiddleware],
)

read_only_annotations = ToolAnnotations(readOnlyHint=True, destructiveHint=False, openWorldHint=False)
read_only_idempotent_annotations = ToolAnnotations(
    readOnlyHint=True,
    destructiveHint=False,
    idempotentHint=True,
    openWorldHint=False,
)


@server.tool(
    name="ping",
    title="Ping",
    description="Return the provided message together with the server name and current UTC time.",
    annotations=read_only_annotations,
)
def pingTool(message: str) -> PingOutput:
    current_time = datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")
    return PingOutput(message=message, server=server_name, current_time=current_time)


@server.tool(
    name="add",
    title="Add",
    description="Return the sum of two floating-point numbers.",
    annotations=read_only_idempotent_annotations,
)
def addTool(a: float, b: float) -> AddOutput:
    return AddOutput(result=a + b)


@server.tool(
    name="get_server_info",
    title="Get Server Info",
    description="Return the operating system type, Python version, MCP SDK version, and server uptime in seconds.",
    annotations=read_only_annotations,
)
def getServerInfoTool() -> ServerInfoOutput:
    try:
        sdk_version = importlib.metadata.version("mcp")
    except importlib.metadata.PackageNotFoundError:
        sdk_version = "unknown"
    return ServerInfoOutput(
        os_type=platform.system(),
        python_version=platform.python_version(),
        mcp_sdk_version=sdk_version,
        uptime_seconds=round(time.monotonic() - process_start_monotonic, 3),
    )


@server.tool(
    name="echo",
    title="Echo",
    description="Return the provided structured JSON object unchanged.",
    annotations=read_only_idempotent_annotations,
)
def echoTool(payload: dict[str, Any]) -> dict[str, Any]:
    return payload


def maybeRegisterBlenderTools() -> None:
    if os.environ.get("MCP_ENABLE_BLENDER", "").strip() == "1":
        from blender_bridge import registerBlenderTools

        registerBlenderTools(server)


def maybeRegisterAiluTools() -> None:
    if os.environ.get("MCP_ENABLE_AILU", "").strip() == "1":
        from ailu_bridge import registerAiluTools

        registerAiluTools(server)


maybeRegisterBlenderTools()
maybeRegisterAiluTools()


def buildHttpApp(token: str | None, agent_identities: list[AgentIdentity] | None = None) -> ASGIApp:
    if agent_identities is None and isMultiAgentEnabled():
        agent_identities = loadAgentIdentities()
    if agent_identities is None and not token:
        raise RuntimeError("Either a single bearer token or multi-agent identities are required.")
    mcp_app = server.streamable_http_app(
        streamable_http_path=mcp_path,
        json_response=True,
        stateless_http=True,
        max_request_body_size=resolveMaxRequestBodySize(),
        transport_security=buildTransportSecurity(),
        host=host,
    )
    app: ASGIApp = RequestTimeoutMiddleware(mcp_app, timeout_seconds=request_timeout_seconds)
    app = ConcurrencyLimitMiddleware(app, limit=max_concurrent_requests)
    app = BearerAuthMiddleware(app, token=token, agent_identities=agent_identities)
    return app


def main() -> None:
    ensureNormalUser()
    configureLogging()
    if isMultiAgentEnabled():
        agent_identities = loadAgentIdentities()
        bearer_token = os.environ.get("MCP_BEARER_TOKEN", "").strip() or None
        app = buildHttpApp(bearer_token, agent_identities)
    else:
        bearer_token = readBearerToken()
        app = buildHttpApp(bearer_token)
    uvicorn_config = uvicorn.Config(app, host=host, port=port, log_level="info", access_log=True)
    uvicorn_server = uvicorn.Server(uvicorn_config)
    asyncio.run(uvicorn_server.serve())


if __name__ == "__main__":
    main()
