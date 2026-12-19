from __future__ import annotations

import asyncio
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
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation

project_root = Path(__file__).resolve().parent.parent
reports_dir = project_root / "reports"
default_report_out = reports_dir / "m5-blender-local.json"
endpoint = "http://127.0.0.1:8765/mcp"
blender_worker_script = project_root / "blender_worker.py"
woodland_file = Path(r"I:\Downloads\Woodland_Cottage_Astra.blend")
expected_tools = {"ping", "add", "get_server_info", "echo", "blender_scene_info", "blender_list_objects", "blender_inspect_object", "blender_list_materials", "blender_list_collections"}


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


def getArtifactRoot() -> Path:
    preferred = Path(r"F:\AiluEngine\TestArtifacts\local-mcp-test\m5")
    if preferred.drive and Path(preferred.drive + "\\").exists():
        preferred.mkdir(parents=True, exist_ok=True)
        return preferred
    return Path(tempfile.mkdtemp(prefix="local-mcp-test-m5-"))


def resolveBlenderExe() -> str:
    candidates = [os.environ.get("BLENDER_EXE", "").strip(), os.environ.get("MCP_BLENDER_EXE", "").strip(), r"D:\blender5.0\blender.exe"]
    located = shutil.which("blender")
    if located:
        candidates.append(located)
    for candidate in candidates:
        if candidate and Path(candidate).exists():
            return candidate
    raise RuntimeError("Blender executable not found")


def runPowershell(args: list[str], capture_output: bool = True, timeout: int = 240) -> subprocess.CompletedProcess[str]:
    command = ["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", *args]
    if not capture_output:
        completed = subprocess.run(command, cwd=project_root, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=timeout, check=False)
        return subprocess.CompletedProcess(command, completed.returncode, "", "")
    return subprocess.run(command, cwd=project_root, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, check=False)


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


def workerProcesses(blend_name: str | None = None) -> list[Any]:
    command = (
        "$p = Get-CimInstance Win32_Process | Where-Object { $_.Name -match '^blender' -and ([string]$_.CommandLine) -like '*"
        + str(blender_worker_script).replace("'", "''")
        + "*' -and ([string]$_.CommandLine) -like '*--background*' }; "
        "if ($p) { @($p | ForEach-Object { [pscustomobject]@{ pid = [int]$_.ProcessId; commandLine = [string]$_.CommandLine } }) | ConvertTo-Json -Compress }"
    )
    completed = subprocess.run(["powershell.exe", "-NoProfile", "-NonInteractive", "-Command", command], capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=30, check=False)
    output = completed.stdout.strip()
    if not output:
        return []
    parsed = json.loads(output)
    entries = parsed if isinstance(parsed, list) else [parsed]
    if blend_name is not None:
        entries = [entry for entry in entries if blend_name in entry.get("commandLine", "")]
    return entries


def createFixture(blender_exe: str, artifact_dir: Path) -> Path:
    fixture_path = artifact_dir / "blender_fixture.blend"
    script_path = artifact_dir / "make_fixture.py"
    script_source = f"""import bpy
bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.name = 'M5FixtureScene'
world = bpy.data.worlds.new('TestWorld')
scene.world = world
props = bpy.data.collections.new('Props')
scene.collection.children.link(props)
root = bpy.data.objects.new('RootEmpty', None)
props.objects.link(root)
bpy.ops.mesh.primitive_cube_add(location=(0, 0, 0))
cube = bpy.context.object
cube.name = 'TestCube'
for collection in list(cube.users_collection):
    collection.objects.unlink(cube)
props.objects.link(cube)
cube.parent = root
bevel = cube.modifiers.new(name='Bevel', type='BEVEL')
mat_red = bpy.data.materials.new('MatRed')
cube.data.materials.append(mat_red)
mat_blue = bpy.data.materials.new('MatBlue')
mat_blue.use_fake_user = True
bpy.ops.mesh.primitive_uv_sphere_add(location=(2, 0, 0))
sphere = bpy.context.object
sphere.name = 'ChildSphere'
for collection in list(sphere.users_collection):
    collection.objects.unlink(sphere)
props.objects.link(sphere)
sphere.parent = cube
bpy.ops.object.camera_add(location=(0, -6, 2))
camera = bpy.context.object
camera.name = 'TestCamera'
scene.camera = camera
bpy.ops.object.light_add(type='POINT', location=(0, 0, 3))
light = bpy.context.object
light.name = 'KeyLight'
bpy.ops.wm.save_as_mainfile(filepath=r'{str(fixture_path)}')
"""
    script_path.write_text(script_source, encoding="utf-8")
    completed = subprocess.run(
        [blender_exe, "--background", "--factory-startup", "--disable-autoexec", "--python", str(script_path)],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=90,
        check=False,
    )
    expect(completed.returncode == 0 and fixture_path.exists(), f"failed to create Blender fixture: {completed.stderr[-300:]}")
    return fixture_path


