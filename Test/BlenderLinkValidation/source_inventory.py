"""Read-only bpy/depsgraph inventory, independent of Live Link conversion and material helpers."""
import hashlib
import json
import os
import sys
import time
from collections import Counter
from pathlib import Path

import bpy


def FileHash(path):
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1])
    output.parent.mkdir(parents=True, exist_ok=True)
    started = time.perf_counter()
    source = Path(bpy.data.filepath)
    result = {"schema_version": 1, "status": "running", "source": str(source), "source_sha256": FileHash(source),
              "blender_version": bpy.app.version_string, "pid": os.getpid(), "objects": [], "dependencies": [],
              "limitations": ["Read-only evaluated source inventory; does not assert Engine equivalence or shader parity.",
                               "Instance entries count evaluated depsgraph instances; geometry is measured per source object."]}
    try:
        result["datablocks"] = {name: len(getattr(bpy.data, name)) for name in ("objects", "meshes", "materials", "images", "scenes")}
        result["object_types"] = dict(Counter(obj.type for obj in bpy.context.scene.objects))
        scene = bpy.context.scene
        result["scene"] = {"name": scene.name_full, "render_engine": scene.render.engine,
                           "resolution": [scene.render.resolution_x, scene.render.resolution_y, scene.render.resolution_percentage],
                           "camera": scene.camera.name_full if scene.camera else None}
        graph_start = time.perf_counter()
        graph = bpy.context.evaluated_depsgraph_get()
        result["depsgraph_acquire_ms"] = (time.perf_counter() - graph_start) * 1000
        result["instances"] = dict(Counter("instance" if item.is_instance else "original" for item in graph.object_instances))
        totals = Counter()
        for obj in scene.objects:
            row = {"name": obj.name_full, "type": obj.type, "parent": obj.parent.name_full if obj.parent else None,
                   "source_guid": obj.get("ailu_live_link_guid"), "hide_render": obj.hide_render,
                   "matrix_world": [list(values) for values in obj.matrix_world]}
            if obj.type in {"MESH", "CURVE", "SURFACE", "FONT", "META"}:
                evaluated = obj.evaluated_get(graph)
                mesh = None
                mesh_started = time.perf_counter()
                try:
                    mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
                    if mesh:
                        mesh.calc_loop_triangles()
                        slots = [material.name_full if material else None for material in mesh.materials]
                        for index, slot in enumerate(evaluated.material_slots):
                            if slot.link == "OBJECT" and index < len(slots):
                                slots[index] = slot.material.name_full if slot.material else None
                        row.update(vertices=len(mesh.vertices), loops=len(mesh.loops), triangles=len(mesh.loop_triangles),
                                   material_slots=slots, triangle_material_counts=dict(Counter(str(item.material_index) for item in mesh.loop_triangles)),
                                   uv_layers=[layer.name for layer in mesh.uv_layers])
                        totals.update(vertices=row["vertices"], loops=row["loops"], triangles=row["triangles"], evaluated_objects=1)
                finally:
                    if mesh is not None:
                        evaluated.to_mesh_clear()
                row["evaluation_ms"] = (time.perf_counter() - mesh_started) * 1000
            result["objects"].append(row)
        result["geometry_totals"] = dict(totals)
        result["materials"] = [{"name": material.name_full, "source_guid": material.get("ailu_live_link_guid"),
                                "use_nodes": material.use_nodes, "node_count": len(material.node_tree.nodes) if material.node_tree else 0,
                                "export_mode_override": material.get("ailu_export_mode"),
                                "bake_resolution_override": material.get("ailu_bake_resolution")} for material in bpy.data.materials]
        paths = {}
        for image in bpy.data.images:
            if image.source == "FILE" and image.filepath and not image.packed_file:
                path = Path(bpy.path.abspath(image.filepath, library=image.library)).resolve()
                paths.setdefault(path, []).append("image:" + image.name_full)
        for library in bpy.data.libraries:
            path = Path(bpy.path.abspath(library.filepath)).resolve()
            paths.setdefault(path, []).append("library:" + library.name_full)
        for path, owners in paths.items():
            exists = path.is_file()
            result["dependencies"].append({"path": str(path), "owners": owners, "exists": exists,
                                            "bytes": path.stat().st_size if exists else None,
                                            "sha256": FileHash(path) if exists else None})
        result["source_unchanged"] = FileHash(source) == result["source_sha256"]
        result["status"] = "PASS" if result["source_unchanged"] and all(row["exists"] for row in result["dependencies"]) else "FAIL"
    except Exception as error:
        result.update(status="FAIL", error=f"{type(error).__name__}: {error}")
        raise
    finally:
        result["elapsed_ms"] = (time.perf_counter() - started) * 1000
        output.write_text(json.dumps(result, indent=2), encoding="utf-8")
        print("SOURCE_INVENTORY", result["status"], str(output), flush=True)


Main()
