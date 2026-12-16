"""Restricted opportunity proofs and whole-object propagation; native Blender metadata only, no baking."""
from contextlib import ExitStack
import json
from pathlib import Path
import sys

import bpy

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools/Blender"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import import_analyzer_report as report
from ailu_live_link import analysis, material_bake as bake


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use an explicit F: task artifact directory")
    output.mkdir(parents=True, exist_ok=True)
    image = bpy.data.images.new("Opportunity source image", 2, 2)
    cases = []

    def Material(name):
        material = bpy.data.materials.new(name)
        material.use_nodes = True
        return material, material.node_tree.nodes.get("Principled BSDF")

    def Math(material, shader, name="Roughness"):
        math = material.node_tree.nodes.new("ShaderNodeMath")
        math.operation = "ADD"
        math.inputs[0].default_value, math.inputs[1].default_value = .2, .3
        material.node_tree.links.new(math.outputs[0], shader.inputs[name])
        return math

    def Image(material, shader, coordinates=False, mapping=False, different_mapping=False, from_instancer=False,
              projection="FLAT", extension="REPEAT"):
        texture = material.node_tree.nodes.new("ShaderNodeTexImage")
        texture.image, texture.projection, texture.extension = image, projection, extension
        material.node_tree.links.new(texture.outputs["Color"], shader.inputs["Base Color"])
        if coordinates:
            coordinate = material.node_tree.nodes.new("ShaderNodeTexCoord")
            coordinate.from_instancer = from_instancer
            source = coordinate.outputs["UV"]
            if mapping:
                transform = material.node_tree.nodes.new("ShaderNodeMapping")
                transform.vector_type = "POINT"
                if different_mapping:
                    transform.inputs["Scale"].default_value = (2, 1, 1)
                material.node_tree.links.new(source, transform.inputs["Vector"])
                source = transform.outputs["Vector"]
            material.node_tree.links.new(source, texture.inputs["Vector"])
        return texture

    def Scene(name, materials, expected, uv=True, different_uv=False, shared=False, expected_before=1):
        scene = bpy.data.scenes.new(name)
        scene.world = None
        mesh = bpy.data.meshes.new(name + " mesh")
        mesh.from_pydata([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [(0, 1, 2)])
        for material in materials:
            mesh.materials.append(material)
        if uv:
            first = mesh.uv_layers.new(name="UVMap")
            first.active_render = True
            if different_uv:
                second = mesh.uv_layers.new(name="DifferentUV")
                second.active_render = True
                mesh.uv_layers.active_index = 0
        obj = bpy.data.objects.new(name + " object", mesh)
        scene.collection.objects.link(obj)
        if shared:
            other = bpy.data.objects.new(name + " shared object", mesh)
            scene.collection.objects.link(other)
        cases.append({"name": name, "scene": scene, "expected": expected, "before": expected_before})
        return scene

    material, shader = Material("Single finite math")
    Math(material, shader)
    Scene("single_math", [material], {"CONSTANT_FOLDING": 1, "COMBINED_IDENTITY": 1})
    material, shader = Material("Independent math and UV")
    Math(material, shader)
    Image(material, shader, coordinates=True)
    # Matching explicit UV is now supported in production, so only the Math blocker remains.
    Scene("math_with_production_uv", [material], {"CONSTANT_FOLDING": 1, "EXPLICIT_UV": 0, "COMBINED_IDENTITY": 1})
    material, shader = Material("Independent math and literal Mix")
    Math(material, shader)
    texture = Image(material, shader)
    mix = material.node_tree.nodes.new("ShaderNodeMix")
    mix.data_type, mix.blend_type, mix.clamp_result = "RGBA", "MIX", False
    mix.inputs[0].default_value = 0
    material.node_tree.links.new(texture.outputs["Color"], mix.inputs[6])
    material.node_tree.links.new(mix.outputs[2], shader.inputs["Base Color"])
    Scene("two_independent_non_uv_blockers", [material], {"CONSTANT_FOLDING": 0, "IDENTITY_MIX": 0, "COMBINED_IDENTITY": 1})
    material, shader = Material("Explicit BAKE finite math")
    Math(material, shader)
    material["ailu_export_mode"] = "BAKE"
    Scene("explicit_bake", [material], {"CONSTANT_FOLDING": 0, "COMBINED_IDENTITY": 0})
    for explicit in (False, True):
        first, shader = Material("Atlas math " + str(explicit))
        Math(first, shader)
        if explicit:
            first["ailu_export_mode"] = "BAKE"
        dependent, shader = Material("Atlas dependent image " + str(explicit))
        Image(dependent, shader)
        Scene("atlas_propagation_" + str(explicit), [first, dependent],
              {"CONSTANT_FOLDING": 0 if explicit else 2, "COMBINED_IDENTITY": 0 if explicit else 2}, uv=False, expected_before=2)
    material, shader = Material("Shared math identity")
    Math(material, shader)
    Scene("shared_identity", [material], {"CONSTANT_FOLDING": 1, "COMBINED_IDENTITY": 1}, shared=True)
    for modern, clamped, blend in ((False, False, "MIX"), (True, False, "MIX"), (False, True, "MIX"),
                                    (True, True, "MIX"), (False, False, "MULTIPLY")):
        label = "mix_" + str((modern, clamped, blend))
        material, shader = Material(label)
        texture = Image(material, shader)
        mix = material.node_tree.nodes.new("ShaderNodeMix" if modern else "ShaderNodeMixRGB")
        mix.blend_type = blend
        if modern:
            mix.data_type = "RGBA"
            mix.clamp_result = clamped
        else:
            mix.use_clamp = clamped
        mix.inputs[0].default_value = 0
        material.node_tree.links.new(texture.outputs["Color"], mix.inputs[6 if modern else 1])
        material.node_tree.links.new(mix.outputs[2 if modern else 0], shader.inputs["Base Color"])
        removed = int(not clamped and blend == "MIX")
        Scene(label, [material], {"IDENTITY_MIX": removed, "COMBINED_IDENTITY": removed})
    for mismatch in (False, True):
        material, shader = Material("Explicit UV " + str(mismatch))
        Image(material, shader, coordinates=True)
        Scene("explicit_uv_" + str(mismatch), [material], {"EXPLICIT_UV": 0, "COMBINED_IDENTITY": 0},
              different_uv=mismatch, expected_before=1 if mismatch else 0)
    for grouped in (False, True):
        material, shader = Material("Resolved coordinate source " + str(grouped))
        texture = Image(material, shader)
        coordinate = material.node_tree.nodes.new("ShaderNodeUVMap" if grouped else "ShaderNodeTexCoord")
        if grouped:
            coordinate.uv_map = "UVMap"
        source = coordinate.outputs["UV"]
        if grouped:
            tree = bpy.data.node_groups.new("UV bridge", "ShaderNodeTree")
            tree.interface.new_socket(name="Vector", in_out="INPUT", socket_type="NodeSocketVector")
            tree.interface.new_socket(name="Vector", in_out="OUTPUT", socket_type="NodeSocketVector")
            group_in, group_out = tree.nodes.new("NodeGroupInput"), tree.nodes.new("NodeGroupOutput")
            tree.links.new(group_in.outputs[0], group_out.inputs[0])
            group = material.node_tree.nodes.new("ShaderNodeGroup")
            group.node_tree = tree
            material.node_tree.links.new(source, group.inputs[0])
            source = group.outputs[0]
        reroute = material.node_tree.nodes.new("NodeReroute")
        material.node_tree.links.new(source, reroute.inputs[0])
        material.node_tree.links.new(reroute.outputs[0], texture.inputs["Vector"])
        # Matching UV behind a reroute/group is part of the production recognition too.
        Scene("resolved_coordinate_" + str(grouped), [material], {"EXPLICIT_UV": 0, "COMBINED_IDENTITY": 0}, expected_before=0)
    for nonidentity, instancer in ((False, False), (True, False), (False, True)):
        material, shader = Material("Mapping " + str((nonidentity, instancer)))
        Image(material, shader, coordinates=True, mapping=True, different_mapping=nonidentity, from_instancer=instancer)
        # Valid unit Mapping has no remaining opportunity: production already takes the direct route.
        already_direct = not nonidentity and not instancer
        Scene("mapping_" + str((nonidentity, instancer)), [material], {"IDENTITY_MAPPING": 0, "COMBINED_IDENTITY": 0},
              expected_before=0 if already_direct else 1)
    for projection, extension, instancer in (("BOX", "REPEAT", False), ("FLAT", "CLIP", False), ("FLAT", "REPEAT", True)):
        material, shader = Material("Sampler " + str((projection, extension, instancer)))
        Image(material, shader, coordinates=True, projection=projection, extension=extension, from_instancer=instancer)
        Scene("sampler_" + str((projection, extension, instancer)), [material], {"EXPLICIT_UV": 0, "COMBINED_IDENTITY": 0})
    material, shader = Material("Unknown noise")
    noise = material.node_tree.nodes.new("ShaderNodeTexNoise")
    material.node_tree.links.new(noise.outputs["Fac"], shader.inputs["Roughness"])
    Scene("unknown_procedural", [material], {"CONSTANT_FOLDING": 0, "COMBINED_IDENTITY": 0})
    material, shader = Material("Linked finite math")
    Math(material, shader)
    library = output / "linked-opportunity-fixture.blend"
    bpy.data.libraries.write(str(library), {material})
    with bpy.data.libraries.load(str(library), link=True) as (available, selected):
        selected.materials = [material.name]
    Scene("linked_material", [selected.materials[0]], {"CONSTANT_FOLDING": 1, "COMBINED_IDENTITY": 1})
    checks, receipts = [], []

    def Check(name, condition):
        checks.append({"name": name, "passed": bool(condition)})
        if not condition:
            raise AssertionError(name)

    def Routes(scene):
        graph = bpy.context.evaluated_depsgraph_get()
        with bake.ReadOnlyAnalysisSnapshot(graph, list(scene.objects)):
            return {obj.name_full: [{"name": material.name_full, "policy": bake.requires_bake(material),
                     "route": bake.requires_bake_for_object(material, obj),
                     "identity": bake.BakeIdentityValue(obj, lambda value: value.name_full)}
                     for material in bake.EvaluatedMaterials(obj) if material] for obj in scene.objects}

    original_scene = bpy.context.window.scene
    try:
        with ExitStack() as stack:
            report.Guards(stack)
            for case in cases:
                bpy.context.window.scene = case["scene"]
                bpy.context.view_layer.update()
                before = report.Fingerprint()
                routes = Routes(case["scene"])
                snapshot = analysis.BuildSnapshot(bpy.context)
                summary = snapshot["summary"]
                full = {value["code"]: value for value in summary["opportunities"] if value["mode"] == "full"}
                preview = {value["code"]: value for value in summary["opportunities"] if value["mode"] == "preview"}
                Check(case["name"] + ": actual identity denominator", summary["modes"]["full"]["unique_bake_identity_count"] == case["before"])
                for code, removed in case["expected"].items():
                    Check(case["name"] + ": " + code, full[code]["provable_removed_identity_count"] == removed)
                    Check(case["name"] + ": remaining " + code, full[code]["remaining_bake_count"] == case["before"] - removed)
                Check(case["name"] + ": candidate never claims proof", all(value["provable_removed_identity_count"] is None
                      for value in full.values() if value["classification"] == "candidate"))
                Check(case["name"] + ": Preview no native material identities", summary["modes"]["preview"]["unique_bake_identity_count"] == 0 and
                      all(value["provable_removed_identity_count"] in (None, 0) for value in preview.values()))
                Check(case["name"] + ": original route unchanged", routes == Routes(case["scene"]))
                Check(case["name"] + ": no source/cache/selection/datablock side effects", before == report.Fingerprint())
                receipts.append({"name": case["name"], "expected": case["expected"], "routes": routes,
                                 "summary": summary["modes"], "opportunities": summary["opportunities"]})
            # The explicit combination must be recomputed; individual scenarios overlap and cannot be added.
            single = next(value for value in receipts if value["name"] == "two_independent_non_uv_blockers")
            counts = {value["code"]: value["provable_removed_identity_count"] for value in single["opportunities"] if value["mode"] == "full"}
            Check("combined recognition is not the sum of independent removal counts", counts["COMBINED_IDENTITY"] == 1 and
                  counts["CONSTANT_FOLDING"] + counts["IDENTITY_MIX"] == 0)
            bake._sync_mode = "preview"
            scene = next(value["scene"] for value in cases if value["name"] == "single_math")
            bpy.context.window.scene = scene
            analysis.BuildSnapshot(bpy.context)
            Check("Analyze restores an existing Preview policy", bake.IsPreview() and all(not bake.requires_bake(material) for material in scene.objects[0].data.materials))
            bake._sync_mode = "full"
    finally:
        bpy.context.window.scene = original_scene
        bake._sync_mode = "full"
    result = {"status": "PASS", "evidence": "native read-only counterfactual fixture; no bake, image conversion, scene export or timing claim",
              "blender": bpy.app.version_string, "checks": checks, "cases": receipts}
    (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps({"status": "PASS", "cases": len(cases), "checks": len(checks)}))


if __name__ == "__main__":
    Main()
