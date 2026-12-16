"""Read-only bounded The Shed source subset A/B; no Full Sync, network, Engine or source save.

blender --background --factory-startup --disable-autoexec I:/Downloads/the_shed/the_shed.blend --python-exit-code 1 --python <this-file> --
  --before F:/AiluEngine/TestArtifacts/blp1/before-blender-bake/material_bake.py --inventory <source_inventory.json> --output F:/AiluEngine/TestArtifacts/blp1/shed-subset
Add --bake to export at most one eligible actual source material per arm at its unchanged source/default resolution (maximum 2048).
The outer coordinator owns timeout and process lifecycle. This establishes a bounded source subset, never full-scene acceptance.
"""
import argparse
from array import array
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import sys
import time

import bpy
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools/Blender"))
import ailu_live_link
from ailu_live_link import diagnostics, identity, material_bake, material_sync, mesh_sync


def FileHash(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def Geometry(obj):
    graph = bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(graph)
    mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
    try:
        mesh.calc_loop_triangles()
        digest = hashlib.sha256()
        for collection, field, count, code in ((mesh.vertices, "co", 3, "f"), (mesh.loops, "vertex_index", 1, "i"),
                (mesh.loop_triangles, "vertices", 3, "i"), (mesh.loop_triangles, "material_index", 1, "i")):
            values = array(code, [0]) * (len(collection) * count)
            collection.foreach_get(field, values)
            digest.update(values.tobytes())
        uv_hashes = {}
        for layer in mesh.uv_layers:
            values = array("f", [0.0]) * (len(mesh.loops) * 2)
            layer.data.foreach_get("uv", values)
            uv_hashes[layer.name] = hashlib.sha256(values.tobytes()).hexdigest()
        slots = [material.original.name_full if material else None for material in mesh.materials]
        for index, slot in enumerate(evaluated.material_slots):
            if slot.link == "OBJECT" and index < len(slots):
                slots[index] = slot.material.name_full if slot.material else None
        return {"triangles": len(mesh.loop_triangles), "vertices": len(mesh.vertices), "loops": len(mesh.loops), "material_slots": slots,
                "geometry_sha256": digest.hexdigest(), "uv_sha256": uv_hashes, "matrix_world": [list(row) for row in obj.matrix_world]}
    finally:
        evaluated.to_mesh_clear()


def Dependencies(materials):
    paths, visited = set(), set()
    def Visit(tree):
        if tree is None or tree.as_pointer() in visited:
            return
        visited.add(tree.as_pointer())
        for node in tree.nodes:
            image = getattr(node, "image", None)
            if image is not None and image.source == "FILE" and not image.packed_file and image.filepath:
                paths.add(Path(bpy.path.abspath(image.filepath, library=image.library)).resolve())
            if node.type == "GROUP":
                Visit(node.node_tree)
    for material in materials:
        Visit(material.node_tree if material.use_nodes else None)
    return [{"path": str(path), "bytes": path.stat().st_size, "sha256": FileHash(path)} for path in sorted(paths)]


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, required=True)
    parser.add_argument("--inventory", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--objects", nargs="+", default=["panel_screw_022", "plank_021"])
    parser.add_argument("--bake", action="store_true")
    parser.add_argument("--pixel-tolerance", type=float, default=0.0, help="Default strict decoded equality; any nonzero threshold needs external noise evidence")
    args = parser.parse_args(sys.argv[sys.argv.index("--") + 1:])
    args.output.mkdir(parents=True, exist_ok=False)
    source = Path(bpy.data.filepath).resolve()
    source_hash = FileHash(source)
    inventory = json.loads(args.inventory.read_text(encoding="utf-8"))
    assert source_hash == inventory["source_sha256"], "Original source differs from preflight inventory"
    assert 1 <= len(args.objects) <= 2 and all("ivy" not in name.lower() for name in args.objects), "Only 1-2 preselected low-cost non-ivy objects allowed"
    selected = [bpy.context.scene.objects.get(name) for name in args.objects]
    assert all(obj is not None and obj.type == "MESH" for obj in selected), "Requested source mesh unavailable"
    reference = {row["name"]: row for row in inventory["objects"]}
    independent = {obj.name_full: Geometry(obj) for obj in selected}
    for name, row in independent.items():
        assert row["triangles"] <= 512 and row["loops"] <= 2048 and len(row["material_slots"]) <= 2, f"Source subset budget exceeded: {name}"
        assert row["triangles"] == reference[name]["triangles"] and row["material_slots"] == reference[name]["material_slots"], "Source subset inventory mismatch"
    source_materials = {slot.material for obj in selected for slot in obj.material_slots if slot.material is not None}
    dependencies = Dependencies(source_materials)
    props = [(value, key, key in value, value.get(key)) for values, key in ((bpy.data.objects, identity.OBJECT_GUID_KEY),
             (bpy.data.meshes, identity.OBJECT_GUID_KEY), (bpy.data.materials, identity.OBJECT_GUID_KEY), (bpy.data.scenes, identity.SESSION_GUID_KEY)) for value in values]
    counts = lambda: tuple(len(values) for values in (bpy.data.objects, bpy.data.meshes, bpy.data.materials, bpy.data.images, bpy.data.scenes))
    source_counts = counts()
    source_scene, source_layer = bpy.context.scene, bpy.context.view_layer
    report = {"schema_version": 1, "status": "incomplete", "source": str(source), "source_sha256": source_hash,
              "inventory": str(args.inventory), "selected": independent, "dependencies": dependencies, "bake_requested": args.bake,
              "limits": ["Actual The Shed bounded 1-2 object subset; never full-scene/native Engine acceptance.",
                         "Source/default resolution, AUTO mode, geometry, material slots and image inputs stay unchanged.",
                         "A single A/B sample reports work and wall time without a stable speedup claim.",
                         "No forced channel omission; an eligible one-material export uses at most the existing five native passes."]}
    spec = importlib.util.spec_from_file_location("ailu_live_link.material_bake_before", args.before)
    before = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = before
    spec.loader.exec_module(before)
    original_module = ailu_live_link.material_bake
    os.environ.update(AILU_BLENDER_BAKE_PNG_PROCESS="0", AILU_BLENDER_BAKE_DEVICE="CPU", AILU_BLENDER_DIAGNOSTICS="1",
                      AILU_BLENDER_DIAGNOSTICS_DIR=str(args.output / "diagnostics"))
    bake_choice = None

    def Run(label, module):
        nonlocal bake_choice
        generated = args.output / (label + "_generated")
        generated.mkdir()
        mesh_sync._session_temp_dir = str(generated)
        ailu_live_link.material_bake = module
        metadata, meshes, values, pixels, images = [], {}, [], {}, {}
        started = time.perf_counter()
        class Recorder:
            def send_json(self, kind, value):
                values.append(dict(value))
        try:
            identity.repair_duplicate_guids(selected)
            with diagnostics.Export(identity.get_session_guid(source_scene), str(source)) as run:
                with module.ExportSession():
                    analysis_start = time.perf_counter()
                    for repeat in range(20):
                        rows = []
                        for obj in selected:
                            materials = module.EvaluatedMaterials(obj)
                            rows.append({"name": obj.name_full, "slots": [mat.name_full if mat else None for mat in materials],
                                "source_uv": module.EvaluatedMeshInfo(obj)["has_source_uv"], "needs_bake": module.object_needs_bake(obj),
                                "identity": module._bake_identity(obj), "routes": [module.requires_bake_for_object(mat, obj) if mat else None for mat in materials],
                                "guids": [module.material_guid(mat, obj) if mat else "" for mat in materials],
                                "spatial": [bool(module._uses_spatial_coordinates(mat)) if mat else None for mat in materials]})
                            if repeat == 0 and label == "before" and bake_choice is None:
                                for mat in materials:
                                    if mat is not None and module.requires_bake_for_object(mat, obj) and module._resolution(mat) <= 2048:
                                        bake_choice = (obj.name_full, mat.name_full)
                                        break
                        metadata.append(rows)
                    analysis_ms = (time.perf_counter() - analysis_start) * 1000
                    for obj in selected:
                        payload = mesh_sync.encode_mesh(obj, bpy.context.evaluated_depsgraph_get())
                        assert payload is not None
                        meshes[obj.name_full] = {"bytes": len(payload), "geometry_without_revision_sha256": hashlib.sha256(payload[:36] + payload[44:]).hexdigest()}
                    if args.bake and bake_choice is not None:
                        obj = bpy.context.scene.objects[bake_choice[0]]
                        mat = bpy.data.materials[bake_choice[1]]
                        assert module._resolution(mat) == int(mat.get("ailu_bake_resolution", 2048)), "No source resolution clamping/override allowed"
                        with material_sync.temporary_image_buffers():
                            module.export(mat, obj, Recorder())
                            module.FlushMaterials()
        finally:
            module.invalidate()
            ailu_live_link.material_bake = original_module
        for value in values:
            for key, path in list(value.items()):
                if not key.endswith("_path") or not path:
                    continue
                image = bpy.data.images.load(path, check_existing=False)
                try:
                    image.colorspace_settings.name = "Non-Color"
                    data = np.empty(len(image.pixels), dtype=np.float32)
                    image.pixels.foreach_get(data)
                    pixels[key] = data
                    images[key] = {"sha256": FileHash(Path(path)), "dimensions": list(image.size)}
                finally:
                    bpy.data.images.remove(image)
                value[key] = "image:" + key
        assert counts() == source_counts and bpy.context.scene == source_scene and bpy.context.view_layer == source_layer, "Source/datablock restoration failed"
        result = {"metadata": metadata, "encoded_meshes": meshes, "analysis_20_repeats_ms": analysis_ms, "wall_ms": (time.perf_counter() - started) * 1000,
                  "counters": dict(run.counters), "phases": dict(run.phases), "materials": values, "images": images,
                  "module_sha256": FileHash(Path(module.__file__)), "bake_status": "EXPORTED" if values else "SKIPPED_NOT_REQUESTED_OR_NO_ELIGIBLE_ROUTE"}
        (args.output / (label + ".json")).write_text(json.dumps(result, indent=2), encoding="utf-8")
        return result, pixels

    try:
        baseline, pixels_before = Run("before", before)
        candidate, pixels_after = Run("after", material_bake)
        assert baseline["metadata"] == candidate["metadata"], "Source routing/GUID/slot/UV analysis parity failed"
        assert baseline["encoded_meshes"] == candidate["encoded_meshes"], "Encoded source geometry/UV/material-index parity failed"
        assert baseline["materials"] == candidate["materials"] and set(pixels_before) == set(pixels_after), "Source material values/output texture set changed"
        pixel_checks = []
        for key in pixels_before:
            assert pixels_before[key].shape == pixels_after[key].shape
            difference = float(np.max(np.abs(pixels_before[key] - pixels_after[key])))
            pixel_checks.append({"channel": key, "max_abs": difference, "tolerance": args.pixel_tolerance, "pass": difference <= args.pixel_tolerance})
            assert difference <= args.pixel_tolerance, pixel_checks[-1]
        assert {obj.name_full: Geometry(obj) for obj in selected} == independent, "Independent evaluated source geometry/UV changed"
        report.update(status="PASS", bake_choice=bake_choice, arms={"before": baseline, "after": candidate}, pixel_checks=pixel_checks)
    except Exception as error:
        report.update(status="FAIL", error=f"{type(error).__name__}: {error}")
        raise
    finally:
        ailu_live_link.material_bake = original_module
        for value, key, existed, previous in props:
            if existed and value.get(key) != previous:
                value[key] = previous
            elif not existed and key in value:
                del value[key]
        report["source_unchanged"] = FileHash(source) == source_hash
        report["dependencies_unchanged"] = all(FileHash(Path(row["path"])) == row["sha256"] for row in dependencies)
        if not report["source_unchanged"] or not report["dependencies_unchanged"]:
            report.update(status="FAIL", source_restoration_error="Original source/dependency disk hash changed")
        (args.output / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("M1_SHED_SUBSET", report["status"], str(args.output / "summary.json"))


if __name__ == "__main__":
    Main()
