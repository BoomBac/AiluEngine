"""Native Blender per-slot UV mapping/negotiation; author/source and Engine V-flipped domains are independent oracles."""
import json
from pathlib import Path
import sys
import traceback
from unittest import mock

import bpy
import numpy as np

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "Tools/Blender"))
from ailu_live_link import analysis, material_bake as bake, material_sync as sync, mesh_sync, texture_processing


def Run(output, result):
    if bpy.data.filepath:
        raise RuntimeError("Factory startup required")
    mesh_sync._session_temp_dir = str(output / "textures")
    Path(mesh_sync._session_temp_dir).mkdir()
    material = bpy.data.materials.new("Runtime UV Mapping")
    material.use_nodes = True
    tree = material.node_tree
    shader = tree.nodes.get("Principled BSDF")
    image = bpy.data.images.new("UV pattern", 8, 8)
    image.colorspace_settings.name = "Non-Color"
    values = np.ones((8, 8, 4), dtype=np.float32)
    values[:, :, 0] = np.arange(8)[None, :] / 8
    values[:, :, 1] = np.arange(8)[:, None] / 8
    values[:, :, 2] = .25
    image.pixels.foreach_set(values.ravel())
    image.filepath_raw, image.file_format = str(output / "pattern.png"), "PNG"
    image.save()
    image.source = "FILE"
    texture = tree.nodes.new("ShaderNodeTexImage")
    texture.image = image
    coordinate = tree.nodes.new("ShaderNodeTexCoord")
    mapping = tree.nodes.new("ShaderNodeMapping")
    tree.links.new(coordinate.outputs["UV"], mapping.inputs["Vector"])
    tree.links.new(mapping.outputs["Vector"], texture.inputs["Vector"])
    tree.links.new(texture.outputs["Color"], shader.inputs["Base Color"])
    mesh = bpy.data.meshes.new("UV quad")
    mesh.from_pydata([(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)], [], [(0, 1, 2, 3)])
    layer = mesh.uv_layers.new(name="UVMap")
    for item, uv in zip(layer.data, ((0, 0), (1, 0), (1, 1), (0, 1))):
        item.uv = uv
    layer.active_render = True
    mesh.materials.append(material)
    obj = bpy.data.objects.new("Runtime UV quad", mesh)
    bpy.context.scene.collection.objects.link(obj)

    def Check(name, passed):
        result["checks"].append({"name": name, "passed": bool(passed)})
        if not passed:
            raise AssertionError(name)

    class Link:
        sync_mode = "full"
        uv_transforms_supported = True

        def __init__(self):
            self.values = []

        def send_json(self, kind, value):
            self.values.append(value)

    target = bpy.data.images.new("UV independent Cycles oracle", 32, 32, alpha=True, float_buffer=True)
    target.colorspace_settings.name = "Non-Color"
    bake_node = tree.nodes.new("ShaderNodeTexImage")
    bake_node.image = target
    emission = tree.nodes.new("ShaderNodeEmission")
    tree.links.new(texture.outputs["Color"], emission.inputs["Color"])
    surface = tree.nodes.get("Material Output").inputs["Surface"]

    def NativeMapping(scale, offset):
        pixels = np.asarray(image.pixels[:], dtype=np.float32).reshape(8, 8, 4)[:, :, :3]
        for selected in bpy.context.selected_objects:
            selected.select_set(False)
        obj.select_set(True)
        bpy.context.view_layer.objects.active = obj
        tree.links.new(emission.outputs[0], surface)
        tree.nodes.active = bake_node
        scene = bpy.context.scene
        scene.render.engine, scene.cycles.device, scene.cycles.samples = "CYCLES", "CPU", 1
        try:
            bpy.ops.object.bake(type="EMIT", use_clear=True, margin=0)
            actual = np.asarray(target.pixels[:], dtype=np.float32).reshape(32, 32, 4)[:, :, :3]
        finally:
            tree.links.new(shader.outputs[0], surface)
        v, u = np.mgrid[:32, :32]
        x = ((u + .5) / 32 * scale[0] + offset[0]) * 8 - .5
        y = ((v + .5) / 32 * scale[1] + offset[1]) * 8 - .5
        ix, iy = np.floor(x).astype(int), np.floor(y).astype(int)
        fx, fy = (x - ix)[:, :, None], (y - iy)[:, :, None]
        expected = ((pixels[iy % 8, ix % 8] * (1 - fx) + pixels[iy % 8, (ix + 1) % 8] * fx) * (1 - fy)
                    + (pixels[(iy + 1) % 8, ix % 8] * (1 - fx) + pixels[(iy + 1) % 8, (ix + 1) % 8] * fx) * fy)
        error = float(np.max(np.abs(expected - actual)))
        result.setdefault("native_mapping_errors", []).append(error)
        Check("actual_Cycles_Mapping_vs_independent_repeat_bilinear", error <= .01)

    for kind, scale, offset in (("POINT", (2., 3., 1.), (.125, .25, 0.)),
                                 ("TEXTURE", (2., 4., 1.), (.5, .25, 0.)),
                                 ("VECTOR", (-2., .5, 1.), (0., 0., 0.)),
                                 ("POINT", (0., 0., 1.), (.25, .75, 0.)),
                                 ("POINT", (1e-9, 1e-9, 1.), (0., 0., 0.))):
        mapping.vector_type = kind
        mapping.inputs["Scale"].default_value = scale
        if kind != "VECTOR":
            mapping.inputs["Location"].default_value = offset
        bake._ClearExportAnalysis()
        info = bake.EvaluatedMeshInfo(obj)
        routes = sync.PlanChannels(material, info)
        Check(kind + repr(scale) + " all channels routed", len(routes) == 5)
        link = Link()
        with mock.patch.object(bake, "export", side_effect=AssertionError("UV mapping entered native bake")):
            sync.export_material(material, link, obj)
        transform = np.asarray(link.values[-1]["base_color_uv_transform"])
        actual_scale = np.asarray(mapping.inputs["Scale"].default_value[:2])
        source_offset = np.asarray(mapping.inputs["Location"].default_value[:2]) if kind != "VECTOR" else np.zeros(2)
        if kind == "TEXTURE":
            source_scale, source_offset = 1 / actual_scale, -source_offset / actual_scale
        else:
            source_scale = actual_scale
        for uv in ((.1, .2), (.9, .8), (-.25, 1.5)):
            # Independently compare source mapping -> V flip against flipped input -> serialized Engine transform.
            source = np.asarray(uv) * source_scale + source_offset
            expected = np.array([source[0], 1 - source[1]])
            engine = np.array([uv[0], 1 - uv[1]]) * transform[:2] + transform[2:]
            Check(kind + repr(scale) + repr(uv) + " conjugation", np.max(np.abs(expected - engine)) < 1e-7)
        NativeMapping(source_scale, source_offset)
        old = Link()
        old.uv_transforms_supported = False
        with bake.ExportPolicy("full", False):
            Check("old peer retains bake " + repr(scale), bake.requires_bake(material, obj))
    mapping.vector_type = "POINT"
    mapping.inputs["Scale"].default_value = (2., 3., 1.)
    mapping.inputs["Location"].default_value = (.125, .25, 0.)
    mapping.inputs["Rotation"].default_value = (0., 0., .5)
    bake._ClearExportAnalysis()
    Check("rotation retains native", bake.requires_bake(material, obj))
    mapping.inputs["Rotation"].default_value = (0., 0., 0.)
    # Source-space 2D pixels are shared across distinct runtime transforms.
    first = texture_processing.Plan(shader.inputs["Base Color"], bake.EvaluatedMeshInfo(obj))
    mapping.inputs["Scale"].default_value = (4., 5., 1.)
    second = texture_processing.Plan(shader.inputs["Base Color"], bake.EvaluatedMeshInfo(obj))
    Check("runtime_UV_not_in_pixel_recipe", texture_processing.RecipeKey(first) == texture_processing.RecipeKey(second))
    Check("runtime_UV_shares_actual_output", texture_processing.Export(first, color=True) == texture_processing.Export(second, color=True))
    before_flag, before_payloads = bake._uv_transform_supported, dict(bake._payloads)
    old_analysis = analysis.BuildSnapshot(bpy.context, uv_transforms=False)
    new_analysis = analysis.BuildSnapshot(bpy.context, uv_transforms=True)
    def MaterialRoute(snapshot):
        material_id = next(row["id"] for row in snapshot["materials"] if row["name"] == material.name_full)
        return next(row["full"]["route"] for row in snapshot["bindings"] if row["material_id"] == material_id)
    Check("analysis_old_peer_matches_native_route", MaterialRoute(old_analysis) == "bake")
    Check("analysis_new_peer_matches_direct_route", MaterialRoute(new_analysis) == "direct")
    Check("analysis_capability_and_payload_cache_restored", bake._uv_transform_supported == before_flag and dict(bake._payloads) == before_payloads)
    material["ailu_bake_resolution"] = 32
    # Save only this disposable fixture, never an original source scene.
    bpy.ops.wm.save_as_mainfile(filepath=str(output / "fixture.blend"))
    result["fixture"] = str(output / "fixture.blend")


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use F: task artifacts")
    output.mkdir(parents=True, exist_ok=False)
    result = {"status": "FAIL", "checks": []}
    try:
        Run(output, result)
        result["status"] = "PASS"
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps({"status": result["status"], "checks": len(result["checks"]), "error": result.get("error")}))
    if result["status"] != "PASS":
        raise SystemExit(1)


if __name__ == "__main__":
    Main()
