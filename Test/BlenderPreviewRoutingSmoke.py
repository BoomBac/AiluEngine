"""CPU-only bpy producer proof. Run background --threads 2 [source.blend] --python this.py -- <artifact-dir>.

No render, network, save_mainfile or bake. The optional original blend is hashed before/after. Fixture PNGs are
encoded with stdlib; during export all legacy image extraction/composition and affine image export are forbidden.
This suite proves producer metadata/packets, not Engine sampling or visual parity.
"""
import ast
from contextlib import ExitStack, redirect_stdout
import hashlib
import inspect
import io
import json
import os
from pathlib import Path
import socket
import struct
import subprocess
import sys
import traceback
from types import SimpleNamespace
from unittest import mock
import zlib

import bpy

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "Tools/Blender"))
from ailu_live_link import dirty_tracker, identity, material_bake, material_sync, preview_emission, protocol, texture_processing


class Recorder:
    sync_mode = "preview"
    scalar_channels_supported = True
    uv_transforms_supported = True
    preview_emission_supported = True

    def __init__(self):
        self.values = []

    def send_json(self, kind, value):
        if kind != protocol.MATERIAL_UPSERT:
            raise AssertionError("Unexpected packet kind")
        self.values.append(value)


def Hash(path):
    value = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            value.update(block)
    return value.hexdigest()


def WritePng(path):
    def Chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xffffffff)
    pixels = (b"\0" + bytes((31, 95, 191)) * 4) * 4
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + Chunk(b"IHDR", struct.pack(">2I5B", 4, 4, 8, 2, 0, 0, 0)) +
                     Chunk(b"IDAT", zlib.compress(pixels)) + Chunk(b"IEND", b""))


