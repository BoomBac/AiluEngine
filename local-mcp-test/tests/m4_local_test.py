from __future__ import annotations

import hashlib
import json
import os
import platform
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import zipfile
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

project_root = Path(__file__).resolve().parent.parent
reports_dir = project_root / "reports"
default_report_out = reports_dir / "m4-local-failure-modes.json"


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def sha256File(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as input_file:
        while True:
            chunk = input_file.read(65536)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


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


def runPowershell(script_name: str, *script_args: str, capture_output: bool = True, timeout: int = 180) -> subprocess.CompletedProcess[str]:
    command = ["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", str(project_root / script_name), *script_args]
    if not capture_output:
        completed = subprocess.run(command, cwd=project_root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout, check=False)
        return subprocess.CompletedProcess(command, completed.returncode, "", "")
    return subprocess.run(command, cwd=project_root, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, check=False)


def runMcpctl(mcpctl_path: Path, config_path: Path, cache_path: Path, token: str, args: list[str], timeout: int = 60) -> tuple[int, dict[str, Any], float]:
    environment = os.environ.copy()
    environment["MCP_BEARER_TOKEN"] = token
    command = [sys.executable, str(mcpctl_path), "--config", str(config_path), "--cache-file", str(cache_path), *args]
    started_at = time.perf_counter()
    process = subprocess.run(command, cwd=project_root, env=environment, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, check=False)
    elapsed_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
    payload = json.loads(process.stdout)
    return process.returncode, payload, elapsed_ms


def main() -> int:
    report: dict[str, Any] = {
        "test": "M4 local reusable package restore, expired config, revoked token",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {"os": platform.platform(), "python_version": platform.python_version()},
        "results": {},
        "status": "FAIL",
    }
    work_dir = Path(tempfile.mkdtemp(prefix="m4-local-test-"))
    server_started = False
    try:
        package_report = json.loads((reports_dir / "m4-package-manifest.json").read_text(encoding="utf-8"))
        archive_path = Path(package_report["archive"]["path"])
        expected_archive_sha = package_report["archive"]["sha256"]
        actual_archive_sha = sha256File(archive_path)
        expect(actual_archive_sha == expected_archive_sha, "archive sha256 mismatch")
        restore_started = time.perf_counter()
        extract_dir = work_dir / "restored"
        with zipfile.ZipFile(archive_path) as archive:
            archive.extractall(extract_dir)
        package_dir = extract_dir / f"{package_report['package_name']}-{package_report['package_version']}"
        manifest = json.loads((package_dir / "manifest.json").read_text(encoding="utf-8"))
        for entry in manifest["files"]:
            path = package_dir / entry["path"]
            expect(path.exists() and path.stat().st_size == int(entry["size"]) and sha256File(path) == entry["sha256"], f"restored file mismatch: {entry['path']}")
        restore_ms = round((time.perf_counter() - restore_started) * 1000.0, 3)
        report["results"]["archive_and_manifest_restore"] = {
            "archive_sha256": actual_archive_sha,
            "files_verified": len(manifest["files"]),
            "restore_verify_ms": restore_ms,
        }
        print("[PASS] package archive SHA-256 and restored manifest verified")

        expect(not (project_root / "runtime" / "state.json").exists(), "service already running")
        expect(not isPortOpen(8765), "port 8765 already in use")
        start_result = runPowershell("start.ps1", "-NoTunnel", capture_output=False)
        expect(start_result.returncode == 0, "start.ps1 -NoTunnel failed")
        server_started = True
        token_one = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
        config_path = work_dir / "servers.json"
        config_path.write_text(
            json.dumps(
                {
                    "servers": {
                        "target": {
                            "endpoint": "http://127.0.0.1:8765/mcp",
                            "token_env": "MCP_BEARER_TOKEN",
                            "timeout_seconds": 10,
                            "allow_localhost_http": True,
                            "cache_ttl_seconds": 300,
                        }
                    }
                }
            ),
            encoding="utf-8",
        )
        cache_path = work_dir / "cache.json"
        restored_mcpctl = package_dir / "mcpctl.py"
        code, payload, elapsed_ms = runMcpctl(restored_mcpctl, config_path, cache_path, token_one, ["health", "target"])
        expect(code == 0 and payload.get("ok") is True, f"restored package health failed: {payload}")
        report["results"]["restored_package_health"] = {"ok": True, "elapsed_ms": elapsed_ms, "protocol_version": payload["protocol_version"]}
        print("[PASS] restored package mcpctl health against local server")

        stop_result = runPowershell("stop.ps1", capture_output=True)
        expect(stop_result.returncode == 0, "stop.ps1 failed")
        server_started = False
        waitPort(8765, False)
        code, payload, elapsed_ms = runMcpctl(restored_mcpctl, config_path, cache_path, token_one, ["health", "target"], timeout=30)
        expect(code == 3 and payload.get("ok") is False, f"expired config should fail with exit 3: {payload}")
        error_type = payload["error"]["type"]
        expect(error_type in {"connection_error", "timeout", "http_error", "protocol_error"}, f"unexpected expired config error type: {error_type}")
        report["results"]["expired_config_failure"] = {"exit_code": code, "error_type": error_type, "elapsed_ms": elapsed_ms}
        print(f"[PASS] expired config fails explicitly: exit={code} type={error_type}")

        start_second = runPowershell("start.ps1", "-NoTunnel", capture_output=False)
        expect(start_second.returncode == 0, "second start.ps1 -NoTunnel failed")
        server_started = True
        token_two = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
        expect(token_two != token_one, "token not rotated")
        code, payload, elapsed_ms = runMcpctl(restored_mcpctl, config_path, cache_path, token_one, ["health", "target"])
        expect(code == 3 and payload["error"]["type"] == "http_error" and payload["error"]["details"]["status_code"] == 401, f"revoked token did not produce HTTP 401: {payload}")
        report["results"]["revoked_token_failure"] = {"exit_code": code, "error_type": "http_error", "status_code": 401, "elapsed_ms": elapsed_ms}
        print("[PASS] revoked token fails explicitly with HTTP 401")
        code, payload, elapsed_ms = runMcpctl(restored_mcpctl, config_path, cache_path, token_two, ["health", "target"])
        expect(code == 0 and payload.get("ok") is True, "new token after rotation failed")
        report["results"]["new_token_after_rotation"] = {"ok": True, "elapsed_ms": elapsed_ms}
        report["status"] = "PASS"
        return 0
    except Exception as exc:
        report["error"] = f"{type(exc).__name__}: {exc}"
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
        return 1
    finally:
        if server_started or (project_root / "runtime" / "state.json").exists():
            runPowershell("stop.ps1", capture_output=False)
        shutil.rmtree(work_dir, ignore_errors=True)
        output_path = Path(default_report_out)
        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"Report: {output_path}")


if __name__ == "__main__":
    sys.exit(main())
