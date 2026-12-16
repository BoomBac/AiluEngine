"""Conservative per-snapshot proofs for existing in-process bake/atlas caches; owns no Blender data."""
import hashlib
import json
import math
import os
import re
import stat

import numpy as np


kProofVersion = 1
# Unknown node implementations may have hidden inputs. Keep their native bake path rather than guessing equivalence.
kNodeTypes = frozenset({
    "ShaderNodeOutputMaterial", "ShaderNodeBsdfPrincipled", "ShaderNodeBsdfDiffuse", "ShaderNodeBsdfGlossy",
    "ShaderNodeBsdfTransparent", "ShaderNodeBsdfTranslucent", "ShaderNodeBsdfGlass", "ShaderNodeBsdfRefraction",
    "ShaderNodeEmission", "ShaderNodeMixShader", "ShaderNodeAddShader", "ShaderNodeMixRGB", "ShaderNodeMix",
    "ShaderNodeMath", "ShaderNodeVectorMath", "ShaderNodeMapRange", "ShaderNodeClamp", "ShaderNodeValue", "ShaderNodeRGB",
    "ShaderNodeTexImage", "ShaderNodeTexCoord", "ShaderNodeUVMap", "ShaderNodeMapping", "ShaderNodeTexNoise",
    "ShaderNodeTexVoronoi", "ShaderNodeTexChecker", "ShaderNodeTexGradient", "ShaderNodeTexWave", "ShaderNodeTexBrick",
    "ShaderNodeNormalMap", "ShaderNodeBump", "ShaderNodeValToRGB", "ShaderNodeHueSaturation", "ShaderNodeBrightContrast",
    "ShaderNodeGamma", "ShaderNodeInvert", "ShaderNodeSeparateColor", "ShaderNodeCombineColor", "ShaderNodeSeparateXYZ",
    "ShaderNodeCombineXYZ", "ShaderNodeSeparateRGB", "ShaderNodeCombineRGB", "ShaderNodeRGBToBW", "ShaderNodeVectorRotate",
    "ShaderNodeNewGeometry", "ShaderNodeObjectInfo", "ShaderNodeAttribute", "ShaderNodeVertexColor", "ShaderNodeLightPath",
    "ShaderNodeGroup", "NodeGroupInput", "NodeGroupOutput", "NodeReroute", "NodeFrame",
})
kUiProperties = frozenset({"rna_type", "name", "label", "location", "width", "height", "dimensions", "parent", "select", "show_options",
                          "show_preview", "hide", "color", "use_custom_color", "inputs", "outputs", "internal_links", "image", "node_tree"})


def Digest(value):
    return hashlib.sha256(json.dumps(value, separators=(",", ":"), allow_nan=False).encode("utf-8")).hexdigest()


def File(path):
    """Read every byte each snapshot, including when size and timestamps have been deliberately preserved."""
    before = os.stat(path)
    digest = hashlib.sha256()
    with open(path, "rb") as source:
        for block in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(block)
    after = os.stat(path)
    stamp = lambda value: (value.st_dev, value.st_ino, value.st_size, value.st_mtime_ns, value.st_ctime_ns)
    if stamp(before) != stamp(after):
        raise ValueError("Bake dependency changed while reading")
    return before.st_size, digest.hexdigest()


def _Value(value):
    if isinstance(value, (str, bool, int)) or value is None:
        return value
    if isinstance(value, float):
        if not math.isfinite(value):
            raise ValueError("Nonfinite bake dependency")
        return value
    if isinstance(value, (set, frozenset)):
        return sorted(_Value(item) for item in value)
    return tuple(_Value(item) for item in value)


def _Properties(value, ignored=(), depth=0):
    if depth > 3:
        raise ValueError("Unsupported nested bake property")
    result = []
    for prop in value.bl_rna.properties:
        name = prop.identifier
        if name in ignored or name == "rna_type":
            continue
        if prop.type in {"BOOLEAN", "INT", "FLOAT", "STRING", "ENUM"}:
            if not prop.is_readonly:
                result.append((name, _Value(getattr(value, name))))
        elif name in {"color_ramp", "mapping", "texture_mapping", "color_mapping", "image_user"}:
            result.append((name, _Properties(getattr(value, name), depth=depth + 1)))
        elif name in {"elements", "curves", "points"}:
            result.append((name, tuple(_Properties(item, depth=depth + 1) for item in getattr(value, name))))
        elif not prop.is_readonly and getattr(value, name) is not None:
            raise ValueError("Unsupported bake pointer: " + name)
    return tuple(result)


