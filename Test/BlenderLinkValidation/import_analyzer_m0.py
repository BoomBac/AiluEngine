"""Native metadata-only route parity; run in a disposable factory Blender process."""
from contextlib import ExitStack
import hashlib
import json
from pathlib import Path
import sys
from types import SimpleNamespace
from unittest import mock

import bpy

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools/Blender"))
from ailu_live_link import analysis, identity, material_bake as bake, material_sync as sync


# Frozen local pre-M0 decision. This is deliberately independent of the new recorder/control flow.
def Baseline(material):
    output = next((node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    if not output or not output.inputs["Surface"].is_linked:
        return True
    surface = output.inputs["Surface"]
    active = sync._shader_source(surface)
    if active and active[0].type == "BSDF_TRANSPARENT":
        return True
    source = sync._principled_source(surface)
    if not source:
        return False
    node, groups = source
    if active[0].type in {"MIX_SHADER", "ADD_SHADER"} and sync._opacity_source(surface) is None:
        return False
    approximations = set()
    for name in ("Base Color", "Color", "Roughness", "Metallic", "Emission Color", "Emission Strength", "Strength", "Alpha"):
        socket = node.inputs.get(name)
        linked = socket is not None and socket.is_linked
        constant = sync._constant_input(socket, groups)
        if name in {"Emission Strength", "Strength"} and linked and constant is None:
            return False
        if linked and constant is None and sync._image_source(socket, groups=groups, approximations=approximations) is None:
            return False
    normal = node.inputs.get("Normal")
    if normal and normal.is_linked and sync._image_source(normal, normal_map=True, groups=groups, approximations=approximations) is None:
        return False
    opacity = sync._opacity_source(surface)
    if opacity:
        socket, groups, _ = opacity
        if socket.is_linked and sync._constant_input(socket, groups) is None and sync._image_source(
                socket, groups=groups, approximations=approximations) is None:
            return False
    return not approximations


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Artifact path outside task root")
    output.mkdir(parents=True, exist_ok=True)
    cases = []
    image = bpy.data.images.new("Analyzer source", 2, 2)

    def Material(name, node_type=None, channel="Base Color"):
        mat = bpy.data.materials.new(name)
        mat.use_nodes = True
        shader = mat.node_tree.nodes.get("Principled BSDF")
        node = mat.node_tree.nodes.new(node_type) if node_type else None
        if node:
            if node.type == "TEX_IMAGE":
                node.image = image
            mat.node_tree.links.new(node.outputs[0], shader.inputs[channel])
        cases.append(mat)
        return mat, shader, node

    Material("constant")
    plain, _, _ = Material("no nodes")
    plain.use_nodes = False
    direct, _, _ = Material("image", "ShaderNodeTexImage")
    empty, shader, _ = Material("no surface")
    empty.node_tree.nodes.remove(shader)
    for label, kind in (("constant math", "ShaderNodeMath"), ("noise", "ShaderNodeTexNoise"),
                        ("ramp", "ShaderNodeValToRGB"), ("bump", "ShaderNodeBump")):
        Material(label, kind, "Normal" if label == "bump" else "Roughness")
    for mode in ("DIRECT", "BAKE"):
        mat, _, _ = Material("override " + mode, "ShaderNodeTexNoise")
        mat["ailu_export_mode"] = mode
    for mapping in (False, True):
        mat, shader, tex = Material("mapping " + str(mapping), "ShaderNodeTexImage")
        coords = mat.node_tree.nodes.new("ShaderNodeTexCoord")
        transform = mat.node_tree.nodes.new("ShaderNodeMapping")
        if mapping:
            transform.inputs["Scale"].default_value = (2, 3, 1)
        mat.node_tree.links.new(coords.outputs["UV"], transform.inputs["Vector"])
        mat.node_tree.links.new(transform.outputs[0], tex.inputs["Vector"])
    for kind in ("ShaderNodeGamma", "ShaderNodeHueSaturation", "ShaderNodeBrightContrast"):
        mat, shader, tex = Material(kind, "ShaderNodeTexImage")
        adjust = mat.node_tree.nodes.new(kind)
        mat.node_tree.links.new(tex.outputs["Color"], adjust.inputs["Color"])
        mat.node_tree.links.new(adjust.outputs[0], shader.inputs["Base Color"])
    for factor in (0.0, 1.0, .5):
        mat, shader, tex = Material("mix " + str(factor), "ShaderNodeTexImage")
        mix = mat.node_tree.nodes.new("ShaderNodeMixRGB")
        mix.inputs[0].default_value = factor
        mat.node_tree.links.new(tex.outputs["Color"], mix.inputs[1])
        mat.node_tree.links.new(tex.outputs["Color"], mix.inputs[2])
        mat.node_tree.links.new(mix.outputs[0], shader.inputs["Base Color"])
    for strength, space, uv in ((1, "TANGENT", ""), (.5, "TANGENT", ""), (1, "OBJECT", ""), (1, "TANGENT", "Other")):
        mat, shader, tex = Material("normal " + str((strength, space, uv)), "ShaderNodeTexImage", "Normal")
        normal = mat.node_tree.nodes.new("ShaderNodeNormalMap")
        normal.space, normal.uv_map = space, uv
        normal.inputs["Strength"].default_value = strength
        mat.node_tree.links.new(tex.outputs[0], normal.inputs["Color"])
        mat.node_tree.links.new(normal.outputs[0], shader.inputs["Normal"])
    mat, shader, tex = Material("nested group", "ShaderNodeTexImage")
    for level in range(2):
        tree = bpy.data.node_groups.new("group " + str(level), "ShaderNodeTree")
        tree.interface.new_socket(name="Color", in_out="INPUT", socket_type="NodeSocketColor")
        tree.interface.new_socket(name="Result", in_out="OUTPUT", socket_type="NodeSocketColor")
        group_in, group_out = tree.nodes.new("NodeGroupInput"), tree.nodes.new("NodeGroupOutput")
        tree.links.new(group_in.outputs[0], group_out.inputs[0])
        group = mat.node_tree.nodes.new("ShaderNodeGroup")
        group.node_tree = tree
        mat.node_tree.links.new(tex.outputs[0], group.inputs[0])
        tex = group
    mat.node_tree.links.new(tex.outputs[0], shader.inputs["Base Color"])
    mat, shader, _ = Material("group surface")
    tree = bpy.data.node_groups.new("surface group", "ShaderNodeTree")
    tree.interface.new_socket(name="Surface", in_out="OUTPUT", socket_type="NodeSocketShader")
    group_out, inner_shader = tree.nodes.new("NodeGroupOutput"), tree.nodes.new("ShaderNodeBsdfPrincipled")
    tree.links.new(inner_shader.outputs[0], group_out.inputs[0])
    group = mat.node_tree.nodes.new("ShaderNodeGroup")
    group.node_tree = tree
    mat.node_tree.links.new(group.outputs[0], mat.node_tree.nodes.get("Material Output").inputs["Surface"])
    for transparent in (False, True):
        mat, shader, _ = Material("layered " + str(transparent))
        mix = mat.node_tree.nodes.new("ShaderNodeMixShader")
        second = mat.node_tree.nodes.new("ShaderNodeBsdfTransparent" if transparent else "ShaderNodeBsdfDiffuse")
        mat.node_tree.links.new(shader.outputs[0], mix.inputs[1])
        mat.node_tree.links.new(second.outputs[0], mix.inputs[2])
        mat.node_tree.links.new(mix.outputs[0], mat.node_tree.nodes.get("Material Output").inputs["Surface"])
    mat, shader, _ = Material("dead noise")
    mat.node_tree.nodes.new("ShaderNodeTexNoise")
    mat, shader, tex = Material("linked emission strength", "ShaderNodeTexImage", "Emission Strength")
    mat, shader, tex = Material("missing image", "ShaderNodeTexImage")
    tex.image = None
    mat, shader, tex = Material("image times constant", "ShaderNodeTexImage")
    multiply = mat.node_tree.nodes.new("ShaderNodeMath")
    multiply.operation = "MULTIPLY"
    mat.node_tree.links.new(tex.outputs[0], multiply.inputs[0])
    mat.node_tree.links.new(multiply.outputs[0], shader.inputs["Roughness"])
    mat, shader, tex = Material("non flat", "ShaderNodeTexImage")
    tex.projection = "BOX"
    mat, shader, _ = Material("spatial dead node")
    coords = mat.node_tree.nodes.new("ShaderNodeTexCoord")
    vector_math = mat.node_tree.nodes.new("ShaderNodeVectorMath")
    mat.node_tree.links.new(coords.outputs["Object"], vector_math.inputs[0])
    mat, shader, _ = Material("volume only")
    mat.node_tree.nodes.remove(shader)
    volume = mat.node_tree.nodes.new("ShaderNodeVolumePrincipled")
    mat.node_tree.links.new(volume.outputs[0], mat.node_tree.nodes.get("Material Output").inputs["Volume"])
    mat, shader, _ = Material("unsupported closure")
    hair = mat.node_tree.nodes.new("ShaderNodeBsdfHairPrincipled")
    mat.node_tree.links.new(hair.outputs[0], mat.node_tree.nodes.get("Material Output").inputs["Surface"])
    no_nodes_bake, _, _ = Material("no nodes BAKE")
    no_nodes_bake.use_nodes = False
    no_nodes_bake["ailu_export_mode"] = "BAKE"
    no_surface_bake, shader, _ = Material("no surface BAKE")
    no_surface_bake.node_tree.nodes.remove(shader)
    no_surface_bake["ailu_export_mode"] = "BAKE"
    mat, shader, tex = Material("gamma missing image", "ShaderNodeTexImage")
    tex.image = None
    gamma = mat.node_tree.nodes.new("ShaderNodeGamma")
    mat.node_tree.links.new(tex.outputs[0], gamma.inputs["Color"])
    mat.node_tree.links.new(gamma.outputs[0], shader.inputs["Base Color"])
    mesh = bpy.data.meshes.new("slots")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [(0, 1, 2)])
    mesh.materials.append(direct)
    mesh.materials.append(cases[9])  # explicit BAKE
    obj = bpy.data.objects.new("atlas", mesh)
    bpy.context.scene.collection.objects.link(obj)
    shared = bpy.data.objects.new("shared", mesh)
    bpy.context.scene.collection.objects.link(shared)
    bpy.context.view_layer.update()

    def State():
        return {"data": {name: [(v.name_full, repr(dict(v.items()))) for v in getattr(bpy.data, name)]
                         for name in ("objects", "meshes", "materials", "images", "scenes", "node_groups")},
                "selected": [v.name for v in bpy.context.selected_objects], "mode": bpy.context.mode,
                "active": bpy.context.view_layer.objects.active.name if bpy.context.view_layer.objects.active else None,
                "graphs": {mat.name: [(node.name, [(socket.name, repr(getattr(socket, "default_value", None))) for socket in node.inputs],
                                       [(link.from_node.name, link.from_socket.name, link.to_socket.name) for socket in node.inputs
                                        for link in socket.links]) for node in mat.node_tree.nodes] for mat in cases if mat.use_nodes},
                "policy": bake._sync_mode, "payloads": repr(bake._payloads), "meshes": repr(bake._meshes)}

    def Block(*args, **kwargs):
        raise AssertionError("Analyzer attempted an export side effect")

    before = State()
    checks, records = [], []
    # A synthetic RNA-like cycle exercises the production visited guard; Blender refuses to create native cycles.
    cycle = SimpleNamespace(as_pointer=lambda: 123, is_linked=True)
    cycle_node = SimpleNamespace(type="REROUTE", inputs=[cycle])
    cycle.links = [SimpleNamespace(from_socket=SimpleNamespace(node=cycle_node))]
    events = []
    assert sync._image_source(cycle, recorder=lambda code, *unused: events.append(code)) is None
    assert events[-1] == "GRAPH_LIMIT_OR_CYCLE"
    with ExitStack() as stack:
        for module, name in ((identity, "get_guid"), (bake, "prepared_mesh"), (bake, "_export_materials"),
                             (bake, "_temporary_scene"), (sync, "_image_path"), (sync, "_pack_base_alpha"),
                             (sync, "_export_scalar_texture")):
            stack.enter_context(mock.patch.object(module, name, Block))
        with bake.ReadOnlyAnalysisSnapshot(bpy.context.evaluated_depsgraph_get(), [obj, shared]):
            for mat in cases:
                expected = Baseline(mat) if mat.use_nodes else True
                recorder = analysis.MaterialDiagnostic()
                actual = sync._can_export_direct_uncached(mat, recorder) if mat.use_nodes else True
                value = analysis.DiagnoseMaterial(mat)
                assert actual == expected == value["direct_eligible"], mat.name
                assert value["policy_requires_bake"] == bake.requires_bake(mat), mat.name
                assert value["route"] == ("bake" if bake.requires_bake(mat) and value["surface_eligibility"] != "invisible_helper" else "direct"), mat.name
                assert not value["route"] == "bake" or value["first_failure"], mat.name
                if value["override"]:
                    assert value["first_failure"] == (value["override"] if value["route"] == "bake" else None)
                    assert all(reason["role"] != "decisive" for channel in value["channels"] for reason in channel["reasons"])
                if mat.name == "dead noise":
                    assert value["first_failure"] is None
                if mat.name == "gamma missing image":
                    assert value["first_failure"]["code"] == "IMAGE_SOURCE_NOT_FOUND"
                    assert value["first_failure"]["decision_stage"] == "image_resolution"
                checks.append(mat.name)
                records.append({"name": mat.name, **value})
            ids = lambda value: value.name_full
            for target in (obj, shared):
                detail = analysis.DiagnoseObject(direct, target, ids)
                assert detail["route"] == "bake" and detail["reasons"][0]["code"] == "FORCED_ATLAS_BY_OTHER_MATERIAL"
            assert bake.BakeIdentityValue(obj, ids) == bake.BakeIdentityValue(shared, ids)
            shared.scale.x = 2
            bpy.context.view_layer.update()
            assert bake.BakeIdentityValue(obj, ids) != bake.BakeIdentityValue(shared, ids)
            shared.scale.x = 1
            bpy.context.view_layer.update()
            modifier = shared.modifiers.new("identity", "TRIANGULATE")
            assert bake.BakeIdentityKind(shared) == "MODIFIER_IDENTITY"
            shared.modifiers.remove(modifier)
            # Conservative all-node spatial identity is intentionally broader than active-channel routing.
            mesh.materials.append(next(value for value in cases if value.name == "spatial dead node"))
            bake._session_evaluated_info.clear()
            assert bake.BakeIdentityKind(obj) == "SPATIAL_IDENTITY"
            mesh.materials.pop(index=2)
            # No-UV promotion without explicit BAKE, then a source UV suppresses that promotion.
            mesh.materials[1] = next(value for value in cases if value.name == "noise")
            bpy.context.view_layer.update()
            bake._session_evaluated_info.clear()
            bake._session_material_analysis.clear()
            bake._session_object_analysis.clear()
            detail = analysis.DiagnoseObject(direct, obj, ids)
            assert detail["reasons"][0]["code"] == "MISSING_SOURCE_UV"
            uv = mesh.uv_layers.new(name="UVMap")
            bpy.context.view_layer.update()
            bake._session_evaluated_info.clear()
            bake._session_object_analysis.clear()
            assert analysis.DiagnoseObject(direct, obj, ids)["route"] == "direct"
            mesh.uv_layers.remove(uv)
            mesh.materials[1] = cases[9]
        # The scope must restore an existing preview policy, without ExportPolicy/cache invalidation.
        bake._sync_mode = "preview"
        with bake.ReadOnlyAnalysisSnapshot(bpy.context.evaluated_depsgraph_get(), [obj]):
            assert not bake.IsPreview()
            assert analysis.DiagnoseMaterial(cases[9])["route"] == "bake"
        assert bake.IsPreview() and not bake.requires_bake(cases[9])
        bake._sync_mode = "full"
    assert before == State(), "Analysis changed source/custom props/selection/policy/cache or leaked temporary data"
    report = {"status": "PASS", "evidence_level": "native Blender metadata / read-only guards; no bake or GPU claim",
              "blender": bpy.app.version_string, "checks": checks, "materials": records,
              "source_hashes": {name: hashlib.sha256((ROOT / "Tools/Blender/ailu_live_link" / name).read_bytes()).hexdigest()
                                for name in ("analysis.py", "material_sync.py", "material_bake.py")}}
    (output / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print("Analyzer M0 PASS", len(checks))


if __name__ == "__main__":
    Main()
