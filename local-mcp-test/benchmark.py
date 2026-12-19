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
from pathlib import Path
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation

project_root = Path(__file__).resolve().parent
default_url = "http://127.0.0.1:8765/mcp"
default_token_file = project_root / "runtime" / "auth_token.txt"
default_server_log = project_root / "logs" / "server.log"
default_reports_dir = project_root / "reports"
client_info = Implementation(name="local-mcp-benchmark", version="0.1.0")
ping_message = "benchmark-ping"
all_modes = ["cold", "reused-http", "reused-session", "concurrency", "http-probe"]


def nowUtc() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds")


def elapsedMs(started_at: float) -> float:
    return round((time.perf_counter() - started_at) * 1000.0, 3)


def sanitizeError(exc: Exception, token: str) -> str:
    text = f"{type(exc).__name__}: {exc}"
    text = text.replace(token, "<redacted>")
    text = " ".join(text.split())
    return text[:300]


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


def buildTimeout(timeout: float | None) -> httpx2.Timeout:
    if timeout is not None:
        return httpx2.Timeout(timeout, read=max(timeout, 60.0))
    return httpx2.Timeout(30.0, read=300.0)


def buildInitializeRequest(request_id: int) -> dict[str, Any]:
    return {
        "jsonrpc": "2.0",
        "id": request_id,
        "method": "initialize",
        "params": {
            "protocolVersion": "2025-11-25",
            "capabilities": {},
            "clientInfo": {"name": "local-mcp-benchmark-probe", "version": "0.1.0"},
        },
    }


def nearestRankPercentile(sorted_values: list[float], percentile: float) -> float | None:
    if not sorted_values:
        return None
    rank = math.ceil(percentile * len(sorted_values))
    rank = max(1, min(len(sorted_values), rank))
    return sorted_values[rank - 1]


def summarizeValues(values: list[float]) -> dict[str, Any] | None:
    if not values:
        return None
    sorted_values = sorted(values)
    return {
        "count": len(values),
        "mean_ms": round(statistics.fmean(values), 3),
        "median_ms": round(statistics.median(values), 3),
        "p95_ms": round(nearestRankPercentile(sorted_values, 0.95) or 0.0, 3),
        "min_ms": round(sorted_values[0], 3),
        "max_ms": round(sorted_values[-1], 3),
    }


def summarizeSamples(samples: list[dict[str, Any]], metric_key: str) -> dict[str, Any]:
    total = len(samples)
    success_count = sum(1 for sample in samples if sample.get("status") == "success")
    failure_count = total - success_count
    values = [float(sample[metric_key]) for sample in samples if isinstance(sample.get(metric_key), (int, float))]
    return {
        "total": total,
        "success_count": success_count,
        "failure_count": failure_count,
        "success_rate_percent": round(success_count / total * 100.0, 2) if total else 0.0,
        "metric": metric_key,
        "p95_method": "nearest-rank: sorted[ceil(0.95*n)-1]",
        "stats": summarizeValues(values),
    }


def summarizeServerLog(log_path: Path, offset: int, expected_count: int) -> dict[str, Any]:
    durations: list[float] = []
    error_count = 0
    if log_path.exists():
        with log_path.open("rb") as log_file:
            log_file.seek(offset)
            data = log_file.read()
        for line in data.decode("utf-8", errors="replace").splitlines():
            line = line.strip()
            if not line:
                continue
            try:
                record = json.loads(line)
            except json.JSONDecodeError:
                continue
            if record.get("tool") != "ping":
                continue
            duration_ms = record.get("duration_ms")
            if isinstance(duration_ms, (int, float)):
                durations.append(float(duration_ms))
            if record.get("status") == "error":
                error_count += 1
    return {
        "source": "server.log middleware duration_ms (includes SDK dispatch and tool handler)",
        "expected_ping_calls": expected_count,
        "observed_ping_logs": len(durations),
        "error_logs": error_count,
        "stats": summarizeValues(durations),
    }


def snapshotLogOffset(log_path: Path) -> int:
    if not log_path.exists():
        return 0
    return log_path.stat().st_size


def validatePingResult(result: Any) -> None:
    if getattr(result, "is_error", False):
        raise AssertionError("ping returned is_error")
    payload = getattr(result, "structured_content", None)
    if not isinstance(payload, dict):
        raise AssertionError("ping did not return structured content")
    if payload.get("message") != ping_message:
        raise AssertionError("ping message mismatch")
    if payload.get("server") != "Local MCP Test":
        raise AssertionError("ping server mismatch")


