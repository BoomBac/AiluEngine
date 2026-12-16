"""Pure-Python parity/operation-count test of session analysis against the preserved pre-M1 source."""
import argparse
import importlib.util
import json
import os
from pathlib import Path
import sys
import types
from unittest import mock


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    sys.dont_write_bytecode = True
    root = Path(__file__).resolve().parents[2] / "Tools/Blender/ailu_live_link"
    package = types.ModuleType("ailu_live_link")
    package.__path__ = [str(root)]
    sys.modules["ailu_live_link"] = package
    bpy = types.ModuleType("bpy")
    bpy.context = types.SimpleNamespace(evaluated_depsgraph_get=lambda: object(), mode="OBJECT")
    bpy.data = types.SimpleNamespace(materials=[], objects=[], meshes=types.SimpleNamespace(remove=lambda value: None))
    bpy.path = types.SimpleNamespace(abspath=lambda value: value)
    sys.modules["bpy"] = bpy
    mesh_sync = types.ModuleType("ailu_live_link.mesh_sync")
    mesh_sync.IsMeshSource = lambda obj: obj.type == "MESH"
    mesh_sync._temp_dir = lambda: str(args.output)
    sys.modules[mesh_sync.__name__] = mesh_sync
    material_sync = types.ModuleType("ailu_live_link.material_sync")
    calls = {"direct": 0}
    def Direct(material, *unused):
        calls["direct"] += 1
        return material.direct
    material_sync._can_export_direct = Direct
    material_sync.ExportUvKey = lambda info: (info.get("active_uv", ""), info.get("render_uv", ""), bool(info.get("independent_atlas"))) if info else None
    material_sync.BeginExportAnalysis = material_sync.EndExportAnalysis = material_sync.ClearExportAnalysis = lambda: None
    sys.modules[material_sync.__name__] = material_sync

    next_pointer = 1
    class Id(dict):
        def __init__(self, name, **kwargs):
            nonlocal next_pointer
            super().__init__(**kwargs)
            self.name = self.name_full = name
            self.pointer = next_pointer
            next_pointer += 1
            self.original, self.library = self, None
            self.bl_rna = types.SimpleNamespace(identifier="Material")
        def __bool__(self):
            return True
        def as_pointer(self):
            return self.pointer

    def Tree(nodes):
        tree = Id("tree")
        tree.nodes = nodes
        return tree

    def Material(name, direct=True, mode="AUTO", spatial=False, nested=False):
        value = Id(name, ailu_live_link_guid=name + "-guid", ailu_export_mode=mode)
        value.use_nodes, value.direct = True, direct
        surface = types.SimpleNamespace(is_linked=True)
        output = types.SimpleNamespace(type="OUTPUT_MATERIAL", is_active_output=True, inputs={"Surface": surface})
        source = types.SimpleNamespace(type="NEW_GEOMETRY" if spatial else "TEX_IMAGE")
        inner = Tree([source])
        value.node_tree = Tree([output, types.SimpleNamespace(type="GROUP", node_tree=inner)] if nested else [output, source])
        return value

    class UvLayers(list):
        @property
        def active(self):
            return self[0] if self else None

    class Object(Id):
        def __init__(self, name, materials, uv=True, modifier=False, override=None):
            super().__init__(name, ailu_live_link_guid=name + "-guid")
            self.type, self.modifiers = "MESH", ["modifier"] if modifier else []
            self.data = Id(name + "Data", ailu_live_link_guid=name + "-mesh-guid")
            self.data.bl_rna.identifier = "Mesh"
            self.matrix_world = types.SimpleNamespace(to_scale=lambda: (1.0, 1.0, 1.0))
            self.mesh = types.SimpleNamespace(materials=materials, uv_layers=UvLayers([types.SimpleNamespace(name="UVMap", active_render=True)] if uv else []))
            self.material_slots = [types.SimpleNamespace(link="DATA", material=value) for value in materials]
            if override is not None:
                self.material_slots[0] = types.SimpleNamespace(link="OBJECT", material=override)
            self.conversions = self.releases = 0
        def evaluated_get(self, graph):
            return self
        def to_mesh(self, **kwargs):
            self.conversions += 1
            return self.mesh
        def to_mesh_clear(self):
            self.releases += 1

    direct, baked = Material("direct"), Material("baked", direct=False)
    explicit = Material("explicit", mode="BAKE")
    forced_direct = Material("forced-direct", direct=False, mode="DIRECT")
    spatial = Material("spatial", direct=False, spatial=True, nested=True)
    nested_uv = Material("nested-uv", direct=False, nested=True)
    linked = Material("linked", direct=False)
    linked.library = types.SimpleNamespace(filepath="X:/readonly/library.blend")
    bpy.data.materials = [direct, baked, explicit, forced_direct, spatial, nested_uv, linked]
    bpy.data.objects = [Object("shared", [direct, baked, direct, None]), Object("no-uv", [direct, baked], uv=False),
        Object("explicit-atlas", [direct, explicit]), Object("override", [baked, direct], override=forced_direct),
        Object("spatial", [spatial]), Object("modifier", [baked], modifier=True), Object("nested-uv", [nested_uv]), Object("linked", [linked])]

    def Load(name, path):
        spec = importlib.util.spec_from_file_location("ailu_live_link." + name, path)
        module = importlib.util.module_from_spec(spec)
        sys.modules[spec.name] = module
        spec.loader.exec_module(module)
        return module
    before = Load("material_bake_before", args.before)
    after = Load("material_bake_after", root / "material_bake.py")

    def Observe(module):
        calls["direct"] = 0
        for obj in bpy.data.objects:
            obj.conversions = obj.releases = 0
        result = []
        with mock.patch.dict(os.environ, {"AILU_BLENDER_BAKE_PNG_PROCESS": "0", "AILU_BLENDER_BAKE_REUSE_DEPSGRAPH": "0",
                                         "AILU_BLENDER_BAKE_REUSE_SCENE": "0", "AILU_BLENDER_BAKE_DEVICE": "CPU"}):
            with module.ExportSession():
                for _ in range(25):
                    rows = []
                    for obj in bpy.data.objects:
                        materials = module.EvaluatedMaterials(obj)
                        rows.append({"object": obj.name, "slots": [mat.name if mat else None for mat in materials],
                            "needs_bake": module.object_needs_bake(obj), "identity": module._bake_identity(obj),
                            "routes": [module.requires_bake_for_object(mat, obj) if mat else None for mat in materials],
                            "guids": [module.material_guid(mat, obj) if mat else "" for mat in materials]})
                    result.append(rows)
                # Collision repair after an initial lookup must invalidate object-specific GUID results.
                obj = bpy.data.objects[5]
                previous = obj["ailu_live_link_guid"]
                obj["ailu_live_link_guid"] = "repaired-object-guid"
                result.append({"repaired_identity": module._bake_identity(obj), "repaired_material_guid": module.material_guid(baked, obj)})
                obj["ailu_live_link_guid"] = previous
                # Re-evaluate graph/routing metadata after an explicit source invalidation in the same scope.
                old_direct = baked.direct
                baked.direct = True
                module.invalidate_material(baked, bpy.data.objects[0])
                result.append({"after_material_edit": module.requires_bake(baked), "after_object_edit": module.object_needs_bake(bpy.data.objects[0])})
                baked.direct = old_direct
                module.invalidate_material(baked, bpy.data.objects[0])
                transient0, transient1 = Material("transient0"), Material("transient1")
                transient1.pointer = transient0.pointer
                result.append({"temporary_pointer_reuse": [module.material_guid(value, bpy.data.objects[0])
                                                          for value in (transient0, transient1)]})
        assert not module._session_evaluated_info and module._session_active is False
        if hasattr(module, "_session_object_analysis"):
            assert not module._session_object_analysis and not module._session_material_analysis
            assert not module._session_source_objects and not module._session_source_materials
        conversions = sum(obj.conversions for obj in bpy.data.objects)
        assert conversions == sum(obj.releases for obj in bpy.data.objects), "Evaluated temporary mesh leaked"
        return {"values": result, "direct_analysis_calls": calls["direct"], "evaluated_conversions": conversions}

    baseline, candidate = Observe(before), Observe(after)
    assert baseline["values"] == candidate["values"], "Cached route/identity/slot semantics differ from pre-M1 source"
    assert candidate["direct_analysis_calls"] < baseline["direct_analysis_calls"], "No material traversal reduction"

    class MembershipOnly:
        def __contains__(self, value):
            return False
        def __iter__(self):
            raise AssertionError("Must not copy all historical sent_materials")
    obj = bpy.data.objects[0]
    old_slots = obj.mesh.materials
    obj.mesh.materials = [baked, baked, direct]
    scheduled = []
    with mock.patch.object(after, "_export_materials", side_effect=lambda materials, *unused: scheduled.append([mat.name for mat in materials])):
        after.prepare_object_materials(obj, MembershipOnly())
    obj.mesh.materials = old_slots
    assert scheduled == [["baked"]], scheduled
    try:
        with mock.patch.dict(os.environ, {"AILU_BLENDER_BAKE_PNG_PROCESS": "0", "AILU_BLENDER_BAKE_REUSE_DEPSGRAPH": "0"}):
            with after.ExportSession():
                after.requires_bake(baked)
                raise ValueError("injected body failure")
    except ValueError:
        pass
    assert after._session_active is False and not after._session_material_analysis and not after._session_object_analysis
    report = {"status": "PASS", "evidence": "pure Python source parity and operation counts; no native Blender/GPU claim",
              "before_source": str(args.before), "cases": ["shared/duplicate/null slots", "no UV", "explicit BAKE/DIRECT", "OBJECT override",
              "nested/spatial graphs", "modifier identity", "linked identity", "GUID repair", "invalidation", "temporary pointer reuse",
              "exception cleanup", "membership-only scheduling"],
              "direct_analysis_calls": {"before": baseline["direct_analysis_calls"], "after": candidate["direct_analysis_calls"]},
              "evaluated_conversions": {"before": baseline["evaluated_conversions"], "after": candidate["evaluated_conversions"]}}
    (args.output / "summary.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    Main()
