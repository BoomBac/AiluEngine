from __future__ import annotations

import asyncio
import atexit
import json
import os
import queue
import shutil
import subprocess
import threading
import time
from pathlib import Path
from typing import Annotated, Any

from mcp.server.mcpserver.exceptions import ToolError
from mcp.types import ToolAnnotations
from pydantic import BaseModel, Field

response_prefix = b"MCP_BLENDER:"
project_root = Path(__file__).resolve().parent


class BlenderToolError(RuntimeError):
    pass


class BlenderObjectSummary(BaseModel):
    name: str
    type: str
    parent: str | None
    collections: list[str]
    hide_viewport: bool
    hide_render: bool


class BlenderListObjectsOutput(BaseModel):
    total: int
    offset: int
    limit: int
    objects: list[BlenderObjectSummary]


class BlenderModifierInfo(BaseModel):
    name: str
    type: str
    show_viewport: bool
    show_render: bool


class BlenderConstraintInfo(BaseModel):
    name: str
    type: str
    mute: bool


class BlenderMeshInfo(BaseModel):
    name: str
    vertices: int
    edges: int
    polygons: int
    uv_layers: list[str]
    color_attributes: list[str]


class BlenderCameraInfo(BaseModel):
    camera_type: str
    lens_mm: float
    sensor_width_mm: float
    clip_start: float
    clip_end: float


class BlenderLightInfo(BaseModel):
    light_type: str
    energy: float
    color: list[float]


class BlenderInspectObjectOutput(BaseModel):
    name: str
    type: str
    parent: str | None
    children: list[str]
    collections: list[str]
    location: list[float]
    rotation_euler: list[float]
    scale: list[float]
    dimensions: list[float] | None
    hide_viewport: bool
    hide_render: bool
    hide_select: bool
    users: int
    materials: list[str]
    modifiers: list[BlenderModifierInfo]
    constraints: list[BlenderConstraintInfo]
    mesh: BlenderMeshInfo | None
    camera: BlenderCameraInfo | None
    light: BlenderLightInfo | None
    armature_bones: int | None
    vertex_groups: int


class BlenderSceneInfoOutput(BaseModel):
    blender_version: str
    python_version: str
    scene_name: str
    frame_start: int
    frame_end: int
    frame_current: int
    object_count: int
    objects_by_type: dict[str, int]
    mesh_count: int
    material_count: int
    collection_count: int
    camera_count: int
    light_count: int
    active_camera: str | None
    world: str | None
    scene_count: int


class BlenderMaterialSummary(BaseModel):
    name: str
    users: int
    use_nodes: bool
    node_count: int


class BlenderListMaterialsOutput(BaseModel):
    total: int
    offset: int
    limit: int
    materials: list[BlenderMaterialSummary]


class BlenderCollectionSummary(BaseModel):
    name: str
    object_count: int
    child_collection_count: int
    children: list[str]
    hide_viewport: bool
    hide_render: bool


class BlenderListCollectionsOutput(BaseModel):
    total: int
    offset: int
    limit: int
    collections: list[BlenderCollectionSummary]


def resolveBlenderExecutable() -> str:
    configured = os.environ.get("MCP_BLENDER_EXE", "").strip()
    if configured:
        path = Path(configured)
        if not path.exists():
            raise RuntimeError("Configured Blender executable does not exist")
        return str(path)
    located = shutil.which("blender")
    if located:
        return located
    for candidate in (Path(r"D:\blender5.0\blender.exe"), Path(r"C:\Program Files\Blender Foundation\Blender 5.0\blender.exe")):
        if candidate.exists():
            return str(candidate)
    raise RuntimeError("Blender executable not found; set MCP_BLENDER_EXE")


