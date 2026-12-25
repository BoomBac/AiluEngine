"""Preview-only UDIM material aliases. Metadata/UV proof only: no pixels, images, atlas, mesh mutation or persistent cache."""
import math
import os
import re
import uuid

from . import material_bake, material_sync


def TilePath(image, tile):
    import bpy
    path = bpy.path.abspath(image.filepath, library=image.library)
    if "<UDIM>" in path:
        path = path.replace("<UDIM>", str(tile))
    elif "<UVTILE>" in path:
        path = path.replace("<UVTILE>", f"u{(tile - 1001) % 10 + 1}_v{(tile - 1001) // 10 + 1}")
    else:
        path, count = re.subn(r"(?<!\d)1\d{3}(?=\.[^.]+$)", str(tile), path)
        if not count and tile != 1001:
            raise RuntimeError("Unsupported UDIM filename: " + image.name)
    if not os.path.isfile(path):
        raise RuntimeError("Missing UDIM tile: " + path)
    return path


def _Images(material):
    if not material or not material.use_nodes:
        return []
    outputs = [node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output]
    if len(outputs) != 1:
        return []
    found, active, seen = [], set(), set()

    def Visit(socket, groups=()):
        source = material_sync._shader_source(socket, groups, with_socket=True)
        if not source:
            return
        node, context, output = source
        key = output.as_pointer(), tuple(group.as_pointer() for group in context)
        if key in active or len(seen) > 256:
            raise RuntimeError("Unsupported UDIM dependency cycle/budget")
        if key in seen:
            return
        active.add(key)
        seen.add(key)
        if node.type == "TEX_IMAGE":
            if node.image:
                found.append((node, context))
        else:
            for value in node.inputs:
                if value.is_linked:
                    Visit(value, context)
        active.remove(key)
    Visit(outputs[0].inputs.get("Surface"))
    return found


def Signature(material):
    """Bounded metadata signature used to promote material changes to geometry updates; no ID assignment."""
    return tuple((node.image.as_pointer(), node.image.filepath, tuple(tile.number for tile in node.image.tiles),
                  repr(material_sync.ImageCoordinateMetadata(node, groups)))
                 for node, groups in _Images(material) if node.image.source == "TILED")


def _Proof(material, info):
    images = _Images(material)
    tiled = [(node, groups) for node, groups in images if node.image.source == "TILED"]
    if not tiled:
        return None
    layouts = {tuple(sorted(tile.number for tile in node.image.tiles)) for node, _ in tiled}
    if len(layouts) != 1 or not next(iter(layouts)):
        raise RuntimeError("Unsupported UDIM: images have different or empty tile layouts")
    tiles = next(iter(layouts))
    transforms = []
    for node, groups in images:
        if len(tiles) > 1 and node.image.source != "TILED":
            raise RuntimeError("Unsupported UDIM: mixed tiled and repeating image coordinates")
        metadata = material_sync.ImageCoordinateMetadata(node, groups)
        if node.image.source == "TILED":
            metadata = dict(metadata, image_source="FILE", image_available=True)
            for tile in tiles:
                TilePath(node.image, tile)
        transform = material_sync.ImageUvTransform(metadata, info, runtime_supported=True)
        if transform is None:
            raise RuntimeError("Unsupported UDIM: image coordinates cannot be proven against exported UV")
        transforms.append(transform)
    if len(set(transforms)) != 1:
        raise RuntimeError("Unsupported UDIM: image slots use different UV transforms")
    return {"tiles": tiles, "transform": transforms[0]}


def Guid(material, tile):
    base = material_bake.material_guid(material, None)
    return str(uuid.uuid5(uuid.NAMESPACE_URL, base + ":preview-udim:" + str(tile))) if tile is not None else base


