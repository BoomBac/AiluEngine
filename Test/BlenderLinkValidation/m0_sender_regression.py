"""Small serial M0 sender cohort using the existing performance CLI, lock and owned lifecycle.

Run with ordinary CPython after the large-scene cohort releases its machine lock:
  python -B Test/BlenderLinkValidation/m0_sender_regression.py --blender <blender.exe> --output F:/AiluEngine/TestArtifacts/<task>/sender-regression
The same file creates its disposable fixed-GUID source when invoked inside Blender.
"""
import argparse
import contextlib
import hashlib
import json
import os
from pathlib import Path
import statistics
import struct
import sys
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
NAMESPACE = uuid.UUID("38b093c5-7382-4e1e-9204-aed342781499")


def Guid(label):
    return str(uuid.uuid5(NAMESPACE, label))


def Write(path, value):
    temporary = path.with_suffix(path.suffix + ".writing")
    temporary.write_text(json.dumps(value, indent=2), encoding="utf-8")
    temporary.replace(path)


def MakeFixture(output):
    import bpy
    output.mkdir(parents=True, exist_ok=True)
    bpy.context.preferences.filepaths.temporary_directory = str(output)
    bpy.context.preferences.filepaths.use_auto_save_temporary_files = False
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete(use_global=False)
    bpy.context.scene.world = None
    bpy.ops.mesh.primitive_cube_add()
    obj = bpy.context.object
    obj.name, obj.data.name = "M0SenderCube", "M0SenderMesh"
    obj["ailu_live_link_guid"], obj.data["ailu_live_link_guid"] = Guid("cube"), Guid("mesh")
    scene = bpy.context.scene
    scene["ailu_live_link_session_guid"] = Guid("session")
    scene.render.resolution_x, scene.render.resolution_y = 256, 256
    image = bpy.data.images.new("M0SenderPackedImage", width=2, height=2, alpha=True)
    image.colorspace_settings.name = "Non-Color"
    image.pixels.foreach_set([0.2, 0.4, 0.6, 1.0, 0.8, 0.3, 0.1, 1.0] * 2)
    image.pack()
    for index, label in enumerate(("direct", "baked")):
        material = bpy.data.materials.new("M0Sender" + label.title())
        material["ailu_live_link_guid"] = Guid(label)
        material.use_nodes = True
        tree = material.node_tree
        shader = next(node for node in tree.nodes if node.type == "BSDF_PRINCIPLED")
        texture = tree.nodes.new("ShaderNodeTexImage")
        texture.image = image
        texture.interpolation = "Closest"
        source = texture.outputs["Color"]
        if index:
            # Explicit fixture override bounds the test; the production default remains 2048.
            material["ailu_bake_resolution"] = 64
            hue = tree.nodes.new("ShaderNodeHueSaturation")
            hue.inputs["Value"].default_value = 0.5
            tree.links.new(source, hue.inputs["Color"])
            source = hue.outputs["Color"]
        tree.links.new(source, shader.inputs["Base Color"])
        shader.inputs["Roughness"].default_value = 0.37 + index * 0.11
        obj.data.materials.append(material)
    for polygon in obj.data.polygons:
        polygon.material_index = polygon.index % 2
    bpy.context.view_layer.update()
    source = output / "m0_sender_fixture.blend"
    bpy.ops.wm.save_as_mainfile(filepath=str(source))
    # Independent fixed identity expectation: unmodified source UVs and no spatial nodes/modifiers.
    bake_identity = Guid("mesh") + ":M0SenderMesh:" + Guid("direct") + ":" + Guid("baked") + ":(1.0, 1.0, 1.0)"
    baked_guid = str(uuid.uuid5(uuid.NAMESPACE_URL, bake_identity + ":" + Guid("baked")))
    Write(output / "fixture_reference.json", {"source": str(source), "object_guid": Guid("cube"),
          "object_name": obj.name, "material_guids": [Guid("direct"), baked_guid], "mesh_guid": Guid("cube"),
          "expected_triangles": 12, "expected_slots": [0, 1], "fixture_bake_resolution": 64, "production_default_resolution": 2048})


def ImportPerformance():
    sys.path.insert(0, str(ROOT / "Test"))
    import BlenderLinkPerformance
    return BlenderLinkPerformance