class BlenderWorker:
    def __init__(self, blender_executable: str, scene_file: Path, worker_script: Path, query_timeout: float = 30.0, startup_timeout: float = 60.0) -> None:
        self._blender_executable = blender_executable
        self._scene_file = scene_file
        self._worker_script = worker_script
        self._query_timeout = query_timeout
        self._startup_timeout = startup_timeout
        self._lock = threading.Lock()
        self._process: subprocess.Popen[bytes] | None = None
        self._reader_thread: threading.Thread | None = None
        self._responses: queue.Queue[dict[str, Any]] = queue.Queue()
        self._next_request_id = 0

    def _readLoop(self, process: subprocess.Popen[bytes]) -> None:
        try:
            stdout = process.stdout
            if stdout is None:
                return
            while True:
                line = stdout.readline()
                if not line:
                    break
                if not line.startswith(response_prefix):
                    continue
                try:
                    payload = json.loads(line[len(response_prefix) :].decode("utf-8"))
                except (UnicodeDecodeError, json.JSONDecodeError):
                    continue
                if isinstance(payload, dict):
                    self._responses.put(payload)
        finally:
            self._responses.put({"__eof__": True})

    def _startLocked(self) -> None:
        if self._process is not None and self._process.poll() is None:
            return
        self._stopLocked()
        if not self._scene_file.exists():
            raise BlenderToolError("Configured Blender scene file does not exist")
        if not self._worker_script.exists():
            raise BlenderToolError("Blender worker script is missing")
        command = [
            self._blender_executable,
            "--background",
            "--factory-startup",
            "--disable-autoexec",
            str(self._scene_file),
            "--python",
            str(self._worker_script),
        ]
        try:
            process = subprocess.Popen(
                command,
                stdin=subprocess.PIPE,
                stdout=subprocess.PIPE,
                stderr=subprocess.DEVNULL,
                bufsize=0,
            )
        except OSError as exc:
            raise BlenderToolError(f"Failed to start Blender worker: {type(exc).__name__}") from None
        self._process = process
        self._responses = queue.Queue()
        self._reader_thread = threading.Thread(target=self._readLoop, args=(process,), daemon=True)
        self._reader_thread.start()
        deadline = time.monotonic() + self._startup_timeout
        while True:
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                self._stopLocked()
                raise BlenderToolError("Blender worker startup timed out")
            try:
                message = self._responses.get(timeout=min(remaining, 0.5))
            except queue.Empty:
                if process.poll() is not None:
                    self._stopLocked()
                    raise BlenderToolError("Blender worker exited during startup") from None
                continue
            if message.get("__eof__"):
                self._stopLocked()
                raise BlenderToolError("Blender worker exited during startup")
            if message.get("ready") is True:
                return
            raise BlenderToolError("Blender worker returned an unexpected startup message")

    def _stopLocked(self) -> None:
        process = self._process
        self._process = None
        if process is not None:
            try:
                if process.stdin is not None:
                    process.stdin.close()
            except OSError:
                pass
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    process.kill()
                    try:
                        process.wait(timeout=3)
                    except subprocess.TimeoutExpired:
                        pass
            try:
                if process.stdout is not None:
                    process.stdout.close()
            except OSError:
                pass
        reader = self._reader_thread
        self._reader_thread = None
        if reader is not None and reader.is_alive():
            reader.join(timeout=1)

    def call(self, command: str, arguments: dict[str, Any] | None = None) -> dict[str, Any]:
        with self._lock:
            self._startLocked()
            self._next_request_id += 1
            request_id = self._next_request_id
            request = {"id": request_id, "cmd": command, "args": arguments or {}}
            process = self._process
            if process is None or process.stdin is None or process.poll() is not None:
                self._stopLocked()
                raise BlenderToolError("Blender worker is not available")
            try:
                process.stdin.write(json.dumps(request, ensure_ascii=True, separators=(",", ":")).encode("ascii") + b"\n")
                process.stdin.flush()
            except OSError:
                self._stopLocked()
                raise BlenderToolError("Failed to send request to Blender worker") from None
            deadline = time.monotonic() + self._query_timeout
            while True:
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    self._stopLocked()
                    raise BlenderToolError("Blender worker request timed out")
                try:
                    response = self._responses.get(timeout=min(remaining, 0.5))
                except queue.Empty:
                    if process.poll() is not None:
                        self._stopLocked()
                        raise BlenderToolError("Blender worker exited while handling request") from None
                    continue
                if response.get("__eof__"):
                    self._stopLocked()
                    raise BlenderToolError("Blender worker exited while handling request")
                if response.get("id") != request_id:
                    continue
                if response.get("ok") is True and isinstance(response.get("result"), dict):
                    return response["result"]
                error = response.get("error") or {}
                error_message = str(error.get("message", "Blender query failed"))[:300]
                raise BlenderToolError(error_message)

    def stop(self) -> None:
        with self._lock:
            self._stopLocked()


