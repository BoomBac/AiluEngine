from __future__ import annotations

import argparse
import asyncio
import contextlib
import json
import os
import sys
import time
from collections.abc import AsyncIterator, Iterable
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any
from urllib.parse import urlsplit, urlunsplit

import httpx2
import jsonschema
import mcp.types as types
from jsonschema.exceptions import SchemaError, ValidationError
from mcp import ClientSession
from mcp.client.streamable_http import StreamableHTTPError, streamable_http_client
from mcp.shared.exceptions import MCPError
from mcp.types import Implementation

kExitSuccess = 0
kExitConfig = 2
kExitConnection = 3
kExitTool = 4

kDefaultTimeoutSeconds = 30.0
kDefaultCacheTtlSeconds = 300.0
kMaxBatchItems = 32
kMaxBatchConcurrency = 8
kMaxToolPages = 100

kLocalhostHosts = {"127.0.0.1", "localhost", "::1"}
kClientInfo = Implementation(name="mcpctl", version="0.1.0")
kProjectRoot = Path(__file__).resolve().parent
kDefaultCachePath = kProjectRoot / "runtime" / "mcpctl_cache.json"

_redactionSecrets: list[str] = []


def registerSecret(value: str) -> None:
    if value and value not in _redactionSecrets:
        _redactionSecrets.append(value)


def sanitizeText(text: Any) -> str:
    result = str(text)
    for secret in _redactionSecrets:
        result = result.replace(secret, "<redacted>")
    result = " ".join(result.split())
    return result[:500]


def sanitizeObject(value: Any) -> Any:
    if isinstance(value, str):
        return sanitizeText(value)
    if isinstance(value, dict):
        return {str(key): sanitizeObject(item) for key, item in value.items()}
    if isinstance(value, (list, tuple)):
        return [sanitizeObject(item) for item in value]
    return value


class CliError(Exception):
    def __init__(self, error_type: str, message: str, exit_code: int, details: dict[str, Any] | None = None) -> None:
        super().__init__(message)
        self.error_type = error_type
        self.exit_code = exit_code
        self.details = details or {}

    def toDict(self) -> dict[str, Any]:
        payload: dict[str, Any] = {"type": self.error_type, "message": sanitizeText(self)}
        if self.details:
            payload["details"] = sanitizeObject(self.details)
        return payload


@dataclass(frozen=True)
class ServerConfig:
    alias: str
    endpoint: str
    normalized_endpoint: str
    token_env: str
    timeout_seconds: float
    allow_localhost_http: bool
    cache_ttl_seconds: float


@dataclass(frozen=True)
class ConfigDocument:
    path: Path
    servers: dict[str, ServerConfig]


@dataclass
class HttpResponseTracker:
    _statuses: list[int] = field(default_factory=list)

    async def onResponse(self, response: httpx2.Response) -> None:
        self._statuses.append(int(response.status_code))
        if len(self._statuses) > 32:
            del self._statuses[:-32]

    def lastErrorStatus(self) -> int | None:
        for status in reversed(self._statuses):
            if status >= 300:
                return status
        return None


