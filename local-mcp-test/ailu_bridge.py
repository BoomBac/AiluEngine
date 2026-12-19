from __future__ import annotations

import asyncio
import base64
import binascii
import contextvars
import hashlib
import json
import os
import re
import secrets
import shutil
import threading
import time
import uuid
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path
from typing import Annotated, Any, Literal

from mcp.server.mcpserver.exceptions import ToolError
from mcp.types import CallToolResult, ImageContent, TextContent, ToolAnnotations
from pydantic import BaseModel, ConfigDict, Field

from ailu_pipe_client import AiluPipeClient, AiluPipeError, resolveProjectRoot
from lease_manager import AgentContext, LeaseError, SceneLease, SceneLeaseManager, getCurrentAgentContext

kWriteDisabledMessage = "Write access is disabled (MCP_AILU_ALLOW_WRITE!=1)"
kCaptureDisabledMessage = "Capture access is disabled (MCP_AILU_ALLOW_CAPTURE!=1)"
kAssetWriteDisabledMessage = "Asset write access is disabled (MCP_AILU_ALLOW_ASSET_WRITE!=1)"
kTransformComponentType = "Ailu.ECS.TransformComponent"
kOutputSchema = {"type": "object", "additionalProperties": True}
kCaptureDefaultWidth = 640
kCaptureDefaultHeight = 360
kCaptureMinDimension = 8
kCaptureMaxWidth = 1280
kCaptureMaxHeight = 720
kCaptureDefaultMaxBytes = 1048576
kCaptureHardMaxBytes = 2097152
kCaptureTimeoutSeconds = 15.0
kPngSignature = b"\x89PNG\r\n\x1a\n"
kUploadStagingRootName = "Staging"
kUploadStagingUriPrefix = "project://Staging/"
kUploadMaxFiles = 80
kUploadMaxTotalBytes = 128 * 1024 * 1024
kUploadMaxFileBytes = 64 * 1024 * 1024
kUploadMaxGltfBytes = 16 * 1024 * 1024
kUploadMaxChunkBytes = 192 * 1024
kUploadMaxPathLength = 512
kUploadModelExtensions = {".gltf", ".glb"}
kUploadAllowedExtensions = {".gltf", ".glb", ".bin", ".png", ".jpg", ".jpeg", ".json"}
kUploadMaxActiveSessions = 16
kUploadIdPattern = re.compile(r"^[A-Za-z0-9_-]{4,64}$")
kReservedWindowsNames = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4", "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3", "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"}

readOnlyAnnotations = ToolAnnotations(readOnlyHint=True, destructiveHint=False, openWorldHint=False)
readOnlyIdempotentAnnotations = ToolAnnotations(readOnlyHint=True, destructiveHint=False, idempotentHint=True, openWorldHint=False)
writeAnnotations = ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)
captureAnnotations = ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)
lockAnnotations = ToolAnnotations(readOnlyHint=False, destructiveHint=False, openWorldHint=False)

kWriteToolNames = {
    "ailu_create_entity",
    "ailu_delete_entity",
    "ailu_rename_entity",
    "ailu_reparent_entity",
    "ailu_add_component",
    "ailu_remove_component",
    "ailu_set_property",
    "ailu_place_mesh",
    "ailu_instantiate_prefab",
    "ailu_apply_transaction",
    "ailu_undo",
    "ailu_redo",
    "ailu_recipe_apply",
    "ailu_set_scene_camera",
    "ailu_upload_begin",
    "ailu_upload_chunk",
    "ailu_upload_finish",
    "ailu_upload_cleanup",
    "ailu_asset_import_gltf",
}
kLockToolNames = {
    "ailu_acquire_scene_lock",
    "ailu_renew_scene_lock",
    "ailu_release_scene_lock",
}


@dataclass
class ToolAuditState:
    tool: str
    action_kind: str
    scene_guid: str = ""
    lease_id: str = ""
    pre_revision: int | None = None
    post_revision: int | None = None


current_tool_audit: contextvars.ContextVar[ToolAuditState | None] = contextvars.ContextVar("mcp_tool_audit", default=None)


def getCurrentAuditState(tool: str = "", actionKind: str = "read") -> ToolAuditState:
    state = current_tool_audit.get()
    return state if state is not None else ToolAuditState(tool=tool, action_kind=actionKind)


def extractErrorCodeFromResult(result: CallToolResult) -> str:
    if isinstance(result.structured_content, dict):
        error = result.structured_content.get("error")
        if isinstance(error, dict) and error.get("code"):
            return str(error["code"])
    return "tool_error"


def extractErrorCodeFromText(text: str) -> str:
    lowered = text.lower()
    if "write access is disabled" in lowered:
        return "write_disabled"
    if "capture access is disabled" in lowered:
        return "capture_disabled"
    for candidate in (
        "lock_required",
        "lock_expired",
        "lock_held",
        "lock_mismatch",
        "undo_ownership_conflict",
        "permission_denied",
        "transport_error",
        "request_timeout",
        "invalid_argument",
        "validation_error",
    ):
        if candidate in lowered:
            return candidate
    return "tool_error"


class TransactionOperationInput(BaseModel):
    model_config = ConfigDict(extra="forbid")

    operation: Annotated[str, Field(min_length=1, description="Transaction operation name, e.g. scene.create_entity.")]
    temporary_id: Annotated[str | None, Field(min_length=1, description="Optional identifier referenced later as $id.")] = None
    arguments: Annotated[dict[str, Any], Field(default_factory=dict, description="Operation-specific arguments.")]


class UploadFileInput(BaseModel):
    model_config = ConfigDict(extra="forbid")

    path: Annotated[str, Field(min_length=1, max_length=kUploadMaxPathLength, description="Relative POSIX path inside the staging upload directory (one .gltf or .glb model plus optional dependencies).")]
    size_bytes: Annotated[int, Field(ge=1, le=kUploadMaxFileBytes, description="Declared exact byte size of the file.")]
    sha256: Annotated[str, Field(min_length=64, max_length=64, description="Lowercase hex SHA-256 of the complete file.")]


@dataclass
class UploadFileState:
    relative_path: str
    size_bytes: int
    expected_sha256: str
    received_bytes: int = 0
    hasher: Any = field(default_factory=hashlib.sha256)
    system_path: Path | None = None


@dataclass
class UploadSession:
    upload_id: str
    staging_dir: Path
    files: dict[str, UploadFileState]
    created_at: float
    finished: bool = False


def resolveProjectAssetDirectory(project_root: Path) -> Path:
    for descriptor in sorted(project_root.glob("*.ailuproject")):
        try:
            payload = json.loads(descriptor.read_text(encoding="utf-8"))
        except (OSError, UnicodeDecodeError, json.JSONDecodeError):
            continue
        raw = str(payload.get("_asset_directory") or "Assets").strip()
        if not raw:
            continue
        candidate = Path(raw)
        if candidate.is_absolute() or ".." in candidate.parts or "\\" in raw or ":" in raw:
            continue
        return candidate
    return Path("Assets")


def validateUploadRelativePath(relative_path: str) -> str | None:
    if not isinstance(relative_path, str) or not relative_path or len(relative_path) > kUploadMaxPathLength:
        return "upload path is empty or too long"
    if "\\" in relative_path:
        return "upload path must use forward slashes"
    if relative_path.startswith("/") or re.match(r"^[A-Za-z]:", relative_path):
        return "upload path must be relative"
    parts = relative_path.split("/")
    for part in parts:
        if not part or part in (".", ".."):
            return "upload path contains an empty or traversal component"
        if part.endswith(" ") or part.endswith("."):
            return "upload path component has a trailing dot or space"
        if any(ord(character) < 32 or character in '<>:"|?*' for character in part):
            return "upload path contains invalid characters"
        base = part.split(".", 1)[0].strip().upper()
        if base in kReservedWindowsNames:
            return "upload path contains a reserved device name"
    extension = Path(relative_path).suffix.lower()
    if extension not in kUploadAllowedExtensions:
        return f"upload extension '{extension}' is not allowed (allowed: {sorted(kUploadAllowedExtensions)})"
    return None


def normalizeUploadSha256(value: str) -> str | None:
    if not isinstance(value, str) or len(value) != 64 or any(character not in "0123456789abcdefABCDEF" for character in value):
        return None
    return value.lower()


class SceneCameraBoxInput(BaseModel):
    model_config = ConfigDict(extra="forbid")

    min: Annotated[list[float], Field(min_length=3, max_length=3, description="World-space AABB minimum [x,y,z].")]
    max: Annotated[list[float], Field(min_length=3, max_length=3, description="World-space AABB maximum [x,y,z].")]


class CameraPoseInput(BaseModel):
    model_config = ConfigDict(extra="forbid")

    position: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="World-space target position [x,y,z].")] = None
    pitch_degrees: Annotated[float | None, Field(description="Target pitch in degrees.")] = None
    yaw_degrees: Annotated[float | None, Field(description="Target yaw in degrees.")] = None
    fov_degrees: Annotated[float | None, Field(gt=1, lt=179, description="Horizontal FOV in degrees (1-179).")] = None
    projection_type: Annotated[Literal[0, 1] | None, Field(description="0 orthographic, 1 perspective.")] = None
    orthographic_size: Annotated[float | None, Field(gt=0, description="Positive orthographic width.")] = None


def compactArguments(values: dict[str, Any]) -> dict[str, Any]:
    return {key: value for key, value in values.items() if value is not None}


def serializeOperations(operations: list[TransactionOperationInput]) -> list[dict[str, Any]]:
    result: list[dict[str, Any]] = []
    for operation in operations:
        payload = operation.model_dump(exclude_none=True)
        if not isinstance(payload.get("arguments"), dict):
            payload["arguments"] = {}
        result.append(payload)
    return result


