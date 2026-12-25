"""Restricted single-image affine shader expressions. Planning never reads pixels or assigns identities."""
import hashlib
import math
import os
import struct
import uuid

import bpy
import numpy as np

kVersion = "texture_affine_rgba8_v1"
kMaxPixels = 16 * 1024 * 1024
kMaxDepth = 64
kLuma = (0.2126, 0.7152, 0.0722)


def _Number(value):
    return isinstance(value, (int, float)) and math.isfinite(value)


def _Literal(value):
    if _Number(value):
        return float(value)
    try:
        values = tuple(float(item) for item in value)
        return values if len(values) == 4 and all(math.isfinite(item) for item in values) else None
    except (TypeError, ValueError):
        return None


def _ImageSize(image, with_alpha=False):
    has_alpha = True
    if image.source == "GENERATED":
        if image.is_float:
            return None
        size = tuple(int(item) for item in image.size)
    elif image.source == "FILE":
        # FILE is_float/size can acquire a decoded buffer. Inspect a bounded encoded header instead.
        if image.packed_file:
            header = bytes(image.packed_file.data[:262144])
        else:
            path = bpy.path.abspath(image.filepath, library=image.library)
            if not path or "<" in path or ">" in path:
                return None
            with open(path, "rb") as stream:
                header = stream.read(262144)
        if header.startswith(b"\x89PNG\r\n\x1a\n") and len(header) >= 33 and header[12:16] == b"IHDR":
            if header[24] != 8 or header[25] not in (0, 2, 4, 6):
                return None
            size = struct.unpack_from(">II", header, 16)
            if header[25] in (0, 2):
                # RGB/gray PNG may still carry keyed transparency; tRNS must precede IDAT.
                offset, opaque = 8, False
                while offset + 8 <= len(header):
                    length = int.from_bytes(header[offset:offset + 4], "big")
                    kind = header[offset + 4:offset + 8]
                    if kind == b"tRNS":
                        break
                    if kind == b"IDAT":
                        opaque = True
                        break
                    offset += length + 12
                has_alpha = not opaque
        elif header.startswith(b"\xff\xd8"):
            offset, size = 2, None
            while offset + 4 <= len(header):
                if header[offset] != 255:
                    return None
                while offset < len(header) and header[offset] == 255:
                    offset += 1
                if offset >= len(header):
                    return None
                marker = header[offset]
                offset += 1
                if marker in (0xD8, 0xD9, 0xDA):
                    return None
                length = int.from_bytes(header[offset:offset + 2], "big")
                if length < 2 or offset + length > len(header):
                    return None
                if marker in (0xC0, 0xC1, 0xC2):
                    if length < 8 or header[offset + 2] != 8:
                        return None
                    height, width = struct.unpack_from(">HH", header, offset + 3)
                    size = width, height
                    has_alpha = False
                    break
                offset += length
            if size is None:
                return None
        else:
            return None
    else:
        return None
    width, height = size
    if not (0 < width <= 16384 and 0 < height <= 16384 and width * height <= kMaxPixels):
        return None
    return ((width, height), has_alpha) if with_alpha else (width, height)


def _Unit(recipe):
    scale, bias = recipe["scale"], recipe["bias"]
    if recipe["scalar"] and recipe["source_channel"] is None:
        coefficients = [weight * value for weight, value in zip(kLuma, scale)]
        offset = sum(weight * value for weight, value in zip(kLuma, bias))
        return offset + sum(min(0.0, value) for value in coefficients) >= 0.0 and offset + sum(max(0.0, value) for value in coefficients) <= 1.0
    return all(math.isfinite(s) and math.isfinite(b) and min(0.0, s) + b >= 0.0 and max(0.0, s) + b <= 1.0
               for s, b in zip(scale, bias))


def _Scalar(recipe):
    if recipe is None or not isinstance(recipe, dict):
        return None
    if recipe["scalar"]:
        return recipe
    result = dict(recipe, scalar=True)
    if recipe["source_channel"] is not None:
        scale = sum(weight * value for weight, value in zip(kLuma, recipe["scale"]))
        bias = sum(weight * value for weight, value in zip(kLuma, recipe["bias"]))
        result.update(scale=(scale, scale, scale, 0.0), bias=(bias, bias, bias, 1.0))
    return result


