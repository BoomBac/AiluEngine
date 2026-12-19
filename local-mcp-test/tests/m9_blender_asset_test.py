from __future__ import annotations

import asyncio
import base64
import hashlib
import json
import os
import platform
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time
import uuid
import zlib
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import ImageContent, Implementation

project_root = Path(__file__).resolve().parent.parent
repo_root = project_root.parent
reports_dir = project_root / "reports"
default_report_out = reports_dir / "m9-blender-asset-local.json"
endpoint = "http://127.0.0.1:8765/mcp"
base_and_ailu_tools = {
    "ping",
    "add",
    "get_server_info",
    "echo",
    "ailu_ping",
    "ailu_get_state",
    "ailu_list_methods",
    "ailu_get_type_schema",
    "ailu_query_entities",
    "ailu_inspect_entity",
    "ailu_asset_query",
    "ailu_asset_inspect",
    "ailu_create_entity",
    "ailu_delete_entity",
    "ailu_rename_entity",
    "ailu_reparent_entity",
    "ailu_add_component",
    "ailu_remove_component",
    "ailu_set_property",
    "ailu_place_mesh",
    "ailu_instantiate_prefab",
    "ailu_preview_transaction",
    "ailu_apply_transaction",
    "ailu_undo",
    "ailu_redo",
    "ailu_recipe_preview",
    "ailu_recipe_apply",
    "ailu_get_scene_camera",
    "ailu_set_scene_camera",
    "ailu_scene_raycast",
    "ailu_physics_query",
    "ailu_observe",
    "ailu_render_stats",
    "ailu_capture_view",
    "ailu_capture_view_status",
    "ailu_capture_view_read",
    "ailu_capture_view_cancel",
    "ailu_capture_snapshot",
    "ailu_acquire_scene_lock",
    "ailu_renew_scene_lock",
    "ailu_release_scene_lock",
    "ailu_get_scene_lock_status",
}
asset_tools = {
    "ailu_upload_begin",
    "ailu_upload_chunk",
    "ailu_upload_finish",
    "ailu_upload_cleanup",
    "ailu_asset_import_gltf",
}
kPngSignature = b"\x89PNG\r\n\x1a\n"


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def sha256Bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256File(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as input_file:
        while True:
            chunk = input_file.read(65536)
            if not chunk:
                break
            digest.update(chunk)
    return digest.hexdigest()


def getArtifactRoot() -> Path:
    preferred = Path(r"F:\AiluEngine\TestArtifacts\dot-mcp-m9\local")
    if preferred.drive and Path(preferred.drive + "\\").exists():
        preferred.mkdir(parents=True, exist_ok=True)
        return preferred
    return Path(tempfile.mkdtemp(prefix="dot-mcp-m9-local-"))


def resolveEditorExe() -> Path:
    candidates = [
        os.environ.get("MCP_AILU_EDITOR", "").strip(),
        os.environ.get("AILU_EDITOR_EXE", "").strip(),
        str(repo_root / "out" / "editor" / "bin" / "x64" / "debug" / "Editor.exe"),
        str(repo_root / "out" / "editor" / "bin" / "x64" / "Debug" / "Editor.exe"),
    ]
    for candidate in candidates:
        if candidate and Path(candidate).exists():
            return Path(candidate).resolve()
    raise RuntimeError("Editor.exe not found; pass MCP_AILU_EDITOR or build Editor debug first")


def resolveBlenderExe() -> Path:
    candidates = [
        os.environ.get("BLENDER_EXE", "").strip(),
        os.environ.get("MCP_BLENDER_EXE", "").strip(),
        r"D:\blender5.0\blender.exe",
    ]
    located = shutil.which("blender")
    if located:
        candidates.append(located)
    for candidate in candidates:
        if candidate and Path(candidate).exists():
            return Path(candidate).resolve()
    raise RuntimeError("Blender executable not found; set BLENDER_EXE or install Blender")


def resolveProjectTemplate() -> Path:
    configured = os.environ.get("MCP_AILU_PROJECT_TEMPLATE", "").strip()
    candidate = Path(configured) if configured else repo_root / "Engine" / "Res" / "ProjTemplate" / "empty"
    expect(candidate.is_dir(), f"project template not found: {candidate}")
    return candidate.resolve()


def runPowershell(args: list[str], capture: bool = True, timeout: int = 240) -> subprocess.CompletedProcess[str]:
    command = ["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", *args]
    ps_env = os.environ.copy()
    ps_env["PSModulePath"] = os.path.expandvars(
        r"%USERPROFILE%\Documents\WindowsPowerShell\Modules;%ProgramFiles%\WindowsPowerShell\Modules;%SystemRoot%\system32\WindowsPowerShell\v1.0\Modules"
    )
    if not capture:
        completed = subprocess.run(command, cwd=project_root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout, check=False, env=ps_env)
        return subprocess.CompletedProcess(command, completed.returncode, "", "")
    return subprocess.run(command, cwd=project_root, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, check=False, env=ps_env)


def isPortOpen(port: int) -> bool:
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=0.5):
            return True
    except OSError:
        return False


