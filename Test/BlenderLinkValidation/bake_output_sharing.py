"""Factory-only real Cycles shared-output regression; no Engine, transport, visual or timing acceptance."""
import copy
import hashlib
import json
import math
from pathlib import Path
import sys
import traceback
from unittest import mock

import bpy
import numpy as np
from mathutils import Matrix

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / "Tools/Blender"))
from ailu_live_link import material_bake as bake, material_sync as sync, mesh_sync


class Link:
    sync_mode = "full"
    uv_transforms_supported = True

    def __init__(self):
        self.values = []

    def send_json(self, kind, value):
        self.values.append(copy.deepcopy(value))


def Pixels(path):
    image = bpy.data.images.load(path, check_existing=False)
    try:
        image.colorspace_settings.name = "Non-Color"
        return np.asarray(image.pixels[:], dtype=np.float32), tuple(image.size)
    finally:
        bpy.data.images.remove(image)


def CountCalls(counters, name):
    return sum(call.args[1] if len(call.args) > 1 else call.kwargs.get("value", 1)
               for call in counters.call_args_list if call.args and call.args[0] == name)


def Run(output, result):
    if bpy.data.filepath:
        raise RuntimeError("Disposable factory startup required")
    mesh_sync._session_temp_dir = str(output / "textures")
    Path(mesh_sync._session_temp_dir).mkdir()
    bake.invalidate()
    sync.invalidate_image_cache()
    material = bpy.data.materials.new("Shared UV noise")
    material.use_nodes = True
    material["ailu_bake_resolution"] = 32
    tree = material.node_tree
    shader = tree.nodes.get("Principled BSDF")
    uv_node = tree.nodes.new("ShaderNodeUVMap")
    uv_node.uv_map = "UVMap"
    noise = tree.nodes.new("ShaderNodeTexNoise")
    noise.inputs["Scale"].default_value = 3.75
    tree.links.new(uv_node.outputs["UV"], noise.inputs["Vector"])
    tree.links.new(noise.outputs["Color"], shader.inputs["Base Color"])
    mesh = bpy.data.meshes.new("Shared source quad")
    mesh.from_pydata([(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)], [], [(0, 1, 2, 3)])
    uv = mesh.uv_layers.new(name="UVMap")
    for item, coordinate in zip(uv.data, ((0, 0), (1, 0), (1, 1), (0, 1))):
        item.uv = coordinate
    uv.active_render = True
    mesh.materials.append(material)

    def Object(name, count=1):
        obj = bpy.data.objects.new(name, mesh)
        bpy.context.scene.collection.objects.link(obj)
        modifier = obj.modifiers.new("Identity forcing Array", "ARRAY")
        modifier.count = count
        modifier.relative_offset_displace = (1.25, 0, 0)
        bpy.context.view_layer.update()
        return obj

    def Check(name, value, **details):
        result["checks"].append(dict(name=name, passed=bool(value), **details))
        if not value:
            raise AssertionError(name)

    def Refresh():
        bpy.context.view_layer.update()
        bake._ClearExportAnalysis()

    def Export(obj, direct=False):
        link = Link()
        with mock.patch.object(bake.diagnostics, "Count", wraps=bake.diagnostics.Count) as counters:
            if direct:
                bake._export_materials([material], obj, link, 32)
            else:
                sync.export_material(material, link, obj)
        Check("one_material_packet_" + obj.name, len(link.values) == 1)
        return link.values[0], {name: CountCalls(counters, name) for name in ("bake_passes", "bake_shared_output_hits")}

    first = Object("Shared first")
    second = Object("Shared translated rotated")
    second.location = (3, -2, 1)
    second.rotation_euler.z = math.pi / 2
    Refresh()
    Check("both_metadata_eligible", bake.SharedBakeEligibility(first) and bake.SharedBakeEligibility(second))
    first_value, first_counts = Export(first)
    # No source input mutation or invalidation between the canonical bake and this alias export.
    second_value, second_counts = Export(second)
    Check("canonical_real_Cycles_passes", first_counts["bake_passes"] > 0 and bool(first_value["base_color_path"]))
    Check("second_zero_passes_one_shared_hit", second_counts == {"bake_passes": 0, "bake_shared_output_hits": 1})
    Check("separate_object_material_GUIDs", first_value["material_guid"] != second_value["material_guid"])
    Check("object_specific_names", first_value["name"] == material.name_full + "@" + first.name_full
          and second_value["name"] == material.name_full + "@" + second.name_full)
    shared_fields = set(first_value) - {"material_guid", "name"}
    Check("shared_paths_factors_and_flags", shared_fields == set(second_value) - {"material_guid", "name"}
          and all(first_value[name] == second_value[name] for name in shared_fields))
    Check("normal_not_baked", not first_value["normal_path"])
    shared_proof = bake._SharedBakeProof(material, second, 32)
    Check("exception_probes_have_canonical_fact", shared_proof is not None and shared_proof in bake._shared_payload_facts)
    worker_error = RuntimeError("Owned fake PNG worker failure")
    worker = mock.Mock()
    worker.WaitPaths.side_effect = worker_error
    raised = None
    with mock.patch.object(bake, "_png_encoder", worker), mock.patch.object(bake.diagnostics, "Count", wraps=bake.diagnostics.Count) as counters:
        try:
            bake._ReuseSharedBake(material, second, 32)
        except RuntimeError as error:
            raised = error
    Check("worker_failure_propagates_exact_exception", raised is worker_error and worker.WaitPaths.call_count == 1)
    Check("worker_failure_not_validation_miss", CountCalls(counters, "bake_shared_output_validation_misses") == 0
          and shared_proof in bake._shared_payload_facts)
    send_error = RuntimeError("Owned fake transport failure")
    broken_link = Link()
    with mock.patch.object(broken_link, "send_json", side_effect=send_error) as send:
        with mock.patch.object(bake.diagnostics, "Count", wraps=bake.diagnostics.Count) as counters:
            raised = None
            try:
                bake._ReuseSharedBake(material, second, 32, broken_link)
            except RuntimeError as error:
                raised = error
    Check("send_failure_propagates_exact_exception", raised is send_error and send.call_count == 1)
    Check("send_failure_not_validation_miss", CountCalls(counters, "bake_shared_output_validation_misses") == 0
          and shared_proof in bake._shared_payload_facts)
    shared_pixels = {name: Pixels(path) for name, path in second_value.items() if name.endswith("_path") and path}
    with mock.patch.object(bake, "_ReuseSharedBake", return_value=False):
        reference, reference_counts = Export(second, direct=True)
    Check("independent_second_native_bake", reference_counts["bake_passes"] > 0 and reference_counts["bake_shared_output_hits"] == 0)
    errors = {}
    for name, (pixels, size) in shared_pixels.items():
        actual, actual_size = Pixels(reference[name])
        error = float(np.max(np.abs(pixels - actual))) if size == actual_size else float("inf")
        errors[name] = error
        Check("independent_Cycles_pixels_" + name, error <= 1 / 255 + 1e-6, max_error=error, tolerance=1 / 255 + 1e-6)
    Check("independent_factors_equal", all(second_value[name] == reference[name] for name in shared_fields if not name.endswith("_path")))
    result["positive"] = dict(first=first_value, second=second_value, independent=reference,
                              first_counts=first_counts, second_counts=second_counts, independent_counts=reference_counts, pixel_errors=errors)
    # Freeze only this disposable positive fixture for the installed-addon/Engine acceptance stage.
    bpy.ops.wm.save_as_mainfile(filepath=str(output / "fixture.blend"), copy=True)
    result["fixture"] = str(output / "fixture.blend")

    # Eligibility negatives use real RNA mutations, then restore before the next case.
    matrix = second.matrix_world.copy()
    parent = bpy.data.objects.new("Shear parent", None)
    bpy.context.scene.collection.objects.link(parent)
    parent.scale = (2, 1, 1)
    second.parent = parent
    second.matrix_parent_inverse = Matrix.Identity(4)
    second.matrix_basis = Matrix.Rotation(math.pi / 4, 4, "Z")
    Refresh()
    linear = np.asarray(second.matrix_world, dtype=np.float64)[:3, :3]
    basis = linear / np.linalg.norm(linear, axis=0)
    Check("shear_fixture_has_nonorthogonal_basis", np.max(np.abs(basis.T @ basis - np.eye(3))) > .1)
    Check("shear_ineligible", not bake.SharedBakeEligibility(second))
    second.parent = None
    bpy.data.objects.remove(parent, do_unlink=True)
    for name, bad_matrix in (("reflection", Matrix.Diagonal((-1, 1, 1, 1))), ("singular", Matrix.Diagonal((0, 1, 1, 1)))):
        second.matrix_world = bad_matrix
        Refresh()
        Check(name + "_ineligible", not bake.SharedBakeEligibility(second))
    second.matrix_world = matrix
    material["ailu_export_mode"] = "BAKE"
    Refresh()
    Check("independent_atlas_ineligible", not bake.SharedBakeEligibility(first))
    del material["ailu_export_mode"]
    alternate = mesh.uv_layers.new(name="AlternateUV")
    mesh.uv_layers.active_index = len(mesh.uv_layers) - 1
    mesh.uv_layers["UVMap"].active_render = True
    Refresh()
    Check("active_render_UV_mismatch_ineligible", not bake.SharedBakeEligibility(first))
    mesh.uv_layers.remove(alternate)
    mesh.uv_layers.active_index = 0
    mesh.uv_layers["UVMap"].active_render = True
    normal = tree.nodes.new("ShaderNodeNormalMap")
    tree.links.new(normal.outputs["Normal"], shader.inputs["Normal"])
    Refresh()
    Check("native_normal_ineligible", not bake.SharedBakeEligibility(first))
    tree.nodes.remove(normal)
    object_info = tree.nodes.new("ShaderNodeObjectInfo")
    tree.links.new(object_info.outputs["Color"], shader.inputs["Base Color"])
    Refresh()
    Check("ObjectInfo_ineligible", not bake.SharedBakeEligibility(first))
    tree.nodes.remove(object_info)
    tree.links.new(noise.outputs["Color"], shader.inputs["Base Color"])
    Refresh()
    Check("eligibility_restored", bake.SharedBakeEligibility(first) and bake.SharedBakeEligibility(second))

    third = Object("Shared material edited")
    old_proof = bake._SharedBakeProof(material, third, 32)
    noise.inputs["Scale"].default_value = 7.125
    Refresh()
    Check("same_source_material_edit_changes_proof", old_proof is not None and bake._SharedBakeProof(material, third, 32) != old_proof)
    Check("material_edit_shared_miss", not bake._ReuseSharedBake(material, third, 32))
    edited, edited_counts = Export(third)
    Check("material_edit_real_rebake", edited_counts["bake_passes"] > 0 and edited_counts["bake_shared_output_hits"] == 0)

    fourth = Object("Shared output corruption probe")
    corrupt_path = Path(edited["base_color_path"])
    before_hash = hashlib.sha256(corrupt_path.read_bytes()).hexdigest()
    with corrupt_path.open("ab") as handle:
        handle.write(b"AILU_OWNED_OUTPUT_CORRUPTION_PROBE")
    with mock.patch.object(bake.diagnostics, "Count", wraps=bake.diagnostics.Count) as counters:
        reused = bake._ReuseSharedBake(material, fourth, 32)
    Check("corrupt_output_not_shared", not reused and CountCalls(counters, "bake_shared_output_hits") == 0)
    Check("corrupt_output_validation_miss", CountCalls(counters, "bake_shared_output_validation_misses") == 1)
    result["corruption"] = dict(path=str(corrupt_path), before_sha256=before_hash,
                                after_sha256=hashlib.sha256(corrupt_path.read_bytes()).hexdigest(), intentionally_preserved=True)

    old_proof = bake._SharedBakeProof(material, second, 32)
    second.modifiers[0].count = 2
    Refresh()
    new_proof = bake._SharedBakeProof(material, second, 32)
    Check("evaluated_modifier_geometry_changes_proof", old_proof is not None and new_proof is not None and old_proof != new_proof)
    Check("different_evaluated_geometry_not_shared", not bake._ReuseSharedBake(material, second, 32))
    with mock.patch.object(bake, "kPayloadCacheLimit", 1):
        different, different_counts = Export(second)
        Check("modifier_edit_real_rebake", different_counts["bake_passes"] > 0 and different_counts["bake_shared_output_hits"] == 0)
        Check("bounded_shared_index_and_payloads", len(bake._shared_payload_facts) <= 1 and len(bake._payloads) <= 1)
    probe = Object("Shared evicted owner probe", count=2)
    proof = bake._SharedBakeProof(material, probe, 32)
    Check("eviction_probe_has_canonical_fact", proof is not None and proof in bake._shared_payload_facts)
    owner, _ = bake._shared_payload_facts[proof]
    bake._payloads.pop(owner)
    bake._payload_proofs.pop(owner)
    with mock.patch.object(bake.diagnostics, "Count", wraps=bake.diagnostics.Count) as counters:
        reused = bake._ReuseSharedBake(material, probe, 32)
    Check("evicted_canonical_owner_not_shared", not reused and CountCalls(counters, "bake_shared_output_hits") == 0)
    Check("evicted_fact_removed", proof not in bake._shared_payload_facts)
    bake.invalidate()
    Check("invalidate_clears_all_shared_facts", not bake._shared_payload_facts and not bake._payloads and not bake._payload_proofs)
    Check("no_generated_bake_datablocks", not any(value.name.startswith("AiluBake") for value in bpy.data.materials)
          and not any(value.name.startswith("AiluLiveLinkBake") for value in bpy.data.scenes))
    result["negative_native_counts"] = dict(material_edit=edited_counts, modifier_geometry=different_counts)