def MeshOracle(payload, reference):
    if len(payload) < 76:
        raise AssertionError("Short mesh payload")
    guid, revision, vertices, submeshes = struct.unpack_from("<36sQII", payload)
    assert guid.decode("ascii") == reference["mesh_guid"], "Mesh owner GUID changed"
    offset, triangles, slots = 76 + vertices * 48, 0, []
    for _ in range(submeshes):
        slot, count = struct.unpack_from("<II", payload, offset)
        offset += 8
        indices = struct.unpack_from("<" + str(count) + "I", payload, offset)
        assert count % 3 == 0 and all(index < vertices for index in indices), "Invalid submesh indices"
        triangles += count // 3
        slots.append(slot)
        offset += count * 4
    assert offset == len(payload), "Unexpected mesh payload tail"
    assert triangles == reference["expected_triangles"] and slots == reference["expected_slots"], "Fixture mesh/slot counts changed"
    return {"guid": guid.decode(), "revision": revision, "vertices": vertices, "triangles": triangles, "slots": slots,
            "geometry_sha256": hashlib.sha256(payload[:36] + payload[44:]).hexdigest()}


def CanonicalSyncs(performance, row, reference):
    recording = Path(row["recording"]["path"])
    dependency_report = json.loads((recording.parent / "dependencies.json").read_text(encoding="utf-8"))
    dependencies = {}
    for item in dependency_report["dependencies"]:
        preserved = Path(item["preserved_path"])
        assert performance.lifecycle.sha256(preserved) == item["sha256"], "Preserved dependency hash changed"
        assert preserved.stat().st_size == item["bytes"], "Preserved dependency size changed"
        dependencies[item["original_path"]] = {"content_sha256": item["sha256"], "bytes": item["bytes"]}
    syncs, active = [], None
    for _, kind, sequence, payload in performance.packet_records(recording):
        if kind == 10:
            assert active is None, "Nested Begin"
            active = {"packets": [], "meshes": [], "objects": [], "materials": []}
        assert active is not None, "Packet outside Full Sync"
        if kind in {20, 24, 32}:
            mesh = MeshOracle(payload, reference)
            active["meshes"].append(mesh)
            # Revision increments for same-session warm sends; retain geometry/binding bytes exactly.
            canonical = {"kind": kind, "payload_without_revision_sha256": mesh["geometry_sha256"]}
        else:
            value = json.loads(payload) if payload else {}
            if kind == 10:
                value.pop("run_id", None)
                value.pop("mode", None)
            for key, path in list(value.items()):
                if key.endswith("_path") and path:
                    assert path in dependencies, f"Dependency missing from manifest: {path}"
                    value[key] = dependencies[path]
            canonical = {"kind": kind, "value": value}
            if kind == 12:
                active["objects"].append(value)
            if kind == 21:
                active["materials"].append(value)
        active["packets"].append(canonical)
        if kind == 11:
            objects = active["objects"]
            assert len(objects) == 1 and objects[0]["guid"] == reference["object_guid"], "Unexpected linked object set"
            assert objects[0]["name"] == reference["object_name"], "Fixture object name changed"
            assert objects[0]["material_guids"] == reference["material_guids"], "Object material slot binding changed"
            assert len(active["meshes"]) == 1, "Unexpected fixture mesh count"
            actual_materials = [value["material_guid"] for value in active["materials"]]
            assert len(actual_materials) == 2 and set(actual_materials) == set(reference["material_guids"]), "Material packet identities changed"
            # Full packet values include every material scalar/mode/binding and dependency content hash.
            active["canonical_sha256"] = hashlib.sha256(json.dumps(active["packets"], sort_keys=True).encode()).hexdigest()
            syncs.append(active)
            active = None
    assert active is None and syncs, "Missing End"
    return syncs


