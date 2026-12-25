import os
import hashlib
import json
import time
import bpy
import numpy as np
from contextlib import contextmanager

from . import diagnostics, identity, protocol
from .mesh_sync import _temp_dir

_packed_image_cache = {}
_packed_image_proofs = {}
_export_image_proofs = {}
_scalar_image_cache = {}
_export_analysis_active = False
_export_direct_cache = {}
_export_channel_cache = {}
_export_source_materials = set()
_scalar_cache_revision = 0
kScalarEncodingVersion = "scalar_noncolor_rgba_float_png_v1"
kPackedEncodingVersion = "prepared_image_content_v1"
kPackedCacheLimit = 4096


def ClearExportAnalysis():
    """Invalidate the current source snapshot without retaining RNA or touching pending image files."""
    global _scalar_cache_revision
    _scalar_cache_revision += 1
    _export_direct_cache.clear()
    _export_channel_cache.clear()
    _scalar_image_cache.clear()
    _export_image_proofs.clear()


def BeginExportAnalysis():
    global _export_analysis_active
    ClearExportAnalysis()
    _export_source_materials.clear()
    _export_source_materials.update(material.as_pointer() for material in bpy.data.materials)
    _export_analysis_active = True


def EndExportAnalysis():
    global _export_analysis_active
    _export_analysis_active = False
    _export_direct_cache.clear()
    _export_channel_cache.clear()
    _scalar_image_cache.clear()
    _export_source_materials.clear()
    _export_image_proofs.clear()


def _shader_source(socket, groups=(), visited=None, with_socket=False):
    if socket is None or not socket.is_linked:
        return None
    if visited is None:
        visited = set()
    key = (socket.as_pointer(), tuple(group.as_pointer() for group in groups))
    if key in visited or len(visited) >= 64:
        return None
    visited.add(key)
    output = socket.links[0].from_socket
    node = output.node
    if node.type == "REROUTE":
        return _shader_source(node.inputs[0], groups, visited, with_socket)
    if node.type == "GROUP" and node.node_tree:
        group_output = next((value for value in node.node_tree.nodes
                             if value.type == "GROUP_OUTPUT" and value.is_active_output), None)
        if group_output:
            target = next((value for value in group_output.inputs if value.identifier == output.identifier), None)
            return _shader_source(target, groups + (node,), visited, with_socket)
    if node.type == "GROUP_INPUT" and groups:
        target = next((value for value in groups[-1].inputs if value.identifier == output.identifier), None)
        return _shader_source(target, groups[:-1], visited, with_socket)
    return (node, groups, output) if with_socket else (node, groups)


def _surface_lobes(socket, groups=()):
    visited = set()

    def lobes(value, groups=()):
        source = _shader_source(value, groups)
        if source is None:
            return {"other"}
        node, groups = source
        key = (node.as_pointer(), tuple(group.as_pointer() for group in groups))
        if key in visited or len(visited) >= 64:
            return {"other"}
        visited.add(key)
        try:
            if node.type in {"BSDF_DIFFUSE", "BSDF_GLOSSY"}:
                return {node.type}
            if node.type in {"BSDF_TRANSPARENT", "EMISSION"}:
                return {"neutral"}
            if node.type in {"MIX_SHADER", "ADD_SHADER"}:
                inputs = list(node.inputs)[1:] if node.type == "MIX_SHADER" else list(node.inputs)
                return lobes(inputs[0], groups) | lobes(inputs[1], groups)
            return {"other"}
        finally:
            visited.remove(key)

    return lobes(socket, groups)


def is_diffuse_only(socket):
    """Preserve Diffuse closures without mistaking a mixed Glossy/Principled branch for diffuse-only."""
    closures = _surface_lobes(socket)
    return "BSDF_DIFFUSE" in closures and closures <= {"BSDF_DIFFUSE", "neutral"}


def is_diffuse_glossy(socket, groups=()):
    closures = _surface_lobes(socket, groups)
    return {"BSDF_DIFFUSE", "BSDF_GLOSSY"} <= closures <= {"BSDF_DIFFUSE", "BSDF_GLOSSY", "neutral"}


def _principled_source(socket, groups=(), visited=None):
    if visited is None:
        visited = set()
    source = _shader_source(socket, groups)
    if source is None:
        return None
    node, groups = source
    key = (node.as_pointer(), tuple(group.as_pointer() for group in groups))
    if key in visited or len(visited) >= 64:
        return None
    visited.add(key)
    if node.type in {"BSDF_PRINCIPLED", "BSDF_DIFFUSE", "BSDF_GLOSSY", "BSDF_GLASS", "BSDF_REFRACTION", "EMISSION"}:
        return node, groups
    if node.type in {"MIX_SHADER", "ADD_SHADER"}:
        inputs = node.inputs[1:] if node.type == "MIX_SHADER" else node.inputs
        for shader_input in inputs:
            result = _principled_source(shader_input, groups, visited)
            if result:
                return result
    return None


def transmission_parameters(surface):
    """Preserve the primary dielectric closure even when other channels need a native texture bake."""
    source = _principled_source(surface)
    if source is None:
        return {"transmission": 0.0, "ior": 1.5, "specular_ior_level": 0.5}
    node, groups = source
    def scalar(names, default):
        socket = next((node.inputs.get(name) for name in names if node.inputs.get(name) is not None), None)
        value = _constant_input(socket, groups)
        if socket is not None and socket.is_linked and value is None:
            print(f"[BlenderLiveLink] Dielectric approximation: {node.name!r} {socket.name!r} uses socket default")
        return float(value if value is not None else socket.default_value if socket else default)
    transmission = (1.0 if node.type in {"BSDF_GLASS", "BSDF_REFRACTION"}
                    else scalar(("Transmission Weight", "Transmission"), 0.0))
    return {"transmission": max(0.0, min(1.0, transmission)), "ior": max(1.0, scalar(("IOR",), 1.5)),
            "specular_ior_level": max(0.0, min(1.0, scalar(("Specular IOR Level", "Specular"), 0.5)))}


def _opacity_source(socket, groups=(), visited=None):
    """Return the opacity factor of a transparent/opaque shader mix, with its group context and inversion."""
    if visited is None:
        visited = set()
    source = _shader_source(socket, groups)
    if source is None:
        return None
    node, groups = source
    key = (node.as_pointer(), tuple(group.as_pointer() for group in groups))
    if key in visited or len(visited) >= 64:
        return None
    visited.add(key)
    if node.type == "MIX_SHADER":
        first = _shader_source(node.inputs[1], groups)
        second = _shader_source(node.inputs[2], groups)
        if first and first[0].type == "BSDF_TRANSPARENT":
            return node.inputs[0], groups, False
        if second and second[0].type == "BSDF_TRANSPARENT":
            return node.inputs[0], groups, True
    if node.type in {"MIX_SHADER", "ADD_SHADER"}:
        inputs = node.inputs[1:] if node.type == "MIX_SHADER" else node.inputs
        for shader_input in inputs:
            result = _opacity_source(shader_input, groups, visited)
            if result:
                return result
    return None


def invalidate_image_cache():
    _packed_image_cache.clear()
    _packed_image_proofs.clear()
    ClearExportAnalysis()


def _PreparedImageInput(images, recipe):
    from . import bake_cache_proof
    try:
        memo = _export_image_proofs if _export_analysis_active else {}
        return bake_cache_proof.Digest((kPackedEncodingVersion, recipe, tuple(bake_cache_proof.Image(image, memo, bpy) for image in images)))
    except (AttributeError, OSError, ReferenceError, RuntimeError, TypeError, ValueError):
        diagnostics.Count("prepared_image_input_unproven")
        return None


def _PreparedImageHit(cache_key, input_proof):
    from . import bake_cache_proof
    path, proof = _packed_image_cache.get(cache_key), _packed_image_proofs.get(cache_key)
    try:
        if path and input_proof is not None and proof and proof[0] == input_proof and proof[1] == bake_cache_proof.File(path):
            _packed_image_cache.pop(cache_key)
            _packed_image_cache[cache_key] = path
            diagnostics.Count("prepared_image_cache_hits")
            return path
    except OSError:
        pass
    _packed_image_cache.pop(cache_key, None)
    _packed_image_proofs.pop(cache_key, None)
    diagnostics.Count("prepared_image_cache_misses")
    return ""


def _RememberPreparedImage(cache_key, input_proof, path):
    from . import bake_cache_proof
    if input_proof is None:
        return
    _packed_image_cache[cache_key] = path
    _packed_image_proofs[cache_key] = (input_proof, bake_cache_proof.File(path))
    while len(_packed_image_cache) > kPackedCacheLimit:
        retired = next(iter(_packed_image_cache))
        _packed_image_cache.pop(retired)
        _packed_image_proofs.pop(retired, None)
        diagnostics.Count("prepared_image_cache_evictions")