async def callPing(session: ClientSession, token: str) -> None:
    result = await session.call_tool("ping", {"message": ping_message})
    validatePingResult(result)


async def runSessionSample(url: str, token: str, timeout: httpx2.Timeout, index: int, create_client: bool) -> dict[str, Any]:
    sample: dict[str, Any] = {"index": index, "status": "success"}
    total_started = time.perf_counter()
    client: httpx2.AsyncClient | None = None
    try:
        init_started = time.perf_counter()
        if create_client:
            client = httpx2.AsyncClient(headers={"Authorization": f"Bearer {token}"}, timeout=timeout)
        else:
            raise AssertionError("reused-http sample requires an existing client")
        async with client:
            async with streamable_http_client(url, http_client=client) as (read_stream, write_stream):
                async with ClientSession(read_stream, write_stream, client_info=client_info) as session:
                    await session.initialize()
                    sample["init_ms"] = elapsedMs(init_started)
                    discovery_started = time.perf_counter()
                    tools_result = await session.list_tools()
                    sample["discovery_ms"] = elapsedMs(discovery_started)
                    if not any(tool.name == "ping" for tool in tools_result.tools):
                        raise AssertionError("ping missing from tools/list")
                    call_started = time.perf_counter()
                    await callPing(session, token)
                    sample["call_ms"] = elapsedMs(call_started)
        sample["total_ms"] = elapsedMs(total_started)
        return sample
    except Exception as exc:
        sample["status"] = "failure"
        sample["error"] = sanitizeError(exc, token)
        sample["total_ms"] = elapsedMs(total_started)
        if client is not None and not client.is_closed:
            with contextlib.suppress(Exception):
                await client.aclose()
        return sample


async def runSessionSampleWithClient(url: str, token: str, client: httpx2.AsyncClient, index: int) -> dict[str, Any]:
    sample: dict[str, Any] = {"index": index, "status": "success"}
    total_started = time.perf_counter()
    try:
        init_started = time.perf_counter()
        async with streamable_http_client(url, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=client_info) as session:
                await session.initialize()
                sample["init_ms"] = elapsedMs(init_started)
                discovery_started = time.perf_counter()
                tools_result = await session.list_tools()
                sample["discovery_ms"] = elapsedMs(discovery_started)
                if not any(tool.name == "ping" for tool in tools_result.tools):
                    raise AssertionError("ping missing from tools/list")
                call_started = time.perf_counter()
                await callPing(session, token)
                sample["call_ms"] = elapsedMs(call_started)
        sample["total_ms"] = elapsedMs(total_started)
        return sample
    except Exception as exc:
        sample["status"] = "failure"
        sample["error"] = sanitizeError(exc, token)
        sample["total_ms"] = elapsedMs(total_started)
        return sample


async def runColdMode(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int, log_path: Path) -> dict[str, Any]:
    warmup_failures = 0
    for index in range(warmup):
        result = await runSessionSample(url, token, timeout, index + 1, create_client=True)
        if result["status"] != "success":
            warmup_failures += 1
    log_offset = snapshotLogOffset(log_path)
    formal_samples: list[dict[str, Any]] = []
    formal_started = time.perf_counter()
    for index in range(samples):
        formal_samples.append(await runSessionSample(url, token, timeout, index + 1, create_client=True))
    wall_seconds = time.perf_counter() - formal_started
    expected_ping_calls = sum(1 for sample in formal_samples if sample["status"] == "success")
    summary = summarizeSamples(formal_samples, "total_ms")
    summary["phases"] = {
        "init": summarizeValues([float(s["init_ms"]) for s in formal_samples if isinstance(s.get("init_ms"), (int, float))]),
        "discovery": summarizeValues([float(s["discovery_ms"]) for s in formal_samples if isinstance(s.get("discovery_ms"), (int, float))]),
        "call": summarizeValues([float(s["call_ms"]) for s in formal_samples if isinstance(s.get("call_ms"), (int, float))]),
    }
    summary["formal_wall_seconds"] = round(wall_seconds, 3)
    summary["throughput_per_second"] = round(samples / wall_seconds, 3) if wall_seconds > 0 else None
    summary["warmup_calls"] = warmup
    summary["warmup_failures"] = warmup_failures
    summary["server_side"] = summarizeServerLog(log_path, log_offset, expected_ping_calls)
    summary["samples"] = formal_samples
    return summary


