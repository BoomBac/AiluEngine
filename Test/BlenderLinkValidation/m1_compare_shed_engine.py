"""Audit bounded real-source native arms and retain raw inclusive timings without claiming a stable speedup."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

import numpy as np
from material_capture_pixels import LoadFrame
from validate_material_bindings import ReadPackets


def Read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def CanonicalMaterials(stage, wire):
    dependencies = {item["original_path"]: item["sha256"] for item in Read(stage / "export/dependencies.json")["dependencies"]}
    result = {}
    for guid, material in wire["materials"].items():
        result[guid] = {key: (dependencies[value] if key.endswith("_path") and value else value) for key, value in material.items()}
    return result


def MeshBodies(stage):
    raw = (stage / "export/packets.bin").read_bytes()
    offset, result = 0, {}
    while offset < len(raw):
        _, _, kind, size, _ = struct.unpack_from("<IHHIQ", raw, offset)
        payload = raw[offset + 20:offset + 20 + size]
        offset += 20 + size
        if kind in (20, 24, 32):
            result[payload[:36].decode()] = hashlib.sha256(payload[:36] + payload[44:]).hexdigest()
    return result


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, required=True)
    parser.add_argument("--after", type=Path, required=True)
    parser.add_argument("--reference", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    stages = [args.before, args.after]
    reference = Read(args.reference)
    summaries = [Read(stage / "summary.json") for stage in stages]
    report = {"status": "PASS", "checks": [], "arms": [], "reference": str(args.reference),
              "scope": "Two actual source meshes, original World/Camera/AUTO/2048, full native End/persistence; not whole The Shed",
              "limits": ["One sequential sample per arm, OS cache and background load uncontrolled; no stable speedup claim.",
                         "Engine binary includes M1 reverse index in both arms; C++ baseline work is covered by independent CPU oracle.",
                         "Inclusive maintenance windows differ in length; do not sum phases or compare totals as fixed-frame costs.",
                         "PSAPI 1s known-owned peaks are lower bounds; GPU budget and encoder child memory unavailable."]}
    def Check(name, condition):
        report["checks"].append({"name": name, "pass": bool(condition)})
        if not condition:
            report["status"] = "FAIL"
    Check("both_runner_native_pass", all(summary["status"] == "PASS" for summary in summaries))
    for key in ("source_sha256", "editor_sha256", "engine_sha256", "plugin_sha256", "blender_sha256"):
        Check(key + "_matched", summaries[0][key] == summaries[1][key])
    wires = [ReadPackets(stage / "export/packets.bin") for stage in stages]
    Check("mesh_bodies_including_uv_and_slots_equal_except_revision", MeshBodies(stages[0]) == MeshBodies(stages[1]))
    Check("material_factors_and_texture_content_equal", CanonicalMaterials(stages[0], wires[0]) == CanonicalMaterials(stages[1], wires[1]))
    for stage, summary, wire in zip(stages, summaries, wires):
        snapshots = {item["entity_guid"]: item for item in Read(stage / "capture/engine_snapshot.json")["inspections"]}
        Check(stage.parent.name + "_two_meshes_only", len(wire["meshes"]) == len(snapshots) == 2)
        for name, source in reference["selected_objects"].items():
            guid = reference["fixed_guids"]["Object:" + name]
            mesh, obj = wire["meshes"].get(guid), wire["objects"].get(guid)
            Check(stage.parent.name + name + "_source_wire_counts", mesh is not None and obj is not None
                  and mesh["triangles"] == source["triangles"] and mesh["loop_vertices"] == source["loops"])
            actual = snapshots.get(guid, {}).get("mesh_data", {})
            Check(stage.parent.name + name + "_actual_engine_mesh", actual.get("triangle_count") == source["triangles"]
                  and actual.get("vertex_count") == source["loops"])
            slots = actual.get("material_slots", [])
            Check(stage.parent.name + name + "_source_wire_engine_binding", len(slots) == len(source["slots"])
                  and all(not slot["is_fallback"] and slot["source_guid"] == obj["material_guids"][index]
                          and wire["materials"][slot["source_guid"]]["name"] == source["slots"][index] + "@" + name
                          for index, slot in enumerate(slots)))
        engine = Read(next((stage / "diagnostics").glob("*/engine_summary.json")))
        blender = Read(next((stage / "diagnostics").glob("*/blender_summary.json")))
        Check(stage.parent.name + "_real_end_and_cleanup", engine["status"] == "completed" and engine["boundaries"]["end_applied"]
              and not engine["apply_failure_observed"] and summary["owned_processes_exited"] and summary["source_unchanged"])
        report["arms"].append({"stage": str(stage), "blender_elapsed_us": blender["elapsed_us"], "blender_counters": blender["counters"],
                               "engine_wall_us": engine["wall_us"], "engine_phases": engine["phases"], "engine_counters": engine["counters"],
                               "memory": Read(stage / "memory_summary.json")})
    poses = [Read(stage / "capture/test_camera.json") for stage in stages]
    Check("requested_capture_pose_exact", Read(stages[0] / "capture/camera.json") == Read(stages[1] / "capture/camera.json"))
    exact_pose_keys = ("target_position", "pitch_degrees", "yaw_degrees", "fov_degrees", "projection_stable", "aa_mode", "sr_mode",
                       "render_width", "render_height", "physical_settings", "jitter", "reference_exposure_multiplier")
    Check("capture_config_equal", all(poses[0][key] == poses[1][key] for key in exact_pose_keys))
    # Camera interpolation arithmetic may round the actual snapped position by one float32 ULP between frame schedules.
    # Compare the rendered transform itself; derived frustum-plane extraction is ill-conditioned and is not a camera input.
    pose_errors = {key: float(np.max(np.abs(np.asarray(poses[0][key]) - np.asarray(poses[1][key]))))
                   for key in ("position", "forward", "rotation", "vp_stable", "vp_render")}
    report["actual_pose_max_abs"] = pose_errors
    Check("rendered_pose_within_float32_rounding_2e6", all(error <= 2e-6 for error in pose_errors.values()))
    for name in ("geometry", "final"):
        arrays, hashes = [], []
        for stage in stages:
            manifest_path = next((stage / "capture" / name).glob("session_*/capture.json"))
            manifest = Read(manifest_path)
            frames = sorted(manifest["frames"], key=lambda item: item["capture_index"])
            Check(stage.parent.name + name + "_three_contiguous", manifest["state"] == "completed" and len(frames) == 3
                  and all(right["engine_frame"] == left["engine_frame"] + 1 for left, right in zip(frames, frames[1:])))
            paths = [manifest_path.parent / frame["file"] for frame in frames]
            arrays.append(np.stack([LoadFrame(path, manifest) for path in paths]))
            hashes.append([hashlib.sha256(path.read_bytes()).hexdigest() for path in paths])
        noise = float(np.max(np.abs(arrays[0] - arrays[0][0])))
        difference = float(np.max(np.abs(arrays[0] - arrays[1])))
        Check(name + "_finite", all(np.isfinite(array).all() for array in arrays))
        Check(name + "_pixel_equivalence", difference <= noise + 2e-6)
        report[name + "_comparison"] = {"aa_max_abs": noise, "ab_max_abs": difference, "tolerance": noise + 2e-6,
                                       "byte_identical": hashes[0] == hashes[1]}
    args.output.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps({"status": report["status"], "checks": len(report["checks"]), "failures": [item for item in report["checks"] if not item["pass"]]}))
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(Main())
