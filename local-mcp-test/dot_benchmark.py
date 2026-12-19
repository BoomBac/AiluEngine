from __future__ import annotations

import argparse
import asyncio
import contextlib
import importlib.metadata
import json
import math
import os
import platform
import statistics
import sys
import time
from datetime import datetime, timezone
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation

client_info = Implementation(name="dot-m2-benchmark", version="0.1.0")
ping_message = "benchmark-ping"


def elapsedMs(started_at: float) -> float:
    return round((time.perf_counter() - started_at) * 1000.0, 3)


def sanitizeError(exc: Exception, token: str) -> str:
    return " ".join(f"{type(exc).__name__}: {exc}".replace(token, "<redacted>").split())[:200]


def summarize(values: list[float]) -> dict[str, Any]:
    if not values:
        return {"count": 0, "mean_ms": None, "median_ms": None, "p95_ms": None, "min_ms": None, "max_ms": None}
    ordered = sorted(values)
    rank = max(1, min(len(ordered), math.ceil(0.95 * len(ordered))))
    return {
        "count": len(ordered),
        "mean_ms": round(statistics.fmean(ordered), 3),
        "median_ms": round(statistics.median(ordered), 3),
        "p95_ms": round(ordered[rank - 1], 3),
        "min_ms": round(ordered[0], 3),
        "max_ms": round(ordered[-1], 3),
    }


def loadToken() -> str:
    token = os.environ.get("MCP_BEARER_TOKEN", "").strip()
    if len(token.encode("utf-8")) < 32:
        raise RuntimeError("Set MCP_BEARER_TOKEN in the runtime environment to a token of at least 32 bytes.")
    return token


def newHeaders(token: str) -> dict[str, str]:
    return {"Authorization": f"Bearer {token}"}


def timeoutConfig(timeout: float | None) -> httpx2.Timeout:
    if timeout is None:
        return httpx2.Timeout(30.0, read=180.0)
    return httpx2.Timeout(timeout, read=max(timeout, 60.0))


async def pingCall(session: ClientSession) -> None:
    result = await session.call_tool("ping", {"message": ping_message})
    if result.is_error:
        raise AssertionError("ping returned is_error")
    payload = result.structured_content
    if not isinstance(payload, dict) or payload.get("message") != ping_message or payload.get("server") != "Local MCP Test":
        raise AssertionError("ping response mismatch")


async def sessionCycleWithClient(url: str, token: str, client: httpx2.AsyncClient, total_started: float) -> dict[str, Any]:
    record: dict[str, Any] = {"status": "success"}
    try:
        init_started = time.perf_counter()
        async with streamable_http_client(url, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=client_info) as session:
                await session.initialize()
                record["init_ms"] = elapsedMs(init_started)
                discovery_started = time.perf_counter()
                tools_result = await session.list_tools()
                record["discovery_ms"] = elapsedMs(discovery_started)
                if not any(tool.name == "ping" for tool in tools_result.tools):
                    raise AssertionError("ping missing from tools/list")
                call_started = time.perf_counter()
                await pingCall(session)
                record["call_ms"] = elapsedMs(call_started)
        record["total_ms"] = elapsedMs(total_started)
    except Exception as exc:
        record["status"] = "failure"
        record["error"] = sanitizeError(exc, token)
        record["total_ms"] = elapsedMs(total_started)
    return record


async def sessionCycle(url: str, token: str, timeout: httpx2.Timeout, client: httpx2.AsyncClient | None) -> dict[str, Any]:
    total_started = time.perf_counter()
    if client is None:
        try:
            async with httpx2.AsyncClient(headers=newHeaders(token), timeout=timeout) as own_client:
                return await sessionCycleWithClient(url, token, own_client, total_started)
        except Exception as exc:
            return {"status": "failure", "error": sanitizeError(exc, token), "total_ms": elapsedMs(total_started)}
    return await sessionCycleWithClient(url, token, client, total_started)