def waitPort(port: int, should_open: bool, timeout: float = 15.0) -> None:
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if isPortOpen(port) == should_open:
            return
        time.sleep(0.15)
    raise AssertionError(f"port {port} did not become {'open' if should_open else 'closed'}")


def sanitizeValue(value: Any, token: str, project_dir: Path) -> Any:
    replacements = [
        (token, "<redacted>"),
        (str(project_dir), "<project>"),
        (str(project_dir).replace("\\", "/"), "<project>"),
        (str(Path.home()), "<redacted_path>"),
        (str(Path.home()).replace("\\", "/"), "<redacted_path>"),
    ]
    if isinstance(value, str):
        result = value
        for old, new in replacements:
            if old:
                result = result.replace(old, new)
        return result
    if isinstance(value, dict):
        return {str(key): sanitizeValue(item, token, project_dir) for key, item in value.items()}
    if isinstance(value, list):
        return [sanitizeValue(item, token, project_dir) for item in value]
    return value


def makeCheckerPng(width: int = 8, height: int = 8) -> bytes:
    rows = []
    for y in range(height):
        row = bytearray([0])
        for x in range(width):
            if (x // 2 + y // 2) % 2 == 0:
                row += bytes((180, 120, 60, 255))
            else:
                row += bytes((120, 70, 30, 255))
        rows.append(bytes(row))
    raw = b"".join(rows)

    def chunk(kind: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    return kPngSignature + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")


def fixtureFileEntries(out_dir: Path, names: list[str]) -> list[dict[str, Any]]:
    entries = []
    for name in names:
        path = out_dir / name
        entries.append({"path": name, "size_bytes": path.stat().st_size, "sha256": sha256File(path), "local_path": str(path)})
    return entries


def generateBlenderGlbFixture(artifact_dir: Path, blender_exe: Path) -> dict[str, Any]:
    fixture_dir = artifact_dir / "blender_fixture"
    out_dir = fixture_dir / "out"
    out_dir.mkdir(parents=True, exist_ok=True)
    texture_path = out_dir / "wood.png"
    texture_path.write_bytes(makeCheckerPng())
    script_path = fixture_dir / "build_fixture.py"
    script_path.write_text(
        '''import os
import sys

import bpy
import bmesh

out_dir = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
mesh = bpy.data.meshes.new("M9_CrateMesh")
obj = bpy.data.objects.new("M9_Crate", mesh)
bpy.context.collection.objects.link(obj)
bm = bmesh.new()
bmesh.ops.create_cube(bm, size=1.0)
bm.to_mesh(mesh)
bm.free()
obj.scale = (0.8, 0.6, 0.5)
obj.location = (0.0, 0.0, 0.25)
material = bpy.data.materials.new("M9_CrateWoodTextured")
material.use_nodes = True
nodes = material.node_tree.nodes
links = material.node_tree.links
bsdf = nodes.get("Principled BSDF")
texture = nodes.new("ShaderNodeTexImage")
texture.image = bpy.data.images.load(os.path.join(out_dir, "wood.png"))
links.new(texture.outputs["Color"], bsdf.inputs["Base Color"])
bsdf.inputs["Roughness"].default_value = 0.72
obj.data.materials.append(material)
bpy.ops.export_scene.gltf(
    filepath=os.path.join(out_dir, "crate.gltf"),
    export_format="GLTF_SEPARATE",
    export_apply=True,
    export_yup=True,
    export_materials="EXPORT",
    export_texcoords=True,
    export_normals=True,
)

obj.name = "M9_CrateGlb"
mesh.name = "M9_CrateGlbMesh"
obj.data.materials.clear()
glb_material = bpy.data.materials.new("M9_CrateGlbWood")
glb_material.use_nodes = True
glb_bsdf = glb_material.node_tree.nodes.get("Principled BSDF")
glb_bsdf.inputs["Base Color"].default_value = (0.58, 0.36, 0.18, 1.0)
glb_bsdf.inputs["Roughness"].default_value = 0.72
obj.data.materials.append(glb_material)
bpy.ops.export_scene.gltf(
    filepath=os.path.join(out_dir, "crate.glb"),
    export_format="GLB",
    export_apply=True,
    export_yup=True,
    export_materials="EXPORT",
    export_texcoords=True,
    export_normals=True,
)
''',
        encoding="utf-8",
    )
    command = [
        str(blender_exe),
        "--background",
        "--factory-startup",
        "--disable-autoexec",
        "--python",
        str(script_path),
        "--",
        str(out_dir),
    ]
    completed = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=180, check=False)
    expect(completed.returncode == 0, f"Blender fixture export failed: {completed.stderr[-500:]}")
    gltf_path = out_dir / "crate.gltf"
    bin_path = out_dir / "crate.bin"
    glb_path = out_dir / "crate.glb"
    expect(gltf_path.is_file() and bin_path.is_file() and texture_path.is_file(), "Blender did not export gltf/bin/png fixtures")
    expect(glb_path.is_file() and glb_path.read_bytes()[:4] == b"glTF", "Blender did not export a GLB container")
    files = fixtureFileEntries(out_dir, ["crate.gltf", "crate.bin", "wood.png"])
    glb_files = fixtureFileEntries(out_dir, ["crate.glb"])
    return {"out_dir": str(out_dir), "files": files, "glb_files": glb_files}


async def withSession(token: str, callback: Any) -> Any:
    headers = {"Authorization": f"Bearer {token}"}
    async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(90.0)) as client:
        async with streamable_http_client(endpoint, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="m9-blender-asset-test", version="0.1.0")) as session:
                return await callback(session)