def startBlenderServer(blender_exe: str, scene_file: Path) -> None:
    result = runPowershell(
        [str(project_root / "start.ps1"), "-NoTunnel", "-EnableBlender", "-BlenderFile", str(scene_file), "-BlenderExe", blender_exe],
        capture_output=False,
    )
    expect(result.returncode == 0, "start.ps1 -NoTunnel -EnableBlender failed; check logs/server.stderr.log")


def stopServer() -> None:
    result = runPowershell([str(project_root / "stop.ps1")], capture_output=True)
    expect(result.returncode == 0, f"stop.ps1 failed: {result.stderr[-300:]}")
    waitPort(8765, False)
    deadline = time.monotonic() + 8.0
    while time.monotonic() < deadline:
        if not workerProcesses():
            break
        time.sleep(0.2)
    expect(not workerProcesses(), "Blender worker process remained after stop.ps1")


def structured(result: Any, name: str) -> dict[str, Any]:
    expect(not result.is_error, f"{name} returned isError: {result.content!r}")
    payload = result.structured_content
    expect(isinstance(payload, dict), f"{name} did not return structuredContent")
    return payload


async def callTool(session: ClientSession, name: str, arguments: dict[str, Any] | None = None) -> Any:
    return await session.call_tool(name, arguments or {})


async def withSession(token: str, callback: Any) -> Any:
    headers = {"Authorization": f"Bearer {token}"}
    async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(60.0)) as client:
        async with streamable_http_client(endpoint, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="m5-blender-test", version="0.1.0")) as session:
                return await callback(session)