async def runCold(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int) -> dict[str, Any]:
    warmup_failures = 0
    for _ in range(warmup):
        if (await sessionCycle(url, token, timeout, None))["status"] != "success":
            warmup_failures += 1
    records = [await sessionCycle(url, token, timeout, None) for _ in range(samples)]
    return summarizeCycles(records, warmup, warmup_failures)


async def runReusedHttp(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int) -> dict[str, Any]:
    warmup_failures = 0
    async with httpx2.AsyncClient(headers=newHeaders(token), timeout=timeout) as client:
        for _ in range(warmup):
            if (await sessionCycle(url, token, timeout, client))["status"] != "success":
                warmup_failures += 1
        records = [await sessionCycle(url, token, timeout, client) for _ in range(samples)]
    return summarizeCycles(records, warmup, warmup_failures)


def summarizeCycles(records: list[dict[str, Any]], warmup: int, warmup_failures: int) -> dict[str, Any]:
    total_values = [float(record["total_ms"]) for record in records]
    failures = [record.get("error", "failure") for record in records if record["status"] != "success"]
    return {
        "total": len(records),
        "success_count": len(records) - len(failures),
        "failure_count": len(failures),
        "success_rate_percent": round((len(records) - len(failures)) / len(records) * 100.0, 2),
        "total_ms": total_values,
        "total_summary": summarize(total_values),
        "init_summary": summarize([float(r["init_ms"]) for r in records if isinstance(r.get("init_ms"), (int, float))]),
        "discovery_summary": summarize([float(r["discovery_ms"]) for r in records if isinstance(r.get("discovery_ms"), (int, float))]),
        "call_summary": summarize([float(r["call_ms"]) for r in records if isinstance(r.get("call_ms"), (int, float))]),
        "warmup_calls": warmup,
        "warmup_failures": warmup_failures,
        "errors": failures,
        "p95_method": "nearest-rank: sorted[ceil(0.95*n)-1]",
    }


async def runReusedSession(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int) -> dict[str, Any]:
    async with httpx2.AsyncClient(headers=newHeaders(token), timeout=timeout) as client:
        async with streamable_http_client(url, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=client_info) as session:
                init_started = time.perf_counter()
                init_result = await session.initialize()
                initialize_ms = elapsedMs(init_started)
                discovery_started = time.perf_counter()
                tools_result = await session.list_tools()
                discovery_ms = elapsedMs(discovery_started)
                warmup_failures = 0
                for _ in range(warmup):
                    try:
                        await pingCall(session)
                    except Exception:
                        warmup_failures += 1
                latencies: list[float] = []
                failures: list[str] = []
                for _ in range(samples):
                    started = time.perf_counter()
                    try:
                        await pingCall(session)
                    except Exception as exc:
                        failures.append(sanitizeError(exc, token))
                    latencies.append(elapsedMs(started))
    return {
        "total": samples,
        "success_count": samples - len(failures),
        "failure_count": len(failures),
        "success_rate_percent": round((samples - len(failures)) / samples * 100.0, 2),
        "latencies_ms": latencies,
        "latency_summary": summarize(latencies),
        "initialize_ms": initialize_ms,
        "discovery_ms": discovery_ms,
        "tools": sorted(tool.name for tool in tools_result.tools),
        "protocol_version": init_result.protocol_version,
        "warmup_calls": warmup,
        "warmup_failures": warmup_failures,
        "errors": failures,
        "p95_method": "nearest-rank: sorted[ceil(0.95*n)-1]",
    }