async def runReusedHttpMode(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int, log_path: Path) -> dict[str, Any]:
    warmup_failures = 0
    async with httpx2.AsyncClient(headers={"Authorization": f"Bearer {token}"}, timeout=timeout) as client:
        for index in range(warmup):
            result = await runSessionSampleWithClient(url, token, client, index + 1)
            if result["status"] != "success":
                warmup_failures += 1
        log_offset = snapshotLogOffset(log_path)
        formal_samples: list[dict[str, Any]] = []
        formal_started = time.perf_counter()
        for index in range(samples):
            formal_samples.append(await runSessionSampleWithClient(url, token, client, index + 1))
        wall_seconds = time.perf_counter() - formal_started
    expected_ping_calls = sum(1 for sample in formal_samples if sample["status"] == "success")
    summary = summarizeSamples(formal_samples, "total_ms")
    summary["phases"] = {
        "init": summarizeValues([float(s["init_ms"]) for s in formal_samples if isinstance(s.get("init_ms"), (int, float))]),
        "discovery": summarizeValues([float(s["discovery_ms"]) for s in formal_samples if isinstance(s.get("discovery_ms"), (int, float))]),
        "call": summarizeValues([float(s["call_ms"]) for s in formal_samples if isinstance(s.get("call_ms"), (int, float))]),
    }
    summary["formal_wall_seconds"] = round(wall_seconds, 3)
    summary["throughput_per_second"] = round(samples / wall_seconds, 3) if wall_seconds > 0 else None
    summary["warmup_calls"] = warmup
    summary["warmup_failures"] = warmup_failures
    summary["server_side"] = summarizeServerLog(log_path, log_offset, expected_ping_calls)
    summary["samples"] = formal_samples
    return summary


def makeFailureSummary(samples: int, token: str, exc: Exception, metric_key: str, extra: dict[str, Any] | None = None) -> dict[str, Any]:
    summary: dict[str, Any] = {
        "status": "FAIL",
        "error": sanitizeError(exc, token),
        "total": samples,
        "success_count": 0,
        "failure_count": samples,
        "success_rate_percent": 0.0,
        "metric": metric_key,
        "p95_method": "nearest-rank: sorted[ceil(0.95*n)-1]",
        "stats": None,
        "samples": [],
    }
    if extra:
        summary.update(extra)
    return summary


async def runReusedSessionMode(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int, log_path: Path) -> dict[str, Any]:
    try:
        async with httpx2.AsyncClient(headers={"Authorization": f"Bearer {token}"}, timeout=timeout) as client:
            async with streamable_http_client(url, http_client=client) as (read_stream, write_stream):
                async with ClientSession(read_stream, write_stream, client_info=client_info) as session:
                    init_started = time.perf_counter()
                    init_result = await session.initialize()
                    initialize_ms = elapsedMs(init_started)
                    discovery_started = time.perf_counter()
                    tools_result = await session.list_tools()
                    discovery_ms = elapsedMs(discovery_started)
                    tool_names = sorted(tool.name for tool in tools_result.tools)
                    warmup_failures = 0
                    for _ in range(warmup):
                        try:
                            await callPing(session, token)
                        except Exception:
                            warmup_failures += 1
                    log_offset = snapshotLogOffset(log_path)
                    formal_samples: list[dict[str, Any]] = []
                    formal_started = time.perf_counter()
                    for index in range(samples):
                        sample: dict[str, Any] = {"index": index + 1, "status": "success"}
                        call_started = time.perf_counter()
                        try:
                            await callPing(session, token)
                        except Exception as exc:
                            sample["status"] = "failure"
                            sample["error"] = sanitizeError(exc, token)
                        sample["call_ms"] = elapsedMs(call_started)
                        formal_samples.append(sample)
                    wall_seconds = time.perf_counter() - formal_started
    except Exception as exc:
        return makeFailureSummary(samples, token, exc, "call_ms", {"phase": "session_setup_or_runtime"})
    expected_ping_calls = sum(1 for sample in formal_samples if sample["status"] == "success")
    summary = summarizeSamples(formal_samples, "call_ms")
    summary["session_setup"] = {
        "initialize_ms": initialize_ms,
        "discovery_ms": discovery_ms,
        "tools": tool_names,
        "server_name": init_result.server_info.name,
        "server_version": init_result.server_info.version,
        "protocol_version": init_result.protocol_version,
    }
    summary["formal_wall_seconds"] = round(wall_seconds, 3)
    summary["throughput_per_second"] = round(samples / wall_seconds, 3) if wall_seconds > 0 else None
    summary["warmup_calls"] = warmup
    summary["warmup_failures"] = warmup_failures
    summary["server_side"] = summarizeServerLog(log_path, log_offset, expected_ping_calls)
    summary["samples"] = formal_samples
    return summary


