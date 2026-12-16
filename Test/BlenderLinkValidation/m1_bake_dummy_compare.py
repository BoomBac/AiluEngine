"""Native CPU A/A/B dummy-target parity, 12 slots with overlapping source UVs and cleanup injection.

blender --background --factory-startup --python-exit-code 1 --python <this-file> -- <F:/task/output>
Uses explicit 64/32px fixture sizes; never changes the production default resolution.
"""
import json
import hashlib
import os
from pathlib import Path
import sys
import uuid

import bpy
import numpy as np

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools/Blender"))
from ailu_live_link import diagnostics, identity, material_bake, mesh_sync


def Guid(label):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "ailu-m1-dummy-fixture:" + label))


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    output.mkdir(parents=True, exist_ok=True)
    generated = output / "generated"
    generated.mkdir(exist_ok=True)
    mesh_sync._session_temp_dir = str(generated)
    os.environ.update(AILU_BLENDER_BAKE_PNG_PROCESS="0", AILU_BLENDER_BAKE_DEVICE="CPU", AILU_BLENDER_DIAGNOSTICS="1",
                      AILU_BLENDER_DIAGNOSTICS_DIR=str(output / "diagnostics"))
    bpy.context.preferences.filepaths.temporary_directory = str(output)
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    scene, view_layer = bpy.context.scene, bpy.context.view_layer
    scene.world = None
    color = bpy.data.images.new("M1DummyColor", width=2, height=2, alpha=True)
    color.colorspace_settings.name = "Non-Color"
    color.pixels.foreach_set([0.2, 0.4, 0.6, 0.25, 0.7, 0.3, 0.5, 0.75] * 2)
    normal = bpy.data.images.new("M1DummyNormal", width=2, height=2, alpha=True)
    normal.colorspace_settings.name = "Non-Color"
    normal.pixels.foreach_set([0.5, 0.5, 1.0, 1.0] * 4)
    materials = []
    for index in range(10):
        material = bpy.data.materials.new("M1DummyMaterial" + str(index))
        material[identity.OBJECT_GUID_KEY] = Guid("material" + str(index))
        material["ailu_bake_resolution"] = 64
        material.use_nodes = True
        tree = material.node_tree
        shader = next(node for node in tree.nodes if node.type == "BSDF_PRINCIPLED")
        texture = tree.nodes.new("ShaderNodeTexImage")
        texture.image = color
        texture.interpolation = "Closest"
        hue = tree.nodes.new("ShaderNodeHueSaturation")
        hue.inputs["Value"].default_value = 0.25 + index * 0.05
        tree.links.new(texture.outputs["Color"], hue.inputs["Color"])
        tree.links.new(hue.outputs["Color"], shader.inputs["Base Color"])
        tree.links.new(texture.outputs["Color"], shader.inputs["Roughness"])
        tree.links.new(texture.outputs["Alpha"], shader.inputs["Alpha"])
        tree.links.new(texture.outputs["Color"], shader.inputs["Emission Color"])
        shader.inputs["Emission Strength"].default_value = 0.3
        normal_texture = tree.nodes.new("ShaderNodeTexImage")
        normal_texture.image = normal
        normal_map = tree.nodes.new("ShaderNodeNormalMap")
        tree.links.new(normal_texture.outputs["Color"], normal_map.inputs["Color"])
        tree.links.new(normal_map.outputs["Normal"], shader.inputs["Normal"])
        materials.append(material)
    vertices, faces = [], []
    for index in range(12):
        x, y = index % 4 * 2, index // 4 * 2
        base = len(vertices)
        vertices += [(x, y, 0), (x + 1, y, 0), (x + 1, y + 1, 0), (x, y + 1, 0)]
        faces.append(tuple(range(base, base + 4)))
    mesh = bpy.data.meshes.new("M1DummyMesh")
    mesh[identity.OBJECT_GUID_KEY] = Guid("mesh")
    mesh.from_pydata(vertices, [], faces)
    mesh.update()
    obj = bpy.data.objects.new("M1DummyObject", mesh)
    obj[identity.OBJECT_GUID_KEY] = Guid("object")
    scene.collection.objects.link(obj)
    uv = mesh.uv_layers.new(name="SourceUV")
    uv.active_render = True
    for polygon in mesh.polygons:
        polygon.material_index = polygon.index
        for loop, coordinate in zip(polygon.loop_indices, ((0, 0), (1, 0), (1, 1), (0, 1))):
            uv.data[loop].uv = coordinate
    for material in materials + [None, materials[0]]:
        mesh.materials.append(material)
    bpy.context.view_layer.objects.active = obj
    obj.select_set(True)
    bpy.context.view_layer.update()
    source_slots = [value.as_pointer() if value else None for value in mesh.materials]
    source_indices = [polygon.material_index for polygon in mesh.polygons]
    source_uv = np.asarray([tuple(loop.uv) for loop in uv.data])
    source_counts = lambda: tuple(len(collection) for collection in (bpy.data.objects, bpy.data.meshes, bpy.data.materials, bpy.data.images, bpy.data.scenes))
    baseline_counts = source_counts()

    class InjectedFailure(RuntimeError):
        pass

    class Proxy:
        def __init__(self, target, **overrides):
            self.target, self.overrides = target, overrides
        def __getattr__(self, name):
            return self.overrides[name] if name in self.overrides else getattr(self.target, name)

    def Run(label, shared, target_count, resolution, inject=False):
        material_bake.invalidate()
        trace, values, decoded = [], [], {}
        targets = materials[:target_count]
        target_guids = {material_bake.material_guid(material, obj) for material in targets}
        slot_guids = [material_bake.material_guid(material, obj) if material else "" for material in mesh.materials]
        original_bake = bpy.ops.object.bake
        original_bpy = material_bake.bpy
        class Recorder:
            def send_json(self, kind, value):
                values.append(dict(value))
        def BakeSpy(**kwargs):
            if inject and len(trace) == 2:
                raise InjectedFailure("injected after two native passes")
            active_mesh = bpy.context.object.data
            actual_indices = [polygon.material_index for polygon in active_mesh.polygons]
            assert actual_indices == source_indices, "Temporary polygon slot mapping changed"
            real, dummy, dimensions, spaces = {}, set(), set(), set()
            for guid, material in zip(slot_guids, active_mesh.materials):
                image = material.node_tree.nodes.active.image
                dimensions.add(tuple(image.size))
                spaces.add(image.colorspace_settings.name)
                assert image.is_float, "Dummy/real target must retain float RGBA storage"
                pointer = image.as_pointer()
                if guid in target_guids:
                    assert guid not in real or real[guid] == pointer, "Duplicate target slots stopped sharing their own target"
                    real[guid] = pointer
                else:
                    dummy.add(pointer)
            assert len(real) == target_count and len(set(real.values())) == target_count
            assert set(real.values()).isdisjoint(dummy), "Dummy aliases a real output target"
            non_target_slots = sum(guid not in target_guids for guid in slot_guids)
            assert len(dummy) == (1 if shared else non_target_slots), "Unexpected dummy allocation count"
            assert dimensions == {(resolution, resolution)}, "Dummy quality/resolution changed"
            trace.append({"pass": kwargs["type"], "real_targets": len(real), "dummy_targets": len(dummy),
                          "dimensions": list(dimensions.pop()), "colorspaces": sorted(spaces),
                          "target_pixels": len(real) * resolution * resolution,
                          "dummy_pixels": len(dummy) * resolution * resolution,
                          "estimated_float_image_bytes": (len(real) + len(dummy)) * resolution * resolution * 16})
            return original_bake(**kwargs)
        os.environ["AILU_BLENDER_BAKE_SHARED_DUMMY"] = "1" if shared else "0"
        caught = False
        try:
            # bpy.ops submodules are dynamic proxies; assigning bpy.ops.object.bake does not reliably intercept a later lookup.
            # Replace only this module's bpy view so real operators and all other add-on modules remain unchanged.
            material_bake.bpy = Proxy(original_bpy, ops=Proxy(original_bpy.ops, object=Proxy(original_bpy.ops.object, bake=BakeSpy)))
            with diagnostics.Export(Guid("session")):
                with material_bake.ExportSession():
                    material_bake._export_materials(targets, obj, Recorder(), resolution)
                    material_bake.FlushMaterials()
        except InjectedFailure:
            caught = True
        finally:
            material_bake.bpy = original_bpy
            material_bake.invalidate()
        assert caught == inject, "Failure injection did not run at the expected boundary"
        assert bpy.context.scene == scene and bpy.context.view_layer == view_layer and obj.data == mesh
        assert [value.as_pointer() if value else None for value in mesh.materials] == source_slots
        assert [polygon.material_index for polygon in mesh.polygons] == source_indices
        assert np.array_equal(np.asarray([tuple(loop.uv) for loop in uv.data]), source_uv)
        assert source_counts() == baseline_counts, "Source/datablock count leaked after cleanup"
        assert material_bake._session_active is False and not material_bake._session_evaluated_info
        metadata, image_hashes = [], {}
        for value in values:
            canonical = dict(value)
            for key, path in value.items():
                if not key.endswith("_path") or not path:
                    continue
                file = Path(path)
                image_key = value["material_guid"] + ":" + key
                image = bpy.data.images.load(str(file), check_existing=False)
                try:
                    image.colorspace_settings.name = "Non-Color"
                    pixels = np.empty(len(image.pixels), dtype=np.float32)
                    image.pixels.foreach_get(pixels)
                    decoded[image_key] = pixels
                    image_hashes[image_key] = hashlib.sha256(file.read_bytes()).hexdigest()
                finally:
                    bpy.data.images.remove(image)
                canonical[key] = "image:" + key
            metadata.append(canonical)
        assert source_counts() == baseline_counts
        report = {"label": label, "shared": shared, "target_count": target_count, "resolution": resolution,
                  "source_restored": True, "failure_injected": caught, "trace": trace, "metadata": metadata, "image_sha256": image_hashes}
        (output / (label + ".json")).write_text(json.dumps(report, indent=2), encoding="utf-8")
        return report, decoded

    summary = {"status": "incomplete", "evidence": "native CPU Bake target parity, not Engine/render acceptance", "cases": [],
               "limits": ["64/32px explicit fixture sizes; production default remains 2048.",
                          "Estimated float image bytes are allocation work, not measured process peak memory.",
                          "Pixel tolerance is original-strategy A/A maximum difference plus 2e-6; no unmeasured quantization allowance."]}
    try:
        for target_count, resolution in ((1, 64), (2, 64), (2, 32)):
            label = f"targets{target_count}_res{resolution}"
            control0, pixels0 = Run(label + "_old0", False, target_count, resolution)
            control1, pixels1 = Run(label + "_old1", False, target_count, resolution)
            candidate, pixels = Run(label + "_shared", True, target_count, resolution)
            assert control0["metadata"] == control1["metadata"] == candidate["metadata"], "Material values/routing/output channels changed"
            assert set(pixels0) == set(pixels1) == set(pixels), "Output texture set changed"
            assert len(control0["trace"]) == len(control1["trace"]) == len(candidate["trace"]) == 5, "Expected color/scalars/emission/normal/coverage"
            assertions = []
            for key in pixels:
                assert pixels0[key].shape == pixels1[key].shape == pixels[key].shape
                noise = float(np.max(np.abs(pixels0[key] - pixels1[key])))
                difference = float(np.max(np.abs(pixels0[key] - pixels[key])))
                tolerance = noise + 2e-6
                assertions.append({"image": key, "control_max_abs": noise, "candidate_max_abs": difference, "tolerance": tolerance,
                                   "byte_identical": control0["image_sha256"][key] == candidate["image_sha256"][key], "pass": difference <= tolerance})
                assert difference <= tolerance, assertions[-1]
            for before, after in zip(control0["trace"], candidate["trace"]):
                assert before["pass"] == after["pass"] and before["target_pixels"] == after["target_pixels"]
                assert before["colorspaces"] == after["colorspaces"] and after["dummy_targets"] < before["dummy_targets"]
            summary["cases"].append({"label": label, "status": "PASS", "assertions": assertions})
        Run("injected_shared_cleanup", True, 2, 64, inject=True)
        summary["cases"].append({"label": "injected_shared_cleanup", "status": "PASS"})
        summary["status"] = "PASS"
    except Exception as error:
        summary.update(status="FAIL", error=f"{type(error).__name__}: {error}")
        raise
    finally:
        (output / "summary.json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    print("M1_DUMMY_COMPARE", json.dumps(summary))


if __name__ == "__main__":
    Main()