def _PreparedImageName(name, input_proof, suffix):
    # Retain older owned files: already queued packets may still reference them.
    import uuid
    token = input_proof[:24] if input_proof is not None else uuid.uuid4().hex
    return os.path.join(_temp_dir(), name.replace("/", "_") + "_" + token + suffix)


@diagnostics.Timed("image_load_or_convert")
def _image_path(image, data_map=False):
    if not image:
        return ""
    if image.packed_file or image.source == "GENERATED" or image.is_dirty:
        cache_key = (image.as_pointer(), "packed")
        input_proof = _PreparedImageInput((image,), "packed")
        cached_path = _PreparedImageHit(cache_key, input_proof)
        if cached_path:
            return cached_path
        path = _PreparedImageName(image.name_full, input_proof, ".png")
        original_path, original_format = image.filepath_raw, image.file_format
        try:
            image.filepath_raw = path
            image.file_format = "PNG"
            image.save(save_copy=True)
        finally:
            image.filepath_raw = original_path
            image.file_format = original_format
        _RememberPreparedImage(cache_key, input_proof, path)
        return path
    source_path = image.filepath_from_user()
    if not source_path or os.path.splitext(source_path)[1].lower() != ".exr":
        return source_path

    cache_key = (image.as_pointer(), "exr_data_png" if data_map else "exr_color_png")
    input_proof = _PreparedImageInput((image,), cache_key[1])
    cached_path = _PreparedImageHit(cache_key, input_proof)
    if cached_path:
        return cached_path

    width, height = (int(value) for value in image.size)
    if width <= 0 or height <= 0:
        try:
            image.reload()
        except (ReferenceError, RuntimeError):
            pass
        width, height = (int(value) for value in image.size)
    if width <= 0 or height <= 0:
        print(f"[BlenderLiveLink] Skip EXR with invalid dimensions: image={image.name_full!r}, size={tuple(image.size)}")
        return ""

    pixels = np.empty(width * height * 4, dtype=np.float32)
    try:
        image.pixels.foreach_get(pixels)
    except (RuntimeError, ValueError) as error:
        print(f"[BlenderLiveLink] Skip unreadable EXR: image={image.name_full!r}, error={error}")
        return ""

    pixels = pixels.reshape((height, width, 4))
    source_colorspace = image.colorspace_settings.name.lower()
    if not data_map and "linear rec.709" in source_colorspace:
        rgb = np.maximum(pixels[:, :, :3], 0.0)
        pixels[:, :, :3] = np.where(
            rgb <= 0.0031308,
            rgb * 12.92,
            1.055 * np.power(rgb, 1.0 / 2.4) - 0.055,
        )

    conversion_kind = "data" if data_map else "color"
    path = _PreparedImageName(image.name_full, input_proof, f"_exr_{conversion_kind}.png")
    converted = bpy.data.images.new(
        f"{image.name_full}_AiluEXR", width=width, height=height, alpha=True, float_buffer=False
    )
    try:
        converted.colorspace_settings.name = "Non-Color"
        converted.pixels.foreach_set(pixels.ravel())
        converted.filepath_raw = path
        converted.file_format = "PNG"
        converted.save()
    except (RuntimeError, ValueError) as error:
        print(f"[BlenderLiveLink] EXR conversion failed: image={image.name_full!r}, error={error}")
        return ""
    finally:
        bpy.data.images.remove(converted)
    _RememberPreparedImage(cache_key, input_proof, path)
    print(
        f"[BlenderLiveLink] EXR prepared for transfer: image={image.name_full!r} "
        f"source_bytes={os.path.getsize(source_path) if os.path.isfile(source_path) else 0} "
        f"png_bytes={os.path.getsize(path) if os.path.isfile(path) else 0}"
    )
    return path


def ExportUvKey(info):
    return (info.get("active_uv", ""), info.get("render_uv", ""), bool(info.get("independent_atlas"))) if info is not None else None


def ImageCoordinateMetadata(node, groups=()):
    """Read coordinate/sampling facts only; never decode pixels, reload images or assign identities."""
    image = node.image
    result = {"image_source": image.source if image else "", "image_available": bool(image and
        (image.packed_file or image.source == "GENERATED" or (image.filepath and
         os.path.isfile(bpy.path.abspath(image.filepath, library=image.library))))),
        "projection": node.projection, "extension": node.extension, "interpolation": node.interpolation}

    def Coordinate(source):
        if source is None:
            return {"node_type": "unknown"}
        upstream, context, output = source
        return {"node_type": upstream.type, "node_name": upstream.name, "socket": output.name,
                "group_path": [group.name for group in context], "from_instancer": bool(getattr(upstream, "from_instancer", False)),
                "object_override": bool(getattr(upstream, "object", None)), "uv_map": getattr(upstream, "uv_map", "")}

    vector = node.inputs["Vector"]
    if vector.is_linked:
        source = _shader_source(vector, groups, with_socket=True)
        result["vector_source"] = Coordinate(source)
        if source and source[0].type == "MAPPING":
            mapping, context, _ = source
            inputs = {}
            for name in ("Location", "Rotation", "Scale"):
                value = mapping.inputs.get(name)
                # VECTOR Mapping has no Location socket; translation is absent by definition.
                constant = [0, 0, 0] if value is None and name == "Location" and mapping.vector_type == "VECTOR" else None
                if value is not None and not value.is_linked:
                    constant = list(value.default_value)
                inputs[name] = {"linked": bool(value and value.is_linked), "constant": constant}
            result["mapping"] = {"vector_type": mapping.vector_type, "inputs": inputs,
                "coordinate_source": Coordinate(_shader_source(mapping.inputs["Vector"], context, with_socket=True))}
    return result


def MatchingExportUv(source, info):
    if not info or info.get("independent_atlas") or source.get("from_instancer") or source.get("object_override"):
        return False
    active, render, _ = ExportUvKey(info)
    # A remaining UV-only bake copies render UV to transport UV0; require both possible paths to agree.
    if not active or active != render:
        return False
    if source.get("node_type") == "TEX_COORD" and source.get("socket") == "UV":
        return active == render
    return source.get("node_type") == "UVMAP" and source.get("uv_map") == active


def ImageCoordinatesCompatible(metadata, info):
    """Restricted equivalence to the existing exported UV and image sampling contract."""
    if (metadata.get("projection") != "FLAT" or metadata.get("extension") != "REPEAT" or metadata.get("interpolation") != "Linear"
            or not metadata.get("image_available") or metadata.get("image_source") not in {"FILE", "GENERATED"}):
        return False
    source = metadata.get("vector_source", {})
    if MatchingExportUv(source, info):
        return True
    mapping = metadata.get("mapping", {})
    if (source.get("node_type") != "MAPPING" or mapping.get("vector_type") not in {"POINT", "TEXTURE", "VECTOR"}
            or not MatchingExportUv(mapping.get("coordinate_source", {}), info)):
        return False
    defaults = {"Location": [0, 0, 0], "Rotation": [0, 0, 0], "Scale": [1, 1, 1]}
    return all(not mapping.get("inputs", {}).get(name, {}).get("linked", True) and
               mapping["inputs"][name].get("constant") == value for name, value in defaults.items())


def ImageUvTransform(metadata, info, runtime_supported=None):
    """Prove a source-UV scale/offset; do not enable old callers that cannot publish a per-slot transform."""
    if (not info or info.get("independent_atlas") or not info.get("active_uv") or info["active_uv"] != info.get("render_uv")
            or metadata.get("projection") != "FLAT" or metadata.get("extension") != "REPEAT" or metadata.get("interpolation") != "Linear"
            or not metadata.get("image_available") or metadata.get("image_source") not in {"FILE", "GENERATED"}):
        return None
    source = metadata.get("vector_source")
    if source is None or MatchingExportUv(source, info):
        return (1.0, 1.0, 0.0, 0.0)
    mapping = metadata.get("mapping", {})
    kind = mapping.get("vector_type")
    if source.get("node_type") != "MAPPING" or kind not in {"POINT", "TEXTURE", "VECTOR"}:
        return None
    if not MatchingExportUv(mapping.get("coordinate_source", {}), info):
        return None
    inputs = mapping.get("inputs", {})
    values = {}
    for name in ("Location", "Rotation", "Scale"):
        entry = inputs.get(name, {})
        value = entry.get("constant")
        if entry.get("linked", True) or value is None or len(value) != 3 or not np.isfinite(value).all():
            return None
        values[name] = value
    if any(value != 0.0 for value in values["Rotation"]):
        return None
    sx, sy = values["Scale"][:2]
    ox, oy = values["Location"][:2]
    if kind == "TEXTURE":
        if any(value == 0.0 for value in values["Scale"]):
            return None
        sx, sy, ox, oy = 1.0 / sx, 1.0 / sy, -ox / sx, -oy / sy
    elif kind == "VECTOR":
        ox, oy = 0.0, 0.0
    result = (sx, sy, ox, oy)
    from . import material_bake
    supported = material_bake._uv_transform_supported if runtime_supported is None else runtime_supported
    if not supported and result != (1.0, 1.0, 0.0, 0.0):
        return None
    return result if all(abs(value) <= np.finfo(np.float32).max for value in result) else None