async def callTool(session: ClientSession, name: str, arguments: dict[str, Any] | None = None) -> Any:
    return await session.call_tool(name, arguments or {})


def structured(result: Any, name: str) -> dict[str, Any]:
    expect(not result.is_error, f"{name} returned isError: {result.content!r}")
    expect(isinstance(result.structured_content, dict), f"{name} did not return structuredContent")
    return result.structured_content


def errorCode(result: Any, name: str) -> str:
    expect(result.is_error, f"{name} should have failed")
    payload = result.structured_content if isinstance(result.structured_content, dict) else {}
    error = payload.get("error")
    if isinstance(error, dict):
        return str(error.get("code") or "")
    text = str(result.content)
    return text


def startAiluServer(project_dir: Path, allow_write: bool, allow_capture: bool, allow_asset_write: bool) -> None:
    args = [
        str(project_root / "start.ps1"),
        "-NoTunnel",
        "-EnableAilu",
        "-AiluProject",
        str(project_dir),
        "-MaxBodyBytes",
        "524288",
    ]
    if allow_write:
        args.append("-AllowAiluWrite")
    if allow_capture:
        args.append("-AllowAiluCapture")
    if allow_asset_write:
        args.append("-AllowAiluAssetWrite")
    completed = runPowershell(args, capture=False)
    expect(completed.returncode == 0, "start.ps1 -EnableAilu failed; check logs/server.stderr.log")
    waitPort(8765, True)


def stopServer() -> None:
    completed = runPowershell([str(project_root / "stop.ps1")], capture=True)
    expect(completed.returncode == 0, f"stop.ps1 failed: {completed.stderr[-300:]}")
    waitPort(8765, False)
    expect(not (project_root / "runtime" / "state.json").exists(), "runtime state not removed after stop")
    expect(not (project_root / "runtime" / "auth_token.txt").exists(), "token file not removed after stop")


def launchEditor(editor_exe: Path, project_dir: Path, artifact_dir: Path) -> subprocess.Popen[bytes]:
    project_file = next(project_dir.glob("*.ailuproject"))
    session_file = project_dir / ".ailu" / "editor_session.json"
    if session_file.exists():
        session_file.unlink()
    process = subprocess.Popen(
        [str(editor_exe), str(project_file), "--automation-grant=read_only,safe_write,external_effect", "--exit-after-frames", "100000"],
        cwd=str(project_dir),
        stdout=(artifact_dir / "editor.log").open("wb"),
        stderr=(artifact_dir / "editor.err.log").open("wb"),
    )
    deadline = time.monotonic() + 90.0
    while time.monotonic() < deadline:
        if session_file.exists():
            try:
                session = json.loads(session_file.read_text(encoding="utf-8"))
                if os.path.normcase(str(Path(session.get("project_path", "")).resolve())) == os.path.normcase(str(project_dir.resolve())):
                    time.sleep(0.75)
                    return process
            except (OSError, json.JSONDecodeError):
                pass
        if process.poll() is not None:
            raise AssertionError(f"Editor exited before creating a session (code {process.returncode})")
        time.sleep(0.2)
    raise AssertionError("timed out waiting for Editor automation session")


def cleanupEditor(process: subprocess.Popen[bytes] | None) -> None:
    if process is None or process.poll() is not None:
        return
    try:
        process.terminate()
        process.wait(timeout=8)
    except Exception:
        try:
            process.kill()
            process.wait(timeout=5)
        except Exception:
            pass


async def testGatedOffSession() -> dict[str, Any]:
    async def runTests(session: ClientSession) -> dict[str, Any]:
        await session.initialize()
        tools = {tool.name for tool in (await session.list_tools()).tools}
        expect(tools == base_and_ailu_tools, f"unexpected default tool set: {sorted(tools ^ base_and_ailu_tools)}")
        expect(not (tools & asset_tools), "asset write tools must not be registered when MCP_AILU_ALLOW_ASSET_WRITE!=1")
        print("[PASS] default server keeps 42 tools and hides asset write tools", file=sys.stderr)
        return {"total_tools": len(tools), "asset_tools_absent": True}

    token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
    return await withSession(token, runTests)