def Main():
    output = Path(sys.argv[sys.argv.index("--") + 1]).resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use a fresh task directory under F:/AiluEngine/TestArtifacts")
    output.mkdir(parents=True, exist_ok=False)
    result = dict(status="FAIL", checks=[], scope=__doc__, blender=bpy.app.version_string, evidence="native Blender/Cycles only")
    try:
        Run(output, result)
        result["status"] = "PASS"
    except Exception:
        result["error"] = traceback.format_exc()
    finally:
        try:
            bake.invalidate()
            sync.invalidate_image_cache()
            result["cache_cleanup"] = not bake._shared_payload_facts and not bake._payloads and not bake._meshes
            if not result["cache_cleanup"]:
                result["status"] = "FAIL"
        except Exception:
            result.update(status="FAIL", cleanup_error=traceback.format_exc())
        result["source_sha256"] = {name: hashlib.sha256((root / "Tools/Blender/ailu_live_link" / name).read_bytes()).hexdigest()
                                   for name in ("material_bake.py", "material_sync.py", "bake_cache_proof.py", "bake_dependencies.py")}
        result["test_sha256"] = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()
        (output / "summary.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(dict(status=result["status"], checks=len(result["checks"]), report=str(output / "summary.json"))))
    if result["status"] != "PASS":
        raise RuntimeError(result.get("error", "Shared bake output regression failed"))


if __name__ == "__main__":
    Main()
