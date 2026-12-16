"""Native snapshot, reference, identity and bounded wire acceptance; no baking or Engine required."""
from contextlib import ExitStack
import json
from pathlib import Path
import sys
from unittest import mock

import bpy

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "Tools/Blender"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import import_analyzer_m0 as fixture
import import_analyzer_report as report
from ailu_live_link import analysis, identity, material_bake as bake


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    output.mkdir(parents=True, exist_ok=True)
    output_index = sys.argv.index("--") + 1
    previous_output = sys.argv[output_index]
    sys.argv[output_index] = str(output / "m0")
    try:
        fixture.Main()
    finally:
        sys.argv[output_index] = previous_output
    materials = list(bpy.data.materials)
    unused = bpy.data.materials.new("Analyzer unused material")
    # Every M0 graph is actually referenced, while unused datablocks stay outside the denominator.
    for index, material in enumerate(materials):
        mesh = bpy.data.meshes.new("Case mesh " + str(index))
        mesh.from_pydata([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [(0, 1, 2)])
        mesh.materials.append(material)
        obj = bpy.data.objects.new("Case object " + str(index), mesh)
        bpy.context.scene.collection.objects.link(obj)
    direct = bpy.data.materials["image"]
    shared_mesh = bpy.data.objects["atlas"].data
    shared_mesh.materials.append(None)
    override = bpy.data.objects.new("OBJECT override", shared_mesh)
    bpy.context.scene.collection.objects.link(override)
    override.material_slots[0].link = "OBJECT"
    override.material_slots[0].material = bpy.data.materials["override DIRECT"]
    collection = bpy.data.collections.new("External prototype collection")
    prototype = bpy.data.objects.new("External prototype", shared_mesh)
    collection.objects.link(prototype)
    empty_external_mesh = bpy.data.meshes.new("Empty external prototype mesh")
    empty_external_material = bpy.data.materials.new("Unexported empty prototype material")
    empty_external_mesh.materials.append(empty_external_material)
    empty_external = bpy.data.objects.new("Empty external prototype", empty_external_mesh)
    collection.objects.link(empty_external)
    for index in range(2):
        instancer = bpy.data.objects.new("Instancer " + str(index), None)
        instancer.instance_type, instancer.instance_collection = "COLLECTION", collection
        bpy.context.scene.collection.objects.link(instancer)
    library_path = output / "linked-fixture.blend"
    bpy.data.libraries.write(str(library_path), {direct})
    with bpy.data.libraries.load(str(library_path), link=True) as (available, selected):
        selected.materials = [direct.name]
    linked = selected.materials[0]
    linked_mesh = shared_mesh.copy()
    linked_mesh.materials.clear()
    linked_mesh.materials.append(linked)
    linked_obj = bpy.data.objects.new("Linked material object", linked_mesh)
    bpy.context.scene.collection.objects.link(linked_obj)
    # Exercise record paging with 257 real materials, without baking or expanding instances.
    many_mesh = shared_mesh.copy()
    many_mesh.materials.clear()
    for index in range(257):
        many_mesh.materials.append(bpy.data.materials.new("Page material " + str(index).zfill(3)))
    many = bpy.data.objects.new("257 slots", many_mesh)
    bpy.context.scene.collection.objects.link(many)
    # Native generated component fixture: Geometry Nodes emits an instance with a complex material.
    generated_mesh = bpy.data.meshes.new("Generated owner")
    generated = bpy.data.objects.new("Generated object", generated_mesh)
    bpy.context.scene.collection.objects.link(generated)
    tree = bpy.data.node_groups.new("Analyzer instances", "GeometryNodeTree")
    tree.interface.new_socket(name="Geometry", in_out="OUTPUT", socket_type="NodeSocketGeometry")
    cube, set_material = tree.nodes.new("GeometryNodeMeshCube"), tree.nodes.new("GeometryNodeSetMaterial")
    instance, group_output = tree.nodes.new("GeometryNodeGeometryToInstance"), tree.nodes.new("NodeGroupOutput")
    set_material.inputs["Material"].default_value = bpy.data.materials["noise"]
    tree.links.new(cube.outputs["Mesh"], set_material.inputs["Geometry"])
    tree.links.new(set_material.outputs["Geometry"], instance.inputs["Geometry"])
    tree.links.new(instance.outputs["Instances"], group_output.inputs["Geometry"])
    generated.modifiers.new("Instances", "NODES").node_group = tree
    bpy.context.view_layer.update()
    before = report.Fingerprint()
    with ExitStack() as stack:
        report.Guards(stack)
        snapshot, packets = report.Capture(bpy.context)
        repeated = analysis.BuildSnapshot(bpy.context)
        assert snapshot["summary"]["modes"] == repeated["summary"]["modes"]
        assert snapshot["materials"] == repeated["materials"]
        assert before == report.Fingerprint()
        # A failing metadata pass cannot leak the temporary route cache or publish a completed End.
        failed_packets = []

        class FailedLink:
            connected, connection_epoch = True, 1

            def send_json(self, kind, value):
                failed_packets.append({"type": kind, "value": value})

        with mock.patch.object(analysis, "BuildSnapshot", side_effect=ValueError("injected metadata failure")):
            try:
                analysis.Analyze(bpy.context, FailedLink(), "failure-probe")
                raise AssertionError("Expected injected metadata failure")
            except ValueError as error:
                assert str(error) == "injected metadata failure"
        assert failed_packets[0]["type"] == 41 and failed_packets[-1]["type"] == 43
        assert failed_packets[-1]["value"]["status"] == "failed"
        assert not any(value["type"] == 43 and value["value"]["status"] == "completed" for value in failed_packets)

        def FailCurrent():
            raise ConnectionError("injected disconnected owner")

        try:
            analysis.BuildSnapshot(bpy.context, FailCurrent)
            raise AssertionError("Expected injected owner failure")
        except ConnectionError:
            pass
        assert not bake._session_active and before == report.Fingerprint()
        # Bounds and failures must not publish completed End.
        with mock.patch.object(analysis, "kMaxRows", 2):
            try:
                report.Capture(bpy.context)
                raise AssertionError("Expected explicit oversized analysis failure")
            except ValueError as error:
                assert "analysis_too_large" in str(error)
    assert before == report.Fingerprint()
    positive_report = output / "report-success"
    positive_report.mkdir(parents=True, exist_ok=True)
    positive_receipt = report.ExportReport(positive_report)
    assert positive_receipt["status"] == "PASS" and positive_receipt["reports_valid"] is True
    negative_report = output / "report-failure"
    negative_report.mkdir(parents=True, exist_ok=True)
    stale_report = negative_report / "material_bake_analysis.json"
    stale_report.write_text('{"previous_success":true}', encoding="utf-8")
    (negative_report / "run.json").write_text('{"status":"PASS","reports_valid":true}', encoding="utf-8")
    with mock.patch.object(report, "Capture", side_effect=ValueError("injected report producer failure")):
        try:
            report.ExportReport(negative_report)
            raise AssertionError("Expected failed report export")
        except ValueError as error:
            assert str(error) == "injected report producer failure"
    failed_receipt = json.loads((negative_report / "run.json").read_text(encoding="utf-8"))
    assert failed_receipt["status"] == "FAIL" and failed_receipt["reports_valid"] is False
    assert json.loads((negative_report / "summary.json").read_text(encoding="utf-8"))["status"] == "FAIL"
    assert json.loads((negative_report / "restoration.json").read_text(encoding="utf-8"))["status"] == "PASS"
    assert json.loads(stale_report.read_text(encoding="utf-8"))["previous_success"] is True
    assert before == report.Fingerprint()
    modes = snapshot["summary"]["modes"]
    assert all(sum(value["route_counts"].values()) == value["source_material_count"] for value in modes.values())
    assert modes["full"]["reason_groups"]["potential_blockers"]
    assert modes["full"]["reason_groups"]["identity"]
    assert modes["preview"]["reason_groups"]["allowed_approximation"]
    assert any(value["modes"]["preview"]["reasons"] for value in snapshot["materials"])
    assert modes["full"]["source_material_count"] >= 257
    assert modes["full"]["unused_material_count"] >= 1
    assert modes["full"]["empty_slot_count"] >= 1 and modes["full"]["instance_count"] >= 2
    assert modes["preview"]["unique_bake_identity_count"] == modes["preview"]["bake_binding_count"] == 0
    assert any(value["source_kind"] == "generated_prototype" for value in snapshot["objects"])
    assert any(value["library"] for value in snapshot["materials"])
    assert not any(value["name"] == empty_external_material.name_full for value in snapshot["materials"]), \
        "Production skips material export for external prototypes without geometry"
    image_record = next(value for value in snapshot["materials"] if value["name"] == direct.name_full and not value["library"])
    assert image_record["modes"]["full"]["route"] == "mixed"
    # Check exact legacy row linkage independently of the C++ receiver's referential-integrity validation.
    legacy_slots = {}
    row_id = 0
    for value in snapshot["objects"]:
        row_id += 1
        for material in value["materials"]:
            row_id += 1
            legacy_slots[row_id] = (value["id"], material["slot"], material["id"])
            row_id += len(material["textures"])
    assert all(legacy_slots[value["scene_row_id"]] == (value["object_id"], value["slot"], value["material_id"])
               for value in snapshot["bindings"])
    override_binding = next(value for value in snapshot["bindings"] if value["object_name"] == "OBJECT override" and value["slot"] == 0)
    assert override_binding["full"]["route"] == "direct"
    generated_binding = next(value for value in snapshot["bindings"] if value["object_name"].startswith("Generated object ["))
    assert generated_binding["full"]["route"] == "direct"
    # Independently compare the equivalence count with production GUID generation, replacing only persistent writes.
    production = set()
    readonly_ids = lambda value: identity.library_guid(value) or value.bl_rna.identifier + ":" + value.name_full
    objects = {obj.name_full: obj for obj in bpy.data.objects}
    material_by_id = {value["id"]: value for value in snapshot["materials"]}
    with mock.patch.object(identity, "get_guid", readonly_ids):
        with bake.ReadOnlyAnalysisSnapshot(bpy.context.evaluated_depsgraph_get(), list(bpy.data.objects)):
            for binding in snapshot["bindings"]:
                if binding["full"]["route"] == "bake":
                    mat_record = material_by_id[binding["material_id"]]
                    mat = next(value for value in bpy.data.materials if value.name_full == mat_record["name"] and
                               (value.library.filepath if value.library else "") == mat_record["library"])
                    production.add(bake.material_guid(mat, objects[binding["object_name"]]))
    assert len(production) == modes["full"]["unique_bake_identity_count"]
    assert before == report.Fingerprint()
    # Zero denominator is represented by null in an empty scene, rather than invented 0/0.
    original_scene = bpy.context.window.scene
    empty = bpy.data.scenes.new("Empty analysis")
    bpy.context.window.scene = empty
    try:
        empty_snapshot = analysis.BuildSnapshot(bpy.context)
        assert empty_snapshot["summary"]["modes"]["full"]["identity_amplification_ratio"] is None
    finally:
        bpy.context.window.scene = original_scene
        bpy.data.scenes.remove(empty)
    (output / "analysis_packets.json").write_text(json.dumps(packets, separators=(",", ":")), encoding="utf-8")
    (output / "material_bake_analysis.json").write_text(json.dumps(snapshot, indent=2), encoding="utf-8")
    (output / "material_bake_analysis.md").write_text(report.Markdown(snapshot), encoding="utf-8")
    result = {"status": "PASS", "blender": bpy.app.version_string, "summary": modes,
              "checks": ["M0 native route fixture", "sparse slot", "OBJECT override", "linked same-name material", "collection instances",
                         "generated objectless route", "257 material slots", "repeated stable statistics", "production GUID-equivalence count",
                         "empty scene null denominator", "oversize explicit failure", "read-only export guards", "unchanged source state"]}
    result["checks"].extend(["unused denominator", "mixed material route", "external no-geometry exclusion", "legacy row linkage",
                             "failed End without completed publish", "owner exception scope cleanup", "report success manifest",
                             "report failure receipts invalidate previous PASS and preserve evidence"])
    (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print("Analyzer M1 native PASS", json.dumps(modes))


if __name__ == "__main__":
    Main()