def RunCli(performance, arguments, label, extra=()):
    argv = [str(ROOT / "Test/BlenderLinkPerformance.py"), "--blender", str(arguments.blender), "--editor", str(arguments.editor),
            "--project", str(arguments.project), "--mode", "receiver", "--source-blend", str(arguments.output / "source/m0_sender_fixture.blend"),
            "--output", str(arguments.output / "cases"), "--stage", label, "--timeout", str(arguments.timeout), *extra]
    previous = sys.argv
    started = time.perf_counter()
    error = None
    controlled = {"AILU_BLENDER_DIAGNOSTICS": "1", "AILU_BLENDER_PERF_INSTALLED": "0", "AILU_BLENDER_BAKE_DEVICE": "CPU",
                  "AILU_BLENDER_BAKE_PNG_PROCESS": "AUTO", "AILU_BLENDER_PERF_BAKE_REFERENCE": None,
                  "AILU_BLENDER_PERF_MATERIAL_REFERENCE": None, "AILU_BLENDER_VALIDATION_MATERIALS": None}
    saved = {key: os.environ.get(key) for key in controlled}
    try:
        for key, value in controlled.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
        sys.argv = argv
        with (arguments.output / (label + ".cli.log")).open("w", encoding="utf-8") as output:
            with contextlib.redirect_stdout(output), contextlib.redirect_stderr(output):
                code = performance.main()
    except Exception as caught:
        code, error = 1, f"{type(caught).__name__}: {caught}"
    finally:
        sys.argv = previous
        for key, value in saved.items():
            if value is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = value
    path = arguments.output / "cases" / label / "summary.json"
    suite = json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {"runs": []}
    rows = suite.get("runs", [])
    return {"label": label, "cli_arguments": argv[1:], "return_code": code, "wall_seconds": time.perf_counter() - started,
            "summary_path": str(path), "row": rows[0] if len(rows) == 1 else {}, "driver_error": error}