async def runConcurrencyLevel(
    url: str,
    token: str,
    timeout: httpx2.Timeout,
    warmup: int,
    samples: int,
    level: int,
    log_path: Path,
) -> dict[str, Any]:
    async with contextlib.AsyncExitStack() as stack:
        client = await stack.enter_async_context(httpx2.AsyncClient(headers={"Authorization": f"Bearer {token}"}, timeout=timeout))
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
                await callPing(sessions[0], token)
            except Exception:
                warmup_failures += 1

        log_offset = snapshotLogOffset(log_path)
        worker_counts = [samples // level + (1 if worker_index < samples % level else 0) for worker_index in range(level)]

        async def runWorker(session: ClientSession, count: int) -> list[dict[str, Any]]:
            worker_samples: list[dict[str, Any]] = []
            for _ in range(count):
                sample: dict[str, Any] = {"status": "success"}
                call_started = time.perf_counter()
                try:
                    await callPing(session, token)
                except Exception as exc:
                    sample["status"] = "failure"
                    sample["error"] = sanitizeError(exc, token)
                sample["call_ms"] = elapsedMs(call_started)
                worker_samples.append(sample)
            return worker_samples

        formal_started = time.perf_counter()
        worker_results = await asyncio.gather(*(runWorker(session, count) for session, count in zip(sessions, worker_counts) if count > 0))
        wall_seconds = time.perf_counter() - formal_started

    flat_samples = [sample for worker_samples in worker_results for sample in worker_samples]
    for sample_index, sample in enumerate(flat_samples, start=1):
        sample["index"] = sample_index
    expected_ping_calls = sum(1 for sample in flat_samples if sample["status"] == "success")
    summary = summarizeSamples(flat_samples, "call_ms")
    summary["concurrency"] = level
    summary["session_setup_ms"] = setup_ms
    summary["formal_wall_seconds"] = round(wall_seconds, 3)
    summary["throughput_per_second"] = round(samples / wall_seconds, 3) if wall_seconds > 0 else None
    summary["warmup_calls"] = warmup
    summary["warmup_failures"] = warmup_failures
    summary["server_side"] = summarizeServerLog(log_path, log_offset, expected_ping_calls)
    summary["samples"] = flat_samples
    return summary


async def runConcurrencyMode(
    url: str,
    token: str,
    timeout: httpx2.Timeout,
    warmup: int,
    samples: int,
    levels: list[int],
    log_path: Path,
) -> dict[str, Any]:
    levels_result: dict[str, Any] = {}
    for level in levels:
        try:
            levels_result[str(level)] = await runConcurrencyLevel(url, token, timeout, warmup, samples, level, log_path)
        except Exception as exc:
            levels_result[str(level)] = makeFailureSummary(samples, token, exc, "call_ms", {"concurrency": level})
        current = levels_result[str(level)]
        print(
            f"[concurrency {level}] success={current['success_count']}/{current['total']} "
            f"throughput={current.get('throughput_per_second')} req/s"
        )
    return {"levels": levels_result, "warmup_calls": warmup, "samples_per_level": samples}


async def runHttpProbeMode(url: str, token: str, timeout: httpx2.Timeout, warmup: int, samples: int) -> dict[str, Any]:
    async with httpx2.AsyncClient(headers={"Authorization": f"Bearer {token}"}, timeout=timeout) as client:
        async def probeOnce(request_id: int) -> tuple[bool, str | None]:
            try:
                response = await client.post(
                    url,
                    headers={"Content-Type": "application/json", "Accept": "application/json, text/event-stream"},
                    json=buildInitializeRequest(request_id),
                )
                if response.status_code != 200:
                    return False, f"HTTP {response.status_code}"
                payload = response.json()
                if not isinstance(payload.get("result"), dict):
                    return False, "missing JSON-RPC result"
                return True, None
            except Exception as exc:
                return False, sanitizeError(exc, token)

        warmup_failures = 0
        for _ in range(warmup):
            ok, _ = await probeOnce(0)
            if not ok:
                warmup_failures += 1
        formal_samples: list[dict[str, Any]] = []
        formal_started = time.perf_counter()
        for index in range(samples):
            call_started = time.perf_counter()
            ok, error = await probeOnce(index + 1)
            sample: dict[str, Any] = {"index": index + 1, "status": "success" if ok else "failure", "call_ms": elapsedMs(call_started)}
            if error:
                sample["error"] = error
            formal_samples.append(sample)
        wall_seconds = time.perf_counter() - formal_started
    summary = summarizeSamples(formal_samples, "call_ms")
    summary["note"] = "Authenticated raw HTTP POST JSON-RPC initialize; equivalent HTTPS RTT probe, not a full MCP SDK session"
    summary["formal_wall_seconds"] = round(wall_seconds, 3)
    summary["throughput_per_second"] = round(samples / wall_seconds, 3) if wall_seconds > 0 else None
    summary["warmup_calls"] = warmup
    summary["warmup_failures"] = warmup_failures
    summary["samples"] = formal_samples
    return summary


def resultHasFailures(result: dict[str, Any]) -> bool:
    if "levels" in result:
        return any(resultHasFailures(level_result) for level_result in result["levels"].values())
    if result.get("status") == "FAIL":
        return True
    return int(result.get("failure_count", 0)) > 0


def formatStatsRow(name: str, summary: dict[str, Any] | None) -> str:
    if not summary:
        return f"| {name} | - | - | - | - | - | - | - | - |"
    return (
        f"| {name} | {summary.get('count', 0)} | {summary.get('mean_ms', '-')} | {summary.get('median_ms', '-')} | "
        f"{summary.get('p95_ms', '-')} | {summary.get('min_ms', '-')} | {summary.get('max_ms', '-')} | - | - |"
    )


def renderMarkdown(report: dict[str, Any]) -> str:
    lines: list[str] = []
    lines.append("# MCP Benchmark Report")
    lines.append("")
    lines.append(f"- Timestamp (UTC): `{report['timestamp_utc']}`")
    lines.append(f"- Label: `{report['config']['label']}`")
    lines.append(f"- Endpoint: `{report['config']['url']}`")
    lines.append(f"- OS: `{report['environment']['os']}`")
    lines.append(f"- Python: `{report['environment']['python_version']}`")
    lines.append(f"- MCP SDK: `{report['environment']['mcp_sdk_version']}`")
    lines.append(f"- Warmup: `{report['config']['warmup']}`, formal samples per mode: `{report['config']['samples']}`")
    lines.append("- Timing: client-side `time.perf_counter()`, P95 nearest-rank `sorted[ceil(0.95*n)-1]`, failures counted separately")
    lines.append("- Server side: `server.log` middleware `duration_ms` (includes SDK dispatch and tool handler)")
    lines.append(f"- Fixed payload: `{json.dumps(report['config']['payload'], ensure_ascii=True)}`")
    lines.append("")
    for mode_name, mode_result in report["results"].items():
        lines.append(f"## {mode_name}")
        lines.append("")
        if mode_name == "concurrency":
            lines.append("| Level | Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Max ms | Throughput req/s |")
            lines.append("|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
            for level, level_result in mode_result["levels"].items():
                stats = level_result.get("stats") or {}
                lines.append(
                    f"| {level} | {level_result['total']} | {level_result['success_count']} | {level_result['failure_count']} | "
                    f"{level_result['success_rate_percent']} | {stats.get('mean_ms', '-')} | {stats.get('median_ms', '-')} | "
                    f"{stats.get('p95_ms', '-')} | {stats.get('max_ms', '-')} | {level_result.get('throughput_per_second', '-')} |"
                )
            lines.append("")
            for level, level_result in mode_result["levels"].items():
                server_stats = (level_result.get("server_side") or {}).get("stats") or {}
                lines.append(
                    f"- Level {level} server-side: observed={level_result['server_side']['observed_ping_logs']} "
                    f"mean={server_stats.get('mean_ms', '-')} median={server_stats.get('median_ms', '-')} "
                    f"p95={server_stats.get('p95_ms', '-')} max={server_stats.get('max_ms', '-')}"
                )
            lines.append("")
            continue
        if isinstance(mode_result, dict) and "stats" not in mode_result:
            lines.append(f"- Note: {mode_result.get('note', '')}")
            lines.append("")
            continue
        stats = mode_result.get("stats") or {}
        lines.append("| Total | Success | Fail | Success % | Mean ms | Median ms | P95 ms | Min ms | Max ms | Throughput req/s |")
        lines.append("|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|")
        lines.append(
            f"| {mode_result['total']} | {mode_result['success_count']} | {mode_result['failure_count']} | {mode_result['success_rate_percent']} | "
            f"{stats.get('mean_ms', '-')} | {stats.get('median_ms', '-')} | {stats.get('p95_ms', '-')} | {stats.get('min_ms', '-')} | "
            f"{stats.get('max_ms', '-')} | {mode_result.get('throughput_per_second', '-')} |"
        )
        lines.append("")
        if "phases" in mode_result:
            lines.append("| Phase | Count | Mean ms | Median ms | P95 ms | Min ms | Max ms |")
            lines.append("|---|---:|---:|---:|---:|---:|---:|")
            for phase_name, phase_stats in mode_result["phases"].items():
                if phase_stats:
                    lines.append(
                        f"| {phase_name} | {phase_stats['count']} | {phase_stats['mean_ms']} | {phase_stats['median_ms']} | "
                        f"{phase_stats['p95_ms']} | {phase_stats['min_ms']} | {phase_stats['max_ms']} |"
                    )
                else:
                    lines.append(f"| {phase_name} | 0 | - | - | - | - | - |")
            lines.append("")
        if "session_setup" in mode_result:
            setup = mode_result["session_setup"]
            lines.append(
                f"- Session setup: initialize={setup['initialize_ms']} ms, discovery={setup['discovery_ms']} ms, "
                f"protocol={setup['protocol_version']}, server={setup['server_name']} {setup['server_version']}"
            )
            lines.append("")
        if mode_result.get("note"):
            lines.append(f"- Note: {mode_result['note']}")
            lines.append("")
        server_side = mode_result.get("server_side")
        if server_side:
            server_stats = server_side.get("stats") or {}
            lines.append(
                f"- Server-side ping handler: expected={server_side['expected_ping_calls']} observed={server_side['observed_ping_logs']} "
                f"mean={server_stats.get('mean_ms', '-')} median={server_stats.get('median_ms', '-')} "
                f"p95={server_stats.get('p95_ms', '-')} max={server_stats.get('max_ms', '-')} ms"
            )
            lines.append("")
    lines.append("## Notes")
    lines.append("")
    lines.append("- Layered differences are estimates; no precise network attribution is claimed.")
    lines.append("- Failures remain in raw JSON and are excluded only from phase aggregates where a phase was not reached.")
    lines.append("- No Bearer Token or Authorization header is written to this report; only the fixed benchmark message is recorded.")
    return "\n".join(lines) + "\n"


def parseArguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="MCP layered benchmark for Local MCP Test.")
    parser.add_argument("--url", default=default_url, help=f"MCP endpoint URL (default: {default_url})")
    parser.add_argument("--token-file", default=None, help=f"Bearer token file (default: {default_token_file})")
    parser.add_argument("--label", default="", help="Environment label, for example windows-localhost or windows-public.")
    parser.add_argument("--modes", default="cold,reused-http,reused-session", help=f"Comma-separated modes from: {','.join(all_modes)}")
    parser.add_argument("--warmup", type=int, default=3, help="Warmup calls per mode (default: 3)")
    parser.add_argument("--samples", type=int, default=30, help="Formal samples per mode/level (default: 30)")
    parser.add_argument("--concurrency-levels", default="1,2,4,8", help="Concurrency levels for concurrency mode (default: 1,2,4,8)")
    parser.add_argument("--timeout", type=float, default=None, help="Optional HTTP timeout in seconds.")
    parser.add_argument("--server-log", default=str(default_server_log), help="Server tool call log path for server-side timing.")
    parser.add_argument("--json-out", default="", help="Raw sanitized JSON output path.")
    parser.add_argument("--md-out", default="", help="Markdown report output path.")
    return parser.parse_args()


def getEnvironmentInfo() -> dict[str, Any]:
    try:
        mcp_version = importlib.metadata.version("mcp")
    except importlib.metadata.PackageNotFoundError:
        mcp_version = "unknown"
    return {
        "os": platform.platform(),
        "python_version": platform.python_version(),
        "mcp_sdk_version": mcp_version,
        "processor": platform.processor(),
    }


def getDefaultLabel(url: str) -> str:
    lowered = url.lower()
    if "127.0.0.1" in lowered or "localhost" in lowered or "[::1]" in lowered:
        return "windows-localhost"
    return "windows-public"


async def runBenchmark(args: argparse.Namespace) -> dict[str, Any]:
    modes = [mode.strip() for mode in args.modes.split(",") if mode.strip()]
    invalid_modes = [mode for mode in modes if mode not in all_modes]
    if invalid_modes:
        raise ValueError(f"Unknown modes: {invalid_modes}")
    if args.samples < 1 or args.warmup < 0:
        raise ValueError("samples must be >= 1 and warmup must be >= 0")
    levels = [int(level) for level in args.concurrency_levels.split(",") if level.strip()]
    if any(level < 1 or level > 8 for level in levels):
        raise ValueError("concurrency levels must be between 1 and 8")
    token = loadBearerToken(args.token_file)
    timeout = buildTimeout(args.timeout)
    log_path = Path(args.server_log)
    label = args.label or getDefaultLabel(args.url)
    timestamp = datetime.now(timezone.utc).strftime("%Y%m%d-%H%M%S")
    reports_dir = default_reports_dir
    json_out = Path(args.json_out) if args.json_out else reports_dir / f"benchmark-{label}-{timestamp}.json"
    md_out = Path(args.md_out) if args.md_out else json_out.with_suffix(".md")

    report: dict[str, Any] = {
        "test": "M2 MCP layered benchmark",
        "timestamp_utc": nowUtc(),
        "environment": getEnvironmentInfo(),
        "config": {
            "label": label,
            "url": args.url,
            "modes": modes,
            "warmup": args.warmup,
            "samples": args.samples,
            "concurrency_levels": levels,
            "payload": {"tool": "ping", "arguments": {"message": ping_message}},
            "timing_method": "client-side time.perf_counter(); P95 nearest-rank sorted[ceil(0.95*n)-1]",
            "command": "python benchmark.py " + " ".join(sys.argv[1:]).replace(token, "<redacted>"),
        },
        "results": {},
    }
    has_failures = False
    try:
        for mode in modes:
            started_at = time.perf_counter()
            try:
                if mode == "cold":
                    result = await runColdMode(args.url, token, timeout, args.warmup, args.samples, log_path)
                elif mode == "reused-http":
                    result = await runReusedHttpMode(args.url, token, timeout, args.warmup, args.samples, log_path)
                elif mode == "reused-session":
                    result = await runReusedSessionMode(args.url, token, timeout, args.warmup, args.samples, log_path)
                elif mode == "concurrency":
                    result = await runConcurrencyMode(args.url, token, timeout, args.warmup, args.samples, levels, log_path)
                else:
                    result = await runHttpProbeMode(args.url, token, timeout, args.warmup, args.samples)
            except Exception as exc:
                result = makeFailureSummary(args.samples, token, exc, "total_ms")
            result["mode_wall_seconds"] = round(time.perf_counter() - started_at, 3)
            report["results"][mode] = result
            if resultHasFailures(result):
                has_failures = True
            print(f"[{label}] mode={mode} completed in {result['mode_wall_seconds']} s")
        report["status"] = "FAIL" if has_failures else "PASS"
    except Exception as exc:
        report["status"] = "FAIL"
        report["error"] = sanitizeError(exc, token)
        has_failures = True
    finally:
        json_out.parent.mkdir(parents=True, exist_ok=True)
        md_out.parent.mkdir(parents=True, exist_ok=True)
        json_out.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        md_out.write_text(renderMarkdown(report), encoding="utf-8")
        print(f"JSON report: {json_out}")
        print(f"Markdown report: {md_out}")
    if has_failures:
        raise RuntimeError(f"Benchmark completed with failures; see {json_out}")
    return report


def main() -> int:
    args = parseArguments()
    try:
        asyncio.run(runBenchmark(args))
        return 0
    except Exception as exc:
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
