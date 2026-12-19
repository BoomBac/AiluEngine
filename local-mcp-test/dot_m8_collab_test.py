from __future__ import annotations

import argparse
import asyncio
import importlib.metadata
import json
import os
import platform
import sys
import time
from datetime import datetime, timezone
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def loadToken(name: str) -> str:
    token = os.environ.get(name, "").strip()
    if len(token.encode("utf-8")) < 32:
        raise RuntimeError(f"{name} must be injected at runtime with at least 32 bytes.")
    return token


def errorCode(result: Any) -> str | None:
    payload = result.structured_content if isinstance(result.structured_content, dict) else {}
    error = payload.get("error")
    if isinstance(error, dict):
        return error.get("code")
    return None


async def callAs(endpoint: str, token: str, calls: list[tuple[str, dict[str, Any]]]) -> list[dict[str, Any]]:
    headers = {"Authorization": f"Bearer {token}"}
    results: list[dict[str, Any]] = []
    async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(90.0)) as client:
        async with streamable_http_client(endpoint, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="dot-m8-collab-test", version="0.1.0")) as session:
                await session.initialize()
                for tool, arguments in calls:
                    started = time.perf_counter()
                    result = await session.call_tool(tool, arguments)
                    elapsed = round((time.perf_counter() - started) * 1000.0, 3)
                    results.append(
                        {
                            "tool": tool,
                            "is_error": bool(result.is_error),
                            "error_code": errorCode(result),
                            "structured": result.structured_content if isinstance(result.structured_content, dict) else {},
                            "elapsed_ms": elapsed,
                        }
                    )
    return results


async def runTest(endpoint: str, observerToken: str, builder1Token: str, builder2Token: str) -> dict[str, Any]:
    report: dict[str, Any] = {
        "test": "M8 multi-agent roles, lease and undo ownership Dot capability check",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {
            "os": platform.platform(),
            "python_version": platform.python_version(),
            "mcp_sdk_version": importlib.metadata.version("mcp"),
        },
        "endpoint": endpoint,
        "results": {},
        "native_subagents_verified": False,
        "known_follow_up": "Dot native independent sub-agent credential injection remains unverified unless product provides separate secure token injection.",
        "status": "FAIL",
    }
    started_at = time.perf_counter()
    observerCalls = await callAs(
        endpoint,
        observerToken,
        [
            ("ailu_acquire_scene_lock", {"scene_guid": "probe"}),
            ("ailu_create_entity", {"name": "DotM8ObserverDenied"}),
        ],
    )
    state_calls = await callAs(endpoint, builder1Token, [("ailu_get_state", {})])
    expect(not state_calls[0]["is_error"], f"builder get_state failed: {state_calls[0]}")
    scene_guid = str(state_calls[0]["structured"].get("scene_guid", ""))
    expect(scene_guid, "missing active scene_guid")
    observerLock = await callAs(endpoint, observerToken, [("ailu_acquire_scene_lock", {"scene_guid": scene_guid})])
    expect(observerLock[0]["is_error"] is True and observerLock[0]["error_code"] == "permission_denied", f"observer lock should be denied: {observerLock[0]}")
    observerWrite = await callAs(endpoint, observerToken, [("ailu_create_entity", {"name": "DotM8ObserverDenied"})])
    expect(observerWrite[0]["is_error"] is True and observerWrite[0]["error_code"] == "permission_denied", f"observer write should be denied: {observerWrite[0]}")
    print("[PASS] observer role denied lock/write", file=sys.stderr)

    lockResult = await callAs(endpoint, builder1Token, [("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})])
    expect(not lockResult[0]["is_error"], f"builder1 acquire failed: {lockResult[0]}")
    lease_id = str(lockResult[0]["structured"].get("lease_id", ""))
    expect(lease_id, "missing lease_id")
    heldResult = await callAs(endpoint, builder2Token, [("ailu_acquire_scene_lock", {"scene_guid": scene_guid, "ttl_seconds": 60})])
    expect(heldResult[0]["is_error"] is True and heldResult[0]["error_code"] == "lock_held", f"builder2 should be lock_held: {heldResult[0]}")
    noLeaseWrite = await callAs(endpoint, builder2Token, [("ailu_create_entity", {"name": "DotM8NoLease"})])
    expect(noLeaseWrite[0]["is_error"] is True and noLeaseWrite[0]["error_code"] == "lock_required", f"builder2 write should require lock: {noLeaseWrite[0]}")
    print("[PASS] role token switching + lease mutual exclusion", file=sys.stderr)

    createResult = await callAs(endpoint, builder1Token, [("ailu_create_entity", {"name": "DotM8TokenSwitch", "lease_id": lease_id})])
    expect(not createResult[0]["is_error"], f"builder1 create failed: {createResult[0]}")
    currentState = await callAs(endpoint, builder1Token, [("ailu_get_state", {})])
    createdGuid = str(createResult[0]["structured"].get("entity_guid", ""))
    lockState = await callAs(endpoint, observerToken, [("ailu_get_scene_lock_status", {"scene_guid": scene_guid})])
    expect(lockState[0]["structured"].get("locked") is True and "lease_id" not in lockState[0]["structured"], "lock status contract mismatch")
    undoResult = await callAs(endpoint, builder1Token, [("ailu_undo", {"lease_id": lease_id})])
    expect(not undoResult[0]["is_error"], f"builder1 undo failed: {undoResult[0]}")
    releaseResult = await callAs(endpoint, builder1Token, [("ailu_release_scene_lock", {"scene_guid": scene_guid, "lease_id": lease_id})])
    expect(not releaseResult[0]["is_error"], f"builder1 release failed: {releaseResult[0]}")
    report["results"]["role_and_lock"] = {
        "observer_denied": True,
        "builder2_lock_held": True,
        "builder2_lock_required": True,
        "lock_status_no_lease_id": True,
        "created_guid": createdGuid,
        "unlocked_after_release": True,
        "state_revision": currentState[0]["structured"].get("scene_revision"),
    }
    report["results"]["evidence_scope"] = "single Dot cloud client switching three role tokens; native independent sub-agent processes not claimed"
    report["elapsed_ms"] = round((time.perf_counter() - started_at) * 1000.0, 3)
    report["status"] = "PASS"
    return report


def main() -> int:
    parser = argparse.ArgumentParser(description="M8 Dot-side multi-role lease/ownership validation.")
    parser.add_argument("--url", default=os.environ.get("MCP_ENDPOINT", ""))
    args = parser.parse_args()
    try:
        endpoint = args.url or os.environ.get("MCP_ENDPOINT", "").strip()
        if not endpoint:
            raise RuntimeError("Missing --url or MCP_ENDPOINT")
        report = asyncio.run(
            runTest(
                endpoint,
                loadToken("MCP_OBSERVER_TOKEN"),
                loadToken("MCP_BUILDER1_TOKEN"),
                loadToken("MCP_BUILDER2_TOKEN"),
            )
        )
        print(json.dumps(report, ensure_ascii=True, separators=(",", ":")))
        return 0
    except Exception as exc:
        message = str(exc)
        for name in ("MCP_OBSERVER_TOKEN", "MCP_BUILDER1_TOKEN", "MCP_BUILDER2_TOKEN"):
            token = os.environ.get(name, "").strip()
            if token:
                message = message.replace(token, "<redacted>")
        print(json.dumps({"test": "M8 Dot capability check", "status": "FAIL", "error": f"{type(exc).__name__}: {message}"}, ensure_ascii=True), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
