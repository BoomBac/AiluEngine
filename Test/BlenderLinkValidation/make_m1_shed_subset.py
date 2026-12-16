"""Create a disposable two-object The Shed source for bounded native Engine A/B.

blender --background --factory-startup --disable-autoexec I:/Downloads/the_shed/the_shed.blend --python-exit-code 1 --python <this-file> --
  F:/AiluEngine/TestArtifacts/blp1/shed2/source.blend
Never saves the original .blend. Keeps the source camera/world and necessary parent chain.
"""
from array import array
import hashlib
import json
from pathlib import Path
import sys
import uuid

import bpy

SELECTED = ("panel_screw_022", "plank_021")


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
        for collection, field, components, code in ((mesh.vertices, "co", 3, "f"), (mesh.loops, "vertex_index", 1, "i"),
                (mesh.loop_triangles, "vertices", 3, "i"), (mesh.loop_triangles, "material_index", 1, "i")):
            values = array(code, [0]) * (len(collection) * components)
            collection.foreach_get(field, values)
            digest.update(values.tobytes())
        uvs = {}
        for layer in mesh.uv_layers:
            values = array("f", [0.0]) * (len(mesh.loops) * 2)
            layer.data.foreach_get("uv", values)
            uvs[layer.name] = {"sha256": hashlib.sha256(values.tobytes()).hexdigest(), "active_render": layer.active_render}
        materials = [material.original if material else None for material in mesh.materials]
        for index, slot in enumerate(evaluated.material_slots):
            if slot.link == "OBJECT" and index < len(materials):
                materials[index] = slot.material.original if slot.material else None
        return {"vertices": len(mesh.vertices), "loops": len(mesh.loops), "triangles": len(mesh.loop_triangles),
                "geometry_sha256": digest.hexdigest(), "uv_layers": uvs, "slots": [material.name_full if material else None for material in materials],
                "material_settings": [{"name": material.name_full, "export_mode": material.get("ailu_export_mode", "AUTO"),
                    "bake_resolution": material.get("ailu_bake_resolution", 2048)} if material else None for material in materials],
                "matrix_world": [list(row) for row in obj.matrix_world], "matrix_local": [list(row) for row in obj.matrix_local],
                "parent": obj.parent.name_full if obj.parent else None}
    finally:
        evaluated.to_mesh_clear()


def ObjectReferences(owner):
    for prop in owner.bl_rna.properties:
        if prop.type == "POINTER":
            value = getattr(owner, prop.identifier, None)
            if isinstance(value, bpy.types.Object):
                yield value


