from __future__ import annotations

import contextvars
import math
import secrets
import threading
import time
from dataclasses import dataclass, field
from typing import Any

kMinLeaseTtlSeconds = 5
kMaxLeaseTtlSeconds = 300
kDefaultLeaseTtlSeconds = 60


@dataclass(frozen=True)
class AgentIdentity:
    agent_id: str
    role: str
    token: str


@dataclass(frozen=True)
class AgentContext:
    agent_id: str
    role: str


current_agent_context: contextvars.ContextVar[AgentContext | None] = contextvars.ContextVar("mcp_agent_context", default=None)


def getCurrentAgentContext() -> AgentContext:
    context = current_agent_context.get()
    return context if context is not None else AgentContext(agent_id="local", role="single")


class LeaseError(RuntimeError):
    def __init__(self, code: str, message: str, details: dict[str, Any] | None = None) -> None:
        super().__init__(message)
        self.code = code
        self.message = message
        self.details = details or {}


@dataclass
class SceneLease:
    scene_guid: str
    lease_id: str
    holder_agent_id: str
    holder_role: str
    acquired_at_monotonic: float
    expires_at_monotonic: float
    baseline_scene_revision: int
    owned_post_revisions: list[int] = field(default_factory=list)
    owned_revisions: list[tuple[int, int]] = field(default_factory=list)
    redone_stack: list[tuple[int, int]] = field(default_factory=list)