def PlanMesh(mesh, materials):
    """Return original slot entries followed by tile aliases and polygon slot indices; caller owns the mesh lifetime."""
    if not material_bake.IsPreview():
        return None
    if not any(Signature(material) for material in materials if material):
        return None
    active = mesh.uv_layers.active
    render = next((layer for layer in mesh.uv_layers if layer.active_render), None)
    info = {"active_uv": active.name if active else "", "render_uv": render.name if render else "",
            "independent_atlas": material_bake.UsesIndependentAtlas(materials)}
    proofs = [_Proof(material, info) if material else None for material in materials]
    slots = [(material, None) for material in materials]
    polygon_slots = [max(face.material_index, 0) for face in mesh.polygons]
    for index, proof in enumerate(proofs):
        if proof is None:
            continue
        used, face_tiles = set(), []
        sx, sy, ox, oy = proof["transform"]
        for face in mesh.polygons:
            if face.material_index != index:
                continue
            values = [(active.data[loop].uv.x * sx + ox, active.data[loop].uv.y * sy + oy) for loop in face.loop_indices]
            if not values or not all(math.isfinite(value) for uv in values for value in uv):
                raise RuntimeError("Unsupported UDIM: invalid face UV")
            low = [math.floor(min(uv[axis] for uv in values) + 1e-6) for axis in (0, 1)]
            high = [math.floor(max(uv[axis] for uv in values) - 1e-6) for axis in (0, 1)]
            if low != high or not 0 <= low[0] <= 9 or low[1] < 0:
                raise RuntimeError("Unsupported UDIM: face crosses tile boundary or has invalid tile coordinates")
            tile = 1001 + low[0] + 10 * low[1]
            if tile not in proof["tiles"]:
                raise RuntimeError("Unsupported UDIM: face references missing tile " + str(tile))
            used.add(tile)
            face_tiles.append((face.index, tile))
        if proof["tiles"] == (1001,):
            continue  # Stable GUID/name/slot for existing single-tile materials.
        tiles = sorted(used) or [proof["tiles"][0]]
        slots[index] = materials[index], tiles[0]
        lookup = {tiles[0]: index}
        for tile in tiles[1:]:
            lookup[tile] = len(slots)
            slots.append((materials[index], tile))
        for face, tile in face_tiles:
            polygon_slots[face] = lookup[tile]
    return {"slots": slots, "polygon_slots": polygon_slots, "uv_info": info}


def ObjectPlan(obj, materials=None):
    if not material_bake.IsPreview():
        return None
    materials = material_bake.EvaluatedMaterials(obj) if materials is None else materials
    if not any(Signature(material) for material in materials if material):
        return None
    cache = material_bake._ObjectAnalysis(obj)
    if cache is not None and "preview_udim_plan" in cache:
        return cache["preview_udim_plan"]
    import bpy
    graph = bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(graph)
    mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
    try:
        result = PlanMesh(mesh, materials)
    finally:
        evaluated.to_mesh_clear()
    if cache is not None:
        cache["preview_udim_plan"] = result
    return result


def MaterialGuids(materials, plan, obj=None):
    return [Guid(material, tile) if material else "" for material, tile in plan["slots"]] if plan else [
        material_bake.material_guid(material, obj) if material else "" for material in materials]


class _AliasLink:
    def __init__(self, link, tile, uv_info):
        self._link = link
        self.preview_udim_tile = tile
        self.preview_udim_uv_info = uv_info
        self._values = []

    def __getattr__(self, name):
        return getattr(self._link, name)

    def send_json(self, kind, value):
        self._values.append((kind, value))


def SendSlots(slots, obj, link, sent_materials, uv_info=None):
    for material, tile in slots:
        if not material:
            continue
        guid = Guid(material, tile)
        if guid in sent_materials:
            continue
        if tile is None and uv_info is None:
            material_sync.export_material(material, link, obj)
        else:
            alias = _AliasLink(link, tile, uv_info)
            material_sync.export_material(material, alias, obj)
            paths = {os.path.normcase(os.path.normpath(TilePath(node.image, tile))) for node, _ in _Images(material)
                     if node.image.source == "TILED"} if tile is not None else set()
            for kind, value in alias._values:
                value = dict(value, material_guid=guid, name=material.name_full + " [UDIM " + str(tile) + "]") if tile is not None else value
                for key, path in list(value.items()):
                    if key.endswith("_path") and path and os.path.normcase(os.path.normpath(path)) in paths:
                        prefix = key[:-5]
                        sx, sy, ox, oy = value.get(prefix + "_uv_transform", [1., 1., 0., 0.])
                        value[prefix + "_uv_transform"] = [sx, sy, ox - (tile - 1001) % 10, oy + (tile - 1001) // 10]
                link.send_json(kind, value)
        sent_materials.add(guid)


def SendObjectMaterials(obj, link, sent_materials):
    materials = material_bake.EvaluatedMaterials(obj)
    plan = ObjectPlan(obj, materials)
    SendSlots(plan["slots"] if plan else [(material, None) for material in materials], obj, link, sent_materials,
              plan["uv_info"] if plan else None)