class AiluEditorBridge:
    def __init__(
        self,
        projectPath: str,
        allowWrite: bool,
        allowCapture: bool = False,
        multiAgent: bool = False,
        allowAssetWrite: bool = False,
    ) -> None:
        self._project_path = projectPath
        self._allow_write = allowWrite
        self._allow_capture = allowCapture
        self._multi_agent = multiAgent
        self._allow_asset_write = allowAssetWrite
        self._lease_manager = SceneLeaseManager()
        self._audit_path = Path(__file__).resolve().parent / "logs" / "audit.jsonl"
        self._audit_lock = threading.Lock()
        self._pipe = AiluPipeClient(projectPath)
        project_root = resolveProjectRoot(projectPath)
        self._project_root = project_root
        self._project_root_text = str(project_root)
        self._asset_root = project_root / resolveProjectAssetDirectory(project_root)
        self._staging_root = self._asset_root / kUploadStagingRootName
        self._upload_lock = threading.Lock()
        self._uploads: dict[str, UploadSession] = {}
        request_body_limit = 65536
        raw_body_limit = os.environ.get("MCP_MAX_BODY_BYTES", "").strip()
        if raw_body_limit:
            try:
                request_body_limit = max(1024, int(raw_body_limit))
            except ValueError:
                request_body_limit = 65536
        self._upload_max_chunk_bytes = min(kUploadMaxChunkBytes, max(1024, ((request_body_limit - 4096) * 3) // 4))
        self._redaction_patterns: list[tuple[re.Pattern[str], str]] = []
        redactions: list[tuple[Path, str]] = [(project_root, "<project>")]
        try:
            redactions.append((Path.home(), "<redacted_path>"))
        except RuntimeError:
            pass
        for path, replacement in redactions:
            candidates = {str(path), str(path).replace("\\", "/"), str(path).replace("/", "\\")}
            for candidate in sorted(candidates, key=len, reverse=True):
                if candidate and candidate not in ("\\", "/"):
                    self._redaction_patterns.append((re.compile(re.escape(candidate), re.IGNORECASE), replacement))
        self._pipe_pattern = re.compile(r"\\\\\.\\pipe\\[^\s\"'<>]+")
        self._drive_path_pattern = re.compile(r"(?i)(?<![A-Za-z0-9])[A-Za-z]:[\\/][^\s\"'<>|,;]*")

    def close(self) -> None:
        self._pipe.close()

    def sanitizeText(self, text: str) -> str:
        result = str(text)
        for pattern, replacement in self._redaction_patterns:
            result = pattern.sub(replacement, result)
        result = self._pipe_pattern.sub("<redacted_path>", result)
        result = self._drive_path_pattern.sub("<redacted_path>", result)
        return result

    def sanitizeValue(self, value: Any) -> Any:
        if isinstance(value, str):
            return self.sanitizeText(value)
        if isinstance(value, dict):
            return {str(key): self.sanitizeValue(item) for key, item in value.items()}
        if isinstance(value, (list, tuple)):
            return [self.sanitizeValue(item) for item in value]
        return value

    def successResult(self, data: Any) -> CallToolResult:
        if data is None:
            payload: dict[str, Any] = {}
        elif isinstance(data, dict):
            payload = data
        else:
            payload = {"value": data}
        payload = self.sanitizeValue(payload)
        return CallToolResult(
            content=[TextContent(type="text", text=json.dumps(payload, ensure_ascii=True, separators=(",", ":")))],
            structured_content=payload,
            is_error=False,
        )

    def normalizeData(self, data: dict[str, Any]) -> dict[str, Any]:
        if "scene_edit_revision" in data and "scene_revision" not in data:
            data["scene_revision"] = data["scene_edit_revision"]
        return data

    def writeAuditRecord(
        self,
        requestTime: str,
        identity: AgentContext,
        audit: ToolAuditState,
        durationMs: float,
        status: str,
        errorCode: str | None,
    ) -> None:
        record = {
            "request_time": requestTime,
            "agent_id": identity.agent_id,
            "role": identity.role,
            "tool": audit.tool,
            "action_kind": audit.action_kind,
            "scene_guid": self.sanitizeText(audit.scene_guid or ""),
            "lease_id": (audit.lease_id or "")[:6],
            "pre_revision": audit.pre_revision,
            "post_revision": audit.post_revision,
            "duration_ms": durationMs,
            "status": status,
            "error_code": self.sanitizeText(errorCode or ""),
        }
        line = json.dumps(record, ensure_ascii=True, separators=(",", ":"))
        try:
            with self._audit_lock:
                self._audit_path.parent.mkdir(parents=True, exist_ok=True)
                with self._audit_path.open("a", encoding="utf-8") as output:
                    output.write(line + "\n")
        except OSError:
            pass

    async def _readEditorStateForFence(self) -> tuple[dict[str, Any] | None, CallToolResult | None]:
        response = await self._invokeEditor("editor.get_state", {}, False)
        if response.get("success") is not True:
            return None, self.responseToResult(response)
        raw_data = response.get("data")
        if not isinstance(raw_data, dict):
            return None, self.errorResult("invalid_editor_state", "Ailu editor returned an unexpected state payload")
        return raw_data, None

    async def prepareMultiAgentWrite(self, audit: ToolAuditState) -> CallToolResult | None:
        identity = getCurrentAgentContext()
        if identity.role != "builder":
            return self.errorResult("permission_denied", f"Role {identity.role} is not allowed to perform scene writes")
        state_data, state_error = await self._readEditorStateForFence()
        if state_error is not None:
            return state_error
        assert state_data is not None
        active_scene_guid = str(state_data.get("scene_guid") or "")
        current_revision = int(state_data.get("scene_edit_revision", state_data.get("scene_revision", 0)) or 0)
        if audit.scene_guid and active_scene_guid and audit.scene_guid != active_scene_guid:
            return self.errorResult(
                "scene_revision_conflict",
                "scene_guid does not match the active Scene",
                {"expected_scene_guid": audit.scene_guid, "actual_scene_guid": active_scene_guid},
            )
        audit.scene_guid = active_scene_guid
        audit.pre_revision = current_revision
        audit.post_revision = current_revision
        try:
            self._lease_manager.validateWrite(active_scene_guid, audit.lease_id or None, identity.agent_id)
        except LeaseError as exc:
            return self.errorResult(exc.code, exc.message, exc.details)
        return None

    async def finishMultiAgentWrite(self, audit: ToolAuditState, succeeded: bool) -> None:
        if not succeeded:
            audit.post_revision = audit.pre_revision
            return
        try:
            state_data, state_error = await self._readEditorStateForFence()
            if state_error is not None or state_data is None:
                return
            post_revision = int(state_data.get("scene_edit_revision", state_data.get("scene_revision", audit.pre_revision or 0)) or 0)
            audit.post_revision = post_revision
            if audit.pre_revision is not None and post_revision > audit.pre_revision and audit.lease_id and audit.scene_guid:
                self._lease_manager.recordRevision(audit.scene_guid, audit.lease_id, audit.pre_revision, post_revision)
        except ToolError:
            pass

    async def acquireSceneLock(self, scene_guid: str, ttl_seconds: int | None) -> CallToolResult:
        identity = getCurrentAgentContext()
        if self._multi_agent and identity.role != "builder":
            return self.errorResult("permission_denied", f"Role {identity.role} may not acquire scene write leases")
        state_data, state_error = await self._readEditorStateForFence()
        if state_error is not None:
            return state_error
        assert state_data is not None
        active_scene_guid = str(state_data.get("scene_guid") or "")
        if active_scene_guid != scene_guid:
            return self.errorResult(
                "scene_not_found",
                "scene_guid does not match the active Scene",
                {"scene_guid": scene_guid, "active_scene_guid": active_scene_guid},
            )
        current_revision = int(state_data.get("scene_edit_revision", state_data.get("scene_revision", 0)) or 0)
        audit = getCurrentAuditState(tool="ailu_acquire_scene_lock", actionKind="lock")
        audit.scene_guid = scene_guid
        try:
            lease, view = self._lease_manager.acquire(
                scene_guid,
                identity.agent_id,
                identity.role if self._multi_agent else "builder",
                ttl_seconds,
                current_revision,
            )
        except LeaseError as exc:
            return self.errorResult(exc.code, exc.message, exc.details)
        audit.lease_id = lease.lease_id
        return self.successResult(view)

    async def renewSceneLock(self, scene_guid: str, lease_id: str, ttl_seconds: int | None) -> CallToolResult:
        identity = getCurrentAgentContext()
        if self._multi_agent and identity.role != "builder":
            return self.errorResult("permission_denied", f"Role {identity.role} may not renew scene write leases")
        audit = getCurrentAuditState(tool="ailu_renew_scene_lock", actionKind="lock")
        audit.scene_guid = scene_guid
        audit.lease_id = lease_id
        try:
            _, view = self._lease_manager.renew(scene_guid, lease_id, identity.agent_id, ttl_seconds)
        except LeaseError as exc:
            return self.errorResult(exc.code, exc.message, exc.details)
        return self.successResult(view)

    async def releaseSceneLock(self, scene_guid: str, lease_id: str) -> CallToolResult:
        identity = getCurrentAgentContext()
        if self._multi_agent and identity.role != "builder":
            return self.errorResult("permission_denied", f"Role {identity.role} may not release scene write leases")
        audit = getCurrentAuditState(tool="ailu_release_scene_lock", actionKind="lock")
        audit.scene_guid = scene_guid
        audit.lease_id = lease_id
        try:
            result = self._lease_manager.release(scene_guid, lease_id, identity.agent_id)
        except LeaseError as exc:
            return self.errorResult(exc.code, exc.message, exc.details)
        return self.successResult(result)

    def getSceneLockStatus(self, scene_guid: str) -> CallToolResult:
        audit = getCurrentAuditState(tool="ailu_get_scene_lock_status", actionKind="read")
        audit.scene_guid = scene_guid
        return self.successResult(self._lease_manager.getStatus(scene_guid))

    async def _callUndoRedoMultiAgent(self, action: Literal["undo", "redo"], audit: ToolAuditState) -> CallToolResult:
        identity = getCurrentAgentContext()
        if identity.role != "builder":
            return self.errorResult("permission_denied", f"Role {identity.role} may not call {action}")
        state_data, state_error = await self._readEditorStateForFence()
        if state_error is not None:
            return state_error
        assert state_data is not None
        scene_guid = str(state_data.get("scene_guid") or "")
        current_revision = int(state_data.get("scene_edit_revision", state_data.get("scene_revision", 0)) or 0)
        audit.scene_guid = scene_guid
        audit.pre_revision = current_revision
        if not audit.lease_id:
            return self.errorResult("lock_required", "A valid scene write lease_id is required", {"scene_guid": scene_guid})
        try:
            self._lease_manager.validateWrite(scene_guid, audit.lease_id, identity.agent_id)
            if action == "undo":
                self._lease_manager.precheckUndo(scene_guid, audit.lease_id, identity.agent_id, current_revision)
            else:
                self._lease_manager.precheckRedo(scene_guid, audit.lease_id, identity.agent_id)
        except LeaseError as exc:
            audit.post_revision = current_revision
            return self.errorResult(exc.code, exc.message, exc.details)
        response = await self._invokeEditor(f"editor.{action}", {}, True)
        if response.get("success") is not True:
            audit.post_revision = current_revision
            return self.responseToResult(response)
        raw_data = response.get("data")
        data: dict[str, Any] = dict(raw_data) if isinstance(raw_data, dict) else {}
        data["action"] = action
        data["undone"] = action == "undo"
        data["redone"] = action == "redo"
        post_revision = current_revision
        try:
            post_state, post_error = await self._readEditorStateForFence()
            if post_error is None and post_state is not None:
                for key, value in post_state.items():
                    if key not in data:
                        data[key] = value
                post_revision = int(post_state.get("scene_edit_revision", post_state.get("scene_revision", current_revision)) or 0)
                data["scene_revision"] = post_revision
        except ToolError as exc:
            data["state_refresh_error"] = self.sanitizeText(str(exc))
        audit.post_revision = post_revision
        if action == "undo":
            self._lease_manager.recordUndoSuccess(scene_guid, audit.lease_id)
        else:
            self._lease_manager.recordRedoSuccess(scene_guid, audit.lease_id, current_revision, post_revision)
        return self.successResult(self.normalizeData(data))

    async def _invokeEditor(self, method: str, arguments: dict[str, Any], write: bool) -> dict[str, Any]:
        if write and not self._allow_write:
            raise ToolError(kWriteDisabledMessage)
        try:
            return await asyncio.to_thread(self._pipe.invoke, method, arguments, write)
        except AiluPipeError as exc:
            message = self.sanitizeText(exc.message)
            if exc.code == "request_timeout":
                message += "; the request may still be executing. Call ailu_get_state and compare scene_revision before retrying."
            elif write:
                message += "; the write result is unknown. Call ailu_get_state and compare scene_revision before retrying."
            raise ToolError(f"{exc.code}: {message}") from None

    def responseToResult(self, response: dict[str, Any]) -> CallToolResult:
        request_id = int(response.get("request_id") or 0)
        if response.get("success") is True:
            raw_data = response.get("data")
            if raw_data is None:
                data: dict[str, Any] = {}
            elif isinstance(raw_data, dict):
                data = raw_data
            else:
                data = {"value": raw_data}
            return self.successResult(self.normalizeData(data))

        raw_error = response.get("error")
        error = raw_error if isinstance(raw_error, dict) else {}
        code = self.sanitizeText(str(error.get("code") or "error"))
        message = self.sanitizeText(str(error.get("message") or "unknown error"))
        error_payload: dict[str, Any] = {"code": code, "message": message}
        if "details" in error:
            error_payload["details"] = self.sanitizeValue(error.get("details"))
        suffix = f" (request_id={request_id})" if request_id else ""
        return CallToolResult(
            content=[TextContent(type="text", text=f"{code}: {message}{suffix}")],
            structured_content={"error": error_payload, "request_id": request_id},
            is_error=True,
        )

    async def callTool(
        self,
        method: str,
        arguments: dict[str, Any],
        write: bool,
        postprocess: Any = None,
    ) -> CallToolResult:
        audit = current_tool_audit.get()
        fence_audit: ToolAuditState | None = None
        if write and self._multi_agent:
            fence_audit = audit if audit is not None else ToolAuditState(tool=method, action_kind="write")
            denial = await self.prepareMultiAgentWrite(fence_audit)
            if denial is not None:
                return denial
        response = await self._invokeEditor(method, arguments, write)
        request_id = int(response.get("request_id") or 0)
        if response.get("success") is True and postprocess is not None:
            raw_data = response.get("data")
            if raw_data is None:
                data: dict[str, Any] = {}
            elif isinstance(raw_data, dict):
                data = raw_data
            else:
                data = {"value": raw_data}
            processed = postprocess(self.normalizeData(data))
            if isinstance(processed, dict):
                response = {"request_id": request_id, "success": True, "data": processed}
        if write and self._multi_agent and fence_audit is not None:
            await self.finishMultiAgentWrite(fence_audit, response.get("success") is True)
        return self.responseToResult(response)

    async def callUndoRedo(self, action: Literal["undo", "redo"]) -> CallToolResult:
        if self._multi_agent:
            audit = current_tool_audit.get() or ToolAuditState(tool=f"ailu_{action}", action_kind="write")
            return await self._callUndoRedoMultiAgent(action, audit)
        response = await self._invokeEditor(f"editor.{action}", {}, True)
        if response.get("success") is not True:
            return self.responseToResult(response)
        raw_data = response.get("data")
        data: dict[str, Any] = dict(raw_data) if isinstance(raw_data, dict) else {}
        data["action"] = action
        data["undone"] = action == "undo"
        data["redone"] = action == "redo"
        try:
            state_response = await self._invokeEditor("editor.get_state", {}, False)
            if state_response.get("success") is True and isinstance(state_response.get("data"), dict):
                state_data = state_response["data"]
                for key, value in state_data.items():
                    if key not in data:
                        data[key] = value
                if "scene_edit_revision" in state_data:
                    data["scene_revision"] = state_data["scene_edit_revision"]
        except ToolError as exc:
            data["state_refresh_error"] = self.sanitizeText(str(exc))
        return self.successResult(self.normalizeData(data))

    async def mergeStateSummary(self, result: CallToolResult) -> CallToolResult:
        if result.is_error or not isinstance(result.structured_content, dict):
            return result
        try:
            state_result = await self.callTool("editor.get_state", {}, False)
        except ToolError:
            return result
        if state_result.is_error or not isinstance(state_result.structured_content, dict):
            return result
        merged = dict(result.structured_content)
        state_data = state_result.structured_content
        for key in ("scene_guid", "scene_name", "scene_edit_revision", "scene_revision", "editor_mode", "selection", "entity_count"):
            if key in state_data and key not in merged:
                merged[key] = state_data[key]
        merged = self.normalizeData(merged)
        return self.successResult(merged)

    def checkAssetWriteEnabled(self) -> None:
        if not self._allow_asset_write:
            raise ToolError(kAssetWriteDisabledMessage)

    async def _invokeAssetEditor(self, method: str, arguments: dict[str, Any]) -> dict[str, Any]:
        self.checkAssetWriteEnabled()
        try:
            return await asyncio.to_thread(self._pipe.invoke, method, arguments, True)
        except AiluPipeError as exc:
            message = self.sanitizeText(exc.message)
            if exc.code == "request_timeout":
                message += "; the asset import may still be running. Inspect the destination directory before retrying."
            raise ToolError(f"{exc.code}: {message}") from None

    def _validateUploadId(self, upload_id: str, code: str = "invalid_upload_id") -> str | None:
        if not isinstance(upload_id, str) or not kUploadIdPattern.fullmatch(upload_id):
            return "upload_id must be 4-64 characters of letters, digits, underscore or hyphen"
        return None

    def _uploadSummaryLocked(self, session: UploadSession) -> dict[str, Any]:
        files: list[dict[str, Any]] = []
        source_path = ""
        for relative_path in sorted(session.files):
            state = session.files[relative_path]
            project_path = f"{kUploadStagingUriPrefix}{session.upload_id}/{relative_path}"
            files.append(
                {
                    "path": relative_path,
                    "project_path": project_path,
                    "size_bytes": state.size_bytes,
                    "sha256": state.expected_sha256,
                }
            )
            if Path(relative_path).suffix.lower() in kUploadModelExtensions:
                source_path = project_path
        return {
            "upload_id": session.upload_id,
            "staging_uri": f"{kUploadStagingUriPrefix}{session.upload_id}",
            "source_path": source_path,
            "files": files,
        }

    def uploadBegin(self, files: list[dict[str, Any]]) -> CallToolResult:
        self.checkAssetWriteEnabled()
        if not isinstance(files, list) or not 1 <= len(files) <= kUploadMaxFiles:
            return self.errorResult("invalid_upload_manifest", f"files must contain between 1 and {kUploadMaxFiles} entries")
        states: dict[str, UploadFileState] = {}
        basenames: set[str] = set()
        total_bytes = 0
        model_count = 0
        for entry in files:
            if not isinstance(entry, dict):
                return self.errorResult("invalid_upload_manifest", "each file entry must be an object")
            relative_path = entry.get("path")
            path_error = validateUploadRelativePath(relative_path) if isinstance(relative_path, str) else "upload path is invalid"
            if path_error:
                return self.errorResult("invalid_upload_path", path_error, {"path": relative_path if isinstance(relative_path, str) else ""})
            assert isinstance(relative_path, str)
            if relative_path in states:
                return self.errorResult("duplicate_upload_path", f"duplicate upload path: {relative_path}")
            basename = relative_path.rsplit("/", 1)[-1].lower()
            if basename in basenames:
                return self.errorResult("duplicate_upload_filename", f"duplicate file name is not allowed by the engine glTF importer: {basename}")
            basenames.add(basename)
            size_value = entry.get("size_bytes")
            if isinstance(size_value, bool) or not isinstance(size_value, int) or size_value <= 0 or size_value > kUploadMaxFileBytes:
                return self.errorResult("invalid_upload_size", f"invalid size_bytes for {relative_path}")
            extension = Path(relative_path).suffix.lower()
            if extension in kUploadModelExtensions:
                if extension == ".gltf" and size_value > kUploadMaxGltfBytes:
                    return self.errorResult("upload_too_large", f"glTF source exceeds {kUploadMaxGltfBytes} bytes: {relative_path}")
                model_count += 1
            sha_value = normalizeUploadSha256(entry.get("sha256")) if isinstance(entry.get("sha256"), str) else None
            if sha_value is None:
                return self.errorResult("invalid_upload_sha256", f"sha256 must be 64 hexadecimal characters: {relative_path}")
            total_bytes += size_value
            if total_bytes > kUploadMaxTotalBytes:
                return self.errorResult("upload_too_large", f"upload exceeds total size limit {kUploadMaxTotalBytes} bytes")
            states[relative_path] = UploadFileState(relative_path=relative_path, size_bytes=size_value, expected_sha256=sha_value)
        if model_count != 1:
            return self.errorResult("invalid_upload_manifest", "upload must contain exactly one .gltf or .glb source file")
        with self._upload_lock:
            if len(self._uploads) >= kUploadMaxActiveSessions:
                return self.errorResult("upload_busy", "too many active staging upload sessions; finish or clean up an existing upload first")
            upload_id = secrets.token_hex(8)
            while upload_id in self._uploads or (self._staging_root / upload_id).exists():
                upload_id = secrets.token_hex(8)
            staging_dir = self._staging_root / upload_id
            try:
                staging_dir.mkdir(parents=True, exist_ok=False)
                for state in states.values():
                    target = staging_dir / Path(state.relative_path)
                    target.parent.mkdir(parents=True, exist_ok=True)
                    with target.open("wb"):
                        pass
                    state.system_path = target
            except OSError as exc:
                shutil.rmtree(staging_dir, ignore_errors=True)
                return self.errorResult("upload_io_error", f"failed to prepare staging directory: {self.sanitizeText(str(exc))}")
            session = UploadSession(upload_id=upload_id, staging_dir=staging_dir, files=states, created_at=time.monotonic())
            self._uploads[upload_id] = session
            summary = self._uploadSummaryLocked(session)
            summary["max_chunk_bytes"] = self._upload_max_chunk_bytes
            summary["max_total_bytes"] = kUploadMaxTotalBytes
            return self.successResult(summary)

    def uploadChunk(self, upload_id: str, path: str, offset: int, data_base64: str) -> CallToolResult:
        self.checkAssetWriteEnabled()
        if self._validateUploadId(upload_id):
            return self.errorResult("invalid_upload_id", "upload_id must be 4-64 characters of letters, digits, underscore or hyphen")
        try:
            raw = base64.b64decode(data_base64, validate=True)
        except (binascii.Error, ValueError):
            return self.errorResult("invalid_upload_chunk", "data_base64 is not valid base64")
        if not raw:
            return self.errorResult("invalid_upload_chunk", "chunk data must not be empty")
        if len(raw) > self._upload_max_chunk_bytes:
            return self.errorResult(
                "upload_chunk_too_large",
                f"chunk exceeds max_chunk_bytes={self._upload_max_chunk_bytes}",
                {"chunk_bytes": len(raw), "max_chunk_bytes": self._upload_max_chunk_bytes},
            )
        with self._upload_lock:
            session = self._uploads.get(upload_id)
            if session is None:
                return self.errorResult("upload_not_found", "staging upload session was not found")
            if session.finished:
                return self.errorResult("upload_finished", "staging upload session is already finished")
            state = session.files.get(path)
            if state is None:
                return self.errorResult("upload_file_not_found", f"file was not declared in this upload: {path}")
            if offset != state.received_bytes:
                return self.errorResult(
                    "upload_offset_mismatch",
                    "chunk offset must equal the current received byte count",
                    {"expected_offset": state.received_bytes, "actual_offset": offset},
                )
            if offset + len(raw) > state.size_bytes:
                return self.errorResult(
                    "upload_too_large",
                    "chunk would exceed the declared file size",
                    {"received_bytes": offset, "chunk_bytes": len(raw), "size_bytes": state.size_bytes},
                )
            try:
                assert state.system_path is not None
                with state.system_path.open("r+b") as output:
                    output.seek(offset)
                    written = output.write(raw)
                    output.flush()
                if written != len(raw):
                    raise OSError("short write")
            except OSError as exc:
                return self.errorResult("upload_io_error", f"failed to write staging chunk: {self.sanitizeText(str(exc))}")
            state.received_bytes += len(raw)
            state.hasher.update(raw)
            return self.successResult(
                {
                    "upload_id": upload_id,
                    "path": path,
                    "offset": offset,
                    "received_bytes": state.received_bytes,
                    "size_bytes": state.size_bytes,
                }
            )

    def uploadFinish(self, upload_id: str) -> CallToolResult:
        self.checkAssetWriteEnabled()
        if self._validateUploadId(upload_id):
            return self.errorResult("invalid_upload_id", "upload_id must be 4-64 characters of letters, digits, underscore or hyphen")
        with self._upload_lock:
            session = self._uploads.get(upload_id)
            if session is None:
                return self.errorResult("upload_not_found", "staging upload session was not found")
            if not session.finished:
                incomplete = [
                    {"path": state.relative_path, "received_bytes": state.received_bytes, "size_bytes": state.size_bytes}
                    for state in sorted(session.files.values(), key=lambda item: item.relative_path)
                    if state.received_bytes != state.size_bytes
                ]
                if incomplete:
                    return self.errorResult("upload_incomplete", "some declared files are not fully uploaded", {"files": incomplete})
                mismatches = [
                    {
                        "path": state.relative_path,
                        "expected_sha256": state.expected_sha256,
                        "actual_sha256": state.hasher.hexdigest(),
                    }
                    for state in sorted(session.files.values(), key=lambda item: item.relative_path)
                    if state.hasher.hexdigest() != state.expected_sha256
                ]
                if mismatches:
                    return self.errorResult("upload_hash_mismatch", "uploaded file SHA-256 does not match the manifest", {"files": mismatches})
                session.finished = True
            return self.successResult(self._uploadSummaryLocked(session))

    def uploadCleanup(self, upload_id: str) -> CallToolResult:
        self.checkAssetWriteEnabled()
        if self._validateUploadId(upload_id):
            return self.errorResult("invalid_upload_id", "upload_id must be 4-64 characters of letters, digits, underscore or hyphen")
        staging_dir = self._staging_root / upload_id
        try:
            root_resolved = self._staging_root.resolve()
            target_resolved = staging_dir.resolve(strict=False)
        except OSError as exc:
            return self.errorResult("upload_io_error", f"failed to resolve staging path: {self.sanitizeText(str(exc))}")
        if root_resolved not in target_resolved.parents:
            return self.errorResult("invalid_upload_path", "staging path escaped the project staging root")
        existed = target_resolved.exists() or staging_dir.is_symlink()
        if staging_dir.is_symlink():
            return self.errorResult("invalid_upload_path", "staging directory must not be a symbolic link")
        try:
            if target_resolved.exists():
                if not target_resolved.is_dir():
                    return self.errorResult("upload_io_error", "staging target is not a directory")
                shutil.rmtree(target_resolved)
        except OSError as exc:
            return self.errorResult("upload_io_error", f"failed to remove staging directory: {self.sanitizeText(str(exc))}")
        with self._upload_lock:
            self._uploads.pop(upload_id, None)
        return self.successResult({"upload_id": upload_id, "cleaned": existed})

    def _validateProjectRelativeUri(self, uri: str, allow_empty: bool = False) -> str | None:
        if not isinstance(uri, str) or not uri or len(uri) > kUploadMaxPathLength:
            return "project URI is empty or too long"
        if not uri.startswith("project://"):
            return "path must use the canonical project:// prefix"
        relative = uri[len("project://"):]
        if not relative:
            return None if allow_empty else "project URI path is empty"
        if relative.startswith("/") or relative.endswith("/") or "\\" in relative or re.match(r"^[A-Za-z]:", relative):
            return "project URI path must be canonical and relative"
        for part in relative.split("/"):
            if not part or part in (".", ".."):
                return "project URI path contains an empty or traversal component"
            if part.endswith(" ") or part.endswith("."):
                return "project URI path component has a trailing dot or space"
            if any(ord(character) < 32 or character in '<>:"|?*' for character in part):
                return "project URI path contains invalid characters"
            base = part.split(".", 1)[0].strip().upper()
            if base in kReservedWindowsNames:
                return "project URI path contains a reserved device name"
        return None

    def _prepareImportDestination(self, destination_uri: str) -> tuple[str | None, Path | None]:
        path_error = self._validateProjectRelativeUri(destination_uri)
        if path_error:
            return path_error, None
        relative = destination_uri[len("project://"):]
        first_component = relative.split("/", 1)[0]
        if first_component.lower() == kUploadStagingRootName.lower():
            return "destination_dir must not be inside project://Staging", None
        if not self._asset_root.is_dir():
            return "project asset directory is not available", None
        try:
            asset_root_resolved = self._asset_root.resolve()
            destination = self._asset_root / Path(relative)
            destination_resolved = destination.resolve(strict=False)
        except OSError as exc:
            return f"failed to resolve destination path: {self.sanitizeText(str(exc))}", None
        if asset_root_resolved not in destination_resolved.parents:
            return "destination_dir escaped the project asset root", None
        cursor = self._asset_root
        parts = relative.split("/")
        for part in parts[:-1]:
            cursor = cursor / part
            if cursor.is_symlink():
                return "destination_dir must not traverse a symbolic link", None
            if cursor.exists():
                if not cursor.is_dir():
                    return "destination_dir parent is not a directory", None
            else:
                try:
                    cursor.mkdir()
                except OSError as exc:
                    return f"failed to create destination parent directory: {self.sanitizeText(str(exc))}", None
        if destination.is_symlink() or destination.exists():
            return "destination_dir already exists; imports never overwrite existing assets", None
        return None, destination

    async def importGltf(self, source_path: str, destination_dir: str) -> CallToolResult:
        self.checkAssetWriteEnabled()
        if (
            not isinstance(source_path, str)
            or not source_path.startswith(kUploadStagingUriPrefix)
            or Path(source_path).suffix.lower() not in kUploadModelExtensions
        ):
            return self.errorResult("invalid_source_path", "source_path must be a project://Staging/<upload_id>/.../*.gltf or *.glb file")
        relative = source_path[len(kUploadStagingUriPrefix):]
        if "/" not in relative:
            return self.errorResult("invalid_source_path", "source_path must include the upload_id directory")
        upload_id, file_path = relative.split("/", 1)
        if self._validateUploadId(upload_id) or validateUploadRelativePath(file_path):
            return self.errorResult("invalid_source_path", "source_path is not a valid staging glTF/GLB path")
        try:
            staging_root_resolved = self._staging_root.resolve()
            source_resolved = (self._staging_root / upload_id / Path(file_path)).resolve(strict=False)
        except OSError as exc:
            return self.errorResult("invalid_source_path", f"failed to resolve staging source: {self.sanitizeText(str(exc))}")
        if staging_root_resolved not in source_resolved.parents:
            return self.errorResult("invalid_source_path", "source_path escaped the project staging root")
        if source_resolved.is_symlink() or not source_resolved.is_file():
            return self.errorResult("staging_not_found", "staging glTF/GLB source file was not found; upload and finish the asset first")
        destination_error, _ = self._prepareImportDestination(destination_dir)
        if destination_error:
            return self.errorResult("invalid_destination_dir", destination_error)
        response = await self._invokeAssetEditor(
            "asset.import_mesh",
            {"source_path": source_path, "destination_dir": destination_dir},
        )
        return self.responseToResult(response)

    def errorResult(
        self,
        code: str,
        message: str,
        details: Any = None,
        requestId: int = 0,
    ) -> CallToolResult:
        code_text = self.sanitizeText(code)
        message_text = self.sanitizeText(message)
        error_payload: dict[str, Any] = {"code": code_text, "message": message_text}
        if details is not None:
            error_payload["details"] = self.sanitizeValue(details)
        suffix = f" (request_id={requestId})" if requestId else ""
        return CallToolResult(
            content=[TextContent(type="text", text=f"{code_text}: {message_text}{suffix}")],
            structured_content={"error": error_payload, "request_id": requestId},
            is_error=True,
        )

    def checkCaptureEnabled(self) -> None:
        if not self._allow_capture:
            raise ToolError(kCaptureDisabledMessage)

    def stripCaptureStatusData(self, data: dict[str, Any]) -> dict[str, Any]:
        allowed_keys = (
            "capture_id",
            "state",
            "view_kind",
            "camera_guid",
            "camera_name",
            "width",
            "height",
            "request_frame",
            "frame_index",
            "render_frame",
            "scene_guid",
            "scene_revision",
            "run_id",
            "run_instance",
            "gameplay_step",
            "camera_position",
            "camera_forward",
            "camera_orthographic",
            "camera_size",
            "camera_near",
            "camera_far",
            "error_code",
            "error_message",
            "image_bytes",
            "image_available",
            "image_error",
            "read_limit_bytes",
        )
        status = {key: data[key] for key in allowed_keys if key in data}
        if "render_frame" not in status and "frame_index" in data:
            status["render_frame"] = data["frame_index"]
        return status

    def resolveCaptureDimensions(self, width: int | None, height: int | None) -> tuple[int, int]:
        def resolve(name: str, value: int | None, default: int, maximum: int) -> int:
            if value is None or value == 0:
                return default
            if value < kCaptureMinDimension or value > maximum:
                raise ToolError(f"{name} must be 0 or between {kCaptureMinDimension} and {maximum}")
            return value

        return (
            resolve("width", width, kCaptureDefaultWidth, kCaptureMaxWidth),
            resolve("height", height, kCaptureDefaultHeight, kCaptureMaxHeight),
        )

    def resolveCaptureMaxBytes(self, max_bytes: int | None) -> int:
        if max_bytes is None or max_bytes == 0:
            return kCaptureDefaultMaxBytes
        if max_bytes < 0:
            raise ToolError(f"max_bytes must be between 1 and {kCaptureHardMaxBytes}, or 0 for the default {kCaptureDefaultMaxBytes}")
        if max_bytes > kCaptureHardMaxBytes:
            raise ToolError(f"max_bytes must not exceed {kCaptureHardMaxBytes} (2 MiB)")
        return max_bytes

    async def captureViewRequest(
        self,
        view_kind: Literal["scene", "game", "camera"],
        camera_guid: str | None,
        width: int | None,
        height: int | None,
        run_id: str | None,
    ) -> CallToolResult:
        self.checkCaptureEnabled()
        if view_kind == "camera" and (camera_guid is None or not camera_guid.strip()):
            raise ToolError("camera_guid is required when view_kind is camera")
        resolved_width, resolved_height = self.resolveCaptureDimensions(width, height)
        arguments: dict[str, Any] = {
            "view_kind": view_kind,
            "width": resolved_width,
            "height": resolved_height,
            "include_ui": False,
            "format": "png",
        }
        if camera_guid:
            arguments["camera_guid"] = camera_guid
        if run_id:
            arguments["run_id"] = run_id
        return await self.callTool("render.capture_view", arguments, False, self.stripCaptureStatusData)

    async def captureViewStatus(self, capture_id: int) -> CallToolResult:
        self.checkCaptureEnabled()
        if capture_id <= 0:
            raise ToolError("capture_id must be a positive integer")
        return await self.callTool("render.capture_view_status", {"capture_id": capture_id}, False, self.stripCaptureStatusData)

    async def captureViewCancel(self, capture_id: int) -> CallToolResult:
        self.checkCaptureEnabled()
        if capture_id <= 0:
            raise ToolError("capture_id must be a positive integer")
        return await self.callTool("render.capture_view_cancel", {"capture_id": capture_id}, False, self.stripCaptureStatusData)

    async def _cancelCaptureQuietly(self, capture_id: int | None) -> None:
        if capture_id is None or capture_id <= 0:
            return
        try:
            await self._invokeEditor("render.capture_view_cancel", {"capture_id": capture_id}, False)
        except ToolError:
            pass

    async def _readCaptureResult(self, capture_id: int, max_bytes: int) -> CallToolResult:
        response = await self._invokeEditor(
            "render.capture_view_read",
            {"capture_id": capture_id, "max_bytes": max_bytes},
            False,
        )
        if response.get("success") is not True:
            return self.responseToResult(response)
        raw_data = response.get("data")
        if not isinstance(raw_data, dict):
            return self.errorResult("invalid_capture_response", "Ailu editor returned an unexpected capture read payload")
        image_base64 = raw_data.get("image_base64")
        image_bytes = raw_data.get("image_bytes")
        if raw_data.get("image_available") is False or not isinstance(image_base64, str):
            if raw_data.get("image_error") == "artifact_too_large" or (isinstance(image_bytes, int) and image_bytes > max_bytes):
                return self.errorResult(
                    "capture_too_large",
                    f"Capture PNG ({image_bytes} bytes) exceeds max_bytes={max_bytes}; reduce width/height or raise max_bytes up to {kCaptureHardMaxBytes}.",
                    {
                        "capture_id": capture_id,
                        "image_bytes": image_bytes,
                        "max_bytes": max_bytes,
                        "read_limit_bytes": raw_data.get("read_limit_bytes", max_bytes),
                    },
                )
            return self.errorResult(
                str(raw_data.get("image_error") or "capture_not_available"),
                "Capture image is not available",
                self.stripCaptureStatusData(raw_data),
                int(response.get("request_id") or 0),
            )
        try:
            png_bytes = base64.b64decode(image_base64, validate=True)
        except (binascii.Error, ValueError):
            return self.errorResult("invalid_capture_image", "Capture payload is not valid base64")
        if len(png_bytes) > max_bytes:
            return self.errorResult(
                "capture_too_large",
                f"Capture PNG ({len(png_bytes)} bytes) exceeds max_bytes={max_bytes}; reduce width/height or raise max_bytes up to {kCaptureHardMaxBytes}.",
                {"capture_id": capture_id, "image_bytes": len(png_bytes), "max_bytes": max_bytes},
            )
        if not png_bytes.startswith(kPngSignature):
            return self.errorResult("invalid_capture_image", "Capture payload is not a PNG image")
        metadata: dict[str, Any] = {
            "capture_id": raw_data.get("capture_id", capture_id),
            "view_kind": raw_data.get("view_kind", ""),
            "width": raw_data.get("width", 0),
            "height": raw_data.get("height", 0),
            "render_frame": raw_data.get("render_frame", raw_data.get("frame_index", 0)),
            "scene_revision": raw_data.get("scene_revision", 0),
            "byte_size": len(png_bytes),
            "png_sha256": hashlib.sha256(png_bytes).hexdigest(),
        }
        metadata = self.sanitizeValue(metadata)
        encoded = base64.b64encode(png_bytes).decode("ascii")
        return CallToolResult(
            content=[
                ImageContent(type="image", data=encoded, mime_type="image/png"),
                TextContent(type="text", text=json.dumps(metadata, ensure_ascii=True, separators=(",", ":"))),
            ],
            structured_content=metadata,
            is_error=False,
        )

    async def captureViewRead(self, capture_id: int, max_bytes: int | None) -> CallToolResult:
        self.checkCaptureEnabled()
        if capture_id <= 0:
            raise ToolError("capture_id must be a positive integer")
        resolved_limit = self.resolveCaptureMaxBytes(max_bytes)
        return await self._readCaptureResult(capture_id, resolved_limit)

    async def captureSnapshot(
        self,
        view_kind: Literal["scene", "game", "camera"],
        camera_guid: str | None,
        width: int | None,
        height: int | None,
        max_bytes: int | None,
        run_id: str | None,
        camera_pose: dict[str, Any] | None,
    ) -> CallToolResult:
        self.checkCaptureEnabled()
        if view_kind == "camera" and (camera_guid is None or not camera_guid.strip()):
            raise ToolError("camera_guid is required when view_kind is camera")
        resolved_width, resolved_height = self.resolveCaptureDimensions(width, height)
        resolved_limit = self.resolveCaptureMaxBytes(max_bytes)
        fence_audit: ToolAuditState | None = None
        if camera_pose is not None:
            if not self._allow_write:
                raise ToolError(kWriteDisabledMessage)
            if view_kind != "scene":
                raise ToolError("camera_pose is only allowed when view_kind is scene")
            if self._multi_agent:
                if getCurrentAgentContext().role != "builder":
                    return self.errorResult("permission_denied", "Only builder agents may use camera_pose")
                fence_audit = current_tool_audit.get() or ToolAuditState(tool="ailu_capture_snapshot", action_kind="capture")
                denial = await self.prepareMultiAgentWrite(fence_audit)
                if denial is not None:
                    return denial

        original_camera: dict[str, Any] | None = None
        if camera_pose is not None:
            backup_response = await self._invokeEditor("editor.get_scene_camera", {}, False)
            if backup_response.get("success") is not True:
                return self.responseToResult(backup_response)
            backup_data = backup_response.get("data")
            if not isinstance(backup_data, dict):
                return self.errorResult("invalid_camera_state", "Ailu editor returned an unexpected SceneView camera state")
            original_camera = dict(backup_data)
            set_arguments = dict(camera_pose)
            set_arguments["snap"] = True
            set_response = await self._invokeEditor("editor.set_scene_camera", set_arguments, True)
            if set_response.get("success") is not True:
                return self.responseToResult(set_response)
            if fence_audit is not None:
                await self.finishMultiAgentWrite(fence_audit, True)

        capture_id: int | None = None
        result: CallToolResult | None = None
        restore_error: str | None = None
        try:
            capture_arguments: dict[str, Any] = {
                "view_kind": view_kind,
                "width": resolved_width,
                "height": resolved_height,
                "include_ui": False,
                "format": "png",
            }
            if camera_guid:
                capture_arguments["camera_guid"] = camera_guid
            if run_id:
                capture_arguments["run_id"] = run_id
            request_response = await self._invokeEditor("render.capture_view", capture_arguments, False)
            if request_response.get("success") is not True:
                result = self.responseToResult(request_response)
            else:
                request_data = request_response.get("data")
                if not isinstance(request_data, dict):
                    result = self.errorResult("invalid_capture_response", "Ailu editor returned an unexpected capture request payload")
                else:
                    capture_id = int(request_data.get("capture_id") or 0)
                    if capture_id <= 0:
                        result = self.errorResult("invalid_capture_response", "Ailu editor did not return a valid capture_id")
                    else:
                        deadline = time.monotonic() + kCaptureTimeoutSeconds
                        while True:
                            status_response = await self._invokeEditor(
                                "render.capture_view_status",
                                {"capture_id": capture_id},
                                False,
                            )
                            if status_response.get("success") is not True:
                                await self._cancelCaptureQuietly(capture_id)
                                result = self.responseToResult(status_response)
                                break
                            status_data = status_response.get("data")
                            status = status_data if isinstance(status_data, dict) else {}
                            state = str(status.get("state") or "")
                            if state == "completed":
                                result = await self._readCaptureResult(capture_id, resolved_limit)
                                break
                            if state in ("failed", "cancelled"):
                                await self._cancelCaptureQuietly(capture_id)
                                code = str(status.get("error_code") or f"capture_{state}")
                                message = str(status.get("error_message") or f"view capture ended as {state}")
                                result = self.errorResult(code, message, self.stripCaptureStatusData(status))
                                break
                            if time.monotonic() >= deadline:
                                await self._cancelCaptureQuietly(capture_id)
                                result = self.errorResult(
                                    "capture_timeout",
                                    f"View capture did not complete within {kCaptureTimeoutSeconds:.1f}s; it was cancelled",
                                    {"capture_id": capture_id, "state": state, "timeout_seconds": kCaptureTimeoutSeconds},
                                )
                                break
                            await asyncio.sleep(0.15)
        except ToolError:
            await self._cancelCaptureQuietly(capture_id)
            raise
        finally:
            if original_camera is not None:
                restore_arguments: dict[str, Any] = {"snap": True}
                for key in ("position", "pitch_degrees", "yaw_degrees", "fov_degrees", "projection_type", "orthographic_size"):
                    if key in original_camera and original_camera[key] is not None:
                        restore_arguments[key] = original_camera[key]
                try:
                    restore_response = await self._invokeEditor("editor.set_scene_camera", restore_arguments, True)
                    if restore_response.get("success") is not True:
                        raw_error = restore_response.get("error")
                        error = raw_error if isinstance(raw_error, dict) else {}
                        restore_error = f"{error.get('code', 'error')}: {error.get('message', 'restore failed')}"
                except ToolError as exc:
                    restore_error = str(exc)

        if result is not None and result.is_error:
            return result
        if restore_error is not None:
            return self.errorResult(
                "camera_restore_failed",
                f"Failed to restore the original SceneView camera: {restore_error}",
                {"capture_completed": result is not None and not result.is_error},
            )
        if result is None:
            return self.errorResult("capture_failed", "View capture did not produce a result")
        return result


def requireRecipeChoice(recipe: dict[str, Any] | None, recipe_path: str | None) -> dict[str, Any]:
    if (recipe is None) == (recipe_path is None):
        raise ToolError("Provide exactly one of recipe or recipe_path")
    arguments: dict[str, Any] = {}
    if recipe is not None:
        arguments["recipe"] = recipe
    else:
        arguments["recipe_path"] = recipe_path
    return arguments


def registerAiluTools(mcp_server: Any) -> AiluEditorBridge:
    project_path = os.environ.get("MCP_AILU_PROJECT", "").strip()
    if not project_path:
        raise RuntimeError("MCP_AILU_PROJECT is required when MCP_ENABLE_AILU=1")
    allow_write = os.environ.get("MCP_AILU_ALLOW_WRITE", "").strip() == "1"
    allow_capture = os.environ.get("MCP_AILU_ALLOW_CAPTURE", "").strip() == "1"
    multi_agent = os.environ.get("MCP_ENABLE_MULTI_AGENT", "").strip() == "1"
    allow_asset_write = os.environ.get("MCP_AILU_ALLOW_ASSET_WRITE", "").strip() == "1"
    bridge = AiluEditorBridge(project_path, allow_write, allow_capture, multi_agent, allow_asset_write)

    def addTool(fn: Any, name: str, title: str, description: str, annotations: ToolAnnotations) -> None:
        if name in kLockToolNames:
            action_kind = "lock"
        elif name.startswith("ailu_capture_"):
            action_kind = "capture"
        elif name in kWriteToolNames:
            action_kind = "write"
        else:
            action_kind = "read"
        mcp_server.add_tool(
            fn,
            name=name,
            title=title,
            description=description,
            annotations=annotations,
            structured_output=False,
        )
        tool = mcp_server._tool_manager.get_tool(name)
        if tool is not None:
            tool.parameters["additionalProperties"] = False
            tool.fn_metadata.output_schema = dict(kOutputSchema)
            original_fn = fn

            async def auditedTool(*args: Any, **kwargs: Any) -> Any:
                identity = getCurrentAgentContext()
                lease_argument = kwargs.get("lease_id")
                audit = ToolAuditState(
                    tool=name,
                    action_kind=action_kind,
                    scene_guid=str(kwargs.get("scene_guid") or kwargs.get("expected_scene_guid") or ""),
                    lease_id=str(lease_argument or ""),
                )
                context_token = current_tool_audit.set(audit)
                request_time = datetime.now(timezone.utc).isoformat(timespec="milliseconds").replace("+00:00", "Z")
                started_at = time.perf_counter()
                status = "success"
                error_code: str | None = None
                try:
                    if bridge._multi_agent and identity.role == "observer" and action_kind in ("write", "lock"):
                        result = bridge.errorResult("permission_denied", f"Role observer is not allowed to call {name}")
                    else:
                        result = await original_fn(*args, **kwargs)
                    if isinstance(result, CallToolResult):
                        if result.is_error:
                            status = "error"
                            error_code = extractErrorCodeFromResult(result)
                        if isinstance(result.structured_content, dict):
                            data = result.structured_content
                            if not audit.scene_guid:
                                scene_value = data.get("scene_guid")
                                if not scene_value and isinstance(data.get("scene"), dict):
                                    scene_value = data["scene"].get("guid")
                                if scene_value:
                                    audit.scene_guid = str(scene_value)
                            if audit.post_revision is None:
                                revision_value = data.get("scene_revision")
                                if revision_value is None and isinstance(data.get("scene"), dict):
                                    revision_value = data["scene"].get("edit_revision")
                                if isinstance(revision_value, int):
                                    audit.post_revision = revision_value
                            if not audit.lease_id and isinstance(data.get("lease_id"), str):
                                audit.lease_id = data["lease_id"]
                    return result
                except ToolError as exc:
                    status = "error"
                    error_code = extractErrorCodeFromText(str(exc))
                    raise
                except Exception:
                    status = "error"
                    error_code = "internal_error"
                    raise
                finally:
                    duration_ms = round((time.perf_counter() - started_at) * 1000.0, 3)
                    bridge.writeAuditRecord(request_time, identity, audit, duration_ms, status, error_code)
                    current_tool_audit.reset(context_token)

            tool.fn = auditedTool

    async def ailuPingTool(
        message: Annotated[str | None, Field(description="Optional message echoed back by automation.ping.")] = None,
    ) -> CallToolResult:
        arguments = compactArguments({"message": message})
        return await bridge.callTool("automation.ping", arguments, False)

    async def ailuGetStateTool() -> CallToolResult:
        return await bridge.callTool("editor.get_state", {}, False)

    async def ailuListMethodsTool(
        prefix: Annotated[str | None, Field(description="Optional method name prefix filter, e.g. scene. or editor.")] = None,
    ) -> CallToolResult:
        def filterMethods(data: dict[str, Any]) -> dict[str, Any]:
            methods = data.get("methods")
            if isinstance(methods, list):
                total = len(methods)
                if prefix:
                    methods = [item for item in methods if isinstance(item, dict) and str(item.get("name", "")).startswith(prefix)]
                data["methods"] = methods
                data["total_methods"] = total
                data["matched_methods"] = len(methods)
            return data

        return await bridge.callTool("automation.list_methods", {}, False, filterMethods)

    async def ailuGetTypeSchemaTool(
        type_name: Annotated[str, Field(min_length=1, max_length=256, description="Stable component or reflected type name.")],
    ) -> CallToolResult:
        return await bridge.callTool("reflection.get_type_schema", {"type_name": type_name}, False)

    async def ailuQueryEntitiesTool(
        name: Annotated[str | None, Field(description="Entity name filter.")] = None,
        name_match: Annotated[Literal["exact", "prefix", "substring"] | None, Field(description="Name matching mode.")] = None,
        required_components: Annotated[list[str] | None, Field(description="Stable component type names the entity must have.")] = None,
        path_prefix: Annotated[str | None, Field(description="Hierarchy path prefix filter.")] = None,
        offset: Annotated[int, Field(ge=0, description="Pagination offset.")] = 0,
        limit: Annotated[int, Field(ge=1, le=100, description="Maximum number of items (1-100).")] = 50,
    ) -> CallToolResult:
        arguments = compactArguments(
            {
                "name": name,
                "name_match": name_match,
                "required_components": required_components,
                "path_prefix": path_prefix,
                "offset": offset,
                "limit": limit,
            }
        )
        return await bridge.callTool("scene.query_entities", arguments, False)

    async def ailuInspectEntityTool(
        entity_guid: Annotated[str, Field(min_length=1, description="Persistent entity GUID.")],
        include_components: Annotated[bool, Field(description="Include the component list.")] = True,
        include_properties: Annotated[bool, Field(description="Include readable component property values.")] = False,
    ) -> CallToolResult:
        arguments = {
            "entity_guid": entity_guid,
            "include_components": include_components,
            "include_properties": include_properties,
        }
        return await bridge.callTool("scene.inspect_entity", arguments, False)

    async def ailuAssetQueryTool(
        name: Annotated[str | None, Field(description="Asset name substring filter.")] = None,
        type: Annotated[str | None, Field(description="Asset type filter, e.g. Ailu.Render.Material.")] = None,
        path_prefix: Annotated[str | None, Field(description="Asset path prefix filter.")] = None,
        domain: Annotated[Literal["engine", "editor", "project", "runtime"] | None, Field(description="Asset domain filter.")] = None,
        state: Annotated[str | None, Field(description="Optional runtime state filter.")] = None,
        limit: Annotated[int, Field(ge=1, le=500, description="Maximum number of items (1-500).")] = 50,
        after_path: Annotated[str | None, Field(description="Exclusive URI cursor from next_after_path.")] = None,
    ) -> CallToolResult:
        arguments = compactArguments(
            {
                "name": name,
                "type": type,
                "path_prefix": path_prefix,
                "domain": domain,
                "state": state,
                "limit": limit,
                "after_path": after_path,
            }
        )
        return await bridge.callTool("asset.query", arguments, False)

    async def ailuAssetInspectTool(
        asset_guid: Annotated[str | None, Field(min_length=1, description="Persistent asset GUID.")] = None,
        asset_path: Annotated[str | None, Field(min_length=1, description="Registered asset URI.")] = None,
    ) -> CallToolResult:
        if (asset_guid is None) == (asset_path is None):
            raise ToolError("Provide exactly one of asset_guid or asset_path")
        arguments = compactArguments({"asset_guid": asset_guid, "asset_path": asset_path})
        return await bridge.callTool("asset.inspect", arguments, False)

    async def ailuCreateEntityTool(
        name: Annotated[str | None, Field(description="Entity name.")] = None,
        position: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="Local position [x,y,z].")] = None,
        rotation: Annotated[list[float] | None, Field(min_length=4, max_length=4, description="Local rotation quaternion [x,y,z,w].")] = None,
        scale: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="Local scale [x,y,z].")] = None,
        select_created: Annotated[bool | None, Field(description="Reserved for compatibility; generic entity selection is not exposed by current Editor automation.")] = None,
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        del select_created
        if position is not None or rotation is not None or scale is not None:
            entity_guid = str(uuid.uuid4())
            operations: list[dict[str, Any]] = [
                {
                    "operation": "scene.create_entity",
                    "arguments": compactArguments({"name": name, "requested_guid": entity_guid}),
                }
            ]
            for property_path, value in (
                ("_local_transform._position", position),
                ("_local_transform._rotation", rotation),
                ("_local_transform._scale", scale),
            ):
                if value is None:
                    continue
                operations.append(
                    {
                        "operation": "scene.set_property",
                        "arguments": {
                            "target": {"entity_guid": entity_guid, "component_type": kTransformComponentType},
                            "property_path": property_path,
                            "value": value,
                        },
                    }
                )
            result = await bridge.callTool("editor.apply_transaction", {"operations": operations}, True)
            if result.is_error or not isinstance(result.structured_content, dict):
                return result
            merged = dict(result.structured_content)
            merged["entity_guid"] = entity_guid
            return await bridge.mergeStateSummary(bridge.successResult(merged))
        return await bridge.callTool("scene.create_entity", compactArguments({"name": name}), True)

    async def ailuDeleteEntityTool(
        entity_guid: Annotated[str, Field(min_length=1, description="Persistent entity GUID.")],
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        return await bridge.callTool("scene.delete_entity", {"entity_guid": entity_guid}, True)

    async def ailuRenameEntityTool(
        entity_guid: Annotated[str, Field(min_length=1, description="Persistent entity GUID.")],
        new_name: Annotated[str, Field(min_length=1, description="New entity name.")],
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        return await bridge.callTool("scene.rename_entity", {"entity_guid": entity_guid, "new_name": new_name}, True)

    async def ailuReparentEntityTool(
        entity_guid: Annotated[str, Field(min_length=1, description="Persistent entity GUID.")],
        new_parent_guid: Annotated[str | None, Field(min_length=1, description="New parent GUID; omit to detach to root.")] = None,
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = compactArguments({"entity_guid": entity_guid, "new_parent_guid": new_parent_guid})
        return await bridge.callTool("scene.reparent_entity", arguments, True)

    async def ailuAddComponentTool(
        entity_guid: Annotated[str, Field(min_length=1, description="Persistent entity GUID.")],
        component_type: Annotated[str, Field(min_length=1, description="Stable component type name.")],
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = {"entity_guid": entity_guid, "component_type": component_type}
        return await bridge.callTool("scene.add_component", arguments, True)

    async def ailuRemoveComponentTool(
        entity_guid: Annotated[str, Field(min_length=1, description="Persistent entity GUID.")],
        component_type: Annotated[str, Field(min_length=1, description="Stable component type name.")],
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = {"entity_guid": entity_guid, "component_type": component_type}
        return await bridge.callTool("scene.remove_component", arguments, True)

    async def ailuSetPropertyTool(
        entity_guid: Annotated[str, Field(min_length=1, description="Persistent entity GUID.")],
        component_type: Annotated[str, Field(min_length=1, description="Stable component type name.")],
        property_path: Annotated[str, Field(min_length=1, description="Stable property path, e.g. _local_transform._position.")],
        value: Annotated[Any, Field(description="New JSON value validated by the target property writer.")],
        expected_scene_revision: Annotated[int, Field(ge=0, description="Required current Scene edit revision.")],
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = {
            "target": {
                "kind": "component",
                "entity_guid": entity_guid,
                "component_type": component_type,
            },
            "property_path": property_path,
            "value": value,
            "expected_scene_revision": expected_scene_revision,
        }
        return await bridge.callTool("scene.set_property", arguments, True)

    async def ailuPlaceMeshTool(
        scene_guid: Annotated[str, Field(min_length=1, description="Active authored Scene GUID.")],
        expected_scene_revision: Annotated[int, Field(ge=0, description="Required current Scene edit revision.")],
        mesh_guid: Annotated[str | None, Field(min_length=1, description="Existing static Mesh GUID; exclusive with mesh_path.")] = None,
        mesh_path: Annotated[str | None, Field(min_length=1, description="Existing engine:// or project:// Mesh URI; exclusive with mesh_guid.")] = None,
        name: Annotated[str | None, Field(description="Optional entity name.")] = None,
        position: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="Local xyz position.")] = None,
        rotation: Annotated[list[float] | None, Field(min_length=4, max_length=4, description="Unit xyzw quaternion.")] = None,
        scale: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="Positive local xyz scale.")] = None,
        select_created: Annotated[bool | None, Field(description="Select the new native entity; defaults to true in the Editor.")] = None,
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = compactArguments(
            {
                "scene_guid": scene_guid,
                "expected_scene_revision": expected_scene_revision,
                "mesh_guid": mesh_guid,
                "mesh_path": mesh_path,
                "name": name,
                "position": position,
                "rotation": rotation,
                "scale": scale,
                "select_created": select_created,
            }
        )
        return await bridge.callTool("scene.place_mesh", arguments, True)

    async def ailuInstantiatePrefabTool(
        scene_guid: Annotated[str, Field(min_length=1, description="Active persistent Scene GUID.")],
        expected_scene_revision: Annotated[int, Field(ge=0, description="Required current Scene edit revision.")],
        prefab_guid: Annotated[str, Field(min_length=1, description="Existing PrefabAssetDocument GUID.")],
        position: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="Optional world xyz position.")] = None,
        rotation: Annotated[list[float] | None, Field(min_length=4, max_length=4, description="Optional world xyzw unit quaternion.")] = None,
        scale: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="Optional positive xyz scale.")] = None,
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = compactArguments(
            {
                "scene_guid": scene_guid,
                "expected_scene_revision": expected_scene_revision,
                "prefab_guid": prefab_guid,
                "position": position,
                "rotation": rotation,
                "scale": scale,
            }
        )
        return await bridge.callTool("scene.instantiate_prefab", arguments, True)

    async def ailuPreviewTransactionTool(
        operations: Annotated[list[TransactionOperationInput], Field(min_length=1, description="Transaction operations.")],
        expected_scene_guid: Annotated[str | None, Field(min_length=1, description="Optional active Scene identity guard.")] = None,
        expected_scene_revision: Annotated[int | None, Field(ge=0, description="Optional Scene edit revision guard.")] = None,
    ) -> CallToolResult:
        arguments = compactArguments(
            {
                "expected_scene_guid": expected_scene_guid,
                "expected_scene_revision": expected_scene_revision,
            }
        )
        arguments["operations"] = serializeOperations(operations)
        return await bridge.callTool("editor.preview_transaction", arguments, False)

    async def ailuApplyTransactionTool(
        expected_scene_guid: Annotated[str, Field(min_length=1, description="Required active Scene identity guard.")],
        expected_scene_revision: Annotated[int, Field(ge=0, description="Required current Scene edit revision.")],
        operations: Annotated[list[TransactionOperationInput], Field(min_length=1, description="Transaction operations.")],
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = {
            "expected_scene_guid": expected_scene_guid,
            "expected_scene_revision": expected_scene_revision,
            "operations": serializeOperations(operations),
        }
        result = await bridge.callTool("editor.apply_transaction", arguments, True)
        return await bridge.mergeStateSummary(result)

    async def ailuUndoTool(
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        return await bridge.callUndoRedo("undo")

    async def ailuRedoTool(
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        return await bridge.callUndoRedo("redo")

    async def ailuRecipePreviewTool(
        recipe: Annotated[dict[str, Any] | None, Field(description="Structured GameRecipe object.")] = None,
        recipe_path: Annotated[str | None, Field(min_length=1, description="Project path to a GameRecipe JSON file.")] = None,
    ) -> CallToolResult:
        arguments = requireRecipeChoice(recipe, recipe_path)
        return await bridge.callTool("game.recipe.preview", arguments, False)

    async def ailuRecipeApplyTool(
        expected_scene_guid: Annotated[str, Field(min_length=1, description="Required active Scene identity guard.")],
        expected_scene_revision: Annotated[int, Field(ge=0, description="Required current Scene edit revision.")],
        recipe: Annotated[dict[str, Any] | None, Field(description="Structured GameRecipe object.")] = None,
        recipe_path: Annotated[str | None, Field(min_length=1, description="Project path to a GameRecipe JSON file.")] = None,
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = requireRecipeChoice(recipe, recipe_path)
        arguments["expected_scene_guid"] = expected_scene_guid
        arguments["expected_scene_revision"] = expected_scene_revision
        result = await bridge.callTool("game.recipe.apply", arguments, True)
        return await bridge.mergeStateSummary(result)

    async def ailuGetSceneCameraTool(
        test_boxes: Annotated[list[SceneCameraBoxInput] | None, Field(max_length=16, description="Optional world-space AABBs to frustum-test.")] = None,
    ) -> CallToolResult:
        arguments: dict[str, Any] = {}
        if test_boxes is not None:
            arguments["test_boxes"] = [box.model_dump() for box in test_boxes]
        return await bridge.callTool("editor.get_scene_camera", arguments, False)

    async def ailuSetSceneCameraTool(
        position: Annotated[list[float] | None, Field(min_length=3, max_length=3, description="World-space target position [x,y,z].")] = None,
        pitch_degrees: Annotated[float | None, Field(description="Target pitch in degrees.")] = None,
        yaw_degrees: Annotated[float | None, Field(description="Target yaw in degrees.")] = None,
        fov_degrees: Annotated[float | None, Field(gt=1, lt=179, description="Horizontal FOV in degrees (1-179).")] = None,
        snap: Annotated[bool, Field(description="Apply pose immediately; defaults to true.")] = True,
        projection_type: Annotated[Literal[0, 1] | None, Field(description="0 orthographic, 1 perspective.")] = None,
        orthographic_size: Annotated[float | None, Field(gt=0, description="Positive orthographic width.")] = None,
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        arguments = compactArguments(
            {
                "position": position,
                "pitch_degrees": pitch_degrees,
                "yaw_degrees": yaw_degrees,
                "fov_degrees": fov_degrees,
                "snap": snap,
                "projection_type": projection_type,
                "orthographic_size": orthographic_size,
            }
        )
        return await bridge.callTool("editor.set_scene_camera", arguments, True)

    async def ailuSceneRaycastTool(
        scene_guid: Annotated[str, Field(min_length=1, description="Expected active Scene GUID.")],
        expected_scene_revision: Annotated[int, Field(ge=0, description="Expected Scene edit revision.")],
        ground_entity_guid: Annotated[str, Field(min_length=1, description="The single static Mesh entity tested.")],
        origin: Annotated[list[float], Field(min_length=3, max_length=3, description="World-space ray origin in meters.")],
        direction: Annotated[list[float], Field(min_length=3, max_length=3, description="Unit world-space ray direction.")],
        max_distance: Annotated[float, Field(gt=0, le=100000, description="Maximum ray distance in meters.")],
    ) -> CallToolResult:
        arguments = {
            "scene_guid": scene_guid,
            "expected_scene_revision": expected_scene_revision,
            "ground_entity_guid": ground_entity_guid,
            "origin": origin,
            "direction": direction,
            "max_distance": max_distance,
        }
        return await bridge.callTool("scene.raycast", arguments, False)

    async def ailuPhysicsQueryTool(
        run_id: Annotated[str, Field(min_length=1, description="Exact active run identity.")],
        run_instance: Annotated[str, Field(min_length=1, description="Opaque current Start identity from gameplay status.")],
        scene_guid: Annotated[str, Field(min_length=1, description="Exact runtime Scene asset identity.")],
        expected_step: Annotated[int, Field(ge=0, description="Exact current fixed step.")],
        expected_scene_revision: Annotated[int, Field(ge=0, description="Exact current runtime Scene revision.")],
        dimension: Annotated[Literal[2, 3], Field(description="Physics dimension 2 or 3.")],
        kind: Annotated[Literal["raycast", "overlap_box", "spherecast", "circlecast"], Field(description="Query kind.")],
        world_epoch: Annotated[str, Field(min_length=1, description="Exact world epoch string from applied physics state.")],
        origin: Annotated[list[float] | None, Field(description="Finite numeric array with exactly dimension components.")] = None,
        direction: Annotated[list[float] | None, Field(description="Finite numeric array with exactly dimension components.")] = None,
        half_extents: Annotated[list[float] | None, Field(description="Finite numeric array with exactly dimension components.")] = None,
        rotation: Annotated[Any, Field(description="Overlap-box rotation: radians number in 2D or unit xyzw quaternion array in 3D.")] = None,
        max_distance: Annotated[float | None, Field(gt=0, description="Positive query distance in meters.")] = None,
        radius: Annotated[float | None, Field(gt=0, description="Positive query radius in meters.")] = None,
        layer_mask: Annotated[int | None, Field(ge=0, le=0xFFFFFFFF, description="Exact uint32 layer mask.")] = None,
        include_triggers: Annotated[bool | None, Field(description="Include trigger shapes.")] = None,
        exclude_entity_guid: Annotated[str | None, Field(min_length=1, description="Optional excluded entity (3D only).")] = None,
        max_items: Annotated[int | None, Field(ge=1, le=128, description="Maximum results (1-128).")] = None,
    ) -> CallToolResult:
        arguments = compactArguments(
            {
                "run_id": run_id,
                "run_instance": run_instance,
                "scene_guid": scene_guid,
                "expected_step": expected_step,
                "expected_scene_revision": expected_scene_revision,
                "dimension": dimension,
                "kind": kind,
                "world_epoch": world_epoch,
                "origin": origin,
                "direction": direction,
                "half_extents": half_extents,
                "rotation": rotation,
                "max_distance": max_distance,
                "radius": radius,
                "layer_mask": layer_mask,
                "include_triggers": include_triggers,
                "exclude_entity_guid": exclude_entity_guid,
                "max_items": max_items,
            }
        )
        return await bridge.callTool("physics.query", arguments, False)

    async def ailuObserveTool(
        since_revision: Annotated[int | None, Field(description="Only include entity summaries when the Scene edit revision differs.")] = None,
        since_log_id: Annotated[int | None, Field(description="Only include warning/error logs newer than this sequence id.")] = None,
        max_entities: Annotated[int | None, Field(ge=1, le=128, description="Maximum entity summaries (1-128).")] = None,
        max_logs: Annotated[int | None, Field(ge=0, le=50, description="Maximum warning/error logs (0-50).")] = None,
    ) -> CallToolResult:
        arguments = compactArguments(
            {
                "since_revision": since_revision,
                "since_log_id": since_log_id,
                "max_entities": max_entities,
                "max_logs": max_logs,
            }
        )
        return await bridge.callTool("editor.observe", arguments, False)

    async def ailuRenderStatsTool() -> CallToolResult:
        submission = await bridge.callTool("render.submission_stats", {}, False)
        if submission.is_error:
            return submission
        timings = await bridge.callTool("render.gpu_timings", {}, False)
        if timings.is_error:
            return timings
        return bridge.successResult(
            {
                "submission_stats": submission.structured_content if isinstance(submission.structured_content, dict) else {},
                "gpu_timings": timings.structured_content if isinstance(timings.structured_content, dict) else {},
            }
        )

    async def ailuCaptureViewTool(
        view_kind: Annotated[Literal["scene", "game", "camera"], Field(description="View to capture: scene, game or camera.")] = "game",
        camera_guid: Annotated[str | None, Field(min_length=1, description="Camera entity GUID when view_kind=camera.")] = None,
        width: Annotated[int | None, Field(description="Output width; 0 or omitted uses 640; nonzero must be 8-1280.")] = None,
        height: Annotated[int | None, Field(description="Output height; 0 or omitted uses 360; nonzero must be 8-720.")] = None,
        run_id: Annotated[str | None, Field(description="Optional caller correlation id copied into status.")] = None,
    ) -> CallToolResult:
        return await bridge.captureViewRequest(view_kind, camera_guid, width, height, run_id)

    async def ailuCaptureViewStatusTool(
        capture_id: Annotated[int, Field(gt=0, description="Capture id returned by ailu_capture_view.")],
    ) -> CallToolResult:
        return await bridge.captureViewStatus(capture_id)

    async def ailuCaptureViewReadTool(
        capture_id: Annotated[int, Field(gt=0, description="Capture id returned by ailu_capture_view.")],
        max_bytes: Annotated[int | None, Field(description="Maximum PNG bytes; default 1048576 (1 MiB), hard maximum 2097152 (2 MiB).")] = None,
    ) -> CallToolResult:
        return await bridge.captureViewRead(capture_id, max_bytes)

    async def ailuCaptureViewCancelTool(
        capture_id: Annotated[int, Field(gt=0, description="Capture id to cancel.")],
    ) -> CallToolResult:
        return await bridge.captureViewCancel(capture_id)

    async def ailuCaptureSnapshotTool(
        view_kind: Annotated[Literal["scene", "game", "camera"], Field(description="View to capture: scene, game or camera.")] = "scene",
        camera_guid: Annotated[str | None, Field(min_length=1, description="Camera entity GUID when view_kind=camera.")] = None,
        width: Annotated[int | None, Field(description="Output width; 0 or omitted uses 640; nonzero must be 8-1280.")] = None,
        height: Annotated[int | None, Field(description="Output height; 0 or omitted uses 360; nonzero must be 8-720.")] = None,
        max_bytes: Annotated[int | None, Field(description="Maximum PNG bytes; default 1048576 (1 MiB), hard maximum 2097152 (2 MiB).")] = None,
        run_id: Annotated[str | None, Field(description="Optional caller correlation id copied into status.")] = None,
        camera_pose: Annotated[CameraPoseInput | None, Field(description="Optional temporary SceneView pose; requires MCP_AILU_ALLOW_WRITE=1 and view_kind=scene.")] = None,
        lease_id: Annotated[str | None, Field(description="Active scene write lease id; required for camera_pose when MCP_ENABLE_MULTI_AGENT=1.")] = None,
    ) -> CallToolResult:
        pose_payload = camera_pose.model_dump(exclude_none=True) if camera_pose is not None else None
        return await bridge.captureSnapshot(view_kind, camera_guid, width, height, max_bytes, run_id, pose_payload)

    async def ailuAcquireSceneLockTool(
        scene_guid: Annotated[str, Field(min_length=1, description="Active Scene GUID to lock.")],
        ttl_seconds: Annotated[int, Field(description="Lease TTL in seconds (clamped to 5-300; default 60).")] = 60,
    ) -> CallToolResult:
        return await bridge.acquireSceneLock(scene_guid, ttl_seconds)

    async def ailuRenewSceneLockTool(
        scene_guid: Annotated[str, Field(min_length=1, description="Scene GUID of the lease.")],
        lease_id: Annotated[str, Field(min_length=1, description="Current scene write lease id.")],
        ttl_seconds: Annotated[int, Field(description="New lease TTL in seconds (clamped to 5-300; default 60).")] = 60,
    ) -> CallToolResult:
        return await bridge.renewSceneLock(scene_guid, lease_id, ttl_seconds)

    async def ailuReleaseSceneLockTool(
        scene_guid: Annotated[str, Field(min_length=1, description="Scene GUID of the lease.")],
        lease_id: Annotated[str, Field(min_length=1, description="Current scene write lease id.")],
    ) -> CallToolResult:
        return await bridge.releaseSceneLock(scene_guid, lease_id)

    async def ailuGetSceneLockStatusTool(
        scene_guid: Annotated[str, Field(min_length=1, description="Scene GUID to inspect.")],
    ) -> CallToolResult:
        return bridge.getSceneLockStatus(scene_guid)

    async def ailuUploadBeginTool(
        files: Annotated[list[UploadFileInput], Field(min_length=1, max_length=kUploadMaxFiles, description="Declared files for one staging glTF/GLB upload (exactly one .gltf plus its relative external buffers/textures, or one self-contained .glb).")],
    ) -> CallToolResult:
        return bridge.uploadBegin([item.model_dump() for item in files])

    async def ailuUploadChunkTool(
        upload_id: Annotated[str, Field(min_length=4, max_length=64, description="Upload id returned by ailu_upload_begin.")],
        path: Annotated[str, Field(min_length=1, max_length=kUploadMaxPathLength, description="Relative path declared in the upload manifest.")],
        offset: Annotated[int, Field(ge=0, description="Zero-based byte offset; must equal the current received byte count.")],
        data_base64: Annotated[str, Field(min_length=4, max_length=262144, description="Base64 encoded chunk bytes; decoded size must not exceed max_chunk_bytes.")],
    ) -> CallToolResult:
        return bridge.uploadChunk(upload_id, path, offset, data_base64)

    async def ailuUploadFinishTool(
        upload_id: Annotated[str, Field(min_length=4, max_length=64, description="Upload id returned by ailu_upload_begin.")],
    ) -> CallToolResult:
        return bridge.uploadFinish(upload_id)

    async def ailuUploadCleanupTool(
        upload_id: Annotated[str, Field(min_length=4, max_length=64, description="Upload id whose staging directory should be removed.")],
    ) -> CallToolResult:
        return bridge.uploadCleanup(upload_id)

    async def ailuAssetImportGltfTool(
        source_path: Annotated[str, Field(min_length=1, max_length=kUploadMaxPathLength, description="Finished staging glTF/GLB path: project://Staging/<upload_id>/.../*.gltf or *.glb.")],
        destination_dir: Annotated[str, Field(min_length=1, max_length=kUploadMaxPathLength, description="New project:// destination directory; parent directories may be created, existing destinations are rejected.")],
    ) -> CallToolResult:
        return await bridge.importGltf(source_path, destination_dir)

    addTool(ailuPingTool, "ailu_ping", "Ailu Ping", "Check connectivity to the configured AiluEngine Editor automation pipe.", readOnlyIdempotentAnnotations)
    addTool(ailuGetStateTool, "ailu_get_state", "Ailu Get State", "Get editor mode, active Scene GUID/revision, selection and entity count.", readOnlyIdempotentAnnotations)
    addTool(ailuListMethodsTool, "ailu_list_methods", "Ailu List Methods", "List registered Editor automation methods, optionally filtered by name prefix.", readOnlyIdempotentAnnotations)
    addTool(ailuGetTypeSchemaTool, "ailu_get_type_schema", "Ailu Get Type Schema", "Describe public properties of a registered component or reflected type.", readOnlyAnnotations)
    addTool(ailuQueryEntitiesTool, "ailu_query_entities", "Ailu Query Entities", "Query entities in the active Scene with pagination and filters.", readOnlyAnnotations)
    addTool(ailuInspectEntityTool, "ailu_inspect_entity", "Ailu Inspect Entity", "Inspect one entity by persistent GUID, including optional component properties.", readOnlyAnnotations)
    addTool(ailuAssetQueryTool, "ailu_asset_query", "Ailu Asset Query", "Query registered project assets by name, type and path prefix.", readOnlyAnnotations)
    addTool(ailuAssetInspectTool, "ailu_asset_inspect", "Ailu Asset Inspect", "Inspect asset metadata and revision by asset GUID or path.", readOnlyAnnotations)
    addTool(ailuCreateEntityTool, "ailu_create_entity", "Ailu Create Entity", "Create an undoable entity in the active Scene; optional local transform is applied in the same undo unit. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuDeleteEntityTool, "ailu_delete_entity", "Ailu Delete Entity", "Delete an entity via scene.delete_entity. Requires MCP_AILU_ALLOW_WRITE=1 and the Editor destructive_write grant.", writeAnnotations)
    addTool(ailuRenameEntityTool, "ailu_rename_entity", "Ailu Rename Entity", "Rename an entity by GUID through an undoable command. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuReparentEntityTool, "ailu_reparent_entity", "Ailu Reparent Entity", "Reparent an entity under another entity or detach it to root. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuAddComponentTool, "ailu_add_component", "Ailu Add Component", "Add a component by stable type name through an undoable command. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuRemoveComponentTool, "ailu_remove_component", "Ailu Remove Component", "Remove a component by stable type name through an undoable command. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuSetPropertyTool, "ailu_set_property", "Ailu Set Property", "Set a component property with a required expected_scene_revision guard. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuPlaceMeshTool, "ailu_place_mesh", "Ailu Place Mesh", "Place a registered static Mesh with required Scene GUID/revision guards. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuInstantiatePrefabTool, "ailu_instantiate_prefab", "Ailu Instantiate Prefab", "Instantiate a registered Prefab with required Scene GUID/revision guards. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuPreviewTransactionTool, "ailu_preview_transaction", "Ailu Preview Transaction", "Dry-run validate an L1 transaction without applying changes.", readOnlyAnnotations)
    addTool(ailuApplyTransactionTool, "ailu_apply_transaction", "Ailu Apply Transaction", "Apply an L1 transaction as one undo unit; requires expected Scene GUID and revision. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuUndoTool, "ailu_undo", "Ailu Undo", "Undo the top Editor command and return the refreshed Scene revision. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuRedoTool, "ailu_redo", "Ailu Redo", "Redo the top undone Editor command and return the refreshed Scene revision. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuRecipePreviewTool, "ailu_recipe_preview", "Ailu Recipe Preview", "Validate a structured GameRecipe and return a dry-run diff and conflicts.", readOnlyAnnotations)
    addTool(ailuRecipeApplyTool, "ailu_recipe_apply", "Ailu Recipe Apply", "Apply a GameRecipe with required Scene GUID/revision guards. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuGetSceneCameraTool, "ailu_get_scene_camera", "Ailu Get Scene Camera", "Read SceneView camera pose, settings and optional frustum visibility for world AABBs.", readOnlyAnnotations)
    addTool(ailuSetSceneCameraTool, "ailu_set_scene_camera", "Ailu Set Scene Camera", "Set temporary SceneView camera pose/settings; record original pose first and restore afterward. Requires MCP_AILU_ALLOW_WRITE=1.", writeAnnotations)
    addTool(ailuSceneRaycastTool, "ailu_scene_raycast", "Ailu Scene Raycast", "Trace a CPU triangle ray against one specified static Mesh entity in the authored Scene.", readOnlyAnnotations)
    addTool(ailuPhysicsQueryTool, "ailu_physics_query", "Ailu Physics Query", "Read a bounded physics query from the exact active gameplay Scene without stepping.", readOnlyAnnotations)
    addTool(ailuObserveTool, "ailu_observe", "Ailu Observe", "Read bounded editor mode, scene revisions, selection, entity summaries and recent warning/error logs.", readOnlyAnnotations)
    addTool(ailuRenderStatsTool, "ailu_render_stats", "Ailu Render Stats", "Return render submission counters and rolling-average GPU pass timings.", readOnlyAnnotations)
    addTool(ailuCaptureViewTool, "ailu_capture_view", "Ailu Capture View", "Queue an async SceneView/GameView/camera PNG capture with bounded 640x360 default and 1280x720 maximum. Requires MCP_AILU_ALLOW_CAPTURE=1.", captureAnnotations)
    addTool(ailuCaptureViewStatusTool, "ailu_capture_view_status", "Ailu Capture View Status", "Poll an async view capture status. Requires MCP_AILU_ALLOW_CAPTURE=1.", readOnlyAnnotations)
    addTool(ailuCaptureViewReadTool, "ailu_capture_view_read", "Ailu Capture View Read", "Read a completed view capture as MCP image content with default 1 MiB and 2 MiB maximum PNG bytes. Requires MCP_AILU_ALLOW_CAPTURE=1.", readOnlyAnnotations)
    addTool(ailuCaptureViewCancelTool, "ailu_capture_view_cancel", "Ailu Capture View Cancel", "Cancel an active view capture and restore camera selection. Requires MCP_AILU_ALLOW_CAPTURE=1.", readOnlyAnnotations)
    addTool(ailuCaptureSnapshotTool, "ailu_capture_snapshot", "Ailu Capture Snapshot", "Capture a bounded PNG snapshot with polling and optional temporary SceneView pose restoration; requires MCP_AILU_ALLOW_CAPTURE=1 (and write access for camera_pose).", captureAnnotations)
    addTool(ailuAcquireSceneLockTool, "ailu_acquire_scene_lock", "Ailu Acquire Scene Lock", "Acquire or renew the explicit scene write lease for the authenticated builder agent.", lockAnnotations)
    addTool(ailuRenewSceneLockTool, "ailu_renew_scene_lock", "Ailu Renew Scene Lock", "Renew an active scene write lease held by the authenticated builder agent.", lockAnnotations)
    addTool(ailuReleaseSceneLockTool, "ailu_release_scene_lock", "Ailu Release Scene Lock", "Release a scene write lease held by the authenticated builder agent; its Undo ownership is invalidated.", lockAnnotations)
    addTool(ailuGetSceneLockStatusTool, "ailu_get_scene_lock_status", "Ailu Get Scene Lock Status", "Read scene write lease status without exposing the lease_id.", readOnlyAnnotations)
    if allow_asset_write:
        addTool(
            ailuUploadBeginTool,
            "ailu_upload_begin",
            "Ailu Staging Upload Begin",
            "Begin a bounded chunked upload of one glTF/GLB asset bundle into project://Staging/<upload_id>. Requires MCP_AILU_ALLOW_ASSET_WRITE=1.",
            writeAnnotations,
        )
        addTool(
            ailuUploadChunkTool,
            "ailu_upload_chunk",
            "Ailu Staging Upload Chunk",
            "Append one base64 chunk at the declared offset to a staging upload file. Requires MCP_AILU_ALLOW_ASSET_WRITE=1.",
            writeAnnotations,
        )
        addTool(
            ailuUploadFinishTool,
            "ailu_upload_finish",
            "Ailu Staging Upload Finish",
            "Verify declared sizes and SHA-256 digests and finish a staging upload. Requires MCP_AILU_ALLOW_ASSET_WRITE=1.",
            writeAnnotations,
        )
        addTool(
            ailuUploadCleanupTool,
            "ailu_upload_cleanup",
            "Ailu Staging Upload Cleanup",
            "Remove a staging upload directory under project://Staging. Requires MCP_AILU_ALLOW_ASSET_WRITE=1.",
            writeAnnotations,
        )
        addTool(
            ailuAssetImportGltfTool,
            "ailu_asset_import_gltf",
            "Ailu Asset Import glTF/GLB",
            "Import a finished staging glTF 2.0 (.gltf or .glb) bundle into a new project asset directory using Editor asset.import_mesh. Requires MCP_AILU_ALLOW_ASSET_WRITE=1 and Editor safe_write grant.",
            writeAnnotations,
        )
    return bridge