def uploadChunks(files: list[dict[str, Any]], max_chunk_bytes: int) -> list[dict[str, Any]]:
    chunks: list[dict[str, Any]] = []
    for file_entry in files:
        data = Path(file_entry["local_path"]).read_bytes()
        offset = 0
        while offset < len(data):
            end = min(len(data), offset + max_chunk_bytes)
            encoded = base64.b64encode(data[offset:end]).decode("ascii")
            chunks.append({"path": file_entry["path"], "offset": offset, "data_base64": encoded})
            offset = end
    return chunks


def manifestFromFiles(files: list[dict[str, Any]]) -> list[dict[str, Any]]:
    return [{"path": entry["path"], "size_bytes": entry["size_bytes"], "sha256": entry["sha256"]} for entry in files]


async def uploadFileSet(session: ClientSession, upload_id: str, files: list[dict[str, Any]], max_chunk_bytes: int) -> int:
    chunks = uploadChunks(files, max_chunk_bytes)
    for chunk in chunks:
        chunk_result = structured(
            await callTool(
                session,
                "ailu_upload_chunk",
                {"upload_id": upload_id, "path": chunk["path"], "offset": chunk["offset"], "data_base64": chunk["data_base64"]},
            ),
            "ailu_upload_chunk",
        )
        expect(chunk_result.get("upload_id") == upload_id, "upload chunk response mismatch")
    return len(chunks)