def Run(output, result):
    def Check(name, condition, actual=None):
        result["checks"].append({"name": name, "passed": bool(condition), "actual": actual})
        if not condition:
            raise AssertionError(name + ": " + repr(actual))

    def Export(material, obj=None, link=None):
        link = link or Recorder()
        material_sync.export_material(material, link, obj)
        Check("one material packet: " + material.name, len(link.values) == 1, len(link.values))
        return link.values[0]

    def Error(name, action, text):
        try:
            action()
        except RuntimeError as error:
            Check(name, text.lower() in str(error).lower(), str(error))
        else:
            Check(name, False, "no error")

    png = output / "fixture-arm-original.png"
    WritePng(png)
    material = bpy.data.materials.new("Preview ARM and brick UV fixture")
    material.use_nodes = True
    tree = material.node_tree
    shader = next(node for node in tree.nodes if node.type == "BSDF_PRINCIPLED")
    texture = tree.nodes.new("ShaderNodeTexImage")
    image = bpy.data.images.load(str(png), check_existing=False)
    image.colorspace_settings.name = "Non-Color"
    image.alpha_mode = "CHANNEL_PACKED"
    texture.image = image
    image.buffers_free()
    separate = tree.nodes.new("ShaderNodeSeparateColor")
    separate.mode = "RGB"
    tree.links.new(texture.outputs["Color"], separate.inputs[0])
    multiply = tree.nodes.new("ShaderNodeMath")
    multiply.operation = "MULTIPLY"
    multiply.inputs[1].default_value = .25
    tree.links.new(separate.outputs["Green"], multiply.inputs[0])
    tree.links.new(multiply.outputs[0], shader.inputs["Roughness"])
    tree.links.new(separate.outputs["Blue"], shader.inputs["Metallic"])
    tree.links.new(texture.outputs["Color"], shader.inputs["Base Color"])
    uv = tree.nodes.new("ShaderNodeTexCoord")
    mapping = tree.nodes.new("ShaderNodeMapping")
    mapping.vector_type = "POINT"
    mapping.inputs["Scale"].default_value = (2., 3., 1.)
    mapping.inputs["Location"].default_value = (.125, .25, 0.)
    tree.links.new(uv.outputs["UV"], mapping.inputs["Vector"])
    tree.links.new(mapping.outputs["Vector"], texture.inputs["Vector"])
    mesh = bpy.data.meshes.new("Preview fixture quad")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)], [], [(0, 1, 2, 3)])
    layer = mesh.uv_layers.new(name="UVMap")
    layer.active_render = True
    for corner, value in zip(layer.data, ((0, 0), (1, 0), (1, 1), (0, 1))):
        corner.uv = value
    mesh.materials.append(material)
    obj = bpy.data.objects.new("Preview fixture", mesh)
    bpy.context.scene.collection.objects.link(obj)
    bpy.context.view_layer.update()
    png_before = {str(path): Hash(path) for path in output.rglob("*.png")}
    image_count = len(bpy.data.images)

    # Static access guard complements the live buffer residency and forbidden materialization entry points below.
    for function in (material_sync._PreviewTextureBinding, material_sync._PreviewImagePath, texture_processing.Plan):
        parsed = ast.parse(inspect.getsource(inspect.unwrap(function)))
        Check("no pixels access in " + function.__name__, not any(isinstance(node, ast.Attribute) and node.attr == "pixels"
                                                                  for node in ast.walk(parsed)))
    with ExitStack() as stack:
        for module, name in ((material_sync, "_image_path"), (material_sync, "_export_scalar_texture"),
                             (material_sync, "_pack_base_alpha"), (texture_processing, "Export")):
            stack.enter_context(mock.patch.object(module, name, side_effect=AssertionError("Unexpected pixel/PNG materialization: " + name)))
        payload = Export(material, obj)
        Check("ARM same original path for G/B and color", all(Path(payload[key]) == png for key in
              ("base_color_path", "roughness_path", "metallic_path")), payload)
        Check("ARM G and B selectors", payload["roughness_channel"] == 1 and payload["metallic_channel"] == 2, payload)
        Check("ARM multiplicative factor", payload["roughness"] == .25 and payload["metallic"] == 1., payload)
        # Engine transport V=1-v: V' = sy*V + 1-sy-oy. Independent expected values.
        expected = [2., 3., .125, -2.25]
        Check("brick UV scale/offset with V flip", payload["base_color_uv_transform"] == expected, payload)
        Check("all slots retain same UV", payload["roughness_uv_transform"] == expected and payload["metallic_uv_transform"] == expected)
        old = Recorder()
        old.scalar_channels_supported = False
        Error("missing scalar feature rejected", lambda: Export(material, obj, old), "scalar texture channels")
        old = Recorder()
        old.uv_transforms_supported = False
        Error("missing UV feature rejected", lambda: Export(material, obj, old), "UV transforms")
        info = {"active_uv": "UVMap", "render_uv": "UVMap", "independent_atlas": False}
        with material_bake.ExportPolicy("full", False):
            Check("full old-peer default planning remains conservative", texture_processing.Plan(
                shader.inputs["Roughness"], info, scalar=True) is None)
        with material_bake.ExportPolicy("full", True):
            Check("full new-peer default planning still proves affine route", texture_processing.Plan(
                shader.inputs["Roughness"], info, scalar=True) is not None)
        with material_bake.ExportPolicy("preview", False):
            Error("direct Math+UV helper rejects old peer independently of FullSync", lambda: material_sync._PreviewTextureBinding(
                shader.inputs["Roughness"], "roughness", (), info, old, set()), "UV transforms")
        # No direct image/color binding may hide a missing scalar-path transform at material level either.
        tree.links.remove(shader.inputs["Base Color"].links[0])
        tree.links.remove(shader.inputs["Metallic"].links[0])
        Error("Math-only material rejects old UV peer", lambda: Export(material, obj, old), "UV transforms")
        tree.links.new(texture.outputs["Color"], shader.inputs["Base Color"])
        tree.links.new(separate.outputs["Blue"], shader.inputs["Metallic"])
        # sRGB selected channels cannot claim exactness when receiver data slots omit color management.
        image.colorspace_settings.name = "sRGB"
        message = io.StringIO()
        with redirect_stdout(message):
            Export(material, obj)
        Check("sRGB scalar approximation explicitly reported", "scalar color-managed image sampled as data" in message.getvalue())
        image.colorspace_settings.name = "Non-Color"
        Check("no fixture image buffer decoded during exports", not image.has_data)

        source_names = ("greenhouse_dust_particle", "shed_dust_particle")
        source_cases = []
        for name in source_names:
            source = bpy.data.materials.get(name)
            if source is None:
                continue
            recipe = preview_emission.Plan(source)
            Check("real source dust recipe: " + name, recipe is not None)
            Check("real source spatial control count: " + name, len(recipe["control_rows"]) == (2 if name == "shed_dust_particle" else 0))
            Check("linked strength is .05, not default14.8: " + name, abs(recipe["strength_scale"] - .05) < 1e-7)
            payload = Export(source)
            Check("real source dust packet matches recipe: " + name, payload.get("dust_recipe") == recipe)
            source_cases.append({"material": name, "recipe": recipe})
            old = Recorder()
            old.preview_emission_supported = False
            Error("missing emission feature rejected: " + name, lambda: Export(source, link=old), "transparent emission preview")
        if bpy.data.filepath:
            Check("both real source dusts tested", len(source_cases) == 2)
        result["source_dust"] = source_cases

        # Generic unsupported Add closure must raise instead of becoming default-strength opaque geometry.
        unsupported = bpy.data.materials.new("Unsupported additive expression fixture")
        unsupported.use_nodes = True
        nodes, links = unsupported.node_tree.nodes, unsupported.node_tree.links
        nodes.clear()
        output_node = nodes.new("ShaderNodeOutputMaterial")
        add = nodes.new("ShaderNodeAddShader")
        emission = nodes.new("ShaderNodeEmission")
        transparent = nodes.new("ShaderNodeBsdfTransparent")
        noise = nodes.new("ShaderNodeTexNoise")
        links.new(noise.outputs["Fac"], emission.inputs["Strength"])
        links.new(emission.outputs[0], add.inputs[0])
        links.new(transparent.outputs[0], add.inputs[1])
        links.new(add.outputs[0], output_node.inputs["Surface"])
        Check("unsupported Add helper rejects", preview_emission.Plan(unsupported) is None)
        Error("unsupported Add export explicitly rejected", lambda: Export(unsupported), "unsupported transparent emission")

        # Verify real bpy control-reference signature and depsgraph marking. No new global dependency registry.
        control = bpy.data.objects.new("Preview control fixture", None)
        bpy.context.scene.collection.objects.link(control)
        coordinates = nodes.new("ShaderNodeTexCoord")
        coordinates.object = control
        before = dirty_tracker._tree_signature(unsupported.node_tree, set())
        control.location.x += 1.
        bpy.context.view_layer.update()
        after = dirty_tracker._tree_signature(unsupported.node_tree, set())
        Check("control matrix changes polling signature", before != after)
        Check("control object dependency recognized", dirty_tracker._uses_data(unsupported, control))
        obj.data.materials.clear()
        obj.data.materials.append(unsupported)
        dirty_tracker._dirty.clear()
        update = SimpleNamespace(id=SimpleNamespace(original=control), is_updated_geometry=False,
                                 is_updated_transform=True, is_updated_shading=False)
        test_scene = bpy.data.scenes.new("Preview dependency fixture")
        test_scene.collection.objects.link(obj)
        test_scene.collection.objects.link(control)
        dirty_tracker._depsgraph_update(test_scene, SimpleNamespace(updates=[update]))
        entry = dirty_tracker._dirty.get(identity.get_guid(obj))
        Check("control depsgraph marks consumer material dirty", entry is not None and entry[3], entry)
        dirty_tracker._dirty.clear()
    png_after = {str(path): Hash(path) for path in output.rglob("*.png")}
    Check("no extra PNG or changed encoded source", png_before == png_after)
    Check("no extra image datablocks", len(bpy.data.images) == image_count)


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    output.mkdir(parents=True, exist_ok=True)
    source = Path(bpy.data.filepath) if bpy.data.filepath else None
    before = Hash(source) if source else None
    result = {"status": "FAIL", "level": "native-bpy producer metadata/packet only; no Engine, render or visual acceptance", "checks": [],
              "host": socket.gethostname(), "blender_version": bpy.app.version_string, "blender_sha256": Hash(bpy.app.binary_path),
              "source": str(source) if source else None, "source_sha256": before,
              "git_head": subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip(),
              "module_sha256": {str(path.relative_to(root)): Hash(path) for path in
                                (Path(material_sync.__file__), Path(dirty_tracker.__file__), Path(preview_emission.__file__),
                                 Path(texture_processing.__file__), Path(__file__))}}
    try:
        Run(output, result)
        result["status"] = "PASS"
    except Exception:
        result["error"] = traceback.format_exc()
        print(result["error"])
    finally:
        result["source_unchanged"] = not source or before == Hash(source)
        if not result["source_unchanged"]:
            result["status"] = "FAIL"
        (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print("PREVIEW_ROUTING_" + result["status"], len(result["checks"]))
    if result["status"] != "PASS":
        raise RuntimeError("See summary.json")


if __name__ == "__main__":
    Main()