async def runConcurrencyLevel(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int, level: int) -> dict[str, Any]:
    async with contextlib.AsyncExitStack() as stack:
        client = await stack.enter_async_context(httpx2.AsyncClient(headers=newHeaders(token), timeout=timeout))
        setup_started = time.perf_counter()
        sessions: list[ClientSession] = []
        for _ in range(level):
            streams = await stack.enter_async_context(streamable_http_client(url, http_client=client))
            session = await stack.enter_async_context(ClientSession(streams[0], streams[1], client_info=client_info))
            await session.initialize()
            sessions.append(session)
        setup_ms = elapsedMs(setup_started)
        warmup_failures = 0
        for _ in range(warmup):
            try:
                await pingCall(sessions[0])
            except Exception:
                warmup_failures += 1
        counts = [samples // level + (1 if worker_index < samples % level else 0) for worker_index in range(level)]

        async def worker(session: ClientSession, count: int) -> tuple[list[float], list[str]]:
            latencies: list[float] = []
            failures: list[str] = []
            for _ in range(count):
                started = time.perf_counter()
                try:
                    await pingCall(session)
                except Exception as exc:
                    failures.append(sanitizeError(exc, token))
                latencies.append(elapsedMs(started))
            return latencies, failures

        wall_started = time.perf_counter()
        worker_results = await asyncio.gather(*(worker(session, count) for session, count in zip(sessions, counts) if count > 0))
        wall_seconds = time.perf_counter() - wall_started
    latencies = [value for worker_latencies, _ in worker_results for value in worker_latencies]
    failures = [error for _, worker_failures in worker_results for error in worker_failures]
    return {
        "concurrency": level,
        "total": samples,
        "success_count": samples - len(failures),
        "failure_count": len(failures),
        "success_rate_percent": round((samples - len(failures)) / samples * 100.0, 2),
        "latencies_ms": latencies,
        "latency_summary": summarize(latencies),
        "throughput_per_second": round(samples / wall_seconds, 3) if wall_seconds > 0 else None,
        "wall_seconds": round(wall_seconds, 3),
        "session_setup_ms": setup_ms,
        "warmup_calls": warmup,
        "warmup_failures": warmup_failures,
        "errors": failures,
        "p95_method": "nearest-rank: sorted[ceil(0.95*n)-1]",
    }


async def runHttpProbe(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int) -> dict[str, Any]:
    body = {
        "jsonrpc": "2.0",
        "id": 1,
        "method": "initialize",
        "params": {
            "protocolVersion": "2025-11-25",
            "capabilities": {},
            "clientInfo": {"name": "dot-http-probe", "version": "0.1.0"},
        },
    }
    async with httpx2.AsyncClient(headers=newHeaders(token), timeout=timeout) as client:
        async def probe() -> str | None:
            try:
                response = await client.post(url, headers={"Content-Type": "application/json", "Accept": "application/json, text/event-stream"}, json=body)
                if response.status_code != 200 or not isinstance(response.json().get("result"), dict):
                    return f"HTTP {response.status_code}"
                return None
            except Exception as exc:
                return sanitizeError(exc, token)

        warmup_failures = 0
        for _ in range(warmup):
            if await probe() is not None:
                warmup_failures += 1
        latencies: list[float] = []
        failures: list[str] = []
        for _ in range(samples):
            started = time.perf_counter()
            error = await probe()
            if error:
                failures.append(error)
            latencies.append(elapsedMs(started))
    return {
        "total": samples,
        "success_count": samples - len(failures),
        "failure_count": len(failures),
        "success_rate_percent": round((samples - len(failures)) / samples * 100.0, 2),
        "latencies_ms": latencies,
        "latency_summary": summarize(latencies),
        "warmup_calls": warmup,
        "warmup_failures": warmup_failures,
        "errors": failures,
        "note": "authenticated raw HTTP POST JSON-RPC initialize; HTTPS RTT probe, not full MCP session",
        "p95_method": "nearest-rank: sorted[ceil(0.95*n)-1]",
    }


def failureResult(samples: int, exc: Exception, token: str, extra: dict[str, Any] | None = None) -> dict[str, Any]:
    result: dict[str, Any] = {
        "status": "FAIL",
        "total": samples,
        "success_count": 0,
        "failure_count": samples,
        "success_rate_percent": 0.0,
        "latencies_ms": [],
        "latency_summary": summarize([]),
        "errors": [sanitizeError(exc, token)],
    }
    if extra:
        result.update(extra)
    return result


def resultFailed(result: dict[str, Any]) -> bool:
    if result.get("status") == "FAIL":
        return True
    return int(result.get("failure_count", 0)) > 0


async def runAll(args: argparse.Namespace) -> dict[str, Any]:
    token = loadToken()
    timeout = timeoutConfig(args.timeout)
    levels = [int(level) for level in args.levels.split(",") if level.strip()]
    report: dict[str, Any] = {
        "test": "Dot M2 remote MCP benchmark",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(timespec="seconds"),
        "environment": {
            "os": platform.platform(),
            "python_version": platform.python_version(),
            "mcp_sdk_version": importlib.metadata.version("mcp"),
            "endpoint": args.url,
        },
        "config": {"warmup": args.warmup, "samples": args.samples, "concurrency_levels": levels, "payload": {"message": ping_message}},
        "results": {},
        "status": "PASS",
    }
    mode_runners = [
        ("cold", lambda: runCold(args.url, token, timeout, args.warmup, args.samples)),
        ("reused-http", lambda: runReusedHttp(args.url, token, timeout, args.warmup, args.samples)),
        ("reused-session", lambda: runReusedSession(args.url, token, timeout, args.warmup, args.samples)),
        ("http-probe", lambda: runHttpProbe(args.url, token, timeout, args.warmup, args.samples)),
    ]
    has_failures = False
    for mode_name, runner in mode_runners:
        try:
            result = await runner()
        except Exception as exc:
            result = failureResult(args.samples, exc, token)
        report["results"][mode_name] = result
        if resultFailed(result):
            has_failures = True
    report["results"]["concurrency"] = {}
    for level in levels:
        try:
            level_result = await runConcurrencyLevel(args.url, token, timeout, args.warmup, args.samples, level)
        except Exception as exc:
            level_result = failureResult(args.samples, exc, token, {"concurrency": level})
        report["results"]["concurrency"][str(level)] = level_result
        if resultFailed(level_result):
            has_failures = True
    report["status"] = "FAIL" if has_failures else "PASS"
    return report


def parseArguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Dot-side M2 benchmark; reads token only from MCP_BEARER_TOKEN env.")
    parser.add_argument("--url", default=os.environ.get("MCP_ENDPOINT", ""), help="MCP endpoint URL (or MCP_ENDPOINT env).")
    parser.add_argument("--warmup", type=int, default=3)
    parser.add_argument("--samples", type=int, default=30)
    parser.add_argument("--levels", default="1,2,4,8")
    parser.add_argument("--timeout", type=float, default=None)
    parser.add_argument("--json-out", default="")
    return parser.parse_args()


def main() -> int:
    args = parseArguments()
    if not args.url:
        print("Missing --url or MCP_ENDPOINT", file=sys.stderr)
        return 2
    try:
        report = asyncio.run(runAll(args))
        text = json.dumps(report, ensure_ascii=False, separators=(",", ":"))
        if args.json_out:
            with open(args.json_out, "w", encoding="utf-8") as output_file:
                output_file.write(text + "\n")
            summary = {
                "status": report["status"],
                "json_out": args.json_out,
                "seconds_sample_counts": args.samples,
                "modes": {
                    "cold": report["results"]["cold"].get("total_summary") or report["results"]["cold"].get("latency_summary"),
                    "reused-http": report["results"]["reused-http"].get("total_summary") or report["results"]["reused-http"].get("latency_summary"),
                    "reused-session": report["results"]["reused-session"].get("latency_summary"),
                    "http-probe": report["results"]["http-probe"].get("latency_summary"),
                },
                "concurrency": {level: result.get("latency_summary") for level, result in report["results"]["concurrency"].items()},
            }
            print(json.dumps(summary, ensure_ascii=False, separators=(",", ":")))
        else:
            print(text)
        return 0
    except Exception as exc:
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
