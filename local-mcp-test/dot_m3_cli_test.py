from __future__ import annotations

import argparse
import importlib.metadata
import json
import os
import platform
import subprocess
import sys
import tempfile
import time
from datetime import datetime, timezone
from pathlib import Path
from typing import Any
from urllib.parse import urlsplit

script_dir = Path(__file__).resolve().parent
default_mcpctl = script_dir / "mcpctl.py"


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def loadToken() -> str:
    token = os.environ.get("MCP_BEARER_TOKEN", "").strip()
    if len(token.encode("utf-8")) < 32:
        raise RuntimeError("MCP_BEARER_TOKEN must be injected at runtime with at least 32 bytes.")
    return token


class DotCliRunner:
    def __init__(self, config_path: Path, cache_path: Path, mcpctl_path: Path, token: str) -> None:
        self.config_path = config_path
        self.cache_path = cache_path
        self.mcpctl_path = mcpctl_path
        self.environment = os.environ.copy()
        self.environment["MCP_BEARER_TOKEN"] = token
        self.outputs: list[str] = []

    def run(self, args: list[str], env_overrides: dict[str, str | None] | None = None, timeout: int = 120) -> tuple[int, dict[str, Any], str, str]:
        environment = dict(self.environment)
        if env_overrides:
            for key, value in env_overrides.items():
                if value is None:
                    environment.pop(key, None)
                else:
                    environment[key] = value
        command = [sys.executable, str(self.mcpctl_path), "--config", str(self.config_path), "--cache-file", str(self.cache_path), *args]
        process = subprocess.run(
            command,
            cwd=script_dir,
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
            raise AssertionError(f"mcpctl did not emit JSON for {args!r}: {process.stdout[:200]!r} {process.stderr[:200]!r}") from None
        if not isinstance(payload, dict):
            raise AssertionError("mcpctl output is not a JSON object")
        return process.returncode, payload, process.stdout, process.stderr


def writeJson(path: Path, payload: Any) -> None:
    path.write_text(json.dumps(payload, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def runTests(args: argparse.Namespace) -> dict[str, Any]:
    token = loadToken()
    endpoint = args.url or os.environ.get("MCP_ENDPOINT", "").strip()
    if not endpoint:
        raise RuntimeError("Missing --url or MCP_ENDPOINT")
    parts = urlsplit(endpoint)
    is_local_http = parts.scheme == "http" and parts.hostname in {"127.0.0.1", "localhost", "::1"}
    if parts.scheme == "http" and not is_local_http:
        raise RuntimeError("Non-local HTTP endpoint is not allowed")
    mcpctl_path = Path(args.mcpctl)
    expect(mcpctl_path.exists(), f"mcpctl.py not found: {mcpctl_path}")
    report: dict[str, Any] = {
        "test": "M3 generic MCP CLI Dot validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {
            "os": platform.platform(),
            "python_version": platform.python_version(),
            "mcp_sdk_version": importlib.metadata.version("mcp"),
            "mcpctl": str(mcpctl_path.name),
        },
        "endpoint": endpoint,
        "results": {},
        "status": "FAIL",
    }
    with tempfile.TemporaryDirectory(prefix="dot-m3-cli-") as temporary_dir:
        work_dir = Path(temporary_dir)
        config_path = work_dir / "servers.json"
        cache_path = work_dir / "cache.json"
        writeJson(
            config_path,
            {
                "servers": {
                    "target": {
                        "endpoint": endpoint,
                        "token_env": "MCP_BEARER_TOKEN",
                        "timeout_seconds": 30,
                        "allow_localhost_http": is_local_http,
                        "cache_ttl_seconds": 300,
                    }
                }
            },
        )
        runner = DotCliRunner(config_path, cache_path, mcpctl_path, token)
        try:
            code, payload, _, _ = runner.run(["servers"])
            expect(code == 0 and payload["ok"] is True, "servers failed")
            expect(payload["servers"][0]["token_configured"] is True, "token not configured")
            report["results"]["servers"] = True
            print("[PASS] servers", file=sys.stderr)

            code, payload, _, _ = runner.run(["health", "target"])
            expect(code == 0 and payload["ok"] is True, "health failed")
            expect(payload["protocol_version"] == "2025-11-25", "unexpected protocol version")
            expect(payload["server_info"]["name"] == "Local MCP Test", "unexpected server info")
            expect(payload["tool_names"] == ["add", "echo", "get_server_info", "ping"], "unexpected tools")
            report["results"]["health"] = {"protocol_version": payload["protocol_version"], "tool_names": payload["tool_names"]}
            print("[PASS] health", file=sys.stderr)

            code, payload, _, _ = runner.run(["tools", "target"])
            expect(code == 0 and payload["ok"] is True and payload["source"] == "live", "tools live failed")
            expect(len(payload["tools"]) == 4 and all(isinstance(t.get("inputSchema"), dict) and isinstance(t.get("outputSchema"), dict) for t in payload["tools"]), "tools schema missing")
            code, payload, _, _ = runner.run(["tools", "target"])
            expect(code == 0 and payload["source"] == "cache", "tools cache hit failed")
            report["results"]["tools_and_cache"] = True
            print("[PASS] tools + cache", file=sys.stderr)

            code, payload, _, _ = runner.run(["schema", "target", "ping"])
            expect(code == 0 and payload["inputSchema"]["properties"]["message"]["type"] == "string" and payload["outputSchema"]["required"] == ["message", "server", "current_time"], "schema failed")
            code, payload, _, _ = runner.run(["schema", "target", "ping", "--refresh"])
            expect(code == 0 and payload["source"] == "live", "schema refresh failed")
            report["results"]["schema"] = True
            print("[PASS] schema + refresh", file=sys.stderr)

            code, payload, _, _ = runner.run(["call", "target", "ping", "--args", json.dumps({"message": "hello from Dot mcpctl"})])
            expect(code == 0 and payload["result"]["structuredContent"]["message"] == "hello from Dot mcpctl", "call ping failed")
            code, payload, _, _ = runner.run(["call", "target", "add", "--args", json.dumps({"a": 1.5, "b": 2.25})])
            expect(code == 0 and abs(payload["result"]["structuredContent"]["result"] - 3.75) < 1e-9, "call add failed")
            echo_payload = {"nested": {"items": [1, True, None, {"deep": "ok"}]}, "text": "Dot"}
            code, payload, _, _ = runner.run(["call", "target", "echo", "--args", json.dumps({"payload": echo_payload})])
            expect(code == 0 and payload["result"]["structuredContent"] == echo_payload, "call echo failed")
            code, payload, _, _ = runner.run(["call", "target", "get_server_info"])
            expect(code == 0 and payload["result"]["structuredContent"]["mcp_sdk_version"] == "2.3.0", "call get_server_info failed")
            report["results"]["four_tools_call"] = True
            print("[PASS] call four tools", file=sys.stderr)

            code, payload, _, _ = runner.run(["call", "target", "ping", "--args", json.dumps({})])
            expect(code == 4 and payload["error"]["type"] == "tool_validation_error", "schema validation error failed")
            code, payload, _, _ = runner.run(["call", "target", "unknown_tool"])
            expect(code == 4 and payload["error"]["type"] == "unknown_tool", "unknown tool error failed")
            code, payload, _, _ = runner.run(["call", "target", "ping"], env_overrides={"MCP_BEARER_TOKEN": "wrong-token-000000000000000000000000"})
            expect(code == 3 and payload["error"]["type"] == "http_error" and payload["error"]["details"]["status_code"] == 401, "wrong token error failed")
            report["results"]["error_classification"] = True
            print("[PASS] error classification (validation/unknown/http 401)", file=sys.stderr)

            batch_ok_path = work_dir / "batch-ok.json"
            writeJson(
                batch_ok_path,
                [
                    {"tool": "ping", "arguments": {"message": "dot-batch-1"}},
                    {"tool": "add", "arguments": {"a": 4, "b": 5}},
                    {"tool": "echo", "arguments": {"payload": {"index": 2}}},
                ],
            )
            code, payload, _, _ = runner.run(["batch", "target", str(batch_ok_path)])
            expect(code == 0 and payload["ok"] is True and payload["total"] == 3 and payload["executed"] == 3 and payload["handshake_count"] == 1, "batch serial failed")
            expect([item["index"] for item in payload["results"]] == [0, 1, 2], "batch order failed")
            expect(payload["results"][0]["result"]["structuredContent"]["message"] == "dot-batch-1", "batch item 0 mismatch")
            expect(abs(payload["results"][1]["result"]["structuredContent"]["result"] - 9.0) < 1e-9, "batch item 1 mismatch")
            expect(payload["results"][2]["result"]["structuredContent"] == {"index": 2}, "batch item 2 mismatch")
            report["results"]["batch_serial_order"] = True
            print("[PASS] batch serial order", file=sys.stderr)

            batch_fail_path = work_dir / "batch-fail.json"
            writeJson(
                batch_fail_path,
                [
                    {"tool": "ping", "arguments": {"message": "first"}},
                    {"tool": "ping", "arguments": {}},
                    {"tool": "add", "arguments": {"a": 1, "b": 2}},
                ],
            )
            code, payload, _, _ = runner.run(["batch", "target", str(batch_fail_path)])
            expect(code == 4 and payload["ok"] is False and payload["executed"] == 2 and payload["stopped_on_error"] is True, "batch fail semantics failed")
            expect(payload["results"][1]["error"]["type"] == "tool_validation_error" and payload["results"][2].get("skipped") is True, "batch failure item mismatch")
            report["results"]["batch_failure_semantics"] = True
            print("[PASS] batch stops on error/skips remaining", file=sys.stderr)

            code, payload, _, _ = runner.run(["batch", "target", str(batch_ok_path), "--concurrency", "3"])
            expect(code == 0 and payload["ok"] is True and payload["concurrency"] == 3 and [i["index"] for i in payload["results"]] == [0, 1, 2], "batch read-only concurrency failed")
            report["results"]["batch_read_only_concurrency"] = True
            print("[PASS] batch read-only concurrency", file=sys.stderr)

            independent_trials: list[dict[str, Any]] = []
            batch_trials: list[dict[str, Any]] = []
            operations_count = args.operations
            trials = args.trials
            compare_batch_path = work_dir / "compare-batch.json"
            writeJson(compare_batch_path, [{"tool": "ping", "arguments": {"message": f"compare-{index}"}} for index in range(operations_count)])
            for trial in range(trials):
                started_at = time.perf_counter()
                handshakes = 0
                for index in range(operations_count):
                    code, payload, _, _ = runner.run(["call", "target", "ping", "--args", json.dumps({"message": f"compare-{index}"})])
                    expect(code == 0 and payload["ok"] is True, "independent CLI call failed")
                    handshakes += int(payload["handshake_count"])
                independent_ms = round((time.perf_counter() - started_at) * 1000.0, 2)
                started_at = time.perf_counter()
                code, payload, _, _ = runner.run(["batch", "target", str(compare_batch_path)])
                expect(code == 0 and payload["ok"] is True, "batch comparison failed")
                batch_ms = round((time.perf_counter() - started_at) * 1000.0, 2)
                independent_trials.append({"trial": trial + 1, "total_ms": independent_ms, "handshakes": handshakes, "processes": operations_count})
                batch_trials.append({"trial": trial + 1, "total_ms": batch_ms, "handshakes": int(payload["handshake_count"]), "processes": 1})
            independent_mean = round(sum(item["total_ms"] for item in independent_trials) / trials, 2)
            batch_mean = round(sum(item["total_ms"] for item in batch_trials) / trials, 2)
            report["comparison"] = {
                "operation_count": operations_count,
                "trials": trials,
                "independent": {"trials": independent_trials, "mean_total_ms": independent_mean},
                "batch": {"trials": batch_trials, "mean_total_ms": batch_mean},
                "mean_speedup_ratio": round(independent_mean / batch_mean, 2) if batch_mean > 0 else None,
                "notes": ["Independent calls include Dot-side Python startup and one MCP initialize per call; batch uses one process/session/handshake."],
            }
            report["results"]["cli_vs_batch_comparison"] = True
            print(f"[PASS] Dot independent vs batch: {operations_count} ops, independent {independent_mean} ms vs batch {batch_mean} ms", file=sys.stderr)

            for output in runner.outputs:
                expect(token not in output, "token leaked into CLI output")
            expect(token not in cache_path.read_text(encoding="utf-8"), "token leaked into cache file")
            report["results"]["no_credential_leak"] = True
            report["status"] = "PASS"
            return report
        except Exception as exc:
            report["error"] = f"{type(exc).__name__}: {exc}"
            raise


def parseArguments() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Dot-side M3 mcpctl command validation and comparison.")
    parser.add_argument("--url", default=os.environ.get("MCP_ENDPOINT", ""))
    parser.add_argument("--mcpctl", default=str(default_mcpctl))
    parser.add_argument("--trials", type=int, default=3)
    parser.add_argument("--operations", type=int, default=8)
    return parser.parse_args()


def main() -> int:
    args = parseArguments()
    try:
        report = runTests(args)
        print(json.dumps(report, ensure_ascii=False, separators=(",", ":")))
        return 0
    except Exception as exc:
        error_report = {
            "test": "M3 generic MCP CLI Dot validation",
            "timestamp_utc": datetime.now(timezone.utc).isoformat(),
            "status": "FAIL",
            "error": f"{type(exc).__name__}: {exc}",
        }
        print(json.dumps(error_report, ensure_ascii=False, separators=(",", ":")))
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