def _Color(recipe):
    if recipe is None or not isinstance(recipe, dict):
        return None
    if recipe["scalar"] and recipe["source_channel"] is None:
        # Broadcasting a luminance expression to RGB needs cross-channel coefficients; leave that wider case to bake.
        return None
    return dict(recipe, scalar=False)


def _Transform(recipe, scale, bias, scalar=None):
    result = dict(recipe, scale=tuple(a * b for a, b in zip(recipe["scale"], scale)),
                  bias=tuple(a * b + c for a, b, c in zip(recipe["bias"], scale, bias)), processed=True)
    if scalar is not None:
        result["scalar"] = scalar
    return result if _Unit(result) else None


def Plan(socket, uv_info, groups=(), scalar=False, runtime_supported=None):
    """Return image/channel + RGBA scale/bias, scalar and processed; None means the complete expression is unproven.

    source_channel=None uses independent source RGB (and source alpha for color). For scalar=True it denotes RGB luminance
    after the per-RGB affine expression. An integer selects one source channel and broadcasts it to output RGB. Scalar alpha is 1.
    """
    from . import material_sync as sync
    active, budget = set(), [0]

    def Read(value, context, depth=0):
        if value is None or depth > kMaxDepth or budget[0] >= 8192:
            return None
        if not value.is_linked:
            return _Literal(getattr(value, "default_value", None))
        if len(value.links) != 1:
            return None
        output = value.links[0].from_socket
        node = output.node
        key = output.as_pointer(), tuple(group.as_pointer() for group in context)
        if key in active or getattr(node, "mute", False):
            return None
        active.add(key)
        budget[0] += 1
        try:
            if node.type == "REROUTE":
                return Read(node.inputs[0], context, depth + 1)
            if node.type == "GROUP" and node.node_tree:
                if any(group.node_tree == node.node_tree for group in context):
                    return None
                outputs = [item for item in node.node_tree.nodes if item.type == "GROUP_OUTPUT" and item.is_active_output]
                target = next((item for item in outputs[0].inputs if item.identifier == output.identifier), None) if len(outputs) == 1 else None
                return Read(target, context + (node,), depth + 1)
            if node.type == "GROUP_INPUT":
                target = next((item for item in context[-1].inputs if item.identifier == output.identifier), None) if context else None
                return Read(target, context[:-1], depth + 1)
            if node.type in {"VALUE", "RGB"}:
                return _Literal(output.default_value)
            if node.type == "TEX_IMAGE":
                image = node.image
                if image is None or image.colorspace_settings.name not in {"sRGB", "Non-Color"} or image.alpha_mode not in {"STRAIGHT", "CHANNEL_PACKED"}:
                    return None
                transform = sync.ImageUvTransform(sync.ImageCoordinateMetadata(node, context), uv_info, runtime_supported=runtime_supported)
                if transform is None:
                    return None
                facts = _ImageSize(image, with_alpha=True)
                if facts is None or output.name not in {"Color", "Alpha"}:
                    return None
                size, has_alpha = facts
                alpha = output.name == "Alpha"
                # Color1 is premultiplied in Blender's straight-color alpha path when Alpha is unused.
                # Unknown RGBA opacity is not a per-channel affine map; keep it on the native bake path.
                if (not alpha and image.colorspace_settings.name == "sRGB" and image.alpha_mode == "STRAIGHT"
                        and (has_alpha or image.is_dirty)):
                    return None
                return {"schema": 1, "image": image, "source_channel": 3 if alpha else None,
                        "scale": (1.0, 1.0, 1.0, 0.0), "bias": (0.0, 0.0, 0.0, 1.0),
                        "scalar": alpha, "processed": False, "source_colorspace": image.colorspace_settings.name,
                        "source_alpha_mode": image.alpha_mode, "size": size, "uv_transform": transform}
            if node.type in {"SEPRGB", "SEPARATE_COLOR"}:
                if node.type == "SEPARATE_COLOR" and node.mode != "RGB":
                    return None
                channel = next((index for index, item in enumerate(node.outputs) if item == output), -1)
                source = _Color(Read(node.inputs[0], context, depth + 1))
                if source is None or channel not in (0, 1, 2):
                    return None
                scale, bias = source["scale"][channel], source["bias"][channel]
                selected = channel if source["source_channel"] is None else source["source_channel"]
                return dict(source, source_channel=selected, scale=(scale, scale, scale, 0.0), bias=(bias, bias, bias, 1.0), scalar=True)
            if node.type == "MATH":
                if node.operation not in {"MULTIPLY", "ADD", "SUBTRACT"} or node.use_clamp:
                    return None
                first, second = Read(node.inputs[0], context, depth + 1), Read(node.inputs[1], context, depth + 1)
                if isinstance(first, dict) and _Number(second):
                    source, constant, reverse = _Scalar(first), second, False
                elif _Number(first) and isinstance(second, dict):
                    source, constant, reverse = _Scalar(second), first, True
                else:
                    return None
                scale, bias = 1.0, 0.0
                if node.operation == "MULTIPLY":
                    scale = constant
                elif node.operation == "ADD":
                    bias = constant
                elif reverse:
                    scale, bias = -1.0, constant
                else:
                    bias = -constant
                return _Transform(source, (scale, scale, scale, 0.0), (bias, bias, bias, 1.0), scalar=True)
            if node.type in {"MIX_RGB", "MIX"}:
                if node.blend_type not in {"MIX", "MULTIPLY"} or getattr(node, "use_clamp", False) or getattr(node, "clamp_result", False):
                    return None
                if node.type == "MIX":
                    if node.data_type != "RGBA":
                        return None
                    find = lambda identifier: next((item for item in node.inputs if item.identifier == identifier), None)
                    factor_socket, first_socket, second_socket = find("Factor_Float"), find("A_Color"), find("B_Color")
                else:
                    if getattr(node, "use_alpha", False):
                        return None
                    factor_socket, first_socket, second_socket = node.inputs[:3]
                factor = Read(factor_socket, context, depth + 1)
                first, second = Read(first_socket, context, depth + 1), Read(second_socket, context, depth + 1)
                if not _Number(factor) or not 0.0 <= factor <= 1.0:
                    return None
                if isinstance(first, dict) and isinstance(second, tuple):
                    source, constant, reverse = _Color(first), second, False
                elif isinstance(first, tuple) and isinstance(second, dict):
                    source, constant, reverse = _Color(second), first, True
                else:
                    return None
                if source is None:
                    return None
                if node.blend_type == "MIX":
                    scale = [factor if reverse else 1.0 - factor] * 3
                    bias = [value * (1.0 - factor if reverse else factor) for value in constant[:3]]
                elif reverse:
                    scale = [factor * value for value in constant[:3]]
                    bias = [(1.0 - factor) * value for value in constant[:3]]
                else:
                    scale = [1.0 - factor + factor * value for value in constant[:3]]
                    bias = [0.0] * 3
                # Blender5 node_mix_blend/node_mix_mult preserve Color1 alpha, independently of the factor/Color2 alpha.
                return _Transform(source, tuple(scale) + (0.0 if reverse else 1.0,),
                                  tuple(bias) + (constant[3] if reverse else 0.0,), scalar=False)
            if node.type == "HUE_SAT":
                settings = [Read(node.inputs.get(name), context, depth + 1) for name in ("Hue", "Saturation", "Value", "Fac")]
                if settings[0] != 0.5 or settings[1] != 1.0 or settings[3] != 1.0 or not _Number(settings[2]) or not 0.0 <= settings[2] <= 1.0:
                    return None
                source = _Color(Read(node.inputs.get("Color"), context, depth + 1))
                if source is None:
                    return None
                # Blender5 hue_sat: fixed hue/saturation leave H/S unchanged; HSV Value scaling is homogeneous for nonnegative RGB.
                # Thus RGB'=Value*RGB and alpha'=alpha. Unit-domain bounds keep the HSV saturation clamp inactive.
                return _Transform(source, (settings[2], settings[2], settings[2], 1.0), (0.0,) * 4)
            if node.type == "INVERT":
                factor = Read(node.inputs.get("Fac"), context, depth + 1)
                source = _Color(Read(node.inputs.get("Color"), context, depth + 1))
                if source is None or not _Number(factor) or not 0.0 <= factor <= 1.0:
                    return None
                return _Transform(source, (1.0 - 2.0 * factor,) * 3 + (1.0,), (factor,) * 3 + (0.0,))
            return None
        finally:
            active.remove(key)

    try:
        result = Read(socket, tuple(groups))
        result = _Scalar(result) if scalar else _Color(result)
        return result if result is not None and _Unit(result) else None
    except (AttributeError, IndexError, KeyError, OSError, ReferenceError, RuntimeError, TypeError, ValueError, OverflowError):
        return None