class ToolCache:
    def __init__(self, path: Path) -> None:
        self._path = path

    def load(self) -> dict[str, Any]:
        if not self._path.exists():
            return {"version": 1, "entries": {}}
        try:
            data = json.loads(self._path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            return {"version": 1, "entries": {}}
        if not isinstance(data, dict) or not isinstance(data.get("entries"), dict):
            return {"version": 1, "entries": {}}
        return data

    def save(self, data: dict[str, Any]) -> None:
        self._path.parent.mkdir(parents=True, exist_ok=True)
        temporary_path = self._path.with_suffix(self._path.suffix + ".tmp")
        temporary_path.write_text(json.dumps(data, ensure_ascii=True, indent=2) + "\n", encoding="utf-8")
        os.replace(temporary_path, self._path)

    def get(self, key: dict[str, Any], ttl_seconds: float) -> dict[str, Any] | None:
        if ttl_seconds <= 0:
            return None
        data = self.load()
        entry = data["entries"].get(json.dumps(key, sort_keys=True, separators=(",", ":")))
        if not isinstance(entry, dict) or not isinstance(entry.get("tools"), list):
            return None
        cached_at = entry.get("cached_at")
        if not isinstance(cached_at, (int, float)):
            return None
        age_seconds = time.time() - float(cached_at)
        if age_seconds < 0 or age_seconds > ttl_seconds:
            return None
        return {
            "tools": entry["tools"],
            "cached_at": float(cached_at),
            "age_seconds": round(age_seconds, 3),
            "ttl_seconds": ttl_seconds,
        }

    def put(self, key: dict[str, Any], tools: list[dict[str, Any]], ttl_seconds: float) -> None:
        data = self.load()
        data["entries"][json.dumps(key, sort_keys=True, separators=(",", ":"))] = {
            "key": key,
            "cached_at": time.time(),
            "ttl_seconds": ttl_seconds,
            "tools": tools,
        }
        self.save(data)

    def invalidateKey(self, key: dict[str, Any]) -> bool:
        data = self.load()
        key_text = json.dumps(key, sort_keys=True, separators=(",", ":"))
        if key_text not in data["entries"]:
            return False
        del data["entries"][key_text]
        self.save(data)
        return True


class NotificationState:
    def __init__(self, cache: ToolCache) -> None:
        self._cache = cache
        self._cache_key: dict[str, Any] | None = None
        self.invalidated = False

    def setCacheKey(self, cache_key: dict[str, Any]) -> None:
        self._cache_key = cache_key

    async def handle(self, message: Any) -> None:
        if isinstance(message, types.ToolListChangedNotification):
            self.invalidated = True
            if self._cache_key is not None:
                self._cache.invalidateKey(self._cache_key)


@dataclass
class SessionContext:
    session: ClientSession
    init_result: types.InitializeResult
    tracker: HttpResponseTracker
    notification_state: NotificationState
    cache_key: dict[str, Any]


class CliArgumentParser(argparse.ArgumentParser):
    def error(self, message: str) -> None:
        raise CliError("invalid_arguments", message, kExitConfig)


def emitJson(payload: dict[str, Any]) -> None:
    sys.stdout.write(json.dumps(payload, ensure_ascii=True, separators=(",", ":")) + "\n")
    sys.stdout.flush()


def collectExceptionLeaves(exc: BaseException, depth: int = 0) -> list[BaseException]:
    if depth > 8:
        return [exc]
    leaves: list[BaseException] = []
    if isinstance(exc, BaseExceptionGroup):
        for child in exc.exceptions:
            leaves.extend(collectExceptionLeaves(child, depth + 1))
        return leaves
    leaves.append(exc)
    cause = getattr(exc, "__cause__", None)
    if cause is not None and cause is not exc:
        leaves.extend(collectExceptionLeaves(cause, depth + 1))
    return leaves


def classifyException(exc: BaseException, tracker: HttpResponseTracker | None = None) -> CliError:
    if isinstance(exc, CliError):
        return exc
    leaves = collectExceptionLeaves(exc)
    for leaf in leaves:
        if isinstance(leaf, CliError):
            return leaf
    for leaf in leaves:
        if isinstance(leaf, MCPError):
            message = sanitizeText(leaf.message)
            status_code = tracker.lastErrorStatus() if tracker is not None else None
            if status_code is not None and 300 <= status_code < 400:
                return CliError("http_error", f"HTTP {status_code}: redirect not followed", kExitConnection, {"status_code": status_code})
            if status_code is not None and status_code >= 400 and leaf.message == "Server returned an error response":
                return CliError("http_error", f"HTTP {status_code}", kExitConnection, {"status_code": status_code})
            details: dict[str, Any] = {"code": leaf.code}
            if leaf.data is not None:
                details["data"] = leaf.data
            return CliError("protocol_error", f"MCP protocol error {leaf.code}: {message}", kExitConnection, details)
    for leaf in leaves:
        if isinstance(leaf, httpx2.HTTPStatusError):
            status_code = int(leaf.response.status_code)
            return CliError("http_error", f"HTTP {status_code}", kExitConnection, {"status_code": status_code})
    for leaf in leaves:
        if isinstance(leaf, (httpx2.TimeoutException, TimeoutError, asyncio.TimeoutError)):
            return CliError("timeout", "Request timed out", kExitConnection)
    for leaf in leaves:
        if isinstance(leaf, httpx2.TransportError):
            return CliError("connection_error", sanitizeText(f"{type(leaf).__name__}: {leaf}"), kExitConnection)
    for leaf in leaves:
        if isinstance(leaf, StreamableHTTPError):
            return CliError("connection_error", sanitizeText(f"{type(leaf).__name__}: {leaf}"), kExitConnection)
    first = leaves[0] if leaves else exc
    return CliError("protocol_error", sanitizeText(f"{type(first).__name__}: {first}"), kExitConnection)


@contextlib.asynccontextmanager
async def openSession(server: ServerConfig, token: str, cache: ToolCache) -> AsyncIterator[SessionContext]:
    tracker = HttpResponseTracker()
    notification_state = NotificationState(cache)
    timeout = httpx2.Timeout(timeout=server.timeout_seconds)
    headers = {"Authorization": f"Bearer {token}"}
    try:
        async with httpx2.AsyncClient(
            headers=headers,
            timeout=timeout,
            follow_redirects=False,
            event_hooks={"response": [tracker.onResponse]},
        ) as client:
            async with streamable_http_client(server.endpoint, http_client=client) as (read_stream, write_stream):
                async with ClientSession(
                    read_stream,
                    write_stream,
                    client_info=kClientInfo,
                    message_handler=notification_state.handle,
                ) as session:
                    init_result = await session.initialize()
                    cache_key = buildCacheKey(server, init_result)
                    notification_state.setCacheKey(cache_key)
                    yield SessionContext(
                        session=session,
                        init_result=init_result,
                        tracker=tracker,
                        notification_state=notification_state,
                        cache_key=cache_key,
                    )
    except CliError:
        raise
    except Exception as exc:
        raise classifyException(exc, tracker) from None


def resolveConfigPath(explicit_path: str | None) -> Path:
    if explicit_path:
        return Path(explicit_path)
    environment_path = os.environ.get("MCPCTL_CONFIG", "").strip()
    if environment_path:
        return Path(environment_path)
    current_servers = Path.cwd() / "servers.json"
    if current_servers.exists():
        return current_servers
    project_servers = kProjectRoot / "servers.json"
    if project_servers.exists():
        return project_servers
    return kProjectRoot / "servers.example.json"


def normalizeEndpoint(raw_endpoint: str, alias: str, allow_localhost_http: bool) -> str:
    if not isinstance(raw_endpoint, str) or not raw_endpoint.strip():
        raise CliError("config_invalid", f"Server {alias!r} has an empty endpoint", kExitConfig)
    parts = urlsplit(raw_endpoint.strip())
    scheme = parts.scheme.lower()
    if scheme not in {"http", "https"}:
        raise CliError("config_invalid", f"Server {alias!r} endpoint must use http or https", kExitConfig)
    if not parts.hostname:
        raise CliError("config_invalid", f"Server {alias!r} endpoint is missing a host", kExitConfig)
    if parts.username or parts.password:
        raise CliError("config_invalid", f"Server {alias!r} endpoint must not contain embedded credentials", kExitConfig)
    if parts.fragment:
        raise CliError("config_invalid", f"Server {alias!r} endpoint must not contain a fragment", kExitConfig)
    try:
        port = parts.port
    except ValueError as exc:
        raise CliError("config_invalid", f"Server {alias!r} endpoint has an invalid port", kExitConfig) from exc
    host = parts.hostname.lower()
    if scheme == "http":
        if host not in kLocalhostHosts:
            raise CliError(
                "insecure_endpoint",
                f"Server {alias!r} uses HTTP for non-local host {host!r}; HTTPS is required",
                kExitConfig,
            )
        if not allow_localhost_http:
            raise CliError(
                "insecure_endpoint",
                f"Server {alias!r} uses HTTP localhost; set allow_localhost_http=true explicitly",
                kExitConfig,
            )
    host_for_netloc = f"[{host}]" if ":" in host else host
    default_port = 443 if scheme == "https" else 80
    netloc = host_for_netloc if port in (None, default_port) else f"{host_for_netloc}:{port}"
    path = parts.path or "/"
    return urlunsplit((scheme, netloc, path, parts.query, ""))


def loadConfig(explicit_path: str | None) -> ConfigDocument:
    config_path = resolveConfigPath(explicit_path)
    try:
        raw_text = config_path.read_text(encoding="utf-8")
    except FileNotFoundError as exc:
        raise CliError("config_missing", f"Config file not found: {config_path}", kExitConfig) from exc
    except OSError as exc:
        raise CliError("config_invalid", f"Cannot read config file: {type(exc).__name__}", kExitConfig) from exc
    try:
        raw_data = json.loads(raw_text)
    except json.JSONDecodeError as exc:
        raise CliError("config_invalid_json", f"Invalid JSON in config: line {exc.lineno} column {exc.colno}", kExitConfig) from exc
    if not isinstance(raw_data, dict) or not isinstance(raw_data.get("servers"), dict):
        raise CliError("config_invalid", "Config must be an object with a 'servers' object", kExitConfig)
    servers: dict[str, ServerConfig] = {}
    forbidden_keys = {"token", "bearer_token", "token_value", "authorization", "password"}
    for alias, raw_server in raw_data["servers"].items():
        if not isinstance(alias, str) or not alias.strip():
            raise CliError("config_invalid", "Server alias must be a non-empty string", kExitConfig)
        if not isinstance(raw_server, dict):
            raise CliError("config_invalid", f"Server {alias!r} config must be an object", kExitConfig)
        for forbidden in forbidden_keys:
            if forbidden in raw_server:
                raise CliError(
                    "credential_in_config",
                    f"Server {alias!r} config contains forbidden field {forbidden!r}; use token_env instead",
                    kExitConfig,
                )
        endpoint = raw_server.get("endpoint")
        token_env = raw_server.get("token_env")
        if not isinstance(endpoint, str) or not endpoint.strip():
            raise CliError("config_invalid", f"Server {alias!r} is missing endpoint", kExitConfig)
        if not isinstance(token_env, str) or not token_env.strip():
            raise CliError("config_invalid", f"Server {alias!r} is missing token_env", kExitConfig)
        allow_localhost_http = raw_server.get("allow_localhost_http", False)
        if not isinstance(allow_localhost_http, bool):
            raise CliError("config_invalid", f"Server {alias!r} allow_localhost_http must be boolean", kExitConfig)
        timeout_seconds = raw_server.get("timeout_seconds", kDefaultTimeoutSeconds)
        if isinstance(timeout_seconds, bool) or not isinstance(timeout_seconds, (int, float)) or float(timeout_seconds) <= 0:
            raise CliError("config_invalid", f"Server {alias!r} timeout_seconds must be a positive number", kExitConfig)
        cache_ttl_seconds = raw_server.get("cache_ttl_seconds", kDefaultCacheTtlSeconds)
        if isinstance(cache_ttl_seconds, bool) or not isinstance(cache_ttl_seconds, (int, float)) or float(cache_ttl_seconds) < 0:
            raise CliError("config_invalid", f"Server {alias!r} cache_ttl_seconds must be a non-negative number", kExitConfig)
        normalized_endpoint = normalizeEndpoint(endpoint, alias, allow_localhost_http)
        servers[alias] = ServerConfig(
            alias=alias,
            endpoint=endpoint.strip(),
            normalized_endpoint=normalized_endpoint,
            token_env=token_env.strip(),
            timeout_seconds=float(timeout_seconds),
            allow_localhost_http=allow_localhost_http,
            cache_ttl_seconds=float(cache_ttl_seconds),
        )
    return ConfigDocument(path=config_path, servers=servers)


def getServer(config: ConfigDocument, alias: str) -> ServerConfig:
    server = config.servers.get(alias)
    if server is None:
        raise CliError("unknown_server", f"Unknown server alias: {alias}", kExitConfig, {"available_servers": sorted(config.servers)})
    return server


def resolveToken(server: ServerConfig) -> str:
    token = os.environ.get(server.token_env, "").strip()
    if not token:
        raise CliError("missing_token", f"Environment variable {server.token_env} is not set", kExitConfig, {"token_env": server.token_env})
    registerSecret(token)
    return token


def getCache(cache_file: str | None) -> ToolCache:
    if cache_file:
        return ToolCache(Path(cache_file))
    environment_path = os.environ.get("MCPCTL_CACHE_FILE", "").strip()
    if environment_path:
        return ToolCache(Path(environment_path))
    return ToolCache(kDefaultCachePath)


def buildCacheKey(server: ServerConfig, init_result: types.InitializeResult) -> dict[str, Any]:
    return {
        "endpoint": server.normalized_endpoint,
        "server_name": init_result.server_info.name,
        "server_version": init_result.server_info.version,
        "protocol_version": init_result.protocol_version,
    }


def serializeInitInfo(init_result: types.InitializeResult) -> dict[str, Any]:
    return {
        "name": init_result.server_info.name,
        "version": init_result.server_info.version,
    }


def serializeTool(tool: types.Tool) -> dict[str, Any]:
    return tool.model_dump(by_alias=True, mode="json", exclude_none=True)


def serializeCallResult(result: types.CallToolResult) -> dict[str, Any]:
    content = [item.model_dump(by_alias=True, mode="json", exclude_none=True) for item in result.content]
    return {
        "content": content,
        "structuredContent": result.structured_content,
        "isError": bool(result.is_error),
    }


async def fetchAllTools(session: ClientSession) -> tuple[list[dict[str, Any]], int]:
    tools: list[dict[str, Any]] = []
    seen_cursors: set[str] = set()
    cursor: str | None = None
    pages = 0
    while True:
        pages += 1
        if pages > kMaxToolPages:
            raise CliError("protocol_error", "tools/list pagination exceeded page limit", kExitConnection)
        params = types.PaginatedRequestParams(cursor=cursor) if cursor is not None else None
        result = await session.list_tools(params=params)
        tools.extend(serializeTool(tool) for tool in result.tools)
        next_cursor = result.next_cursor
        if not next_cursor:
            break
        if next_cursor in seen_cursors:
            raise CliError("protocol_error", "tools/list pagination returned a repeated cursor", kExitConnection)
        seen_cursors.add(next_cursor)
        cursor = next_cursor
    return tools, pages


async def resolveTools(
    ctx: SessionContext,
    server: ServerConfig,
    cache: ToolCache,
    refresh: bool,
) -> tuple[list[dict[str, Any]], dict[str, Any]]:
    if not refresh and not ctx.notification_state.invalidated:
        cached = cache.get(ctx.cache_key, server.cache_ttl_seconds)
        if cached is not None:
            meta = {
                "source": "cache",
                "list_calls": 0,
                "pages": 0,
                "cache_key": ctx.cache_key,
                "cached_at": cached["cached_at"],
                "age_seconds": cached["age_seconds"],
                "ttl_seconds": cached["ttl_seconds"],
            }
            return cached["tools"], meta
    tools, pages = await fetchAllTools(ctx.session)
    cache.put(ctx.cache_key, tools, server.cache_ttl_seconds)
    meta = {
        "source": "live",
        "list_calls": pages,
        "pages": pages,
        "cache_key": ctx.cache_key,
        "cached_at": time.time(),
        "age_seconds": 0.0,
        "ttl_seconds": server.cache_ttl_seconds,
    }
    return tools, meta


def findToolOrRaise(tools: list[dict[str, Any]], tool_name: str) -> dict[str, Any]:
    for tool in tools:
        if tool.get("name") == tool_name:
            return tool
    raise CliError("unknown_tool", f"Unknown tool: {tool_name}", kExitTool, {"tool": tool_name, "available_tools": sorted(str(tool.get("name")) for tool in tools)})


def validateToolArguments(tool: dict[str, Any], arguments: Any) -> None:
    if not isinstance(arguments, dict):
        raise CliError("invalid_arguments", "Tool arguments must be a JSON object", kExitConfig)
    schema = tool.get("inputSchema") or {"type": "object"}
    try:
        validator_class = jsonschema.validators.validator_for(schema)
        validator_class.check_schema(schema)
        validator = validator_class(schema)
        errors = sorted(validator.iter_errors(arguments), key=lambda error: [str(part) for part in error.absolute_path])
    except SchemaError:
        raise CliError("protocol_error", f"Tool {tool.get('name')!r} has an invalid inputSchema", kExitConnection) from None
    if errors:
        violations: list[dict[str, Any]] = []
        for error in errors[:8]:
            path = ".".join(str(part) for part in error.absolute_path) or "$"
            violations.append({"path": path, "validator": str(error.validator)})
        raise CliError(
            "tool_validation_error",
            f"Arguments do not match inputSchema for tool {tool.get('name')!r}",
            kExitTool,
            {"tool": tool.get("name"), "violations": violations},
        )


async def executeToolCall(ctx: SessionContext, tool_name: str, arguments: dict[str, Any]) -> tuple[dict[str, Any], float]:
    started_at = time.perf_counter()
    try:
        result = await ctx.session.call_tool(tool_name, arguments)
    except CliError:
        raise
    except Exception as exc:
        raise classifyException(exc, ctx.tracker) from None
    elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
    return serializeCallResult(result), elapsed_ms


def commandServers(config: ConfigDocument) -> tuple[dict[str, Any], int]:
    servers: list[dict[str, Any]] = []
    for alias in sorted(config.servers):
        server = config.servers[alias]
        servers.append(
            {
                "alias": server.alias,
                "endpoint": server.endpoint,
                "token_env": server.token_env,
                "token_configured": bool(os.environ.get(server.token_env, "").strip()),
                "timeout_seconds": server.timeout_seconds,
                "allow_localhost_http": server.allow_localhost_http,
                "cache_ttl_seconds": server.cache_ttl_seconds,
            }
        )
    return {"ok": True, "config": str(config.path), "servers": servers}, kExitSuccess


async def commandHealth(server: ServerConfig, token: str, cache: ToolCache) -> tuple[dict[str, Any], int]:
    started_at = time.perf_counter()
    async with openSession(server, token, cache) as ctx:
        tools, pages = await fetchAllTools(ctx.session)
        elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        return {
            "ok": True,
            "server": server.alias,
            "endpoint": server.endpoint,
            "protocol_version": ctx.init_result.protocol_version,
            "server_info": serializeInitInfo(ctx.init_result),
            "tool_count": len(tools),
            "tool_names": sorted(str(tool.get("name")) for tool in tools),
            "handshake_count": 1,
            "list_calls": pages,
            "elapsed_ms": elapsed_ms,
        }, kExitSuccess


async def commandTools(server: ServerConfig, token: str, cache: ToolCache, refresh: bool) -> tuple[dict[str, Any], int]:
    started_at = time.perf_counter()
    async with openSession(server, token, cache) as ctx:
        tools, meta = await resolveTools(ctx, server, cache, refresh)
        elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        return {
            "ok": True,
            "server": server.alias,
            "protocol_version": ctx.init_result.protocol_version,
            "server_info": serializeInitInfo(ctx.init_result),
            "handshake_count": 1,
            "elapsed_ms": elapsed_ms,
            "tools": tools,
            **meta,
        }, kExitSuccess


async def commandSchema(server: ServerConfig, token: str, cache: ToolCache, tool_name: str, refresh: bool) -> tuple[dict[str, Any], int]:
    started_at = time.perf_counter()
    async with openSession(server, token, cache) as ctx:
        tools, meta = await resolveTools(ctx, server, cache, refresh)
        tool = findToolOrRaise(tools, tool_name)
        elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        return {
            "ok": True,
            "server": server.alias,
            "protocol_version": ctx.init_result.protocol_version,
            "tool_name": tool_name,
            "inputSchema": tool.get("inputSchema"),
            "outputSchema": tool.get("outputSchema"),
            "tool": tool,
            "handshake_count": 1,
            "elapsed_ms": elapsed_ms,
            **meta,
        }, kExitSuccess


async def commandCall(
    server: ServerConfig,
    token: str,
    cache: ToolCache,
    tool_name: str,
    arguments: dict[str, Any],
    refresh: bool,
) -> tuple[dict[str, Any], int]:
    started_at = time.perf_counter()
    async with openSession(server, token, cache) as ctx:
        tools, meta = await resolveTools(ctx, server, cache, refresh)
        tool = findToolOrRaise(tools, tool_name)
        validateToolArguments(tool, arguments)
        result, call_ms = await executeToolCall(ctx, tool_name, arguments)
        elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        payload: dict[str, Any] = {
            "ok": not result["isError"],
            "server": server.alias,
            "tool": tool_name,
            "handshake_count": 1,
            "elapsed_ms": elapsed_ms,
            "call_ms": call_ms,
            "tool_source": meta["source"],
            "list_calls": meta["list_calls"],
            "result": result,
        }
        if result["isError"]:
            payload["error"] = {"type": "tool_error", "message": f"Tool {tool_name!r} returned isError=true"}
            return payload, kExitTool
        return payload, kExitSuccess


def parseBatchOperations(operations_path: str) -> list[dict[str, Any]]:
    path = Path(operations_path)
    try:
        raw_text = path.read_text(encoding="utf-8")
    except FileNotFoundError as exc:
        raise CliError("batch_file_missing", f"Batch file not found: {path}", kExitConfig) from exc
    except OSError as exc:
        raise CliError("config_invalid", f"Cannot read batch file: {type(exc).__name__}", kExitConfig) from exc
    try:
        raw_data = json.loads(raw_text)
    except json.JSONDecodeError as exc:
        raise CliError("config_invalid_json", f"Invalid JSON in batch file: line {exc.lineno} column {exc.colno}", kExitConfig) from exc
    if not isinstance(raw_data, list):
        raise CliError("config_invalid", "Batch file must contain a JSON array", kExitConfig)
    if len(raw_data) == 0:
        raise CliError("config_invalid", "Batch file must contain at least one operation", kExitConfig)
    if len(raw_data) > kMaxBatchItems:
        raise CliError("config_invalid", f"Batch file contains {len(raw_data)} operations; maximum is {kMaxBatchItems}", kExitConfig)
    operations: list[dict[str, Any]] = []
    for index, item in enumerate(raw_data):
        if not isinstance(item, dict):
            raise CliError("config_invalid", f"Batch item {index} must be an object", kExitConfig)
        tool_name = item.get("tool")
        if not isinstance(tool_name, str) or not tool_name.strip():
            raise CliError("config_invalid", f"Batch item {index} is missing a valid tool name", kExitConfig)
        arguments = item.get("arguments", {})
        if not isinstance(arguments, dict):
            raise CliError("config_invalid", f"Batch item {index} arguments must be a JSON object", kExitConfig)
        operations.append({"tool": tool_name, "arguments": arguments})
    return operations


async def runBatchItem(
    ctx: SessionContext,
    operation: dict[str, Any],
    tools_by_name: dict[str, dict[str, Any]],
) -> tuple[dict[str, Any], int]:
    tool_name = operation["tool"]
    arguments = operation["arguments"]
    started_at = time.perf_counter()
    try:
        tool = tools_by_name.get(tool_name)
        if tool is None:
            available_tools = sorted(tools_by_name)
            raise CliError("unknown_tool", f"Unknown tool: {tool_name}", kExitTool, {"tool": tool_name, "available_tools": available_tools})
        validateToolArguments(tool, arguments)
        result, call_ms = await executeToolCall(ctx, tool_name, arguments)
        elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        if result["isError"]:
            return {
                "tool": tool_name,
                "ok": False,
                "elapsed_ms": elapsed_ms,
                "call_ms": call_ms,
                "result": result,
                "error": {"type": "tool_error", "message": f"Tool {tool_name!r} returned isError=true"},
            }, kExitTool
        return {"tool": tool_name, "ok": True, "elapsed_ms": elapsed_ms, "call_ms": call_ms, "result": result}, kExitSuccess
    except CliError as exc:
        elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        record: dict[str, Any] = {
            "tool": tool_name,
            "ok": False,
            "elapsed_ms": elapsed_ms,
            "error": exc.toDict(),
        }
        return record, exc.exit_code
    except Exception as exc:
        error = classifyException(exc, ctx.tracker)
        elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        return {"tool": tool_name, "ok": False, "elapsed_ms": elapsed_ms, "error": error.toDict()}, error.exit_code


async def commandBatch(
    server: ServerConfig,
    token: str,
    cache: ToolCache,
    operations: list[dict[str, Any]],
    refresh: bool,
    concurrency: int,
) -> tuple[dict[str, Any], int]:
    if concurrency < 1 or concurrency > kMaxBatchConcurrency:
        raise CliError("invalid_arguments", f"Batch concurrency must be between 1 and {kMaxBatchConcurrency}", kExitConfig)
    started_at = time.perf_counter()
    async with openSession(server, token, cache) as ctx:
        tools, meta = await resolveTools(ctx, server, cache, refresh)
        tools_by_name = {str(tool.get("name")): tool for tool in tools}
        if concurrency > 1:
            for operation in operations:
                tool_name = operation["tool"]
                tool = tools_by_name.get(tool_name)
                if tool is None:
                    raise CliError("unknown_tool", f"Unknown tool: {tool_name}", kExitTool, {"tool": tool_name, "available_tools": sorted(tools_by_name)})
                annotations = tool.get("annotations") or {}
                if annotations.get("readOnlyHint") is not True:
                    raise CliError(
                        "concurrency_not_allowed",
                        f"Tool {tool_name!r} is not marked readOnlyHint=true; concurrent batch is disabled for it",
                        kExitTool,
                        {"tool": tool_name},
                    )
        if concurrency == 1:
            results: list[dict[str, Any]] = []
            stopped_on_error = False
            first_error: dict[str, Any] | None = None
            exit_code = kExitSuccess
            executed = 0
            for index, operation in enumerate(operations):
                if stopped_on_error:
                    results.append({"index": index, "tool": operation["tool"], "ok": False, "skipped": True})
                    continue
                record, item_exit_code = await runBatchItem(ctx, operation, tools_by_name)
                record = {"index": index, **record}
                results.append(record)
                executed += 1
                if item_exit_code != kExitSuccess:
                    stopped_on_error = True
                    exit_code = item_exit_code
                    first_error = record.get("error")
            elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
            payload: dict[str, Any] = {
                "ok": exit_code == kExitSuccess,
                "server": server.alias,
                "total": len(operations),
                "executed": executed,
                "stopped_on_error": stopped_on_error,
                "concurrency": 1,
                "handshake_count": 1,
                "tools_list_source": meta["source"],
                "list_calls": meta["list_calls"],
                "elapsed_ms": elapsed_ms,
                "results": results,
            }
            if first_error is not None:
                payload["error"] = first_error
            return payload, exit_code
        worker_results = await asyncio.gather(*(runBatchItem(ctx, operation, tools_by_name) for operation in operations))
        results = []
        exit_code = kExitSuccess
        first_error = None
        for index, (record, item_exit_code) in enumerate(worker_results):
            results.append({"index": index, **record})
            if item_exit_code != kExitSuccess:
                if exit_code == kExitSuccess:
                    exit_code = item_exit_code
                    first_error = record.get("error")
        elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
        payload = {
            "ok": exit_code == kExitSuccess,
            "server": server.alias,
            "total": len(operations),
            "executed": len(operations),
            "stopped_on_error": False,
            "concurrency": concurrency,
            "handshake_count": 1,
            "tools_list_source": meta["source"],
            "list_calls": meta["list_calls"],
            "elapsed_ms": elapsed_ms,
            "results": results,
        }
        if first_error is not None:
            payload["error"] = first_error
        return payload, exit_code


def parseArgs(argv: list[str] | None) -> argparse.Namespace:
    parser = CliArgumentParser(prog="mcpctl", description="Generic local MCP CLI for Streamable HTTP servers.")
    parser.add_argument("--config", default=None, help="Path to servers JSON config (default: servers.json, project servers.json, or servers.example.json)")
    parser.add_argument("--cache-file", default=None, help="Path to tool schema cache file")
    subparsers = parser.add_subparsers(dest="command", required=True)

    subparsers.add_parser("servers", help="List configured servers without secrets")

    health_parser = subparsers.add_parser("health", help="Initialize a server and perform a real tools/list")
    health_parser.add_argument("server")

    tools_parser = subparsers.add_parser("tools", help="List tools with input/output schemas")
    tools_parser.add_argument("server")
    tools_parser.add_argument("--refresh", action="store_true", help="Bypass cache and refresh tools/list")

    schema_parser = subparsers.add_parser("schema", help="Show one tool input/output schema")
    schema_parser.add_argument("server")
    schema_parser.add_argument("tool")
    schema_parser.add_argument("--refresh", action="store_true", help="Bypass cache and refresh tools/list")

    call_parser = subparsers.add_parser("call", help="Call one tool with a JSON object")
    call_parser.add_argument("server")
    call_parser.add_argument("tool")
    call_parser.add_argument("--args", dest="arguments_json", default="{}", help="JSON object arguments")
    call_parser.add_argument("--args-file", default=None, help="Read JSON object arguments from a file")
    call_parser.add_argument("--refresh", action="store_true", help="Bypass cache and refresh tools/list")

    batch_parser = subparsers.add_parser("batch", help="Execute an ordered JSON array of tool calls")
    batch_parser.add_argument("server")
    batch_parser.add_argument("operations_file")
    batch_parser.add_argument("--refresh", action="store_true", help="Bypass cache and refresh tools/list")
    batch_parser.add_argument("--concurrency", type=int, default=1, help="Serial by default; >1 requires readOnlyHint tools and shares one session")
    return parser.parse_args(argv)


async def runCommand(args: argparse.Namespace) -> tuple[dict[str, Any], int]:
    config = loadConfig(args.config)
    cache = getCache(args.cache_file)
    if args.command == "servers":
        return commandServers(config)
    server = getServer(config, args.server)
    token = resolveToken(server)
    if args.command == "health":
        return await commandHealth(server, token, cache)
    if args.command == "tools":
        return await commandTools(server, token, cache, bool(args.refresh))
    if args.command == "schema":
        return await commandSchema(server, token, cache, args.tool, bool(args.refresh))
    if args.command == "call":
        if args.args_file:
            try:
                arguments_text = Path(args.args_file).read_text(encoding="utf-8")
            except OSError as exc:
                raise CliError("config_invalid", f"Cannot read args file: {type(exc).__name__}", kExitConfig) from exc
        else:
            arguments_text = args.arguments_json
        try:
            arguments = json.loads(arguments_text)
        except json.JSONDecodeError as exc:
            raise CliError("invalid_arguments", f"Invalid JSON in tool arguments: {exc.msg}", kExitConfig) from exc
        if not isinstance(arguments, dict):
            raise CliError("invalid_arguments", "Tool arguments must decode to a JSON object", kExitConfig)
        return await commandCall(server, token, cache, args.tool, arguments, bool(args.refresh))
    if args.command == "batch":
        operations = parseBatchOperations(args.operations_file)
        return await commandBatch(server, token, cache, operations, bool(args.refresh), int(args.concurrency))
    raise CliError("invalid_arguments", f"Unknown command: {args.command}", kExitConfig)


def main(argv: list[str] | None = None) -> int:
    payload: dict[str, Any]
    exit_code = kExitConnection
    try:
        args = parseArgs(argv)
        payload, exit_code = asyncio.run(runCommand(args))
    except CliError as exc:
        error = exc.toDict()
        payload = {"ok": False, "error": error}
        exit_code = exc.exit_code
    except Exception as exc:
        error = classifyException(exc).toDict()
        payload = {"ok": False, "error": error}
        error_type = error.get("type")
        exit_code = kExitTool if error_type in {"tool_error", "unknown_tool", "tool_validation_error", "concurrency_not_allowed"} else kExitConnection
    emitJson(payload)
    if exit_code != kExitSuccess:
        error = payload.get("error") if isinstance(payload.get("error"), dict) else {}
        message = sanitizeText(error.get("message", "command failed"))
        sys.stderr.write(f"{error.get('type', 'error')}: {message}\n")
        sys.stderr.flush()
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
