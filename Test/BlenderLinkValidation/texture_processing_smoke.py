"""Real Blender affine planning, RGBA PNG/cache proofs and a small independent Cycles EMIT comparison."""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import traceback
import zlib
from unittest import mock

import bpy
import numpy as np

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "Tools/Blender"))
from ailu_live_link import identity, material_bake as bake, material_sync as sync, mesh_sync, texture_processing as processing


def WritePng(path, rgba):
    height, width = rgba.shape[:2]
    def Chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)
    rows = b"".join(b"\0" + row.tobytes() for row in rgba)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + Chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6 if rgba.shape[2] == 4 else 2, 0, 0, 0))
                     + Chunk(b"IDAT", zlib.compress(rows, 0)) + Chunk(b"IEND", b""))


def Pixels(path):
    image = bpy.data.images.load(str(path), check_existing=False)
    try:
        image.colorspace_settings.name = "Non-Color"
        values = np.asarray(image.pixels[:], dtype=np.float32)
        return values.reshape(image.size[1], image.size[0], 4).copy()
    finally:
        bpy.data.images.remove(image)


def Run(output, report):
    if bpy.data.filepath:
        raise RuntimeError("Factory startup only; never operate on an opened user blend")
    mesh_sync._session_temp_dir = str(output / "textures")
    Path(mesh_sync._session_temp_dir).mkdir()
    sync.invalidate_image_cache()
    uv = {"active_uv": "UVMap", "render_uv": "UVMap", "independent_atlas": False}
    material = bpy.data.materials.new("Affine source fixture")
    material.use_nodes = True
    tree = material.node_tree
    shader = tree.nodes.get("Principled BSDF")
    image = bpy.data.images.new("Unit byte image", 8, 8, alpha=True, float_buffer=False)
    image.colorspace_settings.name = "Non-Color"
    image.alpha_mode = "STRAIGHT"
    values = np.empty((8, 8, 4), dtype=np.float32)
    values[:] = (0.2, 0.4, 0.8, 0.25)
    image.pixels.foreach_set(values.ravel())
    texture = tree.nodes.new("ShaderNodeTexImage")
    texture.image = image

    def Check(name, value):
        report["checks"].append({"name": name, "passed": bool(value)})
        if not value:
            raise AssertionError(name)

    def Route(socket, scalar=False):
        destination = shader.inputs["Roughness" if scalar else "Base Color"]
        for link in list(destination.links):
            tree.links.remove(link)
        tree.links.new(socket, destination)
        return processing.Plan(destination, uv, scalar=scalar)

    before = (dict(material.items()), dict(image.items()), len(bpy.data.images))
    with mock.patch.object(identity, "get_guid", side_effect=AssertionError("Plan assigned identity")), \
            mock.patch.object(sync, "_PreparedImageInput", side_effect=AssertionError("Plan read pixel proof")):
        direct = Route(texture.outputs["Color"])
    Check("pure_image_planned_without_GUID_or_proof", direct is not None and direct["processed"] is False)
    Check("plan_preserved_RNA_metadata", before == (dict(material.items()), dict(image.items()), len(bpy.data.images)))
    separate = tree.nodes.new("ShaderNodeSeparateColor")
    separate.mode = "RGB"
    tree.links.new(texture.outputs["Color"], separate.inputs[0])
    green = Route(separate.outputs[1], True)
    Check("separate_green_neutral_recipe", green is not None and green["source_channel"] == 1 and not green["processed"])
    alpha = Route(texture.outputs["Alpha"], True)
    Check("alpha_selected_without_RGB_decode", alpha is not None and alpha["source_channel"] == 3)
    alpha_path = processing.Export(alpha)
    Check("alpha_scalar_RGBA_pixels", np.max(np.abs(Pixels(alpha_path)[:, :, :3] - .25)) <= 1 / 255 + 1e-6)

    multiply = tree.nodes.new("ShaderNodeMath")
    multiply.operation = "MULTIPLY"
    multiply.inputs[1].default_value = .5
    tree.links.new(separate.outputs[1], multiply.inputs[0])
    scaled = Route(multiply.outputs[0], True)
    Check("scalar_multiply_recipe", scaled is not None and scaled["processed"] and scaled["source_channel"] == 1)
    first_path = processing.Export(scaled)
    Check("scalar_multiply_pixels", np.max(np.abs(Pixels(first_path)[:, :, :3] - .2)) <= 1 / 255 + 1e-6)
    header = Path(first_path).read_bytes()[:33]
    Check("output_RGBA8_not_R8", header[24] == 8 and header[25] == 6)
    Check("same_source_operation_reuses_output", processing.Export(scaled) == first_path)
    other = tree.nodes.new("ShaderNodeMath")
    other.operation = "MULTIPLY"
    other.inputs[1].default_value = .5
    tree.links.new(separate.outputs[1], other.inputs[0])
    Check("different_nodes_same_pixels_share_recipe", processing.RecipeKey(Route(other.outputs[0], True)) == processing.RecipeKey(scaled))
    old_hash = hashlib.sha256(Path(first_path).read_bytes()).hexdigest()
    values[:, :, 1] = .6
    image.pixels.foreach_set(values.ravel())
    changed_path = processing.Export(scaled)
    Check("dirty_source_reproof_misses_cache", changed_path != first_path)
    Check("old_published_path_not_overwritten", hashlib.sha256(Path(first_path).read_bytes()).hexdigest() == old_hash)
    Check("dirty_source_pixels_changed", np.max(np.abs(Pixels(changed_path)[:, :, :3] - .3)) <= 1 / 255 + 1e-6)
    corrupted = Path(changed_path).read_bytes() + b"external corruption"
    Path(changed_path).write_bytes(corrupted)
    replacement = processing.Export(scaled)
    Check("output_content_corruption_invalidates_cache", replacement != changed_path)
    Check("miss_does_not_overwrite_corrupted_published_path", Path(changed_path).read_bytes() == corrupted)

    subtract = tree.nodes.new("ShaderNodeMath")
    subtract.operation = "SUBTRACT"
    subtract.inputs[0].default_value = 1.0
    tree.links.new(separate.outputs[1], subtract.inputs[1])
    inverse = Route(subtract.outputs[0], True)
    Check("reverse_subtract_preserves_operand_order", inverse is not None and inverse["scale"][0] == -1 and inverse["bias"][0] == 1)
    Check("reverse_subtract_pixels", np.max(np.abs(Pixels(processing.Export(inverse))[:, :, :3] - .4)) <= 1 / 255 + 1e-6)
    multiply.inputs[1].default_value = 2.0
    Check("whole_unit_domain_overflow_rejected", Route(multiply.outputs[0], True) is None)
    multiply.operation = "DIVIDE"
    Check("unknown_operation_rejected", Route(multiply.outputs[0], True) is None)
    multiply.operation, multiply.use_clamp = "MULTIPLY", True
    Check("explicit_clamp_rejected", Route(multiply.outputs[0], True) is None)

    mix = tree.nodes.new("ShaderNodeMix")
    mix.data_type, mix.blend_type = "RGBA", "MULTIPLY"
    find = lambda identifier: next(item for item in mix.inputs if item.identifier == identifier)
    find("Factor_Float").default_value = .5
    find("B_Color").default_value = (.2, .4, .6, .1)
    tree.links.new(texture.outputs["Color"], find("A_Color"))
    mix_output = next(item for item in mix.outputs if item.identifier == "Result_Color")
    mixed = Route(mix_output)
    Check("RGBA_multiply_complete_factor_proof", mixed is not None and np.allclose(mixed["scale"], (.6, .7, .8, 0)))
    Check("NonColor_Color1_alpha_clear_preserved", np.max(np.abs(Pixels(processing.Export(mixed))[:, :, 3] - 1)) <= 1 / 255 + 1e-6)
    tree.links.new(texture.outputs["Color"], find("B_Color"))
    Check("second_image_branch_not_ignored", Route(mix_output) is None)
    for link in list(find("B_Color").links):
        tree.links.remove(link)
    tree.links.new(separate.outputs[1], find("Factor_Float"))
    Check("varying_factor_not_ignored", Route(mix_output) is None)

    texture.extension = "CLIP"
    Check("unsupported_extension_rejected", Route(texture.outputs["Color"]) is None)
    texture.extension, texture.interpolation = "REPEAT", "Closest"
    Check("unsupported_filter_rejected", Route(texture.outputs["Color"]) is None)
    texture.interpolation = "Linear"
    Check("independent_atlas_rejected", processing.Plan(shader.inputs["Base Color"], dict(uv, independent_atlas=True)) is None)
    Check("different_active_render_UV_rejected", processing.Plan(shader.inputs["Base Color"], dict(uv, render_uv="Other")) is None)
    coordinates = tree.nodes.new("ShaderNodeTexCoord")
    mapping = tree.nodes.new("ShaderNodeMapping")
    tree.links.new(coordinates.outputs["UV"], mapping.inputs["Vector"])
    tree.links.new(mapping.outputs["Vector"], texture.inputs["Vector"])
    Check("explicit_identity_mapping_accepted", Route(texture.outputs["Color"]) is not None)
    mapping.inputs["Scale"].default_value[0] = 2
    transformed = Route(texture.outputs["Color"])
    Check("nonidentity_mapping_is_runtime_metadata", transformed is not None and transformed["uv_transform"] == (2., 1., 0., 0.))
    Check("UV_does_not_duplicate_processed_pixels", processing.RecipeKey(transformed) == processing.RecipeKey(direct))
    with bake.ExportPolicy("full", False):
        Check("old_peer_keeps_nonidentity_mapping_native", Route(texture.outputs["Color"]) is None)
    mapping.inputs["Scale"].default_value[0] = 1
    image.colorspace_settings.name = "Linear Rec.709"
    Check("unsupported_colorspace_rejected", Route(texture.outputs["Color"]) is None)
    image.colorspace_settings.name = "Non-Color"
    floating = bpy.data.images.new("Float source rejected", 8, 8, float_buffer=True)
    texture.image = floating
    Check("float_image_rejected", Route(texture.outputs["Color"]) is None)
    texture.image = image
    first = tree.nodes.new("ShaderNodeMath")
    second = tree.nodes.new("ShaderNodeMath")
    tree.links.new(first.outputs[0], second.inputs[0])
    tree.links.new(second.outputs[0], first.inputs[0])
    Check("cyclic_graph_rejected", Route(first.outputs[0], True) is None)
    tree.nodes.remove(first)
    tree.nodes.remove(second)

    # Independent native shader evaluation: byte sRGB -> image Color -> constrained Hue/Value -> emission.
    source_path = output / "srgb_source.png"
    raw = np.empty((8, 8, 4), dtype=np.uint8)
    raw[:, :, 0] = np.arange(8, dtype=np.uint8)[None, :] * 25 + 32
    raw[:, :, 1] = np.arange(8, dtype=np.uint8)[:, None] * 20 + 48
    raw[:, :, 2], raw[:, :, 3] = 180, 255
    WritePng(source_path, raw[:, :, :3])
    file_image = bpy.data.images.load(str(source_path), check_existing=False)
    file_image.colorspace_settings.name = "sRGB"
    texture.image = file_image
    loaded = np.asarray(file_image.pixels[:], dtype=np.float32).reshape(8, 8, 4)
    Check("byte_bpy_pixels_are_encoded_samples", np.max(np.abs(loaded - raw[::-1].astype(np.float32) / 255)) <= 1e-6)
    dirty = loaded.copy()
    dirty[:, :, 3] = .5
    file_image.pixels.foreach_set(dirty.ravel())
    Check("dirty_RGB_file_alpha_cannot_use_header_proof", Route(texture.outputs["Color"]) is None)
    file_image.reload()
    hue = tree.nodes.new("ShaderNodeHueSaturation")
    hue.inputs["Hue"].default_value, hue.inputs["Saturation"].default_value = .5, 1
    hue.inputs["Value"].default_value, hue.inputs["Fac"].default_value = .5, 1
    tree.links.new(texture.outputs["Color"], hue.inputs["Color"])
    hue_recipe = Route(hue.outputs[0])
    Check("Hue_value_affine_recipe", hue_recipe is not None and hue_recipe["scale"] == (.5, .5, .5, 0))
    hue.inputs["Saturation"].default_value = .5
    Check("nonlinear_Hue_settings_rejected", Route(hue.outputs[0]) is None)
    hue.inputs["Saturation"].default_value = 1
    processed_path = processing.Export(hue_recipe, color=True)
    processed = Pixels(processed_path)[:, :, :3]
    decoded = np.where(processed <= .04045, processed / 12.92, ((processed + .055) / 1.055) ** 2.4)
    emission = tree.nodes.new("ShaderNodeEmission")
    tree.links.new(hue.outputs[0], emission.inputs["Color"])
    tree.links.new(emission.outputs[0], tree.nodes.get("Material Output").inputs["Surface"])
    mesh = bpy.data.meshes.new("Affine Cycles quad")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)], [], [(0, 1, 2, 3)])
    layer = mesh.uv_layers.new(name="UVMap")
    for item, coordinate in zip(layer.data, ((0, 0), (1, 0), (1, 1), (0, 1))):
        item.uv = coordinate
    layer.active_render = True
    mesh.materials.append(material)
    obj = bpy.data.objects.new("Affine native shader oracle", mesh)
    bpy.context.scene.collection.objects.link(obj)
    for item in bpy.context.selected_objects:
        item.select_set(False)
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    target = bpy.data.images.new("Affine independent linear oracle", 8, 8, alpha=True, float_buffer=True)
    target.colorspace_settings.name = "Non-Color"
    bake_node = tree.nodes.new("ShaderNodeTexImage")
    bake_node.image = target
    tree.nodes.active = bake_node
    scene = bpy.context.scene
    scene.render.engine, scene.cycles.device, scene.cycles.samples = "CYCLES", "CPU", 1
    scene.render.bake.margin = 0
    bpy.ops.object.bake(type="EMIT", use_clear=True, margin=0)
    reference = np.asarray(target.pixels[:], dtype=np.float32).reshape(8, 8, 4)[:, :, :3]
    difference = float(np.max(np.abs(decoded - reference)))
    Check("actual_Cycles_sRGB_HueValue_matches_RGBA8", difference <= .012)
    report["cycles_oracle"] = {"native_operator": "object.bake EMIT", "width": 8, "height": 8,
        "max_linear_rgb_error": difference, "tolerance": .012, "processed_path": processed_path,
        "scope": "Independent real Cycles image-node/HueValue evaluation; PNG quantization included, no Engine/visual claim."}
    scalar_node = tree.nodes.new("ShaderNodeMath")
    scalar_node.operation = "MULTIPLY"
    scalar_node.inputs[1].default_value = .5
    tree.links.new(texture.outputs["Color"], scalar_node.inputs[0])
    scalar_recipe = Route(scalar_node.outputs[0], True)
    scalar_path = processing.Export(scalar_recipe)
    scalar_pixels = Pixels(scalar_path)[:, :, :3]
    tree.links.new(scalar_node.outputs[0], emission.inputs["Color"])
    tree.nodes.active = bake_node
    bpy.ops.object.bake(type="EMIT", use_clear=True, margin=0)
    scalar_reference = np.asarray(target.pixels[:], dtype=np.float32).reshape(8, 8, 4)[:, :, :3]
    scalar_error = float(np.max(np.abs(scalar_pixels - scalar_reference)))
    Check("actual_Cycles_sRGB_to_scalar_affine", scalar_error <= .012)
    report["scalar_cycles_oracle"] = {"max_linear_error": scalar_error, "tolerance": .012, "processed_path": scalar_path}


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use the task-specific F: artifact root")
    output.mkdir(parents=True, exist_ok=False)
    report = {"status": "FAIL", "checks": [], "scope": __doc__, "blender": bpy.app.version_string}
    try:
        Run(output, report)
        report["status"] = "PASS"
    except Exception as error:
        report.update(error=str(error), traceback=traceback.format_exc())
    finally:
        report["source_sha256"] = {name: hashlib.sha256((root / "Tools/Blender/ailu_live_link" / name).read_bytes()).hexdigest()
                                   for name in ("texture_processing.py", "material_sync.py", "material_bake.py")}
        (output / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps({"status": report["status"], "checks": len(report["checks"]), "report": str(output / "summary.json")}))
    if report["status"] != "PASS":
        raise SystemExit(1)


if __name__ == "__main__":
    Main()