def CheckCleanup(case):
    row = case["row"]
    return (row.get("owned_processes_exited") is True and row.get("source_unchanged") is True
            and row.get("source_dependencies_unchanged") is True and all(value.get("restored") for value in row.get("restoration", []))
            and not row.get("cleanup_errors") and not row.get("restoration_error"))


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--blender", type=Path, required=True)
    parser.add_argument("--editor", type=Path, default=Path("F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe"))
    parser.add_argument("--project", type=Path, default=ROOT / "Engine/Res/ProjTemplate/empty/empty.ailuproject")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=float, default=90)
    args = parser.parse_args()
    args.output, args.blender = args.output.resolve(), args.blender.resolve()
    artifact_root = Path("F:/AiluEngine/TestArtifacts").resolve()
    if not args.output.is_relative_to(artifact_root) or args.output == artifact_root:
        parser.error("--output must be a fresh task directory below F:/AiluEngine/TestArtifacts")
    if args.timeout <= 0 or not args.blender.is_file():
        parser.error("A real --blender and positive --timeout are required")
    args.output.mkdir(parents=True, exist_ok=False)
    performance = ImportPerformance()
    lifecycle = performance.lifecycle
    report = {"schema_version": 1, "status": "incomplete", "cases": [], "assertions": [],
              "limits": ["Receiver only; no Engine apply/GPU/render claim.", "Fixture bake override is 64px; production default remains 2048.",
                         "Diagnostics off closes the new Python phase/report collector; existing/new transport batch bookkeeping remains active.",
                         "Two independent repeats per arm provide median/range, not a statistical significance verdict.",
                         "Only Begin run_id/mode, sequence headers, mesh revision and generated path names are normalized; material values/bindings and dependency bytes are strict.",
                         "Injected failure is the existing runner's coordinator failure after completion; producer-exception behavior has a separate unit smoke."]}
    try:
        lifecycle.reject_existing_interactive_processes()
        lifecycle.acquire_run_lock(args.output / ".fixture.lock")
        try:
            source_dir = args.output / "source"
            source_dir.mkdir()
            fixture_env = dict(os.environ, TEMP=str(source_dir), TMP=str(source_dir), PYTHONDONTWRITEBYTECODE="1")
            with (source_dir / "create.log").open("wb") as log:
                process = lifecycle.start_hidden([str(args.blender), "--background", "--factory-startup", "--disable-autoexec", "--python-exit-code", "1",
                    "--python", str(Path(__file__).resolve()), "--", "--make-fixture", str(source_dir)], source_dir, log, fixture_env)
                try:
                    lifecycle.wait_for(lambda: process.poll() is not None, args.timeout, "fixed GUID fixture generation", {})
                    if process.returncode:
                        raise RuntimeError(f"Fixture Blender exited {process.returncode}")
                finally:
                    lifecycle.stop_owned(process)
        finally:
            lifecycle.release_run_lock()
        reference = json.loads((source_dir / "fixture_reference.json").read_text(encoding="utf-8"))
        report["source_sha256"] = lifecycle.sha256(source_dir / "m0_sender_fixture.blend")
        variants = [("on_0", ("--sync-count", "2")), ("off_0", ("--diagnostics-off",)),
                    ("off_1", ("--diagnostics-off",)), ("on_1", ()),
                    ("disconnect", ("--disconnect-after", "2")),
                    ("timeout", ("--receiver-delay-ms", "1000", "--timeout", "2")),
                    ("injected_failure", ("--inject-failure",))]
        canonical = None
        samples = {"on": [], "off": []}
        for label, options in variants:
            case = RunCli(performance, args, label, options)
            report["cases"].append(case)
            clean = CheckCleanup(case)
            report["assertions"].append({"case": label, "check": "owned_cleanup_and_source_restored", "pass": clean})
            if not clean:
                raise RuntimeError(f"Stop cohort: {label} did not prove cleanup/source restoration")
            row = case["row"]
            if label.startswith(("on_", "off_")):
                assert case["return_code"] == 0 and row.get("status") == "PASS", f"Normal cohort failed: {label}"
                syncs = CanonicalSyncs(performance, row, reference)
                Write(args.output / (label + ".canonical.json"), syncs)
                expected_count = 2 if label == "on_0" else 1
                assert len(syncs) == expected_count and len(row.get("exports", [])) == expected_count, "Missing same-session sync"
                for index, sync in enumerate(syncs):
                    digest = sync["canonical_sha256"]
                    if canonical is None:
                        canonical = digest
                    report["assertions"].append({"case": label, "sync_index": index, "check": "exact_geometry_material_binding_dependency_parity",
                                                 "pass": digest == canonical, "actual": digest, "expected": canonical,
                                                 "meshes": sync["meshes"]})
                    assert digest == canonical, f"Geometry/material/binding/dependency parity failed: {label}/{index}"
                if label == "on_0":
                    assert row["exports"][1].get("mode") == "warm", "Second sync is not labelled same-session warm"
                first = row["exports"][0]
                samples[label.split("_")[0]].append({key: first[key] for key in ("generation_ms", "generation_cpu_ms", "export_and_drain_ms")})
            else:
                assert case["return_code"] != 0 and row.get("status") == "FAIL", f"Fault was incorrectly accepted: {label}"
                error = row.get("error", "")
                if label == "disconnect":
                    assert row.get("receiver", {}).get("status") == "failed" and "disconnect" in row["receiver"].get("error", "").lower(), error
                elif label == "timeout":
                    assert "timed out" in error.lower() or "timeout" in error.lower(), error
                else:
                    assert "Injected failure after completion" in error, error
                assert row.get("diagnostic_runs"), f"Fault lacks retained producer diagnostic evidence: {label}"
                report["assertions"].append({"case": label, "check": "fault_has_report_and_explicit_failure", "pass": True, "actual_error": error})
            Write(args.output / "summary_partial.json", report)
        report["overhead"] = {}
        for metric in ("generation_ms", "generation_cpu_ms", "export_and_drain_ms"):
            arms = {arm: [sample[metric] for sample in values] for arm, values in samples.items()}
            medians = {arm: statistics.median(values) for arm, values in arms.items()}
            report["overhead"][metric] = {"samples": arms, "median": medians,
                "range": {arm: [min(values), max(values)] for arm, values in arms.items()},
                "on_minus_off_ms": medians["on"] - medians["off"],
                "on_minus_off_percent": (medians["on"] / medians["off"] - 1) * 100 if medians["off"] else None,
                "verdict": "MEASURED; two-repeat tiny-fixture median/range require review, not a general throughput or significance claim"}
        report["status"] = "PASS"
    except Exception as error:
        report.update(status="FAIL", error=f"{type(error).__name__}: {error}")
    finally:
        lifecycle.release_run_lock()
        Write(args.output / "summary.json", report)
    print(json.dumps({"status": report["status"], "report": str(args.output / "summary.json"), "error": report.get("error")}, indent=2))
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    if "--make-fixture" in sys.argv:
        MakeFixture(Path(sys.argv[sys.argv.index("--make-fixture") + 1]))
    else:
        sys.exit(Main())