class SceneLeaseManager:
    def __init__(self) -> None:
        self._lock = threading.RLock()
        self._leases: dict[str, SceneLease] = {}
        self._retired_leases: dict[str, tuple[str, str]] = {}

    @staticmethod
    def clampTtl(ttl_seconds: int | float | None) -> int:
        if ttl_seconds is None:
            return kDefaultLeaseTtlSeconds
        try:
            value = int(ttl_seconds)
        except (TypeError, ValueError):
            return kDefaultLeaseTtlSeconds
        return max(kMinLeaseTtlSeconds, min(kMaxLeaseTtlSeconds, value))

    @staticmethod
    def now() -> float:
        return time.monotonic()

    def _retireLocked(self, lease: SceneLease, reason: str) -> None:
        self._retired_leases[lease.lease_id] = (lease.scene_guid, reason)
        self._leases.pop(lease.scene_guid, None)

    def _pruneLocked(self, now: float) -> None:
        for lease in list(self._leases.values()):
            if now >= lease.expires_at_monotonic:
                self._retireLocked(lease, "expired")

    def _retiredReasonLocked(self, scene_guid: str, lease_id: str) -> str | None:
        retired = self._retired_leases.get(lease_id)
        if retired is not None and retired[0] == scene_guid:
            return retired[1]
        return None

    def _viewLocked(self, lease: SceneLease) -> dict[str, Any]:
        now = self.now()
        remaining = max(0.0, lease.expires_at_monotonic - now)
        return {
            "scene_guid": lease.scene_guid,
            "lease_id": lease.lease_id,
            "holder_agent_id": lease.holder_agent_id,
            "holder_role": lease.holder_role,
            "baseline_scene_revision": lease.baseline_scene_revision,
            "ttl_seconds": int(round(remaining)),
            "remaining_ttl_seconds": round(remaining, 3),
            "retry_after_seconds": max(1, math.ceil(remaining)) if remaining > 0 else 0,
            "owned_revision_count": len(lease.owned_revisions),
        }

    def acquire(
        self,
        scene_guid: str,
        agent_id: str,
        role: str,
        ttl_seconds: int | float | None,
        baseline_scene_revision: int,
    ) -> tuple[SceneLease, dict[str, Any]]:
        if role != "builder":
            raise LeaseError("permission_denied", "Only builder agents may acquire a scene write lease")
        ttl = self.clampTtl(ttl_seconds)
        with self._lock:
            now = self.now()
            self._pruneLocked(now)
            existing = self._leases.get(scene_guid)
            if existing is not None:
                if existing.holder_agent_id == agent_id:
                    existing.expires_at_monotonic = now + ttl
                    return existing, self._viewLocked(existing)
                remaining = max(1, math.ceil(existing.expires_at_monotonic - now))
                raise LeaseError(
                    "lock_held",
                    f"Scene write lease is held by {existing.holder_agent_id}; retry_after_seconds={remaining}",
                    {
                        "scene_guid": scene_guid,
                        "holder_agent_id": existing.holder_agent_id,
                        "retry_after_seconds": remaining,
                    },
                )
            lease = SceneLease(
                scene_guid=scene_guid,
                lease_id=secrets.token_urlsafe(16),
                holder_agent_id=agent_id,
                holder_role=role,
                acquired_at_monotonic=now,
                expires_at_monotonic=now + ttl,
                baseline_scene_revision=baseline_scene_revision,
            )
            self._leases[scene_guid] = lease
            return lease, self._viewLocked(lease)

    def renew(self, scene_guid: str, lease_id: str, agent_id: str, ttl_seconds: int | float | None) -> tuple[SceneLease, dict[str, Any]]:
        ttl = self.clampTtl(ttl_seconds)
        with self._lock:
            now = self.now()
            self._pruneLocked(now)
            lease = self._leases.get(scene_guid)
            retired_reason = self._retiredReasonLocked(scene_guid, lease_id)
            if retired_reason == "expired":
                raise LeaseError("lock_expired", "Scene write lease has expired", {"scene_guid": scene_guid})
            if lease is None:
                raise LeaseError("lock_expired", "Scene write lease does not exist or has expired", {"scene_guid": scene_guid})
            if lease.lease_id != lease_id:
                if lease.holder_agent_id != agent_id:
                    raise LeaseError("lock_mismatch", "lease_id does not match the current scene lease", {"scene_guid": scene_guid})
                raise LeaseError("lock_mismatch", "lease_id does not match the current scene lease", {"scene_guid": scene_guid})
            if lease.holder_agent_id != agent_id:
                raise LeaseError("lock_mismatch", "Only the current lease holder may renew the lease", {"scene_guid": scene_guid})
            lease.expires_at_monotonic = now + ttl
            return lease, self._viewLocked(lease)

    def release(self, scene_guid: str, lease_id: str, agent_id: str) -> dict[str, Any]:
        with self._lock:
            now = self.now()
            self._pruneLocked(now)
            lease = self._leases.get(scene_guid)
            retired_reason = self._retiredReasonLocked(scene_guid, lease_id)
            if retired_reason is not None:
                raise LeaseError("lock_expired", "Scene write lease is no longer active", {"scene_guid": scene_guid})
            if lease is None:
                raise LeaseError("lock_expired", "Scene write lease does not exist or has expired", {"scene_guid": scene_guid})
            if lease.lease_id != lease_id:
                raise LeaseError("lock_mismatch", "lease_id does not match the current scene lease", {"scene_guid": scene_guid})
            if lease.holder_agent_id != agent_id:
                raise LeaseError("lock_mismatch", "Only the current lease holder may release the lease", {"scene_guid": scene_guid})
            self._retireLocked(lease, "released")
            return {"scene_guid": scene_guid, "released": True, "agent_id": agent_id, "role": lease.holder_role}

    def getStatus(self, scene_guid: str) -> dict[str, Any]:
        with self._lock:
            now = self.now()
            self._pruneLocked(now)
            lease = self._leases.get(scene_guid)
            if lease is None:
                return {
                    "scene_guid": scene_guid,
                    "locked": False,
                    "holder_agent_id": "",
                    "holder_role": "",
                    "remaining_ttl_seconds": 0.0,
                    "retry_after_seconds": 0,
                    "owned_revision_count": 0,
                }
            remaining = max(0.0, lease.expires_at_monotonic - now)
            return {
                "scene_guid": scene_guid,
                "locked": True,
                "holder_agent_id": lease.holder_agent_id,
                "holder_role": lease.holder_role,
                "remaining_ttl_seconds": round(remaining, 3),
                "retry_after_seconds": max(1, math.ceil(remaining)) if remaining > 0 else 0,
                "baseline_scene_revision": lease.baseline_scene_revision,
                "owned_revision_count": len(lease.owned_revisions),
            }

    def getActiveLease(self, scene_guid: str) -> SceneLease | None:
        with self._lock:
            self._pruneLocked(self.now())
            return self._leases.get(scene_guid)

    def validateWrite(self, scene_guid: str, lease_id: str | None, agent_id: str) -> SceneLease:
        if not lease_id:
            raise LeaseError("lock_required", "A valid scene write lease_id is required", {"scene_guid": scene_guid})
        with self._lock:
            now = self.now()
            self._pruneLocked(now)
            lease = self._leases.get(scene_guid)
            retired_reason = self._retiredReasonLocked(scene_guid, lease_id)
            if retired_reason == "expired":
                raise LeaseError("lock_expired", "Scene write lease has expired", {"scene_guid": scene_guid})
            if lease is None:
                if retired_reason is not None:
                    raise LeaseError("lock_expired", "Scene write lease is no longer active", {"scene_guid": scene_guid})
                raise LeaseError("lock_required", "No active scene write lease exists", {"scene_guid": scene_guid})
            if lease.lease_id == lease_id:
                if lease.holder_agent_id != agent_id:
                    remaining = max(1, math.ceil(max(0.0, lease.expires_at_monotonic - now)))
                    raise LeaseError(
                        "lock_held",
                        f"Scene write lease is held by {lease.holder_agent_id}; retry_after_seconds={remaining}",
                        {
                            "scene_guid": scene_guid,
                            "holder_agent_id": lease.holder_agent_id,
                            "retry_after_seconds": remaining,
                        },
                    )
                return lease
            if lease.holder_agent_id != agent_id:
                remaining = max(1, math.ceil(max(0.0, lease.expires_at_monotonic - now)))
                raise LeaseError(
                    "lock_held",
                    f"Scene write lease is held by {lease.holder_agent_id}; retry_after_seconds={remaining}",
                    {
                        "scene_guid": scene_guid,
                        "holder_agent_id": lease.holder_agent_id,
                        "retry_after_seconds": remaining,
                    },
                )
            raise LeaseError("lock_mismatch", "lease_id does not match the active scene lease", {"scene_guid": scene_guid})

    def recordRevision(self, scene_guid: str, lease_id: str, pre_revision: int, post_revision: int) -> bool:
        with self._lock:
            lease = self._leases.get(scene_guid)
            if lease is None or lease.lease_id != lease_id:
                return False
            lease.owned_revisions.append((pre_revision, post_revision))
            lease.owned_post_revisions.append(post_revision)
            lease.redone_stack.clear()
            return True

    def precheckUndo(self, scene_guid: str, lease_id: str, agent_id: str, current_revision: int) -> tuple[int, int]:
        self.validateWrite(scene_guid, lease_id, agent_id)
        with self._lock:
            lease = self._leases.get(scene_guid)
            if lease is None or lease.lease_id != lease_id:
                raise LeaseError("lock_expired", "Scene write lease is no longer active", {"scene_guid": scene_guid})
            if not lease.owned_revisions or lease.owned_revisions[-1][1] != current_revision:
                details: dict[str, Any] = {"scene_guid": scene_guid, "current_revision": current_revision}
                if lease.owned_revisions:
                    details["owned_top_post_revision"] = lease.owned_revisions[-1][1]
                raise LeaseError(
                    "undo_ownership_conflict",
                    "The top Editor undo entry is not owned by the current scene write lease",
                    details,
                )
            return lease.owned_revisions[-1]

    def recordUndoSuccess(self, scene_guid: str, lease_id: str) -> bool:
        with self._lock:
            lease = self._leases.get(scene_guid)
            if lease is None or lease.lease_id != lease_id or not lease.owned_revisions:
                return False
            pair = lease.owned_revisions.pop()
            if lease.owned_post_revisions:
                lease.owned_post_revisions.pop()
            lease.redone_stack.append(pair)
            return True

    def precheckRedo(self, scene_guid: str, lease_id: str, agent_id: str) -> tuple[int, int]:
        self.validateWrite(scene_guid, lease_id, agent_id)
        with self._lock:
            lease = self._leases.get(scene_guid)
            if lease is None or lease.lease_id != lease_id:
                raise LeaseError("lock_expired", "Scene write lease is no longer active", {"scene_guid": scene_guid})
            if not lease.redone_stack:
                raise LeaseError("undo_ownership_conflict", "No redo entry is owned by the current scene write lease", {"scene_guid": scene_guid})
            return lease.redone_stack[-1]

    def recordRedoSuccess(self, scene_guid: str, lease_id: str, pre_revision: int, post_revision: int) -> bool:
        with self._lock:
            lease = self._leases.get(scene_guid)
            if lease is None or lease.lease_id != lease_id or not lease.redone_stack:
                return False
            lease.redone_stack.pop()
            lease.owned_revisions.append((pre_revision, post_revision))
            lease.owned_post_revisions.append(post_revision)
            return True
