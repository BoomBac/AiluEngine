"""M3 native semantic-assets acceptance. Run through run_semantic_assets.ps1."""
import argparse
import ctypes
from contextlib import ExitStack
from ctypes import wintypes
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback

sys.dont_write_bytecode = True
from acceptance import Fixture, RunEditor, Write, Reject


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "editor", "mcp", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    parser.add_argument("--smoke-only", action="store_true", help="Run the small native API fixture; never satisfies the 30-asset gate")
    parser.add_argument("--inventory", type=Path, help="Reviewed local inventory JSON; see examples/semantic_assets/README.md")
    args = parser.parse_args()
    if args.smoke_only == bool(args.inventory):
        parser.error("Select exactly one of --smoke-only or --inventory")
    repo, output = args.repo.resolve(), args.output.resolve()
    sys.path.insert(0, str(repo / "Tools/GameCreation"))
    sys.path.insert(0, str(repo / "Tools/GameCreation/examples"))
    from semantic_assets.inventory import Load as LoadInventory, Stage
    entries = LoadInventory(args.inventory) if args.inventory else None
    from ailu import connect
    from ailu.transport import McpError

    project, descriptor, runtime = Fixture(repo, output)
    runner = ["dotnet", str(args.mcp.resolve())]
    report = dict(result="FAIL", semantic_gate="NOT_RUN", scope="semantic scene and native API smoke" if entries else "native API smoke", steps={}, timings={})
    saved = {}
    staged = Stage(entries, project) if entries else None
    if entries:
        report["inventory"] = dict(path=str(args.inventory.resolve()), sha256=hashlib.sha256(args.inventory.read_bytes()).hexdigest(), count=len(entries))
    project_id = json.loads(descriptor.read_text(encoding="utf-8-sig"))["_project_guid"]

    def Digest(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()

    diff = subprocess.check_output(["git", "-C", str(repo), "diff", "--binary"])
    (output / "source.diff").write_bytes(diff)
    source_hashes = {str(path.relative_to(repo)): Digest(path) for path in (repo / "Tools/GameCreation").rglob("*")
                     if path.is_file() and "__pycache__" not in path.parts}
    Write(output / "tool-source-hashes.json", source_hashes)
    report["provenance"] = dict(command=sys.argv, editor_sha256=Digest(args.editor), mcp_sha256=Digest(args.mcp),
                                engine_sha256=Digest(args.editor.parent / "Engine_d.dll"),
                                source_diff_sha256=hashlib.sha256(diff).hexdigest(), project_guid=project_id,
                                tool_source_hashes="tool-source-hashes.json")

    def Audit(label):
        session = json.loads((project / ".ailu/editor_session.json").read_text(encoding="utf-8-sig"))
        pid = session["pid"]
        user32 = ctypes.WinDLL("user32", use_last_error=True)
        user32.GetForegroundWindow.restype = wintypes.HWND
        user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        user32.IsWindowVisible.argtypes = [wintypes.HWND]
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        windows = []

        def Owner(handle):
            owner = wintypes.DWORD()
            user32.GetWindowThreadProcessId(handle, ctypes.byref(owner))
            return owner.value

        @callback_type
        def Visit(handle, _):
            if Owner(handle) == pid:
                windows.append(dict(handle=int(handle), visible=bool(user32.IsWindowVisible(handle))))
            return True

        user32.EnumWindows(Visit, 0)
        observation = dict(label=label, startup="SW_HIDE", editor_pid=pid, foreground_pid=Owner(user32.GetForegroundWindow()),
                           windows=windows)
        report.setdefault("desktop_observations", []).append(observation)
        assert observation["foreground_pid"] != pid and windows and not any(w["visible"] for w in windows), observation

    def Query(game, name):
        return game.Call("scene.query_entities", dict(name=name, name_match="exact"))["items"]

    def Entity(game, name):
        items = Query(game, name)
        assert len(items) == 1, (name, items)
        return items[0]["entity_guid"]

    def Position(game, guid):
        return game.Call("scene.inspect_entity", dict(entity_guid=guid))["world_transform"]["position"]

    def Near(actual, expected, tolerance=0.001):
        assert len(actual) == len(expected) and all(abs(a - b) <= tolerance for a, b in zip(actual, expected)), (actual, expected)

    def Load(game, guid):
        session = "semantic-acceptance"
        request = game.Call("asset.load", dict(asset_guid=guid, session_id=session))["request_id"]
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            status = game.Call("asset.await_ready", dict(request_id=request, session_id=session, timeout_ms=120000))
            if status["state"] == "ready":
                return request
            if status["state"] not in ("queued", "loading", "reloading"):
                raise RuntimeError(f"Asset load failed: {status}")
            time.sleep(0.1)
        raise TimeoutError("Asset load timed out")

    def Release(game, request):
        # A failed write may block further calls. Preserve the original error and let
        # the task-owned Editor exit rather than bypassing the write guard.
        pending_error = sys.exc_info()[0] is not None
        try:
            game.Call("asset.release", dict(request_id=request, session_id="semantic-acceptance"))
        except Exception as error:
            report.setdefault("cleanup_errors", []).append(dict(request_id=request, error=str(error)))
            if not pending_error:
                raise
    def InspectImported(game, mesh_guid, material_guid, probe_guid):
        mesh = game.Call("asset.inspect", dict(asset_guid=mesh_guid))
        material = game.Call("asset.inspect", dict(asset_guid=material_guid))
        assert mesh["asset_guid"] == mesh_guid and mesh["type"] == "Ailu.Render.Mesh", mesh
        assert material["asset_guid"] == material_guid and material["type"] == "Ailu.Render.Material", material
        edges = [edge for edge in mesh["dependencies"] if edge["asset_guid"] == material_guid]
        assert any(edge["type"] in ("runtime", "build_and_runtime") and "Materials[0]" in edge["origins"] for edge in edges), mesh
        probe = game.Call("scene.inspect_entity", dict(entity_guid=probe_guid, include_mesh_summary=True))
        data = probe["mesh_data"]
        assert data["mesh_guid"] == mesh_guid, data
        assert material_guid in {slot["asset_guid"] for slot in data["material_slots"]}, data
        return dict(mesh=mesh, material=material, probe=probe)
    def Work():
        Audit("start")
        with connect(project=project, runner=runner, allow_write=True, trace_path=output / "native.trace.jsonl") as game:
            cube_uri = "engine://Meshs/src_res/cube.alasset"
            sphere_uri = "engine://Meshs/src_res/sphere.alasset"
            cube = game.ResolveAsset(cube_uri, "Ailu.Render.Mesh")["asset_guid"]
            sphere = game.ResolveAsset(sphere_uri, "Ailu.Render.Mesh")["asset_guid"]
            requests = []
            try:
                for guid in (cube, sphere):
                    requests.append(Load(game, guid))
                # Two locally licensed source palettes exercise real source reimport and stale detection.
                source_dir = project / "Assets/FixtureSources"
                source_dir.mkdir(parents=True, exist_ok=True)
                template = repo / "Engine/Res/ProjTemplate/first-person"
                original = template / "Assets/Textures/KenneyBlasterPalette.png"
                replacement = template / "Assets/Textures/KenneyStationPalette.png"
                notice = template / "Notices/blaster-kit-LICENSE.txt"
                shutil.copy2(original, source_dir / original.name)
                shutil.copy2(notice, source_dir / notice.name)
                shutil.copy2(template / "Notices/space-station-kit-LICENSE.txt", source_dir / "space-station-kit-LICENSE.txt")
                texture_uri = "project://FixtureSources/KenneyBlasterPalette.alasset"
                texture = game.Call("asset.create", dict(kind="texture", asset_path=texture_uri,
                                                        source_path="project://FixtureSources/KenneyBlasterPalette.png"))

                model = template / "Assets/Meshes/KenneySentry.gltf"
                shutil.copy2(model, source_dir / model.name)
                # Invalid source fixtures must be rejected before the importer creates any destination.
                document = json.loads(model.read_text(encoding="utf-8"))
                cases = (
                    ("Cycle", [{"mesh": 0, "children": [0]}], [0], "glTF node cycle or depth limit exceeded"),
                    ("Expanded", [{"mesh": 0} for _ in range(4096)], list(range(4096)),
                     "glTF expanded primitive or element budget exceeded"),
                )
                rejected = []
                for label, nodes, roots, message in cases:
                    invalid = dict(document, nodes=nodes, scenes=[{"nodes": roots}], scene=0)
                    source = source_dir / f"{label}.gltf"
                    Write(source, invalid)
                    state = game.Call("editor.get_state")
                    rejection = Reject(lambda: game.ImportMesh(f"project://FixtureSources/{label}.gltf",
                                                               f"project://Rejected{label}"), McpError, "invalid_argument")
                    assert message in rejection["message"], rejection
                    assert not (project / f"Assets/Rejected{label}").exists()
                    assert not game.Call("asset.query", dict(path_prefix=f"project://Rejected{label}"))["items"]
                    assert game.Call("editor.get_state")["scene_edit_revision"] == state["scene_edit_revision"]
                    rejected.append(dict(case=label, rejection=rejection, source_sha256=Digest(source)))
                report["steps"]["import_rejections"] = rejected

                imported = game.Call("asset.import_mesh", dict(source_path="project://FixtureSources/KenneySentry.gltf",
                                                                destination_dir="project://ImportedSentry"))
                meshes = [item for item in imported["outputs"] if item["type"] == "Ailu.Render.Mesh"]
                assert len(meshes) == 1, imported
                imported_uri = meshes[0]["path"]
                requests.append(Load(game, meshes[0]["asset_guid"]))
                materials = [item for item in imported["outputs"] if item["type"] == "Ailu.Render.Material"]
                assert len(materials) == 1, imported
                material_guid = materials[0]["asset_guid"]
                requests.append(Load(game, material_guid))
                probe = game.Scene().Plan()
                probe.Spawn("ImportedMaterialProbe", mesh=imported_uri, position=[20, 0, 20])
                probe.Preview()
                probe.Apply()
                saved["imported_probe"] = Entity(game, "ImportedMaterialProbe")
                saved["imported_material"] = material_guid
                saved["imported_mesh"] = meshes[0]["asset_guid"]
                report["steps"]["import_dependencies"] = InspectImported(game, saved["imported_mesh"], material_guid, saved["imported_probe"])
                report["steps"]["mesh_import"] = dict(receipt=imported, source_sha256=Digest(model))
                floor_source = template / "Assets/Meshes/ArenaSurface.gltf"
                floor_document = json.loads(floor_source.read_text(encoding="utf-8"))
                assert floor_document["asset"]["generator"] == "Ailu original sample authoring"
                shutil.copy2(floor_source, source_dir / floor_source.name)
                shutil.copy2(template / "Notices/DEPENDENCIES-AND-LICENSE.md", source_dir / "Ailu-sample-provenance.md")
                floor_import = game.ImportMesh("project://FixtureSources/ArenaSurface.gltf", "project://ImportedFloor")
                floor_meshes = [item for item in floor_import["outputs"] if item["type"] == "Ailu.Render.Mesh"]
                assert len(floor_meshes) == 1, floor_import
                floor_uri = floor_meshes[0]["path"]
                requests.append(Load(game, floor_meshes[0]["asset_guid"]))
                saved["floor_uri"] = floor_uri
                report["steps"]["floor_import"] = dict(receipt=floor_import, source_sha256=Digest(floor_source),
                    provenance="Ailu original sample authoring; first-person/Notices/DEPENDENCIES-AND-LICENSE.md")
                catalog = game.Assets()
                start = time.monotonic()
                report["steps"]["rebuild"] = catalog.Rebuild()
                report["timings"]["rebuild_seconds"] = time.monotonic() - start
                imported_record = catalog.Measure(meshes[0]["asset_guid"])
                assert imported_record["bounds"] and imported_record["metadata_status"] == "ready", imported_record
                assert imported_record["geometry_source_matches"] is True, imported_record
                cube_record = catalog.GetCurrent(cube)
                assert cube_record["metadata_status"] == "unknown" and cube_record["geometry_source_matches"] is False, cube_record
                sphere_record = catalog.GetCurrent(sphere)
                assert sphere_record["metadata_status"] == "unknown" and sphere_record["geometry_source_matches"] is False, sphere_record
                floor_record = catalog.Measure(floor_uri)
                assert floor_record["geometry_source_matches"] is True and floor_record["bounds"], floor_record
                report["steps"]["measured_assets"] = [cube_record, sphere_record, floor_record, imported_record]
                # Capture actual native thumbnails, with source/snapshot proof retained in the manifest.
                sheet = game.AssetPreviews().ContactSheet(
                    [cube_uri, sphere_uri, imported_uri, "engine://Materials/MAT_Red.alasset"], project_guid=project_id,
                    output=project / ".ailu/game-creation/previews/smoke", resolution=128)
                assert sheet["count"] == 4 and Path(sheet["contact_sheet"]).is_file(), sheet
                for item in sheet["items"]:
                    image = Path(sheet["contact_sheet"]).parent / item["file"]
                    assert Digest(image) == item["sha256"] and image.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"), item
                repeated = game.AssetPreviews().Capture(sphere_uri, project_guid=project_id, resolution=128)
                assert repeated["sha256"] == sheet["items"][1]["sha256"], repeated["status"]
                assert repeated["status"]["request_id"] == sheet["items"][1]["status"]["request_id"], repeated["status"]
                rows = catalog.Search(sphere_uri, type="mesh", limit=1)
                assert len(rows) == 1 and rows[0]["guid"] == sphere and rows[0]["thumbnail"], rows
                thumbnail = catalog.GetThumbnail(sphere)
                assert Digest(thumbnail) == sheet["items"][1]["sha256"], thumbnail
                imported_preview = sheet["items"][2]
                expected_match = "matched" if imported_preview["record"]["snapshot_source_matches"] is True else "unknown"
                assert imported_preview["source_match"] == expected_match, imported_preview
                assert catalog.Get(meshes[0]["asset_guid"])["thumbnail"]["source_match"] == expected_match
                report["steps"]["thumbnail_search"] = dict(record=rows[0], verified_path=str(thumbnail),
                                                            imported_source_match=expected_match)
                report["steps"]["previews"] = sheet
                # Manual labels survive a derived-index rebuild, including their license proof.
                texture_guid = texture["asset_guid"]
                label = catalog.SetLabel(texture_guid, source="M3 smoke fixture", date="2026-12-16", expected_revision=0,
                                         tags=["palette"], license=dict(id="CC0-1.0", source="Assets/FixtureSources/blaster-kit-LICENSE.txt"))
                catalog.Rebuild()
                assert catalog.Get(texture_guid)["source_license"]["status"] == "local_notice"
                before = catalog.GetCurrent(texture_guid)
                original_copy = source_dir / original.name
                old_digest = Digest(original_copy)
                shutil.copyfile(replacement, original_copy)  # Edit only the private source image.
                assert Digest(original_copy) != old_digest
                report["steps"]["source_stale"] = Reject(lambda: catalog.GetCurrent(texture_guid), ValueError)
                reimport = game.Call("asset.reimport", dict(asset_guid=texture_guid))
                catalog.Refresh()
                after = catalog.GetCurrent(texture_guid)
                assert after["source_hash"] != before["source_hash"] and after["guid"] == texture_guid, (before, after)
                # The source now belongs to the second CC0 pack.
                relabel = catalog.SetLabel(texture_guid, source="M3 smoke fixture", date="2026-12-16", expected_revision=1,
                                           license=dict(id="CC0-1.0", source="Assets/FixtureSources/space-station-kit-LICENSE.txt"))
                new_digest = Digest(original_copy)
                moved = game.Call("asset.move", dict(asset_guid=texture_guid, expected_path=after["uri"],
                                                     expected_revision=after["revision"],
                                                     expected_published_revision=after["published_revision"],
                                                     target_path="project://FixtureSources/RenamedPalette.alasset"))
                report["steps"]["move_stale"] = Reject(lambda: catalog.GetCurrent(texture_guid), ValueError)
                catalog.Refresh()
                moved_record = catalog.GetCurrent(texture_guid)
                assert moved_record["uri"] == "project://FixtureSources/RenamedPalette.alasset", moved_record
                assert moved_record["source_license"]["status"] == "local_notice", moved_record
                game.Call("asset.delete", dict(asset_guid=texture_guid))
                catalog.Refresh()
                deleted = catalog.Get(texture_guid)
                assert deleted["stale"] and deleted["stale_reason"] == "deleted_or_unavailable", deleted
                report["steps"]["asset_lifecycle"] = dict(before=before, after=after, deleted=deleted, reimport=reimport, moved=moved, moved_record=moved_record,
                                                          label=label, relabel=relabel, source_sha256_before=old_digest,
                                                          source_sha256_after=new_digest)

                # Compare identical exact-URI lookups, including transport request counts.
                report["timings"]["lookup"] = {}
                native_call = game.Call
                calls = [0]
                def Counted(method, arguments=None):
                    calls[0] += 1
                    return native_call(method, arguments)
                game.Call = Counted
                for name in ("raw", "cached"):
                    calls[0] = 0
                    start = time.monotonic()
                    for _ in range(20):
                        if name == "raw":
                            rows = game.Call("asset.query", dict(path_prefix=sphere_uri, limit=10))["items"]
                        else:
                            rows = catalog.Search(sphere_uri, type="mesh")
                        assert len(rows) == 1
                        assert rows[0].get("asset_guid", rows[0].get("guid")) == sphere
                    report["timings"]["lookup"][name] = dict(seconds=time.monotonic() - start, iterations=20,
                                                                native_calls=calls[0])

                game.Call = native_call

                bounds = floor_record["bounds"]
                size = [bounds["max"][i] - bounds["min"][i] for i in range(3)]
                assert size[0] > 0 and size[2] > 0, bounds
                assert floor_document["nodes"] == [{"name": "ArenaSurface", "mesh": 0}]
                accessor = floor_document["accessors"][floor_document["meshes"][0]["primitives"][0]["attributes"]["POSITION"]]
                assert accessor["min"][1] == accessor["max"][1], accessor
                for axis in range(3):
                    assert bounds["min"][axis] <= accessor["min"][axis] + 1e-6, (bounds, accessor)
                    assert bounds["max"][axis] >= accessor["max"][axis] - 1e-6, (bounds, accessor)
                scale = [50 / size[0], 1, 50 / size[2]]
                position = [-(bounds["min"][0] + bounds["max"][0]) * scale[0] / 2,
                            -accessor["min"][1] * scale[1],
                            -(bounds["min"][2] + bounds["max"][2]) * scale[2] / 2]
                plan = game.Scene().Plan()
                plan.Spawn("M3Ground", mesh=floor_uri, position=position, scale=scale)
                plan.Spawn("ManualKeep", mesh=cube_uri, position=[20, 0.5, 20])
                camera = plan.CreateEntity("M3Camera")
                plan.AddComponent(camera, "Ailu.ECS.CCamera")
                plan.SetProperty(camera, "Ailu.ECS.TransformComponent", "_local_transform._position", [0, 12, -18])
                plan.SetProperty(camera, "Ailu.ECS.TransformComponent", "_local_transform._rotation", [0.19866933, 0, 0, 0.98006658])
                light = plan.CreateEntity("M3Sun")
                plan.AddComponent(light, "Ailu.ECS.LightComponent")
                plan.SetProperty(light, "Ailu.ECS.TransformComponent", "_local_transform._rotation", [0.3, 0, 0, 0.9539392])
                plan.SetProperty(light, "Ailu.ECS.LightComponent", "_type", "kDirectional")
                plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity_unit", "kLux")
                plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity", 50000.0)
                plan.Preview()
                plan.Apply()
                ground = Entity(game, "M3Ground")
                saved["manual"] = Entity(game, "ManualKeep")
                saved["camera"] = Entity(game, "M3Camera")
                saved["ground"] = ground
                scene = game.Scene()
                ground_hit = game.Call("scene.raycast", dict(scene_guid=scene.guid, expected_scene_revision=scene.revision,
                    ground_entity_guid=ground, origin=[0, 5, 0], direction=[0, -1, 0], max_distance=10))
                assert ground_hit["hit"] and ground_hit["entity_guid"] == ground and ground_hit["precision"] == "triangle", ground_hit
                Near(ground_hit["point"], [0, 0, 0], tolerance=1e-4)
                report["steps"]["ground_triangle"] = dict(hit=ground_hit, source_position_bounds=[accessor["min"], accessor["max"]],
                                                          measured_bounds=bounds)
                # Change only the task-owned imported source, keeping the published Mesh untouched.
                copied_sources = list((project / "Assets/ImportedSentry").glob("*.gltf"))
                assert len(copied_sources) == 1, copied_sources
                copied_source = copied_sources[0]
                original_bytes = copied_source.read_bytes()
                assert hashlib.sha256(original_bytes).hexdigest() == Digest(model)
                baseline = catalog.Measure(imported_uri)
                assert baseline["geometry_source_matches"] is True, baseline
                original_state = game.Call("editor.get_state")
                try:
                    changed = json.loads(original_bytes)
                    root_index = changed["scenes"][changed.get("scene", 0)]["nodes"][0]
                    root_node = changed["nodes"][root_index]
                    assert "matrix" not in root_node
                    translation = list(root_node.get("translation", [0, 0, 0]))
                    translation[0] += 0.5
                    root_node["translation"] = translation
                    copied_source.write_text(json.dumps(changed), encoding="utf-8")
                    catalog.Refresh(persist=False)
                    changed_record = catalog.Measure(imported_uri, persist=False)
                    assert changed_record["geometry_source_matches"] is False, changed_record
                    assert changed_record["bounds"] != baseline["bounds"], (baseline, changed_record)
                    assert changed_record["published_revision"] == baseline["published_revision"], (baseline, changed_record)
                    rejected = Reject(lambda: scene.Layout(catalog).PlaceOnGround(
                        imported_uri, [6, 0], ground, name="ChangedSourceMustNotPlace", ray_start_y=5, max_distance=10), ValueError)
                    assert "match" in rejected["message"] or "proven" in rejected["message"], rejected
                    assert not Query(game, "ChangedSourceMustNotPlace")
                    assert game.Call("editor.get_state")["scene_edit_revision"] == original_state["scene_edit_revision"]
                    report["steps"]["mesh_source_change"] = dict(baseline=baseline, changed=changed_record, rejection=rejected,
                        original_sha256=hashlib.sha256(original_bytes).hexdigest(), changed_sha256=Digest(copied_source))
                finally:
                    copied_source.write_bytes(original_bytes)
                catalog.Refresh(persist=False)
                restored = catalog.Measure(imported_uri)
                assert restored["geometry_source_matches"] is True and restored["bounds"] == baseline["bounds"], restored
                report["steps"]["mesh_source_change"]["restored"] = restored

                def Layout():
                    layout = scene.Layout(catalog)
                    layout.PlaceOnGround(imported_uri, [-5, 0], ground, name="M3Single", ray_start_y=5, max_distance=10)
                    layout.PlaceOnGround(imported_uri, [6, 0], ground, name="M3Imported", ray_start_y=5, max_distance=10)
                    layout.PlaceAlongPath(imported_uri, [[-6, -5], [6, -5]], 4, ground, name="M3Path",
                                          ray_start_y=5, max_distance=10, min_spacing=0.5)
                    result = layout.Scatter(imported_uri, [[-8, 2], [8, 12]], 8, ground, name="M3Scatter", seed=917,
                                            ray_start_y=5, max_distance=10, min_spacing=1.0, max_attempts=64)
                    assert result["complete"], result
                    return layout, result

                start = time.monotonic()
                _, first = Layout()
                layout, second = Layout()
                def Geometry(result):
                    return [{k: v for k, v in item.items() if k != "entity"} for item in result["placements"]]
                assert Geometry(first) == Geometry(second), (first, second)
                for item in second["placements"]:
                    record = catalog.GetCurrent(item["asset_guid"])
                    lower = record["bounds"]["min"][1]
                    assert abs(item["position"][1] + lower - item["ground_point"][1]) < 0.001, item
                footprints = [p["footprint"] for p in second["placements"] if p["entity"] and
                              p["position"][2] >= 2]
                for i, a in enumerate(footprints):
                    for b in footprints[:i]:
                        dx = max(a[0] - b[2], b[0] - a[2], 0)
                        dz = max(a[1] - b[3], b[1] - a[3], 0)
                        assert math.hypot(dx, dz) >= 1 - 1e-6, (a, b)
                assert not Query(game, "M3Single")
                preview = layout.Preview()
                assert not Query(game, "M3Single"), "Preview mutated the scene"
                receipt = layout.Apply()
                report["timings"]["layout_seconds"] = time.monotonic() - start
                report["steps"]["layout"] = dict(first=first, second=second, preview=preview, receipt=receipt)
                saved["single"] = Entity(game, "M3Single")
                saved["imported"] = Entity(game, "M3Imported")
                saved["imported_mesh"] = meshes[0]["asset_guid"]
                saved["path"] = [Entity(game, f"M3Path_{i}") for i in range(4)]
                saved["scatter"] = [Entity(game, f"M3Scatter_{i}") for i in range(8)]
                for item, guid in zip(second["placements"], [saved["single"], Entity(game, "M3Imported")] + saved["path"] + saved["scatter"]):
                    Near(Position(game, guid), item["position"])
                game.Call("editor.undo")
                assert not Query(game, "M3Single")
                game.Call("editor.redo")
                assert Entity(game, "M3Single") == saved["single"]
                assert Entity(game, "ManualKeep") == saved["manual"]

                stale = game.Scene().Layout(catalog)
                stale.PlaceOnGround(imported_uri, [0, 0], ground, name="NeverApplied", ray_start_y=5, max_distance=10)
                stale.Preview()
                edit = game.Scene().Plan()
                edit.SetProperty(saved["single"], "Ailu.ECS.TransformComponent", "_local_transform._position", [-4, 2, 0])
                edit.Apply()
                report["steps"]["stale"] = Reject(stale.Apply, ValueError)
                assert not Query(game, "NeverApplied")
                Near(Position(game, saved["single"]), saved.get("smoke_single_position", [-4, 2, 0]))
                game.Call("scene.delete_entity", dict(entity_guid=saved["scatter"][-1]))
                assert not Query(game, "M3Scatter_7")
                assert Entity(game, "ManualKeep") == saved["manual"]
                saved["scatter"].pop()
                game.Scene().Save()
                report["steps"]["capture"] = game.Capture(view="camera", camera_guid=saved["camera"],
                                                          output=output / "scene.png", width=960, height=540)
                Write(output / "identities.json", saved)
            finally:
                for request in requests:
                    Release(game, request)
        Audit("after_work")

    def Cli():
        environment = os.environ.copy()
        environment["PYTHONPATH"] = str(repo / "Tools/GameCreation")
        command = [sys.executable, "-B", "-m", "ailu", "--project", str(project), "--runner", json.dumps(runner)]
        results = {}
        report["steps"]["cli"] = results
        for label, arguments in (
            ("status", ["assets-status"]),
            ("search", ["assets-search", "engine://Meshs/src_res/cube.alasset", "--type", "mesh", "--limit", "1"]),
        ):
            process = subprocess.run(command + arguments, capture_output=True, text=True, encoding="utf-8",
                                     timeout=180, env=environment, creationflags=subprocess.CREATE_NO_WINDOW)
            (output / f"cli-{label}.stdout.json").write_text(process.stdout, encoding="utf-8")
            (output / f"cli-{label}.stderr.log").write_text(process.stderr, encoding="utf-8")
            result = json.loads(process.stdout)
            results[label] = dict(exit_code=process.returncode, response=result)
            assert process.returncode == 0 and result["ok"], results[label]
        assert results["status"]["response"]["result"]["loaded"], results
        rows = results["search"]["response"]["result"]
        assert len(rows) == 1 and rows[0]["uri"] == "engine://Meshs/src_res/cube.alasset", rows
        assert rows[0]["type"] == "Ailu.Render.Mesh" and rows[0]["reasons"] == ["exact_uri"], rows


    def MeasureCurrent(game, catalog, guid):
        # Import may publish a newer snapshot after registration. Re-observe only
        # that monotonic publication change; never accept changed source identity.
        deadline = time.monotonic() + 60
        while True:
            try:
                return catalog.Measure(guid, persist=False)
            except ValueError as error:
                if str(error) not in ("Asset identity or source changed; refresh the catalog",
                                      "Asset changed during measurement; refresh the catalog"):
                    raise
                previous = catalog.Get(guid)
                current = game.Call("asset.catalog_metadata", dict(asset_guid=guid))
                same = (current["asset_guid"] == previous["guid"] and current["path"] == previous["uri"] and
                        all(current.get(key) == previous.get(key) for key in ("type", "revision", "source_hash")))
                if not same or current["published_revision"] <= previous["published_revision"] or time.monotonic() >= deadline:
                    raise
                report.setdefault("publication_reobservations", []).append(dict(
                    guid=guid, previous=previous["published_revision"], current=current["published_revision"],
                    source_hash=current["source_hash"]))
                catalog.Refresh(persist=False)
    def Full():
        with connect(project=project, runner=runner, allow_write=True, timeout=180, trace_path=output / "semantic.trace.jsonl") as game, ExitStack() as resources:
            catalog = game.Assets()
            # The park has its own ground at z=60. Smoke objects remain untouched.
            floor = catalog.Measure(saved["floor_uri"], persist=False)
            bounds = floor["bounds"]
            extent = [b - a for a, b in zip(bounds["min"], bounds["max"])]
            floor_scale = [50 / extent[0], 1, 50 / extent[2]]
            floor_position = [-(bounds["min"][0] + bounds["max"][0]) * floor_scale[0] / 2, 0,
                              60 - (bounds["min"][2] + bounds["max"][2]) * floor_scale[2] / 2]
            ground_plan = game.Scene().Plan()
            ground_plan.Spawn("ParkGround", mesh=saved["floor_uri"], position=floor_position, scale=floor_scale)
            ground_plan.Preview()
            ground_plan.Apply()
            saved["park_ground"] = Entity(game, "ParkGround")
            imported = []
            report["steps"]["semantic_imports"] = imported
            for entry in staged:
                receipt = game.ImportMesh(entry["source_uri"], f"project://SemanticImport{entry['index']:02d}")
                meshes = [item for item in receipt["outputs"] if item["type"] == "Ailu.Render.Mesh"]
                assert len(meshes) == 1, receipt
                imported.append(dict(entry=entry, mesh=meshes[0], outputs=receipt["outputs"]))
                Write(output / "semantic-imports.json", imported)
            assert len({row["mesh"]["asset_guid"] for row in imported}) == len(staged)
            # Use the supplied chair's neutral gray-green material on the park
            # ground so source furniture and foliage remain visible under daylight.
            ground_import = next(row for row in imported if "chairDesk" in row["entry"]["source"])
            ground_material = next(item for item in ground_import["outputs"]
                                   if item["type"] == "Ailu.Render.Material" and item["path"].endswith("/MAT_metalMedium.alasset"))
            request = Load(game, ground_material["asset_guid"])
            resources.callback(Release, game, request)
            lighting = game.Scene().Plan()
            lighting.SetProperty(saved["park_ground"], "Ailu.ECS.StaticMeshComponent", "_material_guids", [ground_material["asset_guid"]])
            lighting.SetProperty(Entity(game, "M3Sun"), "Ailu.ECS.LightComponent", "_light._intensity", 3000.0)
            lighting.Preview()
            lighting.Apply()
            saved["park_ground_material"] = ground_material["asset_guid"]
            report["steps"]["visual_setup"] = dict(ground_material=ground_material, directional_lux=3000,
                                                    reason="Improve contrast in the task-owned scene")
            # Verify a source-authored wood material from the supplied furniture pack.
            table_import = next(row for row in imported if row["entry"]["category"] == "table")
            material_outputs = [item for item in table_import["outputs"] if item["type"] == "Ailu.Render.Material"]
            assert len(material_outputs) == 1, table_import
            semantic_mesh = table_import["mesh"]
            semantic_material = material_outputs[0]
            for guid in (semantic_mesh["asset_guid"], semantic_material["asset_guid"]):
                request = Load(game, guid)
                resources.callback(Release, game, request)
            probe = game.Scene().Plan()
            probe.Spawn("SemanticMaterialProbe", mesh=semantic_mesh["path"], position=[150, 0, 30])
            probe.Preview()
            probe.Apply()
            saved["semantic_probe"] = dict(mesh=semantic_mesh["asset_guid"], material=semantic_material["asset_guid"],
                                            entity=Entity(game, "SemanticMaterialProbe"))
            report["steps"]["semantic_dependencies"] = InspectImported(
                game, saved["semantic_probe"]["mesh"], saved["semantic_probe"]["material"], saved["semantic_probe"]["entity"])
            def ImportedIdentities():
                page = game.Call("asset.query", dict(path_prefix="project://SemanticImport", limit=500))
                assert not page["has_more"], page
                return sorted((item["asset_guid"], item["path"]) for item in page["items"])
            import_identities = ImportedIdentities()
            start = time.monotonic()
            catalog.Rebuild()
            for row in imported:
                record = MeasureCurrent(game, catalog, row["mesh"]["asset_guid"])
                assert record["metadata_status"] == "ready" and record["bounds"], record
                entry = row["entry"]
                row["record"] = catalog.SetLabel(record["guid"], source="M3 reviewed inventory", date="2026-12-16",
                                                  expected_revision=0, tags=entry["tags"], style=entry["style"],
                                                  pivot_hint=entry.get("pivot_hint"), placement="ground",
                                                  license=dict(id=entry["license"], source=entry["notice_path"]))
                assert row["record"]["source_license"]["status"] == "local_notice", row["record"]
            catalog.Refresh()
            report["timings"]["semantic_index_seconds"] = time.monotonic() - start
            Write(output / "semantic-imports.json", imported)
            queries = {
                "tree": dict(query="低多边形户外树木", type="mesh", tags=["tree", "outdoor"], style="lowpoly", size_min=3, size_max=10),
                "table": dict(query="室内木桌", type="mesh", tags=["table", "wood", "indoor"]),
                "chair": dict(query="游客座椅", type="mesh", tags=["chair"]),
            }
            matches = {}
            for category, query in queries.items():
                first = catalog.Search(**query, limit=40)
                assert first == catalog.Search(**query, limit=40), category
                known = {row["mesh"]["asset_guid"] for row in imported if row["entry"]["category"] == category}
                matches[category] = [record for record in first if record["guid"] in known]
                assert matches[category], (category, first)
                assert all(record["reasons"] for record in matches[category]), matches[category]
            tree = next((r for r in matches["tree"] if 3 <= r["bounds"]["max"][1] - r["bounds"]["min"][1] <= 10), None)
            assert tree is not None, "No reviewed tree has a measured height of 3..10 m"
            table, chair = matches["table"][0], matches["chair"][0]
            report["steps"]["semantic_search"] = matches
            cube_guid = game.ResolveAsset(saved["floor_uri"], "Ailu.Render.Mesh")["asset_guid"]
            # Placement requires a verified published snapshot. Pin only the selected assets.
            for guid in (tree["guid"], table["guid"], chair["guid"], cube_guid):
                request = Load(game, guid)
                resources.callback(Release, game, request)
            catalog.Refresh(persist=False)
            tree, table, chair = (catalog.Measure(r["guid"], persist=False) for r in (tree, table, chair))
            assert all(r["geometry_source_matches"] is True for r in (tree, table, chair)), (tree, table, chair)
            sheet_assets = [tree["guid"], table["guid"], chair["guid"]]
            sheet = game.AssetPreviews().ContactSheet(sheet_assets, project_guid=project_id,
                output=project / ".ailu/game-creation/previews/semantic", resolution=256)
            assert sheet["count"] == 3, sheet
            report["steps"]["semantic_previews"] = sheet

            def Fit(record, extent):
                bounds = record["bounds"]
                size = max(b - a for a, b in zip(bounds["min"], bounds["max"]))
                assert size > 0, bounds
                return [extent / size] * 3

            ground = saved["park_ground"]
            scene = game.Scene()
            cube = catalog.Measure(saved["floor_uri"], persist=False)
            cube_size = [b - a for a, b in zip(cube["bounds"]["min"], cube["bounds"]["max"])]
            path_scale = [1.6 / cube_size[0], 1, 1.8 / cube_size[2]]
            def Layout():
                layout = scene.Layout(catalog)
                layout.PlaceAlongPath(cube["uri"], [[0, 52], [0, 68]], 8, ground, name="ParkPath",
                                      ray_start_y=20, max_distance=30, scale=path_scale, min_spacing=0.2)
                for index, z in enumerate((53, 67)):
                    layout.PlaceOnGround(table["uri"], [6, z], ground, name=f"ParkTable_{index}",
                                         ray_start_y=20, max_distance=30, scale=Fit(table, 1.8), min_spacing=0.2)
                    for side, offset in enumerate((-1.7, 1.7)):
                        layout.PlaceOnGround(chair["uri"], [6, z + offset], ground, name=f"ParkChair_{index}_{side}",
                                             ray_start_y=20, max_distance=30, scale=Fit(chair, 0.8), min_spacing=0.2)
                result = layout.Scatter(tree["uri"], [[-22, 40], [-4, 80]], 4, ground, name="ParkTree", seed=917,
                                        ray_start_y=20, max_distance=30, min_spacing=1, max_attempts=80)
                assert result["complete"] and result["accepted"] == 18, result
                return layout, result

            start = time.monotonic()
            _, first = Layout()
            layout, second = Layout()
            def Geometry(result):
                return [{k: v for k, v in p.items() if k != "entity"} for p in result["placements"]]
            assert Geometry(first) == Geometry(second), (first, second)
            for p in second["placements"]:
                bounds = catalog.GetCurrent(p["asset_guid"])["bounds"]
                assert abs(p["position"][1] + bounds["min"][1] * p["scale"][1] - p["ground_point"][1]) < 0.001, p
            footprints = [p["footprint"] for p in second["placements"]]
            for index, a in enumerate(footprints):
                for b in footprints[:index]:
                    dx = max(a[0] - b[2], b[0] - a[2], 0)
                    dz = max(a[1] - b[3], b[1] - a[3], 0)
                    assert math.hypot(dx, dz) >= 0.2 - 1e-6, (a, b)
            preview = layout.Preview()
            receipt = layout.Apply()
            report["timings"]["semantic_layout_seconds"] = time.monotonic() - start
            assert ImportedIdentities() == import_identities, "Layout imported duplicate source assets"
            assert Entity(game, "ManualKeep") == saved["manual"]
            saved["park"] = []
            names = [f"ParkPath_{i}" for i in range(8)]
            names += [name for i in range(2) for name in (f"ParkTable_{i}", f"ParkChair_{i}_0", f"ParkChair_{i}_1")]
            names += [f"ParkTree_{i}" for i in range(4)]
            # Turn the measured path tiles into a wooden boardwalk. The 2 cm
            # surface lift is an explicit visual adjustment to avoid coplanar faces.
            boardwalk = game.Scene().Plan()
            boardwalk_positions = {}
            for index in range(8):
                name = f"ParkPath_{index}"
                guid = Entity(game, name)
                position = list(second["placements"][index]["position"])
                position[1] += 0.02
                boardwalk_positions[name] = position
                boardwalk.SetProperty(guid, "Ailu.ECS.TransformComponent", "_local_transform._position", position)
                boardwalk.SetProperty(guid, "Ailu.ECS.StaticMeshComponent", "_material_guids", [semantic_material["asset_guid"]])
            boardwalk.Preview()
            boardwalk.Apply()
            for name, placement in zip(names, second["placements"]):
                guid = Entity(game, name)
                position = boardwalk_positions.get(name, placement["position"])
                Near(Position(game, guid), position)
                saved["park"].append(dict(name=name, guid=guid, asset_guid=placement["asset_guid"], position=position))
            camera = game.Scene().Plan()
            camera_entity = camera.CreateEntity("ParkCamera")
            camera.AddComponent(camera_entity, "Ailu.ECS.CCamera")
            camera.SetProperty(camera_entity, "Ailu.ECS.TransformComponent", "_local_transform._position", [0, 24, 28])
            tilt = math.atan2(24, 32) / 2
            camera.SetProperty(camera_entity, "Ailu.ECS.TransformComponent", "_local_transform._rotation", [math.sin(tilt), 0, 0, math.cos(tilt)])
            detail_entity = camera.CreateEntity("ParkDetailCamera")
            camera.AddComponent(detail_entity, "Ailu.ECS.CCamera")
            camera.SetProperty(detail_entity, "Ailu.ECS.TransformComponent", "_local_transform._position", [6.8, 5, 46])
            detail_tilt = math.atan2(4.3, 8) / 2
            camera.SetProperty(detail_entity, "Ailu.ECS.TransformComponent", "_local_transform._rotation",
                               [math.sin(detail_tilt), 0, 0, math.cos(detail_tilt)])
            camera.Apply()
            saved["park_camera"] = Entity(game, "ParkCamera")
            saved["detail_camera"] = Entity(game, "ParkDetailCamera")
            game.Scene().Save()
            capture = game.Capture(view="camera", camera_guid=saved["park_camera"], output=output / "semantic-park.png", width=960, height=540)
            detail = game.Capture(view="camera", camera_guid=saved["detail_camera"], output=output / "semantic-furniture.png", width=960, height=540)
            report["steps"]["semantic_layout"] = dict(first=first, second=second, preview=preview, receipt=receipt, capture=capture, detail=detail)
            report["semantic_gate"] = "AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED"
            Write(output / "identities.json", saved)


    def Reopen():
        Audit("reopen")
        with connect(project=project, runner=runner, allow_write=True, trace_path=output / "reopen.trace.jsonl") as game, ExitStack() as resources:
            for guid in (saved["imported_mesh"], saved["imported_material"]):
                request = Load(game, guid)
                resources.callback(Release, game, request)
            assert Entity(game, "ImportedMaterialProbe") == saved["imported_probe"]
            report["steps"]["reopened_import_dependencies"] = InspectImported(
                game, saved["imported_mesh"], saved["imported_material"], saved["imported_probe"])
            if saved.get("semantic_probe"):
                probe = saved["semantic_probe"]
                for guid in (probe["mesh"], probe["material"]):
                    request = Load(game, guid)
                    resources.callback(Release, game, request)
                assert Entity(game, "SemanticMaterialProbe") == probe["entity"]
                report["steps"]["reopened_semantic_dependencies"] = InspectImported(
                    game, probe["mesh"], probe["material"], probe["entity"])
            assert Entity(game, "ManualKeep") == saved["manual"]
            assert Entity(game, "M3Ground") == saved["ground"]
            assert Entity(game, "M3Single") == saved["single"]
            Near(Position(game, saved["single"]), saved.get("smoke_single_position", [-4, 2, 0]))
            assert Entity(game, "M3Imported") == saved["imported"]
            imported_mesh = game.Call("scene.inspect_entity", dict(entity_guid=saved["imported"], include_mesh_summary=True))["mesh_data"]
            assert imported_mesh["mesh_guid"] == saved["imported_mesh"], imported_mesh
            Near(Position(game, saved["manual"]), [20, 0.5, 20])
            assert not Query(game, "M3Scatter_7")
            for i, guid in enumerate(saved["path"]):
                assert Entity(game, f"M3Path_{i}") == guid
            for i, guid in enumerate(saved["scatter"]):
                assert Entity(game, f"M3Scatter_{i}") == guid
            if saved.get("park_ground"):
                assert Entity(game, "ParkGround") == saved["park_ground"]
                request = Load(game, saved["park_ground_material"])
                resources.callback(Release, game, request)
                ground_mesh = game.Call("scene.inspect_entity", dict(entity_guid=saved["park_ground"], include_mesh_summary=True))["mesh_data"]
                assert saved["park_ground_material"] in {slot["asset_guid"] for slot in ground_mesh["material_slots"]}, ground_mesh
                assert Entity(game, "ParkCamera") == saved["park_camera"]
                assert Entity(game, "ParkDetailCamera") == saved["detail_camera"]
                scene = game.Scene()
                hit = game.Call("scene.raycast", dict(scene_guid=scene.guid, expected_scene_revision=scene.revision,
                    ground_entity_guid=saved["park_ground"], origin=[0, 5, 60], direction=[0, -1, 0], max_distance=10))
                assert hit["hit"] and hit["precision"] == "triangle", hit
                Near(hit["point"], [0, 0, 60], tolerance=1e-4)
                report["steps"]["reopened_ground"] = hit
            if saved.get("park"):
                catalog = game.Assets()
                catalog.Refresh()
                for guid in {item["asset_guid"] for item in saved["park"]}:
                    record = catalog.Measure(guid, persist=False)
                    assert record["bounds"] and record["metadata_status"] == "ready", record
            for item in saved.get("park", []):
                assert Entity(game, item["name"]) == item["guid"], item
                Near(Position(game, item["guid"]), item["position"])
                mesh = game.Call("scene.inspect_entity", dict(entity_guid=item["guid"], include_mesh_summary=True))["mesh_data"]
                assert mesh["mesh_guid"] == item["asset_guid"], (item, mesh)
                if item["name"] == "ParkPath_0":
                    assert saved["semantic_probe"]["material"] in {slot["asset_guid"] for slot in mesh["material_slots"]}, mesh
            report["steps"]["reopen"] = dict(saved)

    try:
        def Author():
            Work()
            Cli()
            if staged:
                Full()
        RunEditor(args.editor, descriptor, runtime, True, "author", output, Author)
        RunEditor(args.editor, descriptor, runtime, True, "reopen", output, Reopen)
        report["result"] = "AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED" if staged else "SMOKE_AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED"
    except Exception:
        report["error"] = traceback.format_exc()
        raise
    finally:
        Write(output / "report.json", report)


if __name__ == "__main__":
    Main()