async def testAssetPipelineSession(project_dir: Path, artifact_dir: Path, fixture: dict[str, Any]) -> dict[str, Any]:
    results: dict[str, Any] = {}

    async def runTests(session: ClientSession) -> None:
        await session.initialize()
        tools = {tool.name: tool for tool in (await session.list_tools()).tools}
        expect(set(tools) == base_and_ailu_tools | asset_tools, f"unexpected asset-enabled tool set: {sorted(set(tools) ^ (base_and_ailu_tools | asset_tools))}")
        for name in sorted(asset_tools):
            tool = tools[name]
            expect(isinstance(tool.input_schema, dict) and bool(tool.input_schema), f"{name} missing inputSchema")
            expect(isinstance(tool.output_schema, dict) and bool(tool.output_schema), f"{name} missing outputSchema")
            expect(tool.annotations is not None and tool.annotations.read_only_hint is False, f"{name} should be non-readOnly")
            expect(tool.annotations.open_world_hint is False, f"{name} openWorldHint should be false")
        results["tools"] = {"total": len(tools), "asset_tools": sorted(asset_tools)}
        print("[PASS] asset tools registered with schemas and annotations", file=sys.stderr)

        gltf_file = next(entry for entry in fixture["files"] if entry["path"].endswith(".gltf"))
        manifest = manifestFromFiles(fixture["files"])
        glb_manifest = manifestFromFiles(fixture["glb_files"])

        invalid_cases = [
            ("traversal", [{"path": "../escape.gltf", "size_bytes": 1, "sha256": "0" * 64}], "invalid_upload_path"),
            ("extension", [{"path": "note.txt", "size_bytes": 1, "sha256": "0" * 64}], "invalid_upload_path"),
            ("two_gltf", [{"path": "a.gltf", "size_bytes": 1, "sha256": "0" * 64}, {"path": "b.gltf", "size_bytes": 1, "sha256": "0" * 64}], "invalid_upload_manifest"),
            (
                "two_models",
                [{"path": "a.gltf", "size_bytes": 1, "sha256": "0" * 64}, {"path": "b.glb", "size_bytes": 1, "sha256": "0" * 64}],
                "invalid_upload_manifest",
            ),
            ("bad_sha", [{"path": "a.gltf", "size_bytes": 1, "sha256": "z" * 64}], "invalid_upload_sha256"),
            ("gltf_size", [{"path": "a.gltf", "size_bytes": 16 * 1024 * 1024 + 1, "sha256": "0" * 64}], "upload_too_large"),
            (
                "duplicate_filename",
                [
                    {"path": "a.gltf", "size_bytes": 1, "sha256": "0" * 64},
                    {"path": "x/data.bin", "size_bytes": 1, "sha256": "0" * 64},
                    {"path": "y/data.bin", "size_bytes": 1, "sha256": "0" * 64},
                ],
                "duplicate_upload_filename",
            ),
        ]
        for case_name, files, expected_code in invalid_cases:
            res = await callTool(session, "ailu_upload_begin", {"files": files})
            expect(errorCode(res, f"upload_begin {case_name}") == expected_code, f"unexpected error for {case_name}: {res.structured_content or res.content}")
        results["invalid_begin_cases"] = len(invalid_cases)
        print("[PASS] upload manifest/path/size/sha validation rejects invalid manifests", file=sys.stderr)

        begun = structured(await callTool(session, "ailu_upload_begin", {"files": manifest}), "ailu_upload_begin")
        upload_id = str(begun["upload_id"])
        source_path = str(begun["source_path"])
        max_chunk_bytes = int(begun["max_chunk_bytes"])
        expect(source_path == f"project://Staging/{upload_id}/crate.gltf", f"unexpected source_path: {source_path}")
        expect(0 < max_chunk_bytes <= 192 * 1024, f"unexpected max_chunk_bytes: {max_chunk_bytes}")
        results["begin"] = {"upload_id": upload_id, "source_path": source_path, "max_chunk_bytes": max_chunk_bytes, "files": len(manifest)}

        bad_offset = await callTool(
            session,
            "ailu_upload_chunk",
            {"upload_id": upload_id, "path": "crate.gltf", "offset": 1, "data_base64": base64.b64encode(b"x").decode("ascii")},
        )
        expect(errorCode(bad_offset, "bad offset") == "upload_offset_mismatch", f"unexpected bad offset response: {bad_offset.structured_content}")
        chunk_count = await uploadFileSet(session, upload_id, fixture["files"], max_chunk_bytes)
        finished = structured(await callTool(session, "ailu_upload_finish", {"upload_id": upload_id}), "ailu_upload_finish")
        expect(finished.get("source_path") == source_path, "finished source_path mismatch")
        results["upload"] = {"chunks": chunk_count, "files": len(finished.get("files", []))}
        print(f"[PASS] chunked glTF upload finished ({chunk_count} chunks)", file=sys.stderr)

        # Hash mismatch and cleanup behavior.
        wrong_manifest = [dict(manifest[0])]
        wrong_manifest[0]["sha256"] = "0" * 64
        bad_begun = structured(await callTool(session, "ailu_upload_begin", {"files": wrong_manifest}), "upload_begin wrong hash")
        wrong_upload_id = str(bad_begun["upload_id"])
        await uploadFileSet(session, wrong_upload_id, [gltf_file], max_chunk_bytes)
        wrong_finish = await callTool(session, "ailu_upload_finish", {"upload_id": wrong_upload_id})
        expect(errorCode(wrong_finish, "wrong hash finish") == "upload_hash_mismatch", "wrong sha upload should fail finish")
        cleaned_bad = structured(await callTool(session, "ailu_upload_cleanup", {"upload_id": wrong_upload_id}), "cleanup wrong upload")
        expect(cleaned_bad.get("cleaned") is True, "wrong upload staging dir should be cleaned")
        results["hash_mismatch_cleanup"] = True
        print("[PASS] upload SHA-256 mismatch rejected and staging cleanup works", file=sys.stderr)

        invalid_import_cases = [
            ("non_staging_source", {"source_path": gltf_file["local_path"], "destination_dir": "project://Imported/M9_Bad"}),
            (
                "non_staging_glb_source",
                {"source_path": fixture["glb_files"][0]["local_path"], "destination_dir": "project://Imported/M9_BadGlb"},
            ),
            ("staging_destination", {"source_path": source_path, "destination_dir": f"project://Staging/{upload_id}/bad"}),
            ("traversal_destination", {"source_path": source_path, "destination_dir": "project://../bad"}),
            ("existing_destination", {"source_path": source_path, "destination_dir": "project://Scenes"}),
        ]
        for case_name, arguments in invalid_import_cases:
            res = await callTool(session, "ailu_asset_import_gltf", arguments)
            expect(errorCode(res, f"import {case_name}").startswith("invalid_"), f"unexpected import error for {case_name}: {res.structured_content or res.content}")
        results["invalid_import_cases"] = len(invalid_import_cases)

        destination = "project://Imported/M9_Crate"
        imported = structured(
            await callTool(session, "ailu_asset_import_gltf", {"source_path": source_path, "destination_dir": destination}),
            "ailu_asset_import_gltf",
        )
        outputs = imported.get("outputs", [])
        expect(isinstance(outputs, list) and bool(outputs), f"import returned no outputs: {imported}")
        by_type: dict[str, list[dict[str, Any]]] = {}
        for output in outputs:
            by_type.setdefault(str(output.get("type")), []).append(output)
        expect(any("Mesh" in key for key in by_type), f"import outputs contain no Mesh: {outputs}")
        expect(any("Material" in key for key in by_type), f"import outputs contain no Material: {outputs}")
        expect(any("Texture" in key for key in by_type), f"import outputs contain no Texture2D: {outputs}")
        mesh_output = next(item for item in outputs if "Mesh" in str(item.get("type")))
        material_outputs = [item for item in outputs if "Material" in str(item.get("type"))]
        texture_outputs = [item for item in outputs if "Texture" in str(item.get("type"))]
        query_result = structured(await callTool(session, "ailu_asset_query", {"path_prefix": destination, "limit": 50}), "query imported assets")
        query_paths = {str(item.get("path")) for item in query_result.get("items", [])}
        expect(str(mesh_output.get("path")) in query_paths, "imported mesh not present in asset query")
        results["import"] = {
            "outputs": outputs,
            "query_count": len(query_paths),
            "mesh": len([item for item in outputs if "Mesh" in str(item.get("type"))]),
            "materials": len(material_outputs),
            "textures": len(texture_outputs),
        }
        print(f"[PASS] glTF imported: {len(outputs)} outputs, mesh={mesh_output.get('path')}", file=sys.stderr)

        conflict = await callTool(session, "ailu_asset_import_gltf", {"source_path": source_path, "destination_dir": destination})
        expect(conflict.is_error is True, "second import into same destination should fail")
        results["existing_destination_rejected"] = True

        # GLB upload and import (single self-contained binary glTF container).
        glb_begun = structured(await callTool(session, "ailu_upload_begin", {"files": glb_manifest}), "glb upload_begin")
        glb_upload_id = str(glb_begun["upload_id"])
        glb_source_path = str(glb_begun["source_path"])
        expect(glb_source_path == f"project://Staging/{glb_upload_id}/crate.glb", f"unexpected GLB source_path: {glb_source_path}")
        glb_chunk_count = await uploadFileSet(session, glb_upload_id, fixture["glb_files"], max_chunk_bytes)
        glb_finished = structured(await callTool(session, "ailu_upload_finish", {"upload_id": glb_upload_id}), "glb upload_finish")
        expect(glb_finished.get("source_path") == glb_source_path, "finished GLB source_path mismatch")
        expect(len(glb_finished.get("files", [])) == 1, "GLB upload should contain one file")
        print(f"[PASS] GLB upload finished ({glb_chunk_count} chunk)", file=sys.stderr)

        glb_destination = "project://Imported/M9_CrateGlb"
        glb_imported = structured(
            await callTool(session, "ailu_asset_import_gltf", {"source_path": glb_source_path, "destination_dir": glb_destination}),
            "ailu_asset_import_gltf GLB",
        )
        glb_outputs = glb_imported.get("outputs", [])
        expect(isinstance(glb_outputs, list) and bool(glb_outputs), f"GLB import returned no outputs: {glb_imported}")
        expect(any("Mesh" in str(item.get("type")) for item in glb_outputs), f"GLB import outputs contain no Mesh: {glb_outputs}")
        expect(any("Material" in str(item.get("type")) for item in glb_outputs), f"GLB import outputs contain no Material: {glb_outputs}")
        glb_mesh_output = next(item for item in glb_outputs if "Mesh" in str(item.get("type")))
        glb_material_outputs = [item for item in glb_outputs if "Material" in str(item.get("type"))]
        glb_query = structured(await callTool(session, "ailu_asset_query", {"path_prefix": glb_destination, "limit": 50}), "query imported GLB assets")
        glb_query_paths = {str(item.get("path")) for item in glb_query.get("items", [])}
        expect(str(glb_mesh_output.get("path")) in glb_query_paths, "imported GLB mesh not present in asset query")
        results["glb"] = {
            "upload_id": glb_upload_id,
            "source_path": glb_source_path,
            "chunks": glb_chunk_count,
            "outputs": glb_outputs,
            "query_count": len(glb_query_paths),
            "textures": len([item for item in glb_outputs if "Texture" in str(item.get("type"))]),
        }
        print(f"[PASS] GLB imported: {len(glb_outputs)} outputs, mesh={glb_mesh_output.get('path')}", file=sys.stderr)

        glb_conflict = await callTool(session, "ailu_asset_import_gltf", {"source_path": glb_source_path, "destination_dir": glb_destination})
        expect(glb_conflict.is_error is True, "second GLB import into same destination should fail")

        # Place both imported meshes in the scene and capture a snapshot to prove usability.
        state = structured(await callTool(session, "ailu_get_state"), "ailu_get_state")
        scene_guid = str(state["scene_guid"])
        revision = int(state["scene_revision"])

        def addPlacedCrate(
            target_operations: list[dict[str, Any]],
            temp_id: str,
            name: str,
            position: list[float],
            mesh_guid: str,
            material_guids: list[str],
        ) -> None:
            target_operations.extend(
                [
                    {"operation": "scene.create_entity", "temporary_id": temp_id, "arguments": {"name": name}},
                    {"operation": "scene.add_component", "arguments": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.StaticMeshComponent"}},
                    {
                        "operation": "scene.set_property",
                        "arguments": {
                            "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.TransformComponent"},
                            "property_path": "_local_transform._position",
                            "value": position,
                        },
                    },
                    {
                        "operation": "scene.set_property",
                        "arguments": {
                            "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.TransformComponent"},
                            "property_path": "_local_transform._scale",
                            "value": [1.0, 1.0, 1.0],
                        },
                    },
                    {
                        "operation": "scene.set_property",
                        "arguments": {
                            "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.StaticMeshComponent"},
                            "property_path": "_mesh_guid",
                            "value": mesh_guid,
                        },
                    },
                ]
            )
            if material_guids:
                target_operations.append(
                    {
                        "operation": "scene.set_property",
                        "arguments": {
                            "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.StaticMeshComponent"},
                            "property_path": "_material_guids",
                            "value": material_guids,
                        },
                    }
                )

        operations: list[dict[str, Any]] = []
        addPlacedCrate(
            operations,
            "crate_gltf",
            "M9_ImportedCrate",
            [-1.2, 0.75, 0.0],
            str(mesh_output["asset_guid"]),
            [str(item["asset_guid"]) for item in material_outputs],
        )
        addPlacedCrate(
            operations,
            "crate_glb",
            "M9_ImportedCrateGlb",
            [1.2, 0.75, 0.0],
            str(glb_mesh_output["asset_guid"]),
            [str(item["asset_guid"]) for item in glb_material_outputs],
        )
        operations.extend(
            [
                {"operation": "scene.create_entity", "temporary_id": "sun", "arguments": {"name": "M9_Sun"}},
                {"operation": "scene.add_component", "arguments": {"entity_guid": "$sun", "component_type": "Ailu.ECS.LightComponent"}},
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$sun", "component_type": "Ailu.ECS.LightComponent"},
                        "property_path": "_type",
                        "value": "kDirectional",
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$sun", "component_type": "Ailu.ECS.LightComponent"},
                        "property_path": "_light._intensity_unit",
                        "value": "kUnitlessLegacy",
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$sun", "component_type": "Ailu.ECS.LightComponent"},
                        "property_path": "_light._intensity",
                        "value": 2.2,
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$sun", "component_type": "Ailu.ECS.TransformComponent"},
                        "property_path": "_local_transform._rotation",
                        "value": [0.277, -0.357, 0.115, 0.884],
                    },
                },
                {"operation": "scene.create_entity", "temporary_id": "sky", "arguments": {"name": "M9_Sky"}},
                {"operation": "scene.add_component", "arguments": {"entity_guid": "$sky", "component_type": "Ailu.ECS.EnvironmentComponent"}},
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$sky", "component_type": "Ailu.ECS.EnvironmentComponent"},
                        "property_path": "_source",
                        "value": "kProceduralSky",
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$sky", "component_type": "Ailu.ECS.EnvironmentComponent"},
                        "property_path": "_intensity",
                        "value": 1.0,
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$sky", "component_type": "Ailu.ECS.EnvironmentComponent"},
                        "property_path": "_enable_ibl",
                        "value": True,
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": "$sky", "component_type": "Ailu.ECS.EnvironmentComponent"},
                        "property_path": "_render_sky",
                        "value": True,
                    },
                },
            ]
        )
        applied = structured(
            await callTool(
                session,
                "ailu_apply_transaction",
                {"expected_scene_guid": scene_guid, "expected_scene_revision": revision, "operations": operations},
            ),
            "place imported mesh",
        )
        expect(isinstance(applied.get("scene_revision"), int), "place transaction did not return scene_revision")
        for entity_name, mesh_guid_value, material_guid_values in (
            ("M9_ImportedCrate", str(mesh_output["asset_guid"]), [str(item["asset_guid"]) for item in material_outputs]),
            ("M9_ImportedCrateGlb", str(glb_mesh_output["asset_guid"]), [str(item["asset_guid"]) for item in glb_material_outputs]),
        ):
            placed_query = structured(
                await callTool(session, "ailu_query_entities", {"name": entity_name, "name_match": "exact", "limit": 5}),
                f"query placed {entity_name}",
            )
            expect(len(placed_query.get("items", [])) == 1, f"placed entity missing: {entity_name}")
            placed_guid = str(placed_query["items"][0]["entity_guid"])
            inspected = structured(
                await callTool(session, "ailu_inspect_entity", {"entity_guid": placed_guid, "include_properties": True}),
                f"inspect placed {entity_name}",
            )
            inspected_text = json.dumps(inspected, ensure_ascii=True)
            expect(mesh_guid_value in inspected_text, f"{entity_name} is missing imported mesh GUID")
            for material_guid_value in material_guid_values:
                expect(material_guid_value in inspected_text, f"{entity_name} is missing imported material GUID")
        structured(await callTool(session, "ailu_set_scene_camera", {"position": [0.0, 1.5, -4.0], "pitch_degrees": 0.0, "yaw_degrees": 0.0, "fov_degrees": 60.0, "snap": True}), "set camera")
        capture = await callTool(session, "ailu_capture_snapshot", {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576})
        expect(not capture.is_error, f"capture failed: {capture.content}")
        images = [item for item in capture.content if isinstance(item, ImageContent) or getattr(item, "type", None) == "image"]
        expect(len(images) == 1 and images[0].mime_type == "image/png", "snapshot missing image/png content")
        image_bytes = base64.b64decode(images[0].data, validate=True)
        expect(image_bytes.startswith(kPngSignature), "snapshot image is not PNG")
        preview_path = artifact_dir / "m9-crates-preview.png"
        preview_path.write_bytes(image_bytes)
        results["placement"] = {
            "scene_revision": applied.get("scene_revision"),
            "preview_bytes": len(image_bytes),
            "preview_sha256": sha256Bytes(image_bytes),
            "entities": ["M9_ImportedCrate", "M9_ImportedCrateGlb"],
        }
        print(f"[PASS] imported glTF and GLB meshes placed and captured ({len(image_bytes)} bytes)", file=sys.stderr)

        for cleanup_id, label in ((upload_id, "glTF"), (glb_upload_id, "GLB")):
            cleaned = structured(await callTool(session, "ailu_upload_cleanup", {"upload_id": cleanup_id}), f"cleanup {label} upload")
            expect(cleaned.get("cleaned") is True, f"{label} upload staging dir should be cleaned")
            expect(not (project_dir / "Assets" / "Staging" / cleanup_id).exists(), f"{label} staging directory still exists after cleanup")
        expect((project_dir / "Assets" / "Imported" / "M9_Crate").is_dir(), "imported glTF destination missing on disk")
        expect((project_dir / "Assets" / "Imported" / "M9_CrateGlb").is_dir(), "imported GLB destination missing on disk")
        results["staging_cleanup"] = True
        print("[PASS] staging cleaned after import", file=sys.stderr)

    token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
    await withSession(token, runTests)
    return results