async def testFixtureSession() -> dict[str, Any]:
    results: dict[str, Any] = {}

    async def runTests(session: ClientSession) -> None:
        init_result = await session.initialize()
        expect(init_result.server_info.name == "Local MCP Test", "unexpected server identity")
        tools_result = await session.list_tools()
        tools_by_name = {tool.name: tool for tool in tools_result.tools}
        expect(expected_tools.issubset(set(tools_by_name)), f"missing tools: {sorted(expected_tools - set(tools_by_name))}")
        blender_tool_names = sorted(name for name in expected_tools if name.startswith("blender_"))
        for name in blender_tool_names:
            tool = tools_by_name[name]
            expect(isinstance(tool.input_schema, dict) and bool(tool.input_schema), f"{name} missing inputSchema")
            expect(isinstance(tool.output_schema, dict) and bool(tool.output_schema), f"{name} missing outputSchema")
            expect(tool.annotations is not None and tool.annotations.read_only_hint is True, f"{name} missing readOnlyHint")
            expect(tool.annotations.destructive_hint is False, f"{name} destructiveHint should be false")
        results["tools"] = {"total_tools": len(tools_by_name), "blender_tools": blender_tool_names}
        print("[PASS] initialize + tools/list with Blender read-only schemas and annotations")

        info = structured(await callTool(session, "blender_scene_info"), "blender_scene_info")
        expect(info["blender_version"].startswith("5."), f"unexpected Blender version: {info['blender_version']}")
        expect(info["scene_name"] == "M5FixtureScene", f"unexpected scene name: {info['scene_name']}")
        expect(info["object_count"] == 5, f"unexpected object_count: {info['object_count']}")
        expect(info["objects_by_type"].get("MESH") == 2 and info["camera_count"] == 1 and info["light_count"] == 1, "unexpected object counts")
        expect(info["material_count"] >= 2 and info["collection_count"] >= 1, "unexpected material/collection counts")
        expect(info["active_camera"] == "TestCamera" and info["world"] == "TestWorld", "unexpected active camera/world")
        info_text = json.dumps(info, ensure_ascii=True)
        expect("blender_fixture.blend" not in info_text and "I:\\\\Downloads" not in info_text, "scene_info leaked a local file path")
        results["scene_info"] = info
        print("[PASS] blender_scene_info")

        listed = structured(await callTool(session, "blender_list_objects", {"limit": 2, "offset": 0}), "blender_list_objects")
        expect(listed["total"] == 5 and listed["limit"] == 2 and len(listed["objects"]) == 2, f"unexpected list_objects page: {listed}")
        meshes = structured(await callTool(session, "blender_list_objects", {"object_type": "MESH", "limit": 10}), "blender_list_objects type filter")
        expect({item["name"] for item in meshes["objects"]} == {"TestCube", "ChildSphere"}, f"unexpected mesh filter: {meshes}")
        props = structured(await callTool(session, "blender_list_objects", {"collection": "Props", "limit": 10}), "blender_list_objects collection filter")
        expect({"TestCube", "RootEmpty", "ChildSphere"}.issubset({item["name"] for item in props["objects"]}), f"unexpected collection filter: {props}")
        contains = structured(await callTool(session, "blender_list_objects", {"name_contains": "cube", "limit": 10}), "blender_list_objects name filter")
        expect([item["name"] for item in contains["objects"]] == ["TestCube"], f"unexpected name filter: {contains}")
        invalid_limit = await callTool(session, "blender_list_objects", {"limit": 101})
        expect(invalid_limit.is_error is True, "limit > 100 should fail schema validation")
        unknown_collection = await callTool(session, "blender_list_objects", {"collection": "NoSuchCollection"})
        expect(unknown_collection.is_error is True and "Collection not found" in str(unknown_collection.content), "unknown collection should return clear tool error")
        results["list_objects"] = {"total": listed["total"], "mesh_filter": sorted(item["name"] for item in meshes["objects"]), "props_count": props["total"]}
        print("[PASS] blender_list_objects pagination/filter/error handling")

        inspected = structured(await callTool(session, "blender_inspect_object", {"name": "TestCube"}), "blender_inspect_object")
        expect(inspected["type"] == "MESH" and inspected["parent"] == "RootEmpty", f"unexpected parent/type: {inspected}")
        expect(inspected["children"] == ["ChildSphere"], f"unexpected children: {inspected['children']}")
        expect("Props" in inspected["collections"] and inspected["materials"] == ["MatRed"], "unexpected collections/materials")
        expect(inspected["mesh"]["vertices"] == 8 and inspected["mesh"]["polygons"] == 6, "unexpected mesh stats")
        expect(any(modifier["type"] == "BEVEL" for modifier in inspected["modifiers"]), "missing Bevel modifier")
        expect(inspected["dimensions"] == [2.0, 2.0, 2.0], f"unexpected dimensions: {inspected['dimensions']}")
        camera = structured(await callTool(session, "blender_inspect_object", {"name": "TestCamera"}), "blender_inspect_object camera")
        expect(camera["type"] == "CAMERA" and camera["camera"]["lens_mm"] > 0, "unexpected camera info")
        light = structured(await callTool(session, "blender_inspect_object", {"name": "KeyLight"}), "blender_inspect_object light")
        expect(light["type"] == "LIGHT" and light["light"]["light_type"] == "POINT", "unexpected light info")
        missing = await callTool(session, "blender_inspect_object", {"name": "NoSuchObject"})
        expect(missing.is_error is True and "Object not found" in str(missing.content), "missing object should return clear tool error")
        results["inspect_object"] = {"cube": inspected, "camera_lens_mm": camera["camera"]["lens_mm"], "light_type": light["light"]["light_type"]}
        print("[PASS] blender_inspect_object mesh/camera/light/error handling")

        materials = structured(await callTool(session, "blender_list_materials", {"limit": 10}), "blender_list_materials")
        expect(materials["total"] >= 2 and {entry["name"] for entry in materials["materials"]} >= {"MatRed", "MatBlue"}, f"unexpected materials: {materials}")
        filtered_materials = structured(await callTool(session, "blender_list_materials", {"name_contains": "blue"}), "blender_list_materials filter")
        expect([entry["name"] for entry in filtered_materials["materials"]] == ["MatBlue"], f"unexpected material filter: {filtered_materials}")
        collections = structured(await callTool(session, "blender_list_collections"), "blender_list_collections")
        props_collection = next((entry for entry in collections["collections"] if entry["name"] == "Props"), None)
        expect(props_collection is not None and props_collection["object_count"] == 3, f"unexpected collections: {collections}")
        results["list_materials"] = {"total": materials["total"], "names": sorted(entry["name"] for entry in materials["materials"])}
        results["list_collections"] = {"total": collections["total"], "props_object_count": props_collection["object_count"]}
        print("[PASS] blender_list_materials + blender_list_collections")

    await withSession((project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip(), runTests)
    return results


async def testWoodlandSession() -> dict[str, Any]:
    async def runTests(session: ClientSession) -> dict[str, Any]:
        await session.initialize()
        info = structured(await callTool(session, "blender_scene_info"), "woodland blender_scene_info")
        expect(info["blender_version"].startswith("5."), "unexpected Blender version for Woodland")
        listed = structured(await callTool(session, "blender_list_objects", {"limit": 5}), "woodland blender_list_objects")
        expect(listed["total"] == info["object_count"] and len(listed["objects"]) <= 5, "Woodland object list mismatch")
        materials = structured(await callTool(session, "blender_list_materials", {"limit": 5}), "woodland blender_list_materials")
        expect(materials["total"] == info["material_count"], "Woodland material list mismatch")
        inspected_name = listed["objects"][0]["name"] if listed["objects"] else None
        inspected = None
        if inspected_name is not None:
            inspected = structured(await callTool(session, "blender_inspect_object", {"name": inspected_name}), "woodland blender_inspect_object")
            expect(inspected["name"] == inspected_name, "Woodland inspect name mismatch")
        info_text = json.dumps(info, ensure_ascii=True)
        expect("Woodland_Cottage_Astra.blend" not in info_text and "I:\\\\Downloads" not in info_text, "Woodland scene_info leaked local path")
        print(f"[PASS] Woodland read-only snapshot: objects={info['object_count']}, materials={info['material_count']}, collections={info['collection_count']}")
        return {"scene_info": info, "first_objects": [entry["name"] for entry in listed["objects"]], "materials_checked": materials["total"]}

    return await withSession((project_root / "runtime" / "auth_token.txt").read_text(encoding="utf-8").strip(), runTests)


def main() -> int:
    report: dict[str, Any] = {
        "test": "M5 Blender read-only MCP local validation",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {"os": platform.platform(), "python_version": platform.python_version()},
        "results": {},
        "status": "FAIL",
    }
    artifact_dir = getArtifactRoot() / f"m5-blender-test-{uuid.uuid4().hex[:8]}"
    artifact_dir.mkdir(parents=True, exist_ok=True)
    server_started = False
    try:
        expect(not (project_root / "runtime" / "state.json").exists(), "service is already running; run stop.ps1 before tests")
        expect(not isPortOpen(8765), "port 8765 already in use")
        blender_exe = resolveBlenderExe()
        fixture_path = createFixture(blender_exe, artifact_dir)
        fixture_hash_before = sha256File(fixture_path)
        fixture_mtime_before = fixture_path.stat().st_mtime_ns

        startBlenderServer(blender_exe, fixture_path)
        server_started = True
        fixture_results = asyncio.run(testFixtureSession())
        workers_during = workerProcesses("blender_fixture.blend")
        expect(len(workers_during) == 1, f"expected one Blender worker, found {len(workers_during)}")
        expect(sha256File(fixture_path) == fixture_hash_before and fixture_path.stat().st_mtime_ns == fixture_mtime_before, "fixture .blend file was modified")
        report["results"]["fixture"] = {"sha256_before": fixture_hash_before, "sha256_after": sha256File(fixture_path), "unchanged": True, "tools": fixture_results}
        print("[PASS] fixture .blend SHA-256 and mtime unchanged")

        stopServer()
        server_started = False
        expect(not (project_root / "runtime" / "state.json").exists(), "state not removed after stop")
        expect(not (project_root / "runtime" / "auth_token.txt").exists(), "token file not removed after stop")
        expect(not workerProcesses(), "worker remained after fixture stop")
        report["results"]["worker_cleanup"] = {"workers_during": len(workers_during), "workers_after_stop": 0}
        print("[PASS] Blender worker started on demand and exited after server stop")

        if woodland_file.exists():
            woodland_hash_before = sha256File(woodland_file)
            woodland_mtime_before = woodland_file.stat().st_mtime_ns
            startBlenderServer(blender_exe, woodland_file)
            server_started = True
            woodland_results = asyncio.run(testWoodlandSession())
            expect(sha256File(woodland_file) == woodland_hash_before and woodland_file.stat().st_mtime_ns == woodland_mtime_before, "Woodland .blend was modified")
            report["results"]["woodland"] = {
                "source_name": woodland_file.name,
                "sha256_before": woodland_hash_before,
                "sha256_after": sha256File(woodland_file),
                "unchanged": True,
                "scene_info": woodland_results["scene_info"],
                "first_objects": woodland_results["first_objects"],
            }
            print("[PASS] Woodland_Cottage_Astra.blend SHA-256 and mtime unchanged")
            stopServer()
            server_started = False
            expect(not workerProcesses(), "worker remained after Woodland stop")
        else:
            report["results"]["woodland"] = {"skipped": True, "reason": "Woodland scene file not found"}

        report["status"] = "PASS"
        return 0
    except Exception as exc:
        report["error"] = f"{type(exc).__name__}: {exc}"
        print(f"[FAIL] {type(exc).__name__}: {exc}", file=sys.stderr)
        import traceback

        def printLeaves(error: BaseException) -> None:
            if isinstance(error, BaseExceptionGroup):
                for child in error.exceptions:
                    printLeaves(child)
            else:
                traceback.print_exception(type(error), error, error.__traceback__)

        printLeaves(exc)
        return 1
    finally:
        if server_started or (project_root / "runtime" / "state.json").exists():
            try:
                runPowershell([str(project_root / "stop.ps1")], capture_output=False)
            except Exception:
                pass
        shutil.rmtree(artifact_dir, ignore_errors=True)
        output_path = reports_dir / default_report_out.name
        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
        print(f"Report: {output_path}")


if __name__ == "__main__":
    sys.exit(main())