def _image_source(socket, normal_map=False, groups=(), visited=None, approximations=None, recorder=None, uv_info=None):
    """Resolve a primary image branch, never a Mix factor or a texture's Vector input.

    Color adjustments and layered materials retain the underlying image as an explicit approximation.
    Group sockets are followed through their actual output and input identifiers, including nested instances.
    """
    if socket is None or not socket.is_linked:
        return None
    if visited is None:
        visited = set()
    key = (socket.as_pointer(), tuple(group.as_pointer() for group in groups))
    if key in visited or len(visited) >= 64:
        if recorder:
            recorder("GRAPH_LIMIT_OR_CYCLE", socket, groups)
        return None
    visited.add(key)
    output = socket.links[0].from_socket
    node = output.node
    if recorder:
        recorder("VISITED_NODE", socket, groups)

    def follow(input_socket, context=groups, is_normal=normal_map):
        return _image_source(input_socket, is_normal, context, visited, approximations, recorder, uv_info)

    def matching_socket(sockets, target):
        return next((value for value in sockets if value.identifier == target.identifier), None)

    if node.type == "TEX_IMAGE":
        if node.image is None:
            if recorder:
                recorder("IMAGE_SOURCE_NOT_FOUND", socket, groups)
            return None
        explicit_coordinates = node.inputs["Vector"].is_linked
        compatible = bool(explicit_coordinates and uv_info is not None and
                          ImageCoordinatesCompatible(ImageCoordinateMetadata(node, groups), uv_info))
        if recorder:
            if explicit_coordinates and not compatible:
                recorder("EXPLICIT_UV_CONNECTION", socket, groups)
            if node.projection != "FLAT":
                recorder("NON_FLAT_PROJECTION", socket, groups)
        if explicit_coordinates and not compatible and approximations is not None:
            approximations.add("texture coordinates: original mesh UV; use BAKE for native Mapping/object coordinates")
        if node.projection != "FLAT" and approximations is not None:
            approximations.add("image projection: original mesh UV; use BAKE for native projection")
        return node.image, 3 if output.name == "Alpha" else None
    if node.type == "REROUTE":
        return follow(node.inputs[0])
    if node.type == "GROUP" and node.node_tree:
        group_output = next((value for value in node.node_tree.nodes
                             if value.type == "GROUP_OUTPUT" and value.is_active_output), None)
        return follow(matching_socket(group_output.inputs, output), groups + (node,)) if group_output else None
    if node.type == "GROUP_INPUT" and groups:
        return follow(matching_socket(groups[-1].inputs, output), groups[:-1])
    if normal_map:
        if node.type == "NORMAL_MAP":
            strength = node.inputs.get("Strength")
            if recorder:
                for condition, code in ((node.space != "TANGENT", "NORMAL_SPACE"), (bool(node.uv_map), "NORMAL_UV_MAP"),
                                        (strength.is_linked or strength.default_value != 1.0, "NORMAL_STRENGTH")):
                    if condition:
                        recorder(code, socket, groups)
            if approximations is not None and (node.space != "TANGENT" or node.uv_map
                                               or strength.is_linked or strength.default_value != 1.0):
                approximations.add("normal map: space/UV/strength omitted")
            return follow(node.inputs.get("Color"), is_normal=False)
        if node.type == "BUMP":
            if recorder:
                recorder("BUMP_NODE", socket, groups)
            if approximations is not None:
                approximations.add("BUMP: height omitted")
            return follow(node.inputs.get("Normal"))
    if not normal_map and node.type in {"HUE_SAT", "GAMMA", "BRIGHTCONTRAST", "CURVE_RGB", "INVERT", "VALTORGB"}:
        if recorder:
            recorder("COLOR_ADJUSTMENT", socket, groups)
        if approximations is not None:
            approximations.add(node.type + ": adjustment omitted")
        return follow(node.inputs.get("Fac") if node.type == "VALTORGB" else node.inputs.get("Color"))
    if node.type in {"MIX", "MIX_RGB"}:
        if recorder:
            recorder("MIX_OPERATION", socket, groups)
        if node.type == "MIX_RGB":
            factor, first, second = node.inputs[0], node.inputs[1], node.inputs[2]
        else:
            # ShaderNodeMix contains float, vector and color sockets with duplicate A/B names.
            offset = {"FLOAT": 2, "VECTOR": 4, "RGBA": 6}.get(node.data_type)
            if offset is None:
                return None
            factor, first, second = node.inputs[0], node.inputs[offset], node.inputs[offset + 1]
        if approximations is not None:
            approximations.add(node.type + ": primary layer only")
        if node.blend_type == "MIX" and not factor.is_linked:
            if float(factor.default_value) >= 1.0:
                return follow(second)
            if float(factor.default_value) <= 0.0:
                return follow(first)
        return follow(first) or follow(second)
    if normal_map:
        if recorder:
            recorder("UNSUPPORTED_NODE", socket, groups)
        return None
    if node.type in {"SEPRGB", "SEPARATE_COLOR"}:
        source = follow(node.inputs[0])
        if source is not None and (node.type == "SEPRGB" or node.mode == "RGB"):
            channel = list(node.outputs).index(output)
            return source[0], channel
    if recorder:
        code = "MATH_OPERATION" if node.type == "MATH" else "PROCEDURAL_TEXTURE" if node.type.startswith("TEX_") else "UNSUPPORTED_NODE"
        recorder(code, socket, groups)
    return None


def _linked_image(socket, normal_map=False, approximations=None, groups=(), uv_info=None):
    source = _image_source(socket, normal_map=normal_map, approximations=approximations, groups=groups, uv_info=uv_info)
    return _image_path(source[0], data_map=normal_map) if source else ""


def _scalar_source(socket, approximations=None, groups=(), uv_info=None):
    return _image_source(socket, approximations=approximations, groups=groups, uv_info=uv_info)


def _constant_input(socket, groups=(), visited=None):
    if socket is None:
        return None
    if not socket.is_linked:
        return getattr(socket, "default_value", None)
    visited = set() if visited is None else visited
    key = (socket.as_pointer(), tuple(group.as_pointer() for group in groups))
    if key in visited or len(visited) >= 64:
        return None
    visited.add(key)
    output = socket.links[0].from_socket
    node = output.node
    if node.type in {"VALUE", "RGB"}:
        return output.default_value
    if node.type == "LIGHT_PATH":
        return 1.0 if output.name == "Is Camera Ray" else 0.0
    if node.type == "AMBIENT_OCCLUSION":
        # Scene occlusion belongs to the engine's lighting path, not a per-instance isolated surface bake.
        return _constant_input(node.inputs.get("Color"), groups, visited) if output.name == "Color" else 1.0
    if node.type == "REROUTE":
        return _constant_input(node.inputs[0], groups, visited)
    if node.type == "GROUP_INPUT" and groups:
        target = next((value for value in groups[-1].inputs if value.identifier == output.identifier), None)
        return _constant_input(target, groups[:-1], visited)
    if node.type == "GROUP" and node.node_tree:
        group_output = next((value for value in node.node_tree.nodes
                             if value.type == "GROUP_OUTPUT" and value.is_active_output), None)
        target = (next((value for value in group_output.inputs if value.identifier == output.identifier), None)
                  if group_output else None)
        return _constant_input(target, groups + (node,), visited) if target else None
    return None