def main() -> int:
    artifact_root = getArtifactRoot() / f"m9-{uuid.uuid4().hex[:8]}"
    artifact_root.mkdir(parents=True, exist_ok=True)
    editor_process: subprocess.Popen[bytes] | None = None
    server_started = False
    token = ""
    report: dict[str, Any] = {
        "test": "M9 cloud Blender glTF/GLB staging upload and asset import local validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {"os": platform.platform(), "python_version": platform.python_version()},
        "results": {},
        "status": "FAIL",
    }
    try:
        expect(not (project_root / "runtime" / "state.json").exists(), "service is already running; run stop.ps1 before tests")
        expect(not isPortOpen(8765), "port 8765 already in use")
        editor_exe = resolveEditorExe()
        blender_exe = resolveBlenderExe()
        template_dir = resolveProjectTemplate()
        fixture = generateBlenderGlbFixture(artifact_root, blender_exe)
        project_dir = artifact_root / "project"
        shutil.copytree(template_dir, project_dir)
        scene_file = project_dir / "Assets" / "Scenes" / "Main.almap"
        scene_hash_before = sha256File(scene_file)
        editor_process = launchEditor(editor_exe, project_dir, artifact_root)

        startAiluServer(project_dir, allow_write=True, allow_capture=True, allow_asset_write=False)
        server_started = True
        report["results"]["gate_off"] = asyncio.run(testGatedOffSession())
        stopServer()
        server_started = False

        startAiluServer(project_dir, allow_write=True, allow_capture=True, allow_asset_write=True)
        server_started = True
        token = (project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip()
        report["results"]["pipeline"] = asyncio.run(testAssetPipelineSession(project_dir, artifact_root, fixture))
        stopServer()
        server_started = False

        expect(sha256File(scene_file) == scene_hash_before, "scene file was modified without scene.save")
        server_log = (project_root / "logs" / "server.log").read_text(encoding="utf-8", errors="replace") if (project_root / "logs" / "server.log").exists() else ""
        report_text = json.dumps(report, ensure_ascii=True)
        expect(token not in server_log and "Bearer " not in server_log and "\\\\.\\pipe\\" not in server_log, "server log leaked sensitive transport data")
        expect(token not in report_text and "\\\\.\\pipe\\" not in report_text, "report leaked sensitive transport data")
        expect(str(Path.home()) not in report_text and str(project_dir) not in report_text, "report leaked local paths")
        report["results"]["integrity"] = {
            "scene_sha256_before": scene_hash_before,
            "scene_sha256_after": sha256File(scene_file),
            "unchanged": True,
            "staging_cleaned": True,
        }
        report["status"] = "PASS"
        print("[PASS] M9 local validation", file=sys.stderr)
        return 0
    except Exception as exc:
        report["error"] = sanitizeValue(f"{type(exc).__name__}: {exc}", token, artifact_root)
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
        import traceback

        traceback.print_exc()
        return 1
    finally:
        try:
            if server_started or (project_root / "runtime" / "state.json").exists():
                runPowershell([str(project_root / "stop.ps1")], capture=False)
        except Exception:
            pass
        cleanupEditor(editor_process)
        output_path = reports_dir / default_report_out.name
        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_text(json.dumps(sanitizeValue(report, token, artifact_root), ensure_ascii=True, indent=2) + "\n", encoding="utf-8")
        print(f"Report: {output_path}", file=sys.stderr)


if __name__ == "__main__":
    sys.exit(main())
