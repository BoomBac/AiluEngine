"""Real Cycles fallback versus per-channel export; disposable factory scene only."""
import hashlib
import json
import os
from pathlib import Path
import sys
import traceback
from unittest import mock

import bpy
import numpy as np

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "Tools/Blender"))
from ailu_live_link import material_bake as bake, material_sync as sync, mesh_sync


def Run(output, result):
    if bpy.data.filepath:
        raise RuntimeError("Factory startup required")
    mesh_sync._session_temp_dir = str(output / "textures")
    Path(mesh_sync._session_temp_dir).mkdir()
    scene = bpy.context.scene
    material = bpy.data.materials.new("Mixed channel proof")
    material.use_nodes = True
    tree = material.node_tree
    shader = tree.nodes.get("Principled BSDF")
    noise = tree.nodes.new("ShaderNodeTexNoise")
    tree.links.new(noise.outputs["Color"], shader.inputs["Base Color"])
    images = []
    for name, pixels in (("normal", [.5, .5, 1., 1.] * 256), ("roughness", [.25, .25, .25, 1.] * 256)):
        image = bpy.data.images.new(name, 16, 16)
        image.colorspace_settings.name = "Non-Color"
        image.pixels[:] = pixels
        image.filepath_raw, image.file_format = str(output / (name + ".png")), "PNG"
        image.save()
        image.source = "FILE"
        images.append(image)
        texture = tree.nodes.new("ShaderNodeTexImage")
        texture.image = image
        if name == "normal":
            normal = tree.nodes.new("ShaderNodeNormalMap")
            tree.links.new(texture.outputs["Color"], normal.inputs["Color"])
            tree.links.new(normal.outputs["Normal"], shader.inputs["Normal"])
        else:
            separate = tree.nodes.new("ShaderNodeSeparateColor")
            separate.mode = "RGB"
            tree.links.new(texture.outputs["Color"], separate.inputs[0])
            tree.links.new(separate.outputs[0], shader.inputs["Roughness"])
    mesh = bpy.data.meshes.new("quad")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)], [], [(0, 1, 2, 3)])
    uv = mesh.uv_layers.new(name="UVMap")
    for value, coordinate in zip(uv.data, ((0, 0), (1, 0), (1, 1), (0, 1))):
        value.uv = coordinate
    uv.active_render = True
    mesh.materials.append(material)
    obj = bpy.data.objects.new("quad", mesh)
    scene.collection.objects.link(obj)
    material["ailu_bake_resolution"] = 32
    before = {str(Path(image.filepath_raw)): hashlib.sha256(Path(image.filepath_raw).read_bytes()).hexdigest() for image in images}

    def Check(name, value):
        result["checks"].append({"name": name, "passed": bool(value)})
        if not value:
            raise AssertionError(name)

    class Link:
        sync_mode = "full"

        def __init__(self):
            self.values = []

        def send_json(self, kind, value):
            self.values.append(value.copy())

    def Export(legacy):
        link = Link()
        bake.invalidate()
        manager = mock.patch.object(sync, "PlanChannels", return_value={}) if legacy else mock.patch.object(sync, "PlanChannels", wraps=sync.PlanChannels)
        with manager, mock.patch.object(bake.diagnostics, "Count", wraps=bake.diagnostics.Count) as counters:
            sync.export_material(material, link, obj)
            return link.values[-1], sum(call.args[0] == "bake_passes" for call in counters.call_args_list)

    baseline, before_passes = Export(True)
    candidate, after_passes = Export(False)
    result.update(before_passes=before_passes, after_passes=after_passes)
    Check("fallback_color_still_native", "@" in candidate["name"] and bool(candidate["base_color_path"]))
    Check("normal_reuses_source", candidate["normal_path"] == images[0].filepath_raw)
    Check("roughness_shared_source_resolution", bool(candidate["roughness_path"]))
    Check("fewer_cycles_passes", after_passes < before_passes)
    Check("normal_scalar_native_passes_removed", before_passes - after_passes >= 2)

    def Pixels(path):
        image = bpy.data.images.load(path, check_existing=False)
        try:
            image.colorspace_settings.name = "Non-Color"
            return np.asarray(image.pixels[:], dtype=np.float32), tuple(image.size)
        finally:
            bpy.data.images.remove(image)

    old, old_size = Pixels(baseline["base_color_path"])
    new, new_size = Pixels(candidate["base_color_path"])
    Check("native_color_size_unchanged", old_size == new_size)
    Check("native_color_pixels_unchanged", np.max(np.abs(old - new)) <= 1 / 255 + 1e-6)
    roughness, size = Pixels(candidate["roughness_path"])
    Check("roughness_keeps_16px_source", size == (16, 16))
    Check("roughness_pixels", np.max(np.abs(roughness.reshape(-1, 4)[:, :3] - .25)) <= 1 / 255 + 1e-6)
    Check("source_files_unchanged", all(hashlib.sha256(Path(path).read_bytes()).hexdigest() == digest for path, digest in before.items()))
    Check("no_generated_material_leaks", not any(value.name.startswith("AiluBake") for value in bpy.data.materials))
    result.update(before_passes=before_passes, after_passes=after_passes, baseline=baseline, candidate=candidate)
    shader.inputs["Alpha"].default_value = .5
    old_alpha, _ = Export(True)
    new_alpha, _ = Export(False)
    Check("partial_alpha_blend_classification_unchanged", old_alpha["alpha_blend"] == new_alpha["alpha_blend"])
    old_pixels, _ = Pixels(old_alpha["base_color_path"])
    new_pixels, _ = Pixels(new_alpha["base_color_path"])
    Check("partial_alpha_coverage_pixels_unchanged", np.max(np.abs(old_pixels - new_pixels)) <= 1 / 255 + 1e-6)
    Check("partial_alpha_still_routes_normal", new_alpha["normal_path"] == images[0].filepath_raw)
    shader.inputs["Alpha"].default_value = 1.
    rough_texture = next(node for node in tree.nodes if node.type == "TEX_IMAGE" and node.image == images[1])
    images[1].pixels[:] = [.2, .4, .8, 1.] * 256
    images[1].save()
    tree.links.new(rough_texture.outputs["Color"], shader.inputs["Roughness"])
    legacy_rgb, _ = Export(True)
    routed_rgb, _ = Export(False)
    Check("partial_RGB_scalar_preserves_legacy_red", abs(legacy_rgb["roughness"] - routed_rgb["roughness"]) <= 1 / 255 + 1e-6)
    if routed_rgb["roughness_path"]:
        old_rgb_pixels, old_rgb_size = Pixels(legacy_rgb["roughness_path"])
        new_rgb_pixels, new_rgb_size = Pixels(routed_rgb["roughness_path"])
        Check("partial_RGB_native_texture_unchanged", old_rgb_size == new_rgb_size and np.max(np.abs(old_rgb_pixels - new_rgb_pixels)) <= 1 / 255 + 1e-6)
        center = (new_rgb_size[1] // 2 * new_rgb_size[0] + new_rgb_size[0] // 2) * 4
        actual_red = new_rgb_pixels[center] * routed_rgb["roughness"]
    else:
        actual_red = routed_rgb["roughness"]
    Check("partial_RGB_scalar_is_not_luminance", abs(actual_red - .2) <= 1 / 255 + 1e-6)
    # A second slot changing the object's UV contract must suppress every source-UV route.
    atlas = bpy.data.materials.new("explicit atlas")
    atlas.use_nodes = True
    atlas["ailu_export_mode"] = "BAKE"
    mesh.materials.append(atlas)
    bake._ClearExportAnalysis()
    Check("other_slot_atlas_blocks_routes", sync.PlanChannels(material, bake.EvaluatedMeshInfo(obj)) == {})


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Task artifacts must be on F:")
    output.mkdir(parents=True, exist_ok=False)
    result = {"status": "FAIL", "checks": []}
    try:
        Run(output, result)
        result["status"] = "PASS"
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result))
    if result["status"] != "PASS":
        raise RuntimeError(result.get("error", "Channel routing failed"))


if __name__ == "__main__":
    Main()