def RecipeKey(recipe, color=False):
    """A process-local source+operation key; no material/entity identity or retained RNA enters the cache."""
    return (kVersion, recipe["image"].as_pointer(), recipe["source_channel"], tuple(recipe["scale"]), tuple(recipe["bias"]),
            bool(recipe["scalar"]), bool(color), recipe["source_colorspace"], tuple(recipe["size"]))


def Export(recipe, color=False):
    from . import diagnostics, material_bake, material_sync as sync
    if recipe.get("schema") != 1 or not _Unit(recipe):
        raise ValueError("Unproven affine texture recipe")
    image = recipe["image"]
    if (image.colorspace_settings.name != recipe["source_colorspace"] or image.alpha_mode != recipe["source_alpha_mode"]
            or _ImageSize(image) != tuple(recipe["size"])):
        raise ValueError("Image interpretation/shape changed after texture planning")
    if (color and not recipe["scalar"] and recipe["source_channel"] is None and recipe["scale"][:3] == (1.0,) * 3
            and recipe["bias"][:3] == (0.0,) * 3 and image.colorspace_settings.name == "sRGB" and image.source == "FILE"
            and not image.packed_file and not image.is_dirty and _ImageSize(image, with_alpha=True)[1] is False):
        return sync._image_path(image)
    width, height = recipe["size"]
    values = np.empty(width * height * 4, dtype=np.float32)
    image.pixels.foreach_get(values)
    if not np.isfinite(values).all() or values.min() < 0.0 or values.max() > 1.0:
        raise ValueError("Affine image processing requires finite unit-domain byte pixels")
    cache_key = RecipeKey(recipe, color)
    # Include the actual loaded buffer: a clean FILE's disk contents can change independently of Blender's buffer/reload state.
    input_proof = sync._PreparedImageInput((image,), (cache_key, hashlib.sha256(values.tobytes()).hexdigest()))
    hit = sync._PreparedImageHit(cache_key, input_proof)
    if hit:
        return hit
    pixels = values.reshape(height, width, 4)
    if image.colorspace_settings.name == "sRGB":
        rgb = pixels[:, :, :3]
        pixels[:, :, :3] = np.where(rgb <= 0.04045, rgb / 12.92, ((rgb + 0.055) / 1.055) ** 2.4)
    channel = recipe["source_channel"]
    if channel is not None:
        selected = pixels[:, :, channel].copy()
        pixels[:, :, :3] = selected[:, :, None]
        pixels[:, :, 3] = 1.0
    pixels *= np.asarray(recipe["scale"], dtype=np.float32)
    pixels += np.asarray(recipe["bias"], dtype=np.float32)
    if recipe["scalar"]:
        scalar_values = pixels[:, :, :3] @ np.asarray(kLuma, dtype=np.float32) if channel is None else pixels[:, :, 0].copy()
        pixels[:, :, :3] = scalar_values[:, :, None]
        pixels[:, :, 3] = 1.0
    name = "processed_" + hashlib.sha256(repr(cache_key).encode("utf-8")).hexdigest()[:24] + "_" + uuid.uuid4().hex
    # A cache miss always publishes a fresh owned path; never overwrite an output already referenced by queued packets.
    with diagnostics.Measure("texture_affine_process", image.name_full, pixels.nbytes):
        path = material_bake._save_pixels(name, pixels, color=bool(color))
    if material_bake._png_encoder:
        material_bake._png_encoder.WaitPaths({"processed_path": path})
    if not os.path.isfile(path):
        raise RuntimeError("Processed RGBA PNG publication failed")
    sync._RememberPreparedImage(cache_key, input_proof, path)
    return path
