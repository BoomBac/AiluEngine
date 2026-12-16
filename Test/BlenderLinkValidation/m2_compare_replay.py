"""Audit same-recording M2 replay, real imported bindings and captures, with raw inclusive work/memory retained."""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from material_capture_pixels import LoadFrame
from validate_material_bindings import ReadPackets


def Read(path):
    return json.loads(path.read_text(encoding="utf-8"))


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--before", type=Path, required=True)
    parser.add_argument("--after", type=Path, required=True)
    parser.add_argument("--packets", type=Path, required=True)
    parser.add_argument("--source-reference", type=Path, required=True)
    parser.add_argument("--dependencies", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    reference, wire = Read(args.source_reference), ReadPackets(args.packets)
    recording_hash = hashlib.sha256(args.packets.read_bytes()).hexdigest()
    report = {"status": "PASS", "checks": [], "arms": [], "scope": "Same complete two-object real-source recording; not original full The Shed",
              "limits": ["One sequential Debug sample each; OS cache/background load uncontrolled; no stable wall-speedup claim.",
                         "Inclusive phase totals overlap; maintenance windows differ in frame count.",
                         "PSAPI 1s known-owned peaks are lower bounds; encoder children and GPU budget unavailable.",
                         "Session consumer/durable material identity correctness fix is included; residency policy is unchanged."]}
    def Check(name, condition):
        report["checks"].append({"name": name, "pass": bool(condition)})
        if not condition:
            report["status"] = "FAIL"
    for dependency in Read(args.dependencies)["dependencies"]:
        Check("unchanged_dependency_" + dependency["sha256"],
              hashlib.sha256(Path(dependency["original_path"]).read_bytes()).hexdigest() == dependency["sha256"])
    for stage in (args.before, args.after):
        summary = Read(stage / "summary.json")
        engine = Read(next((stage / "diagnostics").glob("*/engine_summary.json")))
        Check(stage.parent.name + "_runner_end_cleanup", summary["status"] == "PASS" and summary["owned_processes_exited"]
              and engine["status"] == "completed" and engine["boundaries"]["end_applied"] and not engine["apply_failure_observed"])
        Check(stage.parent.name + "_identical_recording", summary["recording"]["sha256"] == recording_hash)
        Check(stage.parent.name + "_original_configuration", summary["configuration_changes"] == [])
        snapshots = {item["entity_guid"]: item for item in Read(stage / "capture/engine_snapshot.json")["inspections"]}
        Check(stage.parent.name + "_exact_mesh_membership", set(snapshots) == set(wire["meshes"]))
        for name, source in reference["selected_objects"].items():
            guid = reference["fixed_guids"]["Object:" + name]
            actual = snapshots.get(guid, {}).get("mesh_data", {})
            Check(stage.parent.name + name + "_source_wire_engine_geometry", actual.get("triangle_count") == wire["meshes"][guid]["triangles"]
                  == source["triangles"] and actual.get("vertex_count") == wire["meshes"][guid]["loop_vertices"] == source["loops"])
            slots = actual.get("material_slots", [])
            expected_guids = wire["objects"][guid]["material_guids"]
            Check(stage.parent.name + name + "_source_materials", len(slots) == len(source["slots"])
                  and all(not slot["is_fallback"] and slot["source_guid"] == expected_guids[index]
                          and slot["name"] == wire["materials"][expected_guids[index]]["name"] for index, slot in enumerate(slots)))
            for index, slot in enumerate(slots):
                expected = wire["materials"][expected_guids[index]]
                Check(stage.parent.name + name + "_factors_" + str(index), np.allclose(slot["base_color"], expected["base_color"], atol=1e-6, rtol=0)
                      and abs(slot["roughness"] - expected["roughness"]) < 1e-6 and abs(slot["metallic"] - expected["metallic"]) < 1e-6)
        report["arms"].append({"stage": str(stage), "engine_wall_us": engine["wall_us"], "phases": engine["phases"],
                               "counters": engine["counters"], "memory": Read(stage / "memory_summary.json"),
                               "binaries": {key: summary[key] for key in ("editor_sha256", "engine_sha256", "plugin_sha256")}})
    requested = [Read(stage / "capture/camera.json") for stage in (args.before, args.after)]
    Check("same_requested_camera", requested[0] == requested[1])
    poses = [Read(stage / "capture/test_camera.json") for stage in (args.before, args.after)]
    exact_keys = ("target_position", "fov_degrees", "aa_mode", "physical_settings", "projection_stable", "render_width", "render_height")
    Check("same_capture_configuration", all(poses[0][key] == poses[1][key] for key in exact_keys))
    report["pose_max_abs"] = {key: float(np.max(np.abs(np.asarray(poses[0][key]) - np.asarray(poses[1][key]))))
                              for key in ("position", "forward", "rotation", "vp_stable", "vp_render")}
    Check("actual_render_pose_rounding_only", max(report["pose_max_abs"].values()) <= 2e-6)
    for name in ("geometry", "final"):
        arrays, hashes = [], []
        for stage in (args.before, args.after):
            manifest_path = next((stage / "capture" / name).glob("session_*/capture.json"))
            manifest = Read(manifest_path)
            frames = sorted(manifest["frames"], key=lambda item: item["capture_index"])
            Check(stage.parent.name + name + "_contiguous", manifest["state"] == "completed" and len(frames) == 3
                  and all(right["engine_frame"] == left["engine_frame"] + 1 for left, right in zip(frames, frames[1:])))
            paths = [manifest_path.parent / frame["file"] for frame in frames]
            arrays.append(np.stack([LoadFrame(path, manifest) for path in paths]))
            hashes.append([hashlib.sha256(path.read_bytes()).hexdigest() for path in paths])
        noise = float(np.max(np.abs(arrays[0] - arrays[0][0])))
        difference = float(np.max(np.abs(arrays[0] - arrays[1])))
        Check(name + "_finite", all(np.isfinite(array).all() for array in arrays))
        Check(name + "_equivalent", difference <= noise + 2e-6)
        report[name + "_comparison"] = {"baseline_aa_max_abs": noise, "ab_max_abs": difference, "tolerance": noise + 2e-6,
                                       "byte_identical": hashes[0] == hashes[1]}
    args.output.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps({"status": report["status"], "checks": len(report["checks"]),
                      "failures": [item for item in report["checks"] if not item["pass"]]}))
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(Main())