def Main():
    target = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    source = Path(bpy.data.filepath).resolve()
    artifact_root = Path("F:/AiluEngine/TestArtifacts").resolve()
    if target == source or target.suffix.lower() != ".blend" or not target.is_relative_to(artifact_root):
        raise ValueError("Target must be a distinct .blend under F:/AiluEngine/TestArtifacts")
    target.parent.mkdir(parents=True, exist_ok=True)
    reference_path = target.with_name(target.stem + "_reference.json")
    if target.exists() or reference_path.exists():
        raise FileExistsError("Refusing to overwrite an existing subset or its reference")
    source_hash = FileHash(source)
    scene = bpy.context.scene
    selected = [scene.objects.get(name) for name in SELECTED]
    if any(obj is None or obj.type != "MESH" for obj in selected):
        raise ValueError("The expected actual The Shed mesh objects are unavailable")
    before = {obj.name_full: Geometry(obj) for obj in selected}
    if any(row["triangles"] > 512 or row["loops"] > 2048 or len(row["slots"]) > 2 for row in before.values()):
        raise ValueError("Selected source object exceeds the bounded subset budget")
    keep = set(selected)
    if scene.camera:
        keep.add(scene.camera)
    for obj in tuple(keep):
        parent = obj.parent
        while parent:
            keep.add(parent)
            parent = parent.parent
    if any(obj.type == "MESH" and obj not in selected for obj in keep):
        raise ValueError("A required parent has extra mesh geometry; this fixed two-mesh fixture cannot represent it safely")
    material_set = {slot.material for obj in selected for slot in obj.material_slots if slot.material}
    visited = set()
    def CheckTree(tree):
        if tree is None or tree.as_pointer() in visited:
            return
        visited.add(tree.as_pointer())
        for node in tree.nodes:
            external = list(ObjectReferences(node))
            external += [socket.default_value for socket in node.inputs if isinstance(getattr(socket, "default_value", None), bpy.types.Object)]
            if any(obj not in keep for obj in external):
                raise ValueError("Material/world graph depends on an excluded object")
            if node.type == "GROUP":
                CheckTree(node.node_tree)
    for material in material_set:
        CheckTree(material.node_tree if material.use_nodes else None)
    if scene.world:
        CheckTree(scene.world.node_tree if scene.world.use_nodes else None)
    for obj in keep:
        for owner in list(obj.modifiers) + list(obj.constraints):
            if any(other not in keep for other in ObjectReferences(owner)):
                raise ValueError("Selected object or camera depends on an excluded modifier/constraint target")
    # Absolute paths preserve original external bytes when the disposable .blend moves to F:.
    for image in bpy.data.images:
        if image.filepath:
            image.filepath = bpy.path.abspath(image.filepath, library=image.library)
    for library in bpy.data.libraries:
        library.filepath = bpy.path.abspath(library.filepath)
    for obj in list(bpy.data.objects):
        if obj not in keep:
            bpy.data.objects.remove(obj, do_unlink=True)
    for other_scene in list(bpy.data.scenes):
        if other_scene != scene:
            bpy.data.scenes.remove(other_scene)
    bpy.data.orphans_purge(do_local_ids=True, do_linked_ids=False, do_recursive=True)
    bpy.context.view_layer.update()
    after = {obj.name_full: Geometry(obj) for obj in selected}
    if after != before:
        raise AssertionError("Trimming changed source evaluated geometry, UVs, material slots/settings or transforms")
    fixed_guids = {}
    for values in (bpy.data.objects, bpy.data.meshes, bpy.data.materials):
        for value in values:
            if value.library is None:
                guid = str(uuid.uuid5(uuid.NAMESPACE_URL, "ailu-m1-shed-subset:" + source_hash + ":" + value.bl_rna.identifier + ":" + value.name_full))
                value["ailu_live_link_guid"] = guid
                fixed_guids[value.bl_rna.identifier + ":" + value.name_full] = guid
    scene["ailu_live_link_session_guid"] = str(uuid.uuid5(uuid.NAMESPACE_URL, "ailu-m1-shed-subset-session:" + source_hash))
    dependencies = []
    paths = set()
    for image in bpy.data.images:
        if image.source == "FILE" and image.filepath and not image.packed_file:
            paths.add(Path(bpy.path.abspath(image.filepath, library=image.library)).resolve())
    for library in bpy.data.libraries:
        paths.add(Path(library.filepath).resolve())
    for path in sorted(paths):
        dependencies.append({"path": str(path), "bytes": path.stat().st_size, "sha256": FileHash(path)})
    bpy.ops.wm.save_as_mainfile(filepath=str(target), relative_remap=False, check_existing=False)
    unchanged = FileHash(source) == source_hash
    reference = {"schema_version": 1, "status": "PASS" if unchanged else "FAIL", "source": str(source), "source_sha256": source_hash,
                 "source_unchanged": unchanged, "target": str(target), "target_sha256": FileHash(target), "target_bytes": target.stat().st_size,
                 "selected_objects": before, "kept_objects": [{"name": obj.name_full, "type": obj.type} for obj in keep], "fixed_guids": fixed_guids,
                 "camera": scene.camera.name_full if scene.camera else None, "world": scene.world.name_full if scene.world else None,
                 "session_guid": scene["ailu_live_link_session_guid"], "dependencies": dependencies,
                 "selection_reason": "Two preflight-confirmed actual source meshes: panel_screw_022 140 triangles and plank_021 12 triangles; no unrelated meshes or ivy.",
                 "limits": ["Real-source bounded subset, not full The Shed scene or visual parity.",
                            "Original material graphs/AUTO/default resolution, source geometry/UV/slots and transforms are preserved.",
                            "Only the disposable target is saved; fixed GUIDs are shared by both native comparison arms."]}
    reference_path.write_text(json.dumps(reference, indent=2), encoding="utf-8")
    if not unchanged:
        raise AssertionError("Original source disk hash changed")
    print("M1_SHED_SUBSET_CREATED", str(target), str(reference_path))


if __name__ == "__main__":
    Main()