def ObjectBoxBumpSource(material):
    """Return only an exactly representable native Object/BOX image-height branch."""
    if not material.use_nodes or str(material.get("ailu_export_mode", "AUTO")).upper() == "DIRECT":
        return None
    output = next((node for node in material.node_tree.nodes
                   if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    source = _principled_source(output.inputs["Surface"]) if output else None
    if source is None or source[0].type != "BSDF_PRINCIPLED" or source[1]:
        return None
    normal = source[0].inputs.get("Normal")
    if normal is None or not normal.is_linked:
        return None
    bump = normal.links[0].from_node
    if bump.type != "BUMP" or bump.inputs["Normal"].is_linked:
        return None
    visited = set()

    def competing_normal(socket):
        shader = _shader_source(socket)
        if shader is None or shader[1]:
            return True
        node = shader[0]
        if node.as_pointer() in visited:
            return False
        visited.add(node.as_pointer())
        if node.type in {"ADD_SHADER", "MIX_SHADER"}:
            inputs = list(node.inputs) if node.type == "ADD_SHADER" else list(node.inputs)[1:]
            return any(competing_normal(value) for value in inputs)
        value = node.inputs.get("Normal")
        return value is not None and value.is_linked and value.links[0].from_node != bump

    if competing_normal(output.inputs["Surface"]):
        return None
    if any(bump.inputs[name].is_linked for name in ("Strength", "Distance")):
        return None
    strength = float(bump.inputs["Strength"].default_value)
    distance = float(bump.inputs["Distance"].default_value)
    if not (0.0 <= strength <= 1.0 and 0.0 <= distance and np.isfinite(distance)):
        return None
    filter_width = bump.inputs.get("Filter Width")
    if filter_width and (filter_width.is_linked or filter_width.default_value != 1.0):
        return None
    height = bump.inputs["Height"]
    if not height.is_linked or height.links[0].from_socket.name != "Color":
        return None
    texture = height.links[0].from_node
    if (texture.type != "TEX_IMAGE" or texture.image is None or texture.projection != "BOX"
            or texture.extension != "REPEAT" or texture.interpolation != "Linear"
            or texture.image.colorspace_settings.name not in {"sRGB", "Non-Color"}):
        return None
    vector = texture.inputs["Vector"]
    if not vector.is_linked:
        return None
    coordinates = vector.links[0].from_node
    if (coordinates.type != "TEX_COORD" or coordinates.object is not None
            or getattr(coordinates, "from_instancer", False)
            or vector.links[0].from_socket.name != "Object"):
        return None
    return bump, texture


def ObjectBoxBumpProvidesColor(material, texture):
    """Recognize an opaque single closure whose base color is exactly the height image's RGB."""
    output = next((node for node in material.node_tree.nodes
                   if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    source = _shader_source(output.inputs["Surface"]) if output else None
    if source is None or source[1] or source[0].type != "BSDF_PRINCIPLED":
        return False
    shader = source[0]
    alpha = shader.inputs["Alpha"]
    if alpha.is_linked or alpha.default_value != 1.0:
        return False
    socket = shader.inputs["Base Color"]
    visited = set()
    while socket.is_linked:
        link = socket.links[0]
        node = link.from_node
        if node == texture:
            return link.from_socket.name == "Color"
        if node.as_pointer() in visited:
            return False
        visited.add(node.as_pointer())
        # All RGB Mix blend modes return A at factor zero. Do not discard nonzero color operations.
        if node.type == "MIX" and node.data_type == "RGBA":
            factor = node.inputs[0]
            if not factor.is_linked and factor.default_value == 0.0 and not node.clamp_result:
                socket = node.inputs[6]
                continue
        return False
    return False


def _can_export_direct(material, uv_info=None):
    diagnostics.Count("direct_analysis_calls")
    material_pointer = material.as_pointer()
    key = (material_pointer, material.node_tree.as_pointer() if material.node_tree else 0, ExportUvKey(uv_info))
    cacheable = _export_analysis_active and material_pointer in _export_source_materials
    if cacheable and key in _export_direct_cache:
        diagnostics.Count("direct_analysis_cache_hits")
        return _export_direct_cache[key]
    diagnostics.Count("direct_analysis_cache_misses")
    result = _can_export_direct_uncached(material, uv_info=uv_info)
    if cacheable:
        _export_direct_cache[key] = result
    return result


def PlanChannels(material, uv_info, native_fallback=False):
    """Read-only, per-channel proof for one Principled closure on the actual transported UV."""
    key = (material.as_pointer() if material else 0, ExportUvKey(uv_info))
    cacheable = _export_analysis_active and key[0] in _export_source_materials
    if cacheable and key in _export_channel_cache:
        result = _export_channel_cache[key]
    else:
        result = _PlanChannels(material, uv_info)
        if cacheable and len(_export_channel_cache) < kPackedCacheLimit:
            _export_channel_cache[key] = result
    if native_fallback:
        # The legacy native scalar graph consumes Red; direct scalar export uses luminance. Preserve that boundary.
        result = {channel: route for channel, route in result.items()
                  if not (channel in {"roughness", "metallic"} and route["kind"] == "texture"
                          and route["recipe"]["source_channel"] is None)}
    return result


def _PlanChannels(material, uv_info):
    from . import texture_processing
    if not material or not material.use_nodes or not uv_info or uv_info.get("independent_atlas"):
        return {}
    if not uv_info.get("active_uv") or uv_info.get("active_uv") != uv_info.get("render_uv"):
        return {}
    output = next((node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    source = _shader_source(output.inputs.get("Surface")) if output else None
    if source is None or source[0].type != "BSDF_PRINCIPLED":
        return {}
    node, groups = source
    alpha = _constant_input(node.inputs.get("Alpha"), groups)
    strength = _constant_input(node.inputs.get("Emission Strength"), groups)
    routes = {}
    for channel, name in (("color", "Base Color"), ("roughness", "Roughness"), ("metallic", "Metallic"), ("emission", "Emission Color")):
        # Native alpha/coverage still owns base packing. Other UV channels do not depend on that packing.
        if channel == "color" and alpha != 1.0:
            continue
        if channel == "emission" and (strength is None or not np.isfinite(strength) or strength < 0):
            continue
        socket = node.inputs.get(name)
        constant = _constant_input(socket, groups)
        if constant is not None and np.isfinite(constant).all():
            routes[channel] = {"kind": "constant", "value": constant}
        elif channel == "emission" and strength == 0:
            routes[channel] = {"kind": "constant", "value": (0.0, 0.0, 0.0, 1.0)}
        else:
            recipe = texture_processing.Plan(socket, uv_info, groups, scalar=channel in {"roughness", "metallic"})
            if recipe is not None:
                routes[channel] = {"kind": "texture", "recipe": recipe}
        if channel == "emission" and channel in routes:
            routes[channel]["strength"] = float(strength)
    normal = node.inputs.get("Normal")
    if normal is None or not normal.is_linked:
        routes["normal"] = {"kind": "constant", "value": None}
    else:
        normal_source = _shader_source(normal, groups)
        if normal_source is not None and normal_source[0].type == "NORMAL_MAP":
            normal_node, context = normal_source
            normal_strength = _constant_input(normal_node.inputs.get("Strength"), context)
            recipe = texture_processing.Plan(normal_node.inputs.get("Color"), uv_info, context)
            if (normal_node.space == "TANGENT" and not normal_node.uv_map and normal_strength == 1.0 and recipe is not None
                    and not recipe.get("processed") and recipe.get("source_channel") is None
                    and recipe["image"].colorspace_settings.name == "Non-Color"):
                routes["normal"] = {"kind": "normal", "image": recipe["image"], "uv_transform": recipe.get("uv_transform", (1., 1., 0., 0.))}
    return routes


def ExportChannelValues(channel, route):
    """Resolve only a proven route; callers own material identity, opacity and native fallback."""
    from . import texture_processing
    prefix = "base_color" if channel == "color" else channel
    recipe = route.get("recipe")
    sx, sy, ox, oy = (recipe or route).get("uv_transform", (1.0, 1.0, 0.0, 0.0))
    transform = [sx, sy, ox, 1.0 - sy - oy]
    if channel == "normal":
        return {"normal_path": _image_path(route["image"], data_map=True) if route["kind"] == "normal" else "",
                "normal_uv_transform": transform}
    if route["kind"] == "constant":
        value = route["value"]
        value = list(value[:3]) + [1.0] if channel == "color" else list(value[:3]) if channel == "emission" else float(value)
        result = {prefix: value, prefix + "_path": ""}
    else:
        path = texture_processing.Export(route["recipe"], color=channel in {"color", "emission"})
        if not path:
            raise RuntimeError("Proven channel texture produced no output: " + channel)
        factor = [1.0] * (4 if channel == "color" else 3) if channel in {"color", "emission"} else 1.0
        result = {prefix: factor, prefix + "_path": path}
    if channel == "emission":
        result.update(emission_strength=route["strength"], emission_texture_factor=True)
    result[prefix + "_uv_transform"] = transform
    diagnostics.Count("channel_route_" + route["kind"])
    return result


def _can_export_direct_uncached(material, recorder=None, uv_info=None):
    routes = PlanChannels(material, uv_info)
    if len(routes) == 5:
        if recorder:
            source = _shader_source(next(node for node in material.node_tree.nodes
                if node.type == "OUTPUT_MATERIAL" and node.is_active_output).inputs["Surface"])
            recorder.Surface("SUPPORTED_SURFACE_SHADER", source)
            for channel, name in (("color", "Base Color"), ("roughness", "Roughness"), ("metallic", "Metallic"),
                                  ("emission", "Emission Color"), ("normal", "Normal")):
                route = routes[channel]
                recorder.Channel(name, source[0].inputs.get(name), source[1])
                recipe = route.get("recipe")
                image = ((recipe["image"], recipe["source_channel"]) if recipe else
                         (route["image"], None) if route["kind"] == "normal" else None)
                recorder.Result(name, route.get("value"), image, set(), False, "")
                recorder.channels[-1]["route"] = "processed_texture" if recipe and recipe.get("processed") else route["kind"]
            recorder.Finish()
        return True
    diagnostics.Count("direct_analysis_evaluations")
    output = next((node for node in material.node_tree.nodes
                   if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    if not output or not output.inputs["Surface"].is_linked:
        if recorder:
            recorder.Surface("NO_ACTIVE_SURFACE", None)
        return True
    surface = output.inputs["Surface"]
    active = _shader_source(surface)
    if active and active[0].type == "BSDF_TRANSPARENT":
        if recorder:
            recorder.Surface("TRANSPARENT_SURFACE", active)
        return True
    source = _principled_source(surface)
    if not source:
        if recorder:
            recorder.Surface("UNSUPPORTED_SURFACE_SHADER", active, failure=True)
        return False
    node, groups = source
    # Preserve native evaluation of layered opaque shaders; a transparent/Principled image mask is direct PBR.
    if recorder:
        recorder.Surface("SUPPORTED_SURFACE_SHADER", source)
    if active[0].type in {"MIX_SHADER", "ADD_SHADER"} and _opacity_source(surface) is None:
        if recorder is None:
            return False
        recorder.Surface("LAYERED_SHADER", active, failure=True)
    channels = ("Base Color", "Color", "Roughness", "Metallic", "Emission Color", "Emission Strength",
                "Strength", "Alpha")
    approximations = set()
    failed = bool(recorder and recorder.first_failure)
    for name in channels:
        socket = node.inputs.get(name)
        linked = socket is not None and socket.is_linked
        constant = _constant_input(socket, groups)
        strength_failure = name in {"Emission Strength", "Strength"} and linked and constant is None
        if strength_failure and recorder is None:
            return False
        channel_approximations = set() if recorder else approximations
        record = recorder.Channel(name, socket, groups) if recorder else None
        image = (_image_source(socket, groups=groups, approximations=channel_approximations, recorder=record, uv_info=uv_info)
                 if linked and constant is None else None)
        channel_failure = strength_failure or (linked and constant is None and image is None)
        if recorder:
            recorder.Result(name, constant, image, channel_approximations, channel_failure,
                            "LINKED_EMISSION_STRENGTH" if strength_failure else "IMAGE_SOURCE_NOT_FOUND")
            approximations.update(channel_approximations)
        if channel_failure:
            if recorder is None:
                return False
            failed = True
    normal = node.inputs.get("Normal")
    normal_approximations = set() if recorder else approximations
    record = recorder.Channel("Normal", normal, groups) if recorder else None
    normal_image = (_image_source(normal, normal_map=True, groups=groups, approximations=normal_approximations, recorder=record, uv_info=uv_info)
                    if normal and normal.is_linked else None)
    normal_failure = bool(normal and normal.is_linked and normal_image is None)
    if recorder:
        recorder.Result("Normal", None, normal_image, normal_approximations, normal_failure, "IMAGE_SOURCE_NOT_FOUND")
        approximations.update(normal_approximations)
    if normal_failure:
        if recorder is None:
            return False
        failed = True
    opacity = _opacity_source(surface)
    if opacity:
        socket, groups, _ = opacity
        constant = _constant_input(socket, groups)
        opacity_approximations = set() if recorder else approximations
        record = recorder.Channel("Opacity", socket, groups) if recorder else None
        image = (_image_source(socket, groups=groups, approximations=opacity_approximations, recorder=record, uv_info=uv_info)
                 if socket.is_linked and constant is None else None)
        opacity_failure = socket.is_linked and constant is None and image is None
        if recorder:
            recorder.Result("Opacity", constant, image, opacity_approximations, opacity_failure, "UNSUPPORTED_OPACITY")
            approximations.update(opacity_approximations)
        if opacity_failure:
            if recorder is None:
                return False
            failed = True
    if recorder:
        recorder.Finish()
        names = {"Base Color": "color", "Roughness": "roughness", "Metallic": "metallic", "Emission Color": "emission", "Normal": "normal"}
        for record in recorder.channels:
            route = routes.get(names.get(record["channel"]))
            if route:
                recipe = route.get("recipe")
                record["route"] = "processed_texture" if recipe and recipe.get("processed") else route["kind"]
    return not failed and not approximations


@diagnostics.Timed("base_alpha_pack")
def _pack_base_alpha(material, base_source, alpha_source, base_color, invert_alpha=False):
    cache_key = (material.as_pointer(), "base_alpha", base_source[0].as_pointer() if base_source else 0,
                 alpha_source[0].as_pointer(), alpha_source[1], tuple(base_color), invert_alpha)
    source_images = (base_source[0], alpha_source[0]) if base_source else (alpha_source[0],)
    input_proof = _PreparedImageInput(source_images, cache_key)
    cached_path = _PreparedImageHit(cache_key, input_proof)
    if cached_path:
        return cached_path

    def read_pixels(image):
        width, height = (int(value) for value in image.size)
        if width <= 0 or height <= 0:
            image.reload()
            width, height = (int(value) for value in image.size)
        if width <= 0 or height <= 0:
            raise ValueError(f"Invalid alpha/base image dimensions: {image.name_full!r}")
        pixels = np.empty(width * height * 4, dtype=np.float32)
        with diagnostics.Measure("image_read", image.name_full, pixels.nbytes):
            image.pixels.foreach_get(pixels)
        return pixels.reshape(height, width, 4)

    alpha_pixels = read_pixels(alpha_source[0])
    if base_source:
        pixels = read_pixels(base_source[0])
        # Float color images contain linear values; byte color images retain their encoded samples.
        if base_source[0].is_float and "linear rec.709" in base_source[0].colorspace_settings.name.lower():
            rgb = np.maximum(pixels[:, :, :3], 0.0)
            pixels[:, :, :3] = np.where(rgb <= 0.0031308, rgb * 12.92,
                                      1.055 * np.power(rgb, 1.0 / 2.4) - 0.055)
    else:
        pixels = np.empty_like(alpha_pixels)
        rgb = np.maximum(np.array(base_color[:3]), 0.0)
        rgb = np.where(rgb <= 0.0031308, rgb * 12.92, 1.055 * np.power(rgb, 1.0 / 2.4) - 0.055)
        pixels[:, :, :3] = rgb
    height, width = pixels.shape[:2]
    source_height, source_width = alpha_pixels.shape[:2]
    channel = alpha_source[1]
    alpha = (alpha_pixels[:, :, channel] if channel is not None
             else alpha_pixels[:, :, :3] @ np.array((0.2126, 0.7152, 0.0722), dtype=np.float32))
    if invert_alpha:
        alpha = 1.0 - alpha
    y_indices = np.minimum(source_height - 1, np.arange(height) * source_height // height)
    x_indices = np.minimum(source_width - 1, np.arange(width) * source_width // width)
    pixels[:, :, 3] = np.clip(alpha[y_indices[:, None], x_indices[None, :]], 0.0, 1.0)
    path = _PreparedImageName(material.name_full, input_proof, "_base_alpha.png")
    packed = bpy.data.images.new(f"{material.name_full}_AiluAlpha", width=width, height=height, alpha=True)
    try:
        packed.colorspace_settings.name = "Non-Color"
        packed.alpha_mode = "STRAIGHT"
        packed.pixels.foreach_set(pixels.ravel())
        packed.filepath_raw = path
        packed.file_format = "PNG"
        packed.save()
    finally:
        bpy.data.images.remove(packed)
    _RememberPreparedImage(cache_key, input_proof, path)
    return path


@diagnostics.Timed("scalar_conversion")
def _export_scalar_texture(principled, material, input_name, approximations=None, groups=(), uv_info=None):
    global _scalar_cache_revision
    source = _scalar_source(principled.inputs.get(input_name), approximations, groups, uv_info)
    if source is None:
        return ""
    image, source_channel = source
    width, height = (int(value) for value in image.size)
    if width <= 0 or height <= 0:
        try:
            image.reload()
        except (ReferenceError, RuntimeError):
            pass
        width, height = (int(value) for value in image.size)
    if width <= 0 or height <= 0:
        print(f"[BlenderLiveLink] Skip scalar image with invalid dimensions: image={image.name_full!r}")
        return ""
    # The caller's material/input name does not affect these pixels. Reuse only within one immutable source snapshot.
    if not _export_analysis_active:
        _scalar_cache_revision += 1
    cache_key = (kScalarEncodingVersion, _scalar_cache_revision, image.as_pointer(), width, height, source_channel,
                 image.colorspace_settings.name, bool(image.is_float))
    cached_path = _scalar_image_cache.get(cache_key) if _export_analysis_active else None
    if cached_path and os.path.isfile(cached_path):
        diagnostics.Count("scalar_cache_hits")
        return cached_path
    diagnostics.Count("scalar_cache_misses")
    pixels = np.empty(width * height * 4, dtype=np.float32)
    try:
        with diagnostics.Measure("image_read", image.name_full, pixels.nbytes):
            image.pixels.foreach_get(pixels)
    except (RuntimeError, ValueError) as error:
        print(f"[BlenderLiveLink] Skip unreadable scalar image: image={image.name_full!r}, error={error}")
        return ""
    pixels = pixels.reshape((height, width, 4))
    scalar = (pixels[:, :, source_channel] if source_channel is not None
              else pixels[:, :, :3] @ np.array((0.2126, 0.7152, 0.0722), dtype=np.float32))
    result = np.ones((height, width, 4), dtype=np.float32)
    result[:, :, :3] = scalar[:, :, None]
    conversion_hash = hashlib.sha256(json.dumps(cache_key, separators=(",", ":")).encode("utf-8")).hexdigest()
    packed = bpy.data.images.new("AiluScalar_" + conversion_hash, width=width, height=height,
                                 alpha=True, float_buffer=True)
    try:
        packed.colorspace_settings.name = "Non-Color"
        packed.pixels.foreach_set(result.ravel())
        filename = "scalar_" + conversion_hash + ".png"
        packed.filepath_raw = os.path.join(_temp_dir(), filename)
        packed.file_format = "PNG"
        packed.save()
        path = packed.filepath_raw
    finally:
        bpy.data.images.remove(packed)
    if not os.path.isfile(path):
        raise RuntimeError("Scalar PNG save produced no readable output: " + path)
    diagnostics.Count("scalar_conversion_count")
    diagnostics.Count("scalar_png_bytes", os.path.getsize(path))
    if _export_analysis_active:
        _scalar_image_cache[cache_key] = path
    return path


@contextmanager
def temporary_image_buffers():
    # Image decoding/Cycles may populate source buffers that were not resident before this operation.
    # Release only newly loaded, reloadable clean files; keep user-painted/generated/preloaded images intact.
    started = time.perf_counter()
    unloaded = [image for image in bpy.data.images
                if image.source == "FILE" and not image.has_data and not image.is_dirty]
    scanned = time.perf_counter()
    try:
        yield
    finally:
        cleanup_start = time.perf_counter()
        released = 0
        for image in unloaded:
            if (image.has_data and not image.is_dirty
                    and (image.packed_file or os.path.isfile(bpy.path.abspath(image.filepath, library=image.library)))):
                image.buffers_free()
                released += 1
        diagnostics.Record("source_buffer_cleanup", time.perf_counter() - cleanup_start)
        diagnostics.Count("source_buffer_releases", released)
        if released:
            print(f"[BlenderLiveLink] Source image buffers: released={released} "
                  f"scan={(scanned - started) * 1000:.2f}ms "
                  f"free={(time.perf_counter() - cleanup_start) * 1000:.2f}ms")


@diagnostics.Timed("material_export")
def export_material(material, link, obj=None):
    from . import material_bake
    with material_bake.ExportPolicy(getattr(link, "sync_mode", "full"), getattr(link, "uv_transforms_supported", False)), temporary_image_buffers():
        _export_material(material, link, obj)


def _PreviewImagePath(image, tile=None):
    """Prefer original files; extraction is reserved for images without a usable external source."""
    if image is None:
        return ""
    path = bpy.path.abspath(image.filepath, library=image.library) if image.filepath else ""
    if image.source == "TILED":
        from . import preview_udim
        numbers = tuple(value.number for value in image.tiles)
        if tile is None and numbers != (1001,):
            raise RuntimeError("Unsupported UDIM: multi-tile image requires a proven mesh/material alias")
        if (1001 if tile is None else tile) not in numbers:
            raise RuntimeError("Unsupported UDIM: requested tile is missing")
        return preview_udim.TilePath(image, 1001 if tile is None else tile)
    if path and os.path.isfile(path) and not image.packed_file:
        return path
    if image.packed_file or image.source == "GENERATED":
        return _image_path(image)
    return ""


def _PreviewBaseColorMultiplyRoughnessR(socket, roughness_socket, groups, uv_info):
    """Prove only diffuse Color * the same roughness image's raw Red, with independently proven slot UVs."""
    source = _shader_source(socket, groups, with_socket=True)
    if not source:
        return None
    node, context, _ = source
    if (node.type not in {"MIX", "MIX_RGB"} or node.mute or node.blend_type != "MULTIPLY"
            or getattr(node, "clamp_result", False) or getattr(node, "use_clamp", False)):
        return None
    if node.type == "MIX":
        if node.data_type != "RGBA" or getattr(node, "factor_mode", "UNIFORM") != "UNIFORM":
            return None
        factor, left, right = node.inputs[0], node.inputs[6], node.inputs[7]
    else:
        factor, left, right = node.inputs[:3]
    if _constant_input(factor, context) != 1.0:
        return None

    def image_route(value, current_groups):
        resolved = _shader_source(value, current_groups, with_socket=True)
        if not resolved:
            return None
        image_node, image_groups, output = resolved
        selected = None
        if image_node.type in {"SEPRGB", "SEPARATE_COLOR"}:
            if image_node.type == "SEPARATE_COLOR" and image_node.mode != "RGB":
                return None
            selected = {"R": 0, "Red": 0, "G": 1, "Green": 1, "B": 2, "Blue": 2}.get(output.name)
            resolved = _shader_source(image_node.inputs[0], image_groups, with_socket=True)
            if selected is None or not resolved:
                return None
            image_node, image_groups, output = resolved
            if output.name != "Color":
                return None
        elif output.name == "Alpha":
            selected = 3
        elif output.name != "Color":
            return None
        image = getattr(image_node, "image", None)
        if (image_node.type != "TEX_IMAGE" or image_node.mute or image is None or image.source not in {"FILE", "TILED"}
                or image.packed_file or not image.filepath or image_node.interpolation != "Linear"):
            return None
        metadata = ImageCoordinateMetadata(image_node, image_groups)
        if image.source == "TILED":
            metadata = dict(metadata, image_source="FILE", image_available=True)
        transform = ImageUvTransform(metadata, uv_info, runtime_supported=True)
        return (image, selected, transform) if transform is not None else None

    roughness = image_route(roughness_socket, groups)
    if roughness is None or roughness[0].colorspace_settings.name != "Non-Color":
        return None
    for color_socket, red_socket in ((left, right), (right, left)):
        color, red = image_route(color_socket, context), image_route(red_socket, context)
        if (color and red and color[1] is None and color[0].colorspace_settings.name == "sRGB" and red[1] == 0
                and red[0] == roughness[0] and red[2] == roughness[2]):
            return {"color_socket": color_socket, "groups": context, "roughness_image": roughness[0], "roughness_uv": roughness[2]}
    return None


def _PreviewTextureBinding(socket, prefix, groups, uv_info, link, approximations, normal=False):
    """Keep original pixels; publish proven UV/channel/factor operations for the existing runtime sampler."""
    from . import texture_processing
    image_nodes = []
    scalar = prefix in {"roughness", "metallic"}
    recipe = texture_processing.Plan(socket, uv_info, groups, scalar=scalar, runtime_supported=True) if not normal else None

    def record(event, target, context):
        if event == "VISITED_NODE" and target.is_linked and target.links[0].from_node.type == "TEX_IMAGE":
            image_nodes.append((target.links[0].from_node, context))

    source = _image_source(socket, normal_map=normal, groups=groups, approximations=approximations, recorder=record, uv_info=uv_info)
    if source is None and recipe is not None:
        source = recipe["image"], recipe["source_channel"]
    if source is None:
        return {prefix + "_path": ""}
    image, selected = source
    path = _PreviewImagePath(image, getattr(link, "preview_udim_tile", None))
    result = {prefix + "_path": path}
    if not path:
        return result
    transform = recipe["uv_transform"] if recipe is not None and recipe["image"] == image else None
    for image_node, context in reversed(image_nodes):
        if image_node.image != image:
            continue
        metadata = ImageCoordinateMetadata(image_node, context)
        if image.source == "TILED":
            # The existing preview contract selects one encoded tile. UV scale/offset remains valid on that tile;
            # this does not claim a full UDIM sampler or change which tile the preview exports.
            metadata = dict(metadata, image_source="FILE", image_available=True)
            approximations.add("preview: first UDIM tile only")
        transform = ImageUvTransform(metadata, uv_info, runtime_supported=True)
        break
    if transform is not None:
        if transform != (1.0, 1.0, 0.0, 0.0) and not getattr(link, "uv_transforms_supported", False):
            raise RuntimeError("Preview texture UV transforms require an updated Engine and Blender add-on.")
        sx, sy, ox, oy = transform
        result[prefix + "_uv_transform"] = [sx, sy, ox, 1.0 - sy - oy]
    if scalar and image.colorspace_settings.name != "Non-Color":
        approximations.add("preview: scalar color-managed image sampled as data; color conversion omitted")
    factor = [1.0] * (4 if prefix == "base_color" else 3) if prefix in {"base_color", "emission"} else 1.0
    selector = selected if selected is not None else 0
    if recipe is not None and recipe["image"] == image:
        # Multiplicative finite 2D expressions commute with linear-light filtering and need no PNG/pixel readback.
        # Nonzero bias/cross-channel color operations keep the explicitly reported preview approximation.
        scale, bias = recipe["scale"][:3], recipe["bias"][:3]
        if not any(bias) and (not scalar and recipe["source_channel"] is None or scalar and len(set(scale)) == 1):
            if scalar:
                selector = recipe["source_channel"] if recipe["source_channel"] is not None else 4
                factor = float(scale[0])
            else:
                factor = list(scale) + ([1.0] if prefix == "base_color" else [])
            diagnostics.Count("preview_runtime_affine_routes")
        elif recipe.get("processed"):
            approximations.add("preview: non-multiplicative affine expression omitted")
    if scalar:
        if selected is None and recipe is None and image.colorspace_settings.name == "Non-Color":
            selector = 4  # Blender's unseparated RGB-to-scalar conversion.
        if selector != 0 and not getattr(link, "scalar_channels_supported", False):
            raise RuntimeError("Scalar texture channels require an updated Engine and Blender add-on.")
        result[prefix + "_channel"] = selector
        diagnostics.Count("preview_scalar_channel_routes")
    if not normal:
        result[prefix] = factor
    return result


@diagnostics.Timed("preview_material_export")
def _ExportPreviewMaterial(material, link, obj):
    from . import material_bake, preview_emission
    value = {
        "material_guid": material_bake.material_guid(material, obj), "name": material.name_full,
        "base_color": list(material.diffuse_color), "roughness": float(material.roughness), "metallic": float(material.metallic),
        "emission": [0.0] * 3, "emission_strength": 0.0, "emission_texture_factor": True,
        "base_color_path": "", "normal_path": "", "emission_path": "", "roughness_path": "", "metallic_path": "",
        "alpha_blend": False, "alpha_test": False, "alpha_cutoff": 0.5, "double_sided": not material.use_backface_culling,
    }
    output = next((node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None) if material.use_nodes else None
    surface = output.inputs.get("Surface") if output else None
    active = _shader_source(surface)
    if (output and not surface.is_linked) or (active and active[0].type == "BSDF_TRANSPARENT"):
        value.update(base_color=[0.0] * 4, alpha_test=True)
        link.send_json(protocol.MATERIAL_UPSERT, value)
        return
    dust = preview_emission.Plan(material)
    if dust is not None:
        if not getattr(link, "preview_emission_supported", False):
            raise RuntimeError("Transparent emission preview requires an updated Engine and Blender add-on.")
        # Add(Emission, white Transparent) preserves the entire background. Its radiance is evaluated by the additive shader;
        # alpha is not an opacity approximation and a linked Strength must never fall back to its socket default.
        value.update(base_color=[0.0] * 4, alpha_blend=True, dust_recipe=dust)
        diagnostics.Count("preview_additive_emission_materials")
        link.send_json(protocol.MATERIAL_UPSERT, value)
        return
    source = _principled_source(surface)
    approximations = {"preview: shader layers, spatial mapping and unsupported channels are approximate"}
    if active and active[0].type == "ADD_SHADER":
        closures = [_shader_source(socket, active[1]) for socket in active[0].inputs]
        if {entry[0].type for entry in closures if entry} == {"EMISSION", "BSDF_TRANSPARENT"}:
            raise RuntimeError("Unsupported transparent emission expression; preview will not replace it with opaque default strength.")
    uv_info = getattr(link, "preview_udim_uv_info", None) or (material_bake.EvaluatedMeshInfo(obj) if obj is not None else None)
    if source:
        node, groups = source
        def get_value(name, default):
            socket = node.inputs.get(name)
            constant = _constant_input(socket, groups)
            return constant if constant is not None else getattr(socket, "default_value", default)
        def bind(socket, prefix, normal=False):
            value.update(_PreviewTextureBinding(socket, prefix, groups, uv_info, link, approximations, normal))
        is_emission = node.type == "EMISSION"
        value["base_color"] = list(get_value("Base Color", get_value("Color", material.diffuse_color)))
        value["roughness"] = float(get_value("Roughness", material.roughness))
        value["metallic"] = float(get_value("Metallic", material.metallic))
        value["emission"] = list((get_value("Color", (0.0, 0.0, 0.0, 1.0)) if is_emission else
                                  get_value("Emission Color", get_value("Emission", (0.0, 0.0, 0.0, 1.0)))))[:3]
        value["emission_strength"] = float(get_value("Strength", 1.0) if is_emission else get_value("Emission Strength", 0.0))
        if not is_emission:
            base_socket = node.inputs.get("Base Color", node.inputs.get("Color"))
            multiply = _PreviewBaseColorMultiplyRoughnessR(base_socket, node.inputs.get("Roughness"), groups, uv_info)
            if multiply:
                if not getattr(link, "base_color_multiply_roughness_r_supported", False):
                    raise RuntimeError("Base Color diffuse * roughness Red requires an updated Engine and Blender add-on.")
                value.update(_PreviewTextureBinding(multiply["color_socket"], "base_color", multiply["groups"], uv_info, link, approximations))
                value["base_color_multiply_roughness_r"] = True
            else:
                bind(base_socket, "base_color")
        bind(node.inputs.get("Normal"), "normal", True)
        bind(node.inputs.get("Color") if is_emission else node.inputs.get("Emission Color", node.inputs.get("Emission")), "emission")
        for channel in ("roughness", "metallic"):
            bind(node.inputs.get(channel.title()), channel)
        if value.get("base_color_multiply_roughness_r"):
            sx, sy, ox, oy = multiply["roughness_uv"]
            if (not value.get("base_color_path") or value.get("roughness_path") != _PreviewImagePath(multiply["roughness_image"])
                    or value.get("roughness_uv_transform") != [sx, sy, ox, 1.0 - sy - oy]):
                raise RuntimeError("Proven Base Color multiply lost its matching roughness source/UV binding.")
            diagnostics.Count("preview_base_color_multiply_roughness_r_routes")
        if is_emission:
            value["base_color"] = [0.0, 0.0, 0.0, 1.0]
        alpha = node.inputs.get("Alpha")
        opacity = _opacity_source(surface)
        alpha_groups, inverted = groups, False
        if opacity:
            alpha, alpha_groups, inverted = opacity
        constant = _constant_input(alpha, alpha_groups)
        if constant is not None:
            value["base_color"][3] = 1.0 - float(constant) if inverted else float(constant)
        elif alpha is not None and alpha.is_linked:
            # Only the existing base image alpha is usable without a new texture slot or full-image composition.
            alpha_source = _image_source(alpha, groups=alpha_groups)
            base_source = _image_source(node.inputs.get("Base Color"), groups=groups)
            if alpha_source and base_source and alpha_source[0] == base_source[0] and alpha_source[1] == 3 and not inverted:
                value["alpha_test"] = True
            else:
                approximations.add("independent alpha omitted; no base/alpha composition")
        value.update(transmission_parameters(surface))
    elif material.use_nodes:
        approximations.add("unsupported surface: material viewport constants")
    alpha_value = value["base_color"][3]
    value["alpha_blend"] = 0.0 < alpha_value < 1.0
    value["alpha_test"] |= alpha_value <= 0.0
    diagnostics.Unique("preview_material_ids", value["material_guid"])
    print(f"[BlenderLiveLink] Preview material: material={material.name_full!r}, details={', '.join(sorted(approximations))}")
    link.send_json(protocol.MATERIAL_UPSERT, value)


def _export_material(material, link, obj=None):
    if not material:
        return
    from . import material_bake
    if material_bake.IsPreview():
        _ExportPreviewMaterial(material, link, obj)
        return
    output = next((node for node in material.node_tree.nodes
                   if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None) if material.use_nodes else None
    if output and not output.inputs["Surface"].is_linked:
        # A volume-only helper must not acquire an opaque checker surface.
        link.send_json(protocol.MATERIAL_UPSERT, {
            "material_guid": material_bake.material_guid(material, obj), "name": material.name_full,
            "base_color": [0.0] * 4, "roughness": 0.5, "metallic": 0.0,
            "emission": [0.0] * 3, "emission_strength": 0.0,
            "base_color_path": "", "normal_path": "", "emission_path": "",
            "roughness_path": "", "metallic_path": "",
            "alpha_test": True, "alpha_blend": False, "double_sided": not material.use_backface_culling,
        })
        if output.inputs["Volume"].is_linked:
            print(f"[BlenderLiveLink] Volume not transferred: material={material.name_full!r}; surface stays invisible")
        return
    if obj is not None and material_bake.requires_bake_for_object(material, obj):
        material_bake.export(material, obj, link)
        return
    uv_info = material_bake.EvaluatedMeshInfo(obj) if obj is not None else None
    routes = PlanChannels(material, uv_info)
    if len(routes) == 5:
        value = {"material_guid": identity.get_guid(material), "name": material.name_full,
                 "alpha_test": False, "alpha_blend": False, "alpha_cutoff": 0.5, "double_sided": not material.use_backface_culling}
        for channel, route in routes.items():
            value.update(ExportChannelValues(channel, route))
        output = next(node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output)
        value.update(transmission_parameters(output.inputs["Surface"]))
        link.send_json(protocol.MATERIAL_UPSERT, value)
        diagnostics.Unique("direct_material_ids", identity.get_guid(material))
        return
    diagnostics.Unique("direct_material_ids", identity.get_guid(material))
    if not material.use_nodes:
        link.send_json(protocol.MATERIAL_UPSERT, {
            "material_guid": identity.get_guid(material), "name": material.name_full,
            "base_color": list(material.diffuse_color), "roughness": material.roughness,
            "metallic": material.metallic, "emission": [0.0] * 3, "emission_strength": 0.0,
            "base_color_path": "", "normal_path": "", "emission_path": "",
            "roughness_path": "", "metallic_path": "",
            "alpha_test": False, "alpha_blend": material.diffuse_color[3] < 1.0,
            "double_sided": not material.use_backface_culling,
        })
        return
    export_start = time.perf_counter()
    output = next((node for node in material.node_tree.nodes
                   if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    surface = output.inputs.get("Surface") if output else None
    active_shader = _shader_source(surface)
    if active_shader and active_shader[0].type == "BSDF_TRANSPARENT":
        # Invisible decal/helper planes must not become opaque fallback walls.
        link.send_json(protocol.MATERIAL_UPSERT, {
            "material_guid": identity.get_guid(material), "name": material.name_full,
            "base_color": [1.0, 1.0, 1.0, 0.0], "roughness": 0.5, "metallic": 0.0,
            "emission": [0.0, 0.0, 0.0], "emission_strength": 0.0,
            "base_color_path": "", "normal_path": "", "emission_path": "",
            "roughness_path": "", "metallic_path": "",
            "alpha_test": True, "alpha_cutoff": 0.5, "double_sided": False,
        })
        return
    source = _principled_source(surface)
    principled, groups = source if source else (None, ())
    if principled is None:
        principled = next((node for node in material.node_tree.nodes if node.type == "BSDF_PRINCIPLED"), None)
        if principled is not None:
            print(f"[BlenderLiveLink] Material approximation: material={material.name_full!r}, "
                  "details=active shader is not a direct Principled BSDF; using fallback")
    if not principled:
        print(f"[BlenderLiveLink] Unsupported surface shader: material={material.name_full!r}")
        return
    approximations = set()
    def get_value(key, default):
        socket = principled.inputs.get(key)
        constant = _constant_input(socket, groups)
        return constant if constant is not None else socket.default_value if socket else default
    is_emission = principled.type == "EMISSION"
    base = (0.0, 0.0, 0.0, 1.0) if is_emission else get_value("Base Color", get_value("Color", (0.8, 0.8, 0.8, 1.0)))
    emission = (get_value("Color", (0.0, 0.0, 0.0, 1.0)) if is_emission
                else get_value("Emission Color", get_value("Emission", (0.0, 0.0, 0.0, 1.0))))
    base_socket = principled.inputs.get("Base Color", principled.inputs.get("Color"))
    emission_socket = (principled.inputs.get("Color") if is_emission
                       else principled.inputs.get("Emission Color", principled.inputs.get("Emission")))
    value = {
        "material_guid": identity.get_guid(material),
        "name": material.name_full,
        "base_color": list(base),
        "roughness": float(get_value("Roughness", 0.5)),
        "metallic": float(get_value("Metallic", 1.0 if principled.type == "BSDF_GLOSSY" else 0.0)),
        "emission": list(emission[:3]),
        "emission_strength": float(get_value("Strength", 1.0) if is_emission else get_value("Emission Strength", 0.0)),
        "emission_texture_factor": True,
        "base_color_path": ("" if is_emission else
                            _linked_image(base_socket, approximations=approximations, groups=groups, uv_info=uv_info)),
        "normal_path": _linked_image(principled.inputs.get("Normal"), normal_map=True, approximations=approximations,
                                     groups=groups, uv_info=uv_info),
        "emission_path": _linked_image(emission_socket, approximations=approximations, groups=groups, uv_info=uv_info),
        "roughness_path": _export_scalar_texture(principled, material, "Roughness", approximations, groups, uv_info),
        "metallic_path": _export_scalar_texture(principled, material, "Metallic", approximations, groups, uv_info),
    }
    value.update(transmission_parameters(surface))
    for channel in ("roughness", "metallic"):
        if value[channel + "_path"]:
            value[channel] = 1.0
    if is_diffuse_only(surface):
        # Diffuse roughness describes Oren-Nayar scattering, not the engine's GGX reflection width.
        value.update(roughness=1.0, metallic=0.0, roughness_path="", metallic_path="")
    # A linked texture replaces the Blender socket default; Ailu multiplies its texture by this factor.
    if value["base_color_path"]:
        value["base_color"] = [1.0, 1.0, 1.0, 1.0]
    if value["emission_path"]:
        value["emission"] = [1.0] * 3
    alpha_socket = principled.inputs.get("Alpha")
    alpha_groups, invert_alpha = groups, False
    opacity = _opacity_source(surface)
    if opacity is not None:
        alpha_socket, alpha_groups, invert_alpha = opacity
    alpha_source = _image_source(alpha_socket, groups=alpha_groups, approximations=approximations, uv_info=uv_info)
    alpha_constant = _constant_input(alpha_socket, alpha_groups)
    alpha_value = float(alpha_constant if alpha_constant is not None
                        else alpha_socket.default_value) if alpha_socket else 1.0
    if invert_alpha:
        alpha_value = 1.0 - alpha_value
    if alpha_source is not None:
        base_source = _image_source(principled.inputs.get("Base Color"), groups=groups)
        value["base_color_path"] = _pack_base_alpha(material, base_source, alpha_source, base, invert_alpha)
        value["base_color"] = [1.0, 1.0, 1.0, 1.0]
    else:
        value["base_color"][3] = alpha_value
    value["alpha_blend"] = alpha_source is None and 0.0 < alpha_value < 1.0
    value["alpha_test"] = (alpha_source is not None or alpha_value < 1.0) and not value["alpha_blend"]
    if alpha_source is not None:
        image = alpha_source[0]
        pixels = np.empty(image.size[0] * image.size[1] * 4, dtype=np.float32)
        image.pixels.foreach_get(pixels)
        pixels = pixels.reshape(-1, 4)
        alpha = (pixels[:, alpha_source[1]] if alpha_source[1] is not None
                 else pixels[:, :3] @ np.array((0.2126, 0.7152, 0.0722)))
        value["alpha_blend"], value["alpha_test"] = material_bake.opacity_mode(
            material, 1.0 - alpha if invert_alpha else alpha)
    value["alpha_cutoff"] = float(np.clip(material.get("ailu_alpha_cutoff", 0.5), 0.0, 1.0))
    value["double_sided"] = not material.use_backface_culling
    if opacity is not None or (active_shader and active_shader[0].type in {"MIX_SHADER", "ADD_SHADER"}):
        approximations.add("shader layers: primary surface closure and alpha coverage; extra reflection lobes omitted")
    if approximations:
        print(f"[BlenderLiveLink] Material approximation: material={material.name_full!r}, "
              f"details={', '.join(sorted(approximations))}")
    for key in ("Base Color", "Roughness", "Metallic", "Normal"):
        socket = principled.inputs.get(key)
        source = _image_source(socket, normal_map=key == "Normal", groups=groups)
        if socket is not None and socket.is_linked and source is None:
            print(f"[BlenderLiveLink] Unsupported texture branch: material={material.name_full!r}, input={key!r}")
    link.send_json(protocol.MATERIAL_UPSERT, value)
    export_ms = (time.perf_counter() - export_start) * 1000.0
    if export_ms >= 50.0:
        texture_paths = sum(bool(value[key]) for key in (
            "base_color_path", "normal_path", "emission_path", "roughness_path", "metallic_path"
        ))
        print(
            f"[BlenderLiveLink] Slow material export: material={material.name_full!r} "
            f"texture_paths={texture_paths} export_ms={export_ms:.2f}"
        )


def send_object_materials(obj, link, sent_materials=None):
    from . import material_bake
    with material_bake.ExportPolicy(getattr(link, "sync_mode", "full"), getattr(link, "uv_transforms_supported", False)):
        _SendObjectMaterials(obj, link, sent_materials)


def _SendObjectMaterials(obj, link, sent_materials=None):
    from . import material_bake
    if sent_materials is None:
        sent_materials = set()
    if material_bake.IsPreview():
        from . import preview_udim
        preview_udim.SendObjectMaterials(obj, link, sent_materials)
        return
    with temporary_image_buffers():
        material_bake.prepare_object_materials(obj, sent_materials)
    for material in material_bake.EvaluatedMaterials(obj):
        if not material:
            continue
        diagnostics.Unique("source_materials", identity.get_guid(material))
        material_guid = material_bake.material_guid(material, obj)
        if material_guid in sent_materials:
            continue
        export_material(material, link, obj)
        sent_materials.add(material_guid)