def Image(image, memo, bpy):
    pointer = image.as_pointer()
    if pointer in memo:
        return memo[pointer]
    if image.source not in {"FILE", "GENERATED", "TILED"}:
        raise ValueError("Unsupported animated/tiled bake image")
    # Image.is_float acquires/decodes a FILE buffer in Blender. Encoded content already proves its dimensions and sample format.
    metadata = (pointer, image.colorspace_settings.name, image.alpha_mode, image.source)
    if image.source == "TILED":
        tiles = tuple(tile.number for tile in image.tiles)
        if tiles != (1001,) or image.packed_file or image.is_dirty:
            raise ValueError("Only one clean file-backed UDIM tile 1001 is proven")
        path = bpy.path.abspath(image.filepath, library=image.library)
        if path.count("<UDIM>") == 1 and "<UVTILE>" not in path:
            path = path.replace("<UDIM>", "1001")
        elif path.count("<UVTILE>") == 1 and "<UDIM>" not in path:
            path = path.replace("<UVTILE>", "u1_v1")
        elif "<" in path or ">" in path or not re.search(r"(?<!\d)1001(?!\d)", os.path.basename(path)):
            raise ValueError("Unknown single-tile source path")
        if "<" in path or ">" in path or not stat.S_ISREG(os.lstat(path).st_mode):
            raise ValueError("Single-tile source is not a regular file")
        payload = (tiles, os.path.normcase(os.path.abspath(path)), File(path))
    elif image.packed_file and not image.is_dirty:
        packed = image.packed_file.data
        payload = ("packed", len(packed), hashlib.sha256(packed).hexdigest())
    elif image.source == "FILE" and not image.is_dirty:
        payload = File(bpy.path.abspath(image.filepath, library=image.library))
    else:
        metadata += (tuple(image.size), bool(image.is_float))
        count = len(image.pixels)
        pixels = np.empty(count, dtype=np.float32)
        image.pixels.foreach_get(pixels)
        payload = (count, hashlib.sha256(pixels.tobytes()).hexdigest())
    result = metadata, payload
    memo[pointer] = result
    return result


def Tree(tree, image_memo, bpy, stack=None, memo=None, budget=None):
    if tree is None:
        return ()
    stack = set() if stack is None else stack
    memo = {} if memo is None else memo
    budget = [0] if budget is None else budget
    pointer = tree.as_pointer()
    if pointer in stack or len(stack) >= 64 or len(tree.nodes) > 4096:
        raise ValueError("Cyclic or oversized bake graph")
    if pointer in memo:
        return memo[pointer]
    budget[0] += len(tree.nodes)
    if budget[0] > 8192:
        raise ValueError("Bake graph exceeds proof budget")
    stack.add(pointer)
    try:
        nodes = []
        for node in tree.nodes:
            if node.bl_idname not in kNodeTypes:
                raise ValueError("Unsupported bake cache node: " + node.bl_idname)
            sockets = tuple(tuple((socket.identifier, _Value(socket.default_value)) for socket in collection if hasattr(socket, "default_value"))
                            for collection in (node.inputs, node.outputs))
            image = getattr(node, "image", None)
            group = Tree(node.node_tree, image_memo, bpy, stack, memo, budget) if node.type == "GROUP" else ()
            nodes.append((node.name, node.bl_idname, _Properties(node, kUiProperties), sockets,
                          Image(image, image_memo, bpy) if image else (), group))
        links = tuple((link.from_node.name, link.from_socket.identifier, link.to_node.name, link.to_socket.identifier) for link in tree.links)
        result = Digest((tuple(nodes), links))
        memo[pointer] = result
        return result
    finally:
        stack.remove(pointer)


def Geometry(obj, depsgraph):
    """Hash evaluated bake inputs and discard all temporary arrays/to_mesh borrows before returning."""
    evaluated = obj.evaluated_get(depsgraph)
    mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=depsgraph)
    if mesh is None:
        raise ValueError("No evaluated bake geometry")
    try:
        digest = hashlib.sha256()
        metadata = (tuple((layer.name, layer.active_render) for layer in mesh.uv_layers),
                    tuple(material.as_pointer() if material else 0 for material in mesh.materials),
                    tuple(mesh.texspace_location), tuple(mesh.texspace_size))
        digest.update(Digest(metadata).encode("ascii"))
        for collection, name, width, dtype in ((mesh.vertices, "co", 3, np.float32), (mesh.loops, "vertex_index", 1, np.int32),
                                              (mesh.polygons, "loop_start", 1, np.int32), (mesh.polygons, "loop_total", 1, np.int32),
                                              (mesh.polygons, "material_index", 1, np.int32), (mesh.polygons, "use_smooth", 1, np.bool_),
                                              (mesh.corner_normals, "vector", 3, np.float32)):
            values = np.empty(len(collection) * width, dtype=dtype)
            collection.foreach_get(name, values)
            digest.update(values.tobytes())
        for attribute in sorted(mesh.attributes, key=lambda item: item.name):
            digest.update(Digest((attribute.name, attribute.domain, attribute.data_type)).encode("ascii"))
            if not len(attribute.data):
                continue
            fields = [prop for prop in attribute.data[0].bl_rna.properties if prop.type in {"BOOLEAN", "INT", "FLOAT"}]
            if not fields:
                raise ValueError("Unsupported bake mesh attribute")
            for prop in fields:
                dtype = np.float32 if prop.type == "FLOAT" else np.int32 if prop.type == "INT" else np.bool_
                values = np.empty(len(attribute.data) * (prop.array_length if prop.is_array else 1), dtype=dtype)
                attribute.data.foreach_get(prop.identifier, values)
                digest.update(values.tobytes())
        return digest.hexdigest()
    finally:
        evaluated.to_mesh_clear()


def Outputs(payload):
    return tuple((name, path, File(path)) for name, path in sorted(payload.items()) if name.endswith("_path") and path)


def UsesObjectContext(tree, visited=None):
    visited = set() if visited is None else visited
    if tree is None or tree.as_pointer() in visited:
        return False
    visited.add(tree.as_pointer())
    return any(node.type == "OBJECT_INFO" or node.type == "GROUP" and UsesObjectContext(node.node_tree, visited) for node in tree.nodes)