def registerBlenderTools(mcp_server: Any) -> BlenderWorker:
    scene_file_value = os.environ.get("MCP_BLENDER_FILE", "").strip()
    if not scene_file_value:
        raise RuntimeError("MCP_BLENDER_FILE is required when MCP_ENABLE_BLENDER=1")
    worker = BlenderWorker(
        resolveBlenderExecutable(),
        Path(scene_file_value).resolve(),
        project_root / "blender_worker.py",
    )
    atexit.register(worker.stop)
    read_only_annotations = ToolAnnotations(readOnlyHint=True, destructiveHint=False, openWorldHint=False)

    async def runWorker(command: str, arguments: dict[str, Any] | None = None) -> dict[str, Any]:
        try:
            return await asyncio.to_thread(worker.call, command, arguments)
        except BlenderToolError as exc:
            raise ToolError(str(exc)) from None

    @mcp_server.tool(
        name="blender_scene_info",
        title="Blender Scene Info",
        description="Read-only summary of the configured Blender scene snapshot (no file paths returned).",
        annotations=read_only_annotations,
    )
    async def blenderSceneInfoTool() -> BlenderSceneInfoOutput:
        result = await runWorker("scene_info", {})
        return BlenderSceneInfoOutput.model_validate(result)

    @mcp_server.tool(
        name="blender_list_objects",
        title="Blender List Objects",
        description="Read-only paginated list of objects in the configured Blender scene snapshot.",
        annotations=read_only_annotations,
    )
    async def blenderListObjectsTool(
        object_type: Annotated[str | None, Field(description="Optional object type filter, e.g. MESH, CAMERA, LIGHT.")] = None,
        collection: Annotated[str | None, Field(description="Optional direct collection name filter.")] = None,
        name_contains: Annotated[str | None, Field(description="Optional case-insensitive object name substring filter.")] = None,
        offset: Annotated[int, Field(ge=0, description="Pagination offset.")] = 0,
        limit: Annotated[int, Field(ge=1, le=100, description="Maximum objects to return (1-100).")] = 50,
    ) -> BlenderListObjectsOutput:
        arguments = {"object_type": object_type, "collection": collection, "name_contains": name_contains, "offset": offset, "limit": limit}
        result = await runWorker("list_objects", arguments)
        return BlenderListObjectsOutput.model_validate(result)

    @mcp_server.tool(
        name="blender_inspect_object",
        title="Blender Inspect Object",
        description="Read-only detailed inspection of one Blender object by exact name.",
        annotations=read_only_annotations,
    )
    async def blenderInspectObjectTool(
        name: Annotated[str, Field(min_length=1, description="Exact Blender object name.")],
    ) -> BlenderInspectObjectOutput:
        result = await runWorker("inspect_object", {"name": name})
        return BlenderInspectObjectOutput.model_validate(result)

    @mcp_server.tool(
        name="blender_list_materials",
        title="Blender List Materials",
        description="Read-only paginated list of materials in the configured Blender scene snapshot.",
        annotations=read_only_annotations,
    )
    async def blenderListMaterialsTool(
        name_contains: Annotated[str | None, Field(description="Optional case-insensitive material name substring filter.")] = None,
        offset: Annotated[int, Field(ge=0, description="Pagination offset.")] = 0,
        limit: Annotated[int, Field(ge=1, le=100, description="Maximum materials to return (1-100).")] = 50,
    ) -> BlenderListMaterialsOutput:
        arguments = {"name_contains": name_contains, "offset": offset, "limit": limit}
        result = await runWorker("list_materials", arguments)
        return BlenderListMaterialsOutput.model_validate(result)

    @mcp_server.tool(
        name="blender_list_collections",
        title="Blender List Collections",
        description="Read-only paginated list of collections and their direct counts.",
        annotations=read_only_annotations,
    )
    async def blenderListCollectionsTool(
        offset: Annotated[int, Field(ge=0, description="Pagination offset.")] = 0,
        limit: Annotated[int, Field(ge=1, le=200, description="Maximum collections to return (1-200).")] = 100,
    ) -> BlenderListCollectionsOutput:
        arguments = {"offset": offset, "limit": limit}
        result = await runWorker("list_collections", arguments)
        return BlenderListCollectionsOutput.model_validate(result)

    return worker
