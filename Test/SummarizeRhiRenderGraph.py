"""Aggregate M14 evidence; missing, ambiguous and different-binary evidence cannot become a pass."""
import argparse
import csv
import hashlib
import json
import math
import re
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()


class Evidence:
    def __init__(self, root, engine_hash):
        self._root = root
        self._engine_hash = engine_hash
        self._failures = []
        self._blockers = []
        self._runs = []
        self._core_hash = None
        self._core_evidence = set()
        self._version_boundary = None
        self._version_evidence = []
        self._quality_followups = []

    def Check(self, condition, message):
        if not condition:
            self._failures.append(message)

    def Guard(self, label, operation):
        try:
            return operation()
        except (OSError, KeyError, ValueError, TypeError, IndexError, OverflowError) as error:
            self._failures.append(f"{label}: malformed or inaccessible evidence ({error})")
            return None

    def Load(self, path):
        try:
            return ReadJson(path)
        except (OSError, ValueError) as error:
            self._blockers.append(f"{path.relative_to(self._root)}: missing or unreadable evidence ({error})")
            return None

    def ConfigureVersionBoundary(self):
        path = self._root / "version-boundary.json"
        if not path.is_file():
            return
        failure_count, blocker_count = len(self._failures), len(self._blockers)
        boundary = self.Load(path)
        manifest_path = self._root / "core-source-manifest.json"
        manifest = self.Load(manifest_path)
        if boundary is None or manifest is None:
            return
        core_hash = str(boundary.get("core_engine_sha256", "")).upper()
        final_hash = str(boundary.get("final_engine_sha256", "")).upper()
        self.Check(bool(re.fullmatch(r"[0-9A-F]{64}", core_hash)) and final_hash == self._engine_hash and core_hash != final_hash,
                   "Version boundary: invalid core/final binary identities")
        self.Check(str(manifest.get("engine_sha256", "")).upper() == core_hash and bool(boundary.get("reason")),
                   "Version boundary: source manifest binary/reason mismatch")
        manifest_hash = boundary.get("core_source_manifest_sha256")
        if manifest_hash is None:
            self._blockers.append("Version boundary: core_source_manifest_sha256 not recorded")
        else:
            self.Check(str(manifest_hash).upper() == Digest(manifest_path), "Version boundary: frozen core source manifest changed")
        changed = {str(item).replace("\\", "/") for item in boundary.get("changed_files", [])}
        common = "Engine/Src/Render/Features/CommonPasses.cpp"
        allowed_changes = {common, "Engine/Src/Render/Features/VolumetricClouds.cpp", "Editor/Src/Render/PickPass.cpp"}
        expected = {"Engine/Inc/RHI/DX12/D3DTexture.h", "Engine/Inc/Render/RenderGraph/RenderGraph.h",
                    "Engine/Src/RHI/DX12/D3DTexture.cpp", "Engine/Src/Render/RenderGraph/RenderGraph.cpp", "Engine/Src/Render/Shader.cpp"} | allowed_changes
        self.Check(changed == allowed_changes, "Version boundary: only the three documented pass-integration files may differ from the core")
        sources = manifest.get("source_hashes", [])
        self.Check(len(sources) == 8 and {item.get("path") for item in sources} == expected,
                   "Version boundary: frozen eight-file source inventory incomplete/changed")
        proof = []
        repository = Path(__file__).resolve().parents[1]
        for item in sources:
            relative = item["path"]
            if relative not in expected:
                continue
            actual_hash = Digest(repository / relative)
            recorded_hash = str(item.get("sha256", "")).upper()
            self.Check(actual_hash != recorded_hash if relative in allowed_changes else actual_hash == recorded_hash,
                       "Version boundary: source unchanged/changed assertion failed: " + relative)
            proof.append({"path": relative, "core_sha256": recorded_hash, "current_sha256": actual_hash,
                          "changed": actual_hash != recorded_hash})
        directories = boundary.get("core_evidence_directories")
        if not isinstance(directories, list) or not directories:
            self._blockers.append("Version boundary: explicit core_evidence_directories inventory missing")
            directories = []
        for directory in directories:
            self.Check(isinstance(directory, str) and Path(directory).name == directory and "-final-" in directory and
                       (self._root / directory).is_dir(), "Version boundary: invalid core evidence directory: " + str(directory))
        self._version_boundary = {**boundary, "source_proof": proof, "manifest_sha256": Digest(manifest_path),
                                  "verified": failure_count == len(self._failures) and blocker_count == len(self._blockers)}
        if self._version_boundary["verified"]:
            self._core_hash = core_hash
            self._core_evidence = set(directories)

    def Version(self, run, label, allow_core=False):
        actual = run.get("EngineSHA256", run.get("engine_sha256"))
        classification = "unaccepted"
        if actual is None:
            self._blockers.append(f"{label}: Engine SHA256 not recorded")
        else:
            actual = str(actual).upper()
            directory_name = str(label).replace("\\", "/").split("/", 1)[0]
            if actual == self._engine_hash:
                classification = "final"
            elif allow_core and actual == self._core_hash and directory_name in self._core_evidence:
                classification = "core"
            self.Check(classification != "unaccepted", f"{label}: Engine binary mismatch or unauthorized core evidence")
        self._version_evidence.append({"label": str(label), "engine_sha256": actual, "version": classification,
                                       "core_permitted_for_category": allow_core})

    def Integrity(self, directory, restored=False):
        rows = self.Load(directory / "workspace-integrity.json")
        if rows is None:
            return
        key = "Restored" if restored else "Unchanged"
        self.Check(isinstance(rows, list) and bool(rows), f"{directory.name}: empty workspace integrity inventory")
        if isinstance(rows, list):
            self.Check(all(row.get(key) is True for row in rows), f"{directory.name}: incomplete/failed workspace {key}")

    def FinalDirectories(self, pattern):
        # Never silently take the lexically latest attempt. Multiple final candidates require an explicit evidence-index selection.
        return sorted(path for path in self._root.glob(pattern) if path.is_dir() and
                      "-final-" in path.name.lower() and not re.search(r"(?:^|-)(red|attempt|failed|old)(?:-|$)", path.name.lower()))

    def Select(self, label, pattern, index):
        selection = index.get(label)
        if selection:
            directory = (self._root / selection).resolve()
            if self._root.resolve() not in directory.parents or "-final-" not in directory.name.lower():
                self._failures.append(f"{label}: selected directory must be a final evidence directory inside root")
                return None
            if not directory.is_dir():
                self._blockers.append(f"{label}: selected directory absent: {selection}")
                return None
            return directory
        candidates = self.FinalDirectories(pattern)
        if len(candidates) != 1:
            self._blockers.append(f"{label}: expected one {pattern} directory, found {[path.name for path in candidates]}")
            return None
        return candidates[0]

    def Detail(self, directory, names):
        paths = [directory / name for name in names if (directory / name).is_file()]
        if len(paths) != 1:
            self._blockers.append(f"{directory.name}: expected one assertion detail from {list(names)}")
            return None
        detail = self.Load(paths[0])
        if detail is not None:
            status = detail.get("status", detail.get("result", "PASS" if detail.get("passed") is True else None))
            self.Check(status == "PASS" and not detail.get("failures"), f"{directory.name}: assertion detail failed")
            if "checks" in detail:
                self.Check(isinstance(detail["checks"], int) and detail["checks"] > 0, f"{directory.name}: no assertion checks")
        return detail

    def Csv(self, directory, name):
        try:
            with (directory / name).open(encoding="utf-8-sig", newline="") as stream:
                return list(csv.DictReader(stream))
        except OSError as error:
            self._blockers.append(f"{directory.name}/{name}: missing oracle ({error})")
            return []

    def Business(self, directory, detail):
        if detail is None:
            return
        self.Check(detail.get("hot_publications") == 2 and detail.get("inflight_replacements") == 2 and
                   detail.get("gpu_cases") == 6 and detail.get("volume_words") == 4 and detail.get("legacy_volume_words") == 4 and
                   detail.get("raster_channels") == 256,
                   f"{directory.name}: business GPU/in-flight coverage incomplete")
        cases = self.Csv(directory, "business-bridge.csv")
        self.Check(len(cases) == detail.get("checks") and all(row.get("result") == "PASS" for row in cases),
                   f"{directory.name}: business case inventory failed/incomplete")
        for filename in ("business-volume-samples.csv", "business-legacy-volume-samples.csv"):
            volume = self.Csv(directory, filename)
            self.Check(len(volume) == 4 and {row.get("channel") for row in volume} == {"0", "1", "2", "3"} and
                       all(float(row["actual"]) == (.25, .5, .75, 1.)[int(row["channel"])] for row in volume),
                       f"{directory.name}: {filename} 3D view numerical oracle failed")
        for iteration in range(2):
            for label in ("old-inflight", "new"):
                pixels = self.Csv(directory, f"business-{label}-pixels-{iteration}.csv")
                color = (1., 0., 0., 1.) if (iteration == 0) == (label == "old-inflight") else (0., 1., 0., 1.)
                coordinates = {(int(row["x"]), int(row["y"]), int(row["channel"])) for row in pixels}
                expected_coordinates = {(x, y, channel) for y in range(4) for x in range(4) for channel in range(4)}
                self.Check(len(pixels) == 64 and coordinates == expected_coordinates and
                           all(math.isfinite(float(row["actual"])) and float(row["actual"]) == color[int(row["channel"])] for row in pixels),
                           f"{directory.name}: {label} publication {iteration} raster oracle failed")

    def Static(self, directory, detail):
        if detail is None:
            return
        frames = detail.get("static_frames", 0)
        rows = self.Csv(directory, "rendergraph-static-observations.csv")
        self.Check(frames >= 1000 and len(rows) == frames and detail.get("gpu_pixels", 0) >= frames * 32 and
                   detail.get("final_subresources_verified") == 6, f"{directory.name}: 1000-frame/all-subresource GPU coverage incomplete")
        if rows:
            source_ids = {row["source_id"] for row in rows}
            self.Check(len(source_ids) == 1 and [int(row["frame"]) for row in rows] == list(range(frames)),
                       f"{directory.name}: static identity or continuous frame inventory changed")
            self.Check(all(row["pixels_match"] == "1" and int(row["pending"]) == 0 and
                           int(row["completed"]) >= int(row["submitted"]) and
                           int(row["state_entries"]) <= detail["resident_before"] + detail["transient_allocations"] for row in rows),
                       f"{directory.name}: frame data/Fence/state boundedness oracle failed")
        self.Check(0 < detail.get("transient_allocations", 0) <= 4 and detail.get("pending_retire") == 0 and
                   detail.get("completed", -1) >= detail.get("submitted", 0), f"{directory.name}: transient working set/final Fence failed")

    def Runtime(self, directory, case_id, gbv, detail_names=(), numeric=False, minimum_iterations=1, allow_core=False):
        run, result = self.Load(directory / "run-summary.json"), self.Load(directory / "result.json")
        self.Integrity(directory)
        if run is None or result is None:
            return None
        self.Version(run, directory.name, allow_core)
        self.Check(run.get("ExitCode") == 0 and run.get("TimedOut") is False, f"{directory.name}: process failed/timeout/unrecorded")
        self.Check(result.get("case_id") == case_id and result.get("status") == "PASS", f"{directory.name}: case result failed/mismatch")
        validation = result.get("validation", {})
        self.Check(validation.get("debug_layer") is True and validation.get("gpu_based_validation") is gbv and
                   validation.get("errors") == 0 and validation.get("complete_message_evidence") is True,
                   f"{directory.name}: incomplete/failed Debug message evidence or wrong mode")
        self.Check(isinstance(result.get("iterations"), int) and result["iterations"] >= minimum_iterations,
                   f"{directory.name}: insufficient recorded iterations")
        detail = self.Detail(directory, detail_names) if detail_names else None
        if numeric:
            analysis = self.Load(directory / "numeric_analysis.json")
            if analysis is not None:
                self.Check(analysis.get("status") == "PASS" and not analysis.get("failures"), f"{directory.name}: numeric oracle failed")
        self._runs.append({"directory": directory.name, "case_id": case_id, "status": result.get("status"),
                           "validation": validation, "iterations": result.get("iterations"), "detail": detail})
        return detail

    def Cpu(self, directory):
        summary = self.Load(directory / "cpu-summary.json")
        version = self.Load(directory / "run-summary.json")
        if version is not None:
            self.Version(version, directory.name, allow_core=True)
        if summary is None:
            return
        rows = summary if isinstance(summary, list) else summary.get("tests", summary.get("runs", []))
        self.Check(isinstance(rows, list) and bool(rows), "CPU: empty smoke test inventory")
        if isinstance(rows, list):
            self.Check(all(row.get("exit_code", row.get("ExitCode")) == 0 for row in rows), "CPU: failed/unrecorded smoke exit")
            required_names = {"MaterialShaderLifetimeSmoke", "RhiResourcePoolSmoke-buffer-hash", "RhiResourcePoolSmoke-buffer-pool",
                              "RhiResourcePoolSmoke-texture-pool", "VolumetricFogSmoke", "DescriptorLifetimeModelSmoke",
                              "GfxCommandLifetimeSmoke", "RhiDeviceCapsSmoke", "ShaderPsoIdentitySmoke", "PathTracingDenoiserSmoke"}
            names = [row.get("name") for row in rows]
            self.Check(required_names.issubset(names) and len(set(names)) == len(names), "CPU: missing or duplicate required smoke cases")
            for row in rows:
                source = row.get("reused_from")
                if not source:
                    continue
                source_directory = (self._root / source).resolve()
                if self._root.resolve() not in source_directory.parents:
                    self.Check(False, f"CPU {row.get('name')}: reused evidence escapes root")
                    continue
                source_version = self.Load(source_directory.parent / "run-summary.json")
                source_summary = self.Load(source_directory.parent / "cpu-summary.json")
                if source_version is not None:
                    self.Version(source_version, str(source), allow_core=True)
                if source_summary is None:
                    continue
                source_rows = source_summary if isinstance(source_summary, list) else source_summary.get("tests", source_summary.get("runs", []))
                matches = [item for item in source_rows if item.get("name") == row.get("name")]
                self.Check(source_directory.is_dir() and len(matches) == 1 and
                           matches[0].get("exit_code", matches[0].get("ExitCode")) == 0 and
                           bool(row.get("executable_sha256")) and matches[0].get("executable_sha256") == row.get("executable_sha256"),
                           f"CPU {row.get('name')}: reused result/source executable mismatch")
        self._runs.append({"directory": directory.name, "category": "cpu", "tests": rows})

    def Editor(self, directory):
        run, analysis = self.Load(directory / "run-summary.json"), self.Load(directory / "performance-analysis.json")
        self.Integrity(directory, restored=True)
        if run is not None:
            self.Version(run, directory.name)
            self.Check(run.get("ExitCode") == 0 and run.get("TimedOut") is False and run.get("Screenshot") is True and
                       run.get("ForegroundVerified") is True, f"{directory.name}: actual Editor presentation incomplete/failed")
            self.Check((directory / "editor-presented.png").is_file(), f"{directory.name}: presented image absent")
        if analysis is not None:
            self.Check(analysis.get("status") == "PASS" and not analysis.get("failures"), f"{directory.name}: Editor frame/numeric analysis failed")
        self._runs.append({"directory": directory.name, "category": "editor", "run": run, "analysis": analysis})

    def Dxr(self, directory):
        run = self.Load(directory / "run-summary.json")
        analyses = sorted(directory.rglob("numeric_analysis.json"))
        self.Integrity(directory, restored=True)
        if run is not None:
            self.Version(run, directory.name)
            self.Check(run.get("EditorExit") == 0 and run.get("NodeExit") == 0 and run.get("ForcedStop") is False and
                       run.get("RenderThread") is True, f"{directory.name}: DXR worker/process failed/incomplete")
        if len(analyses) != 1:
            self._blockers.append(f"{directory.name}: expected one DXR numeric analysis, found {len(analyses)}")
            return
        analysis = self.Load(analyses[0])
        if analysis is not None:
            self.Check(analysis.get("status") == "PASS" and not analysis.get("failures") and analysis.get("native_frames") == 12 and
                       len(analysis.get("frames", [])) == 12, f"{directory.name}: actual 12 DXR/Compute/DXR frames not proven")
        self._runs.append({"directory": directory.name, "category": "dxr", "run": run, "analysis": analysis})

    def RenderGraphEditor(self, directory):
        run = self.Load(directory / "run-summary.json")
        client = self.Load(directory / "rendergraph-editor-client.json")
        analysis = self.Load(directory / "rendergraph-editor-analysis.json")
        self.Integrity(directory, restored=True)
        if run is not None:
            self.Version(run, directory.name)
            self.Check(run.get("EditorExit") == run.get("NodeExit") == 0 and run.get("ForcedStop") is False and
                       run.get("RenderThread") is True and run.get("NoWindowInput") is False and run.get("Screenshot") is True and
                       run.get("WindowActions", 0) >= 3 and
                       run.get("AcceptanceClient") == "RhiRenderGraphEditorAcceptance.mjs",
                       f"{directory.name}: RG Editor worker/client/process evidence incomplete/failed")
        if client is not None:
            self.Check(client.get("status") == "PASS" and client.get("error") is None and client.get("restore_errors") == [] and
                       client.get("captures") == 8 and client.get("scene_saved") is False and client.get("window_actions", 0) >= 3 and
                       client.get("cloud_status") == "NOT_REGISTERED_IN_DEFAULT_EDITOR",
                       f"{directory.name}: RG Editor capture/restoration client failed/incomplete")
        if analysis is not None:
            expected = {"fog_native": "VolumetricFog_LightIntegration", "fog_composite": "VolumetricFog_Composite",
                        "taa_native": "TemporalAA", "bloom_native": "BloomDownsample_0", "bloom_compose": "BloomCompose",
                        "tone_native": "ToneMapping", "present_native": "FinalBlit",
                        "outline_native": "ApplyOutline"}
            outputs = analysis.get("outputs", [])
            self.Check(analysis.get("status") == "PASS" and analysis.get("failures") == [] and analysis.get("native_frames") == 32 and
                       analysis.get("cloud_status") == "NOT_REGISTERED_IN_DEFAULT_EDITOR" and
                       analysis.get("selection_restored") is True and analysis.get("native_selection_verified") is True and
                       analysis.get("native_screenshot_verified") is True,
                       f"{directory.name}: RG Editor independent native analysis failed/incomplete")
            self.Check(len(outputs) == 8 and {row.get("name"): row.get("pass_name") for row in outputs} == expected and
                       all(len(row.get("frames", [])) == 4 for row in outputs),
                       f"{directory.name}: eight registered RG pass outputs/32 native frames not proven")
        self._runs.append({"directory": directory.name, "category": "rendergraph_editor", "run": run, "client": client, "analysis": analysis})

    def CloudScene(self, directory):
        failure_count, blocker_count = len(self._failures), len(self._blockers)
        run = self.Load(directory / "run-summary.json")
        analysis = self.Load(directory / "captures" / "analysis.json")
        self.Integrity(directory)
        if run is not None:
            self.Version(run, directory.name)
            self.Check(run.get("ExitCode") == 0 and run.get("TimedOut") is False and "--cloud" in run.get("Arguments", []) and
                       run.get("DefaultEditorCloud") == "NOT_REGISTERED", f"{directory.name}: independent Cloud fixture failed/incomplete")
        validation_path = directory / "captures" / "validation.txt"
        if not validation_path.is_file():
            self._blockers.append(f"{directory.name}: legacy fixture validation.txt absent")
        else:
            values = dict(line.split("=", 1) for line in validation_path.read_text(encoding="utf-8-sig").splitlines() if "=" in line)
            self.Check(values.get("D3D12_debug_layer") == "enabled" and values.get("ERROR_CORRUPTION") == values.get("failed") == "0",
                       f"{directory.name}: legacy fixture reports native errors/failure")
        if analysis is None:
            return
        rows = self.Csv(directory / "captures", "m6_observations.csv")
        self.Check(len(rows) == 384 and [int(row["sample"]) for row in rows] == list(range(384)) and
                   {int(row["combination"]) for row in rows} == {0, 1, 2, 3},
                   f"{directory.name}: four 96-sample Cloud/TAA combinations incomplete")
        if rows:
            frames = [int(row["engine_frame"]) for row in rows]
            self.Check(all(b - a == 1 for a, b in zip(frames, frames[1:])), f"{directory.name}: nonconsecutive fixture engine frames")
        self.Check(analysis.get("transport_pass") is True and analysis.get("samples") == 384 and analysis.get("errors") == [] and
                   analysis.get("manifests") == analysis.get("expected_manifests") and analysis.get("manifests", 0) > 0 and
                   len(list((directory / "captures").rglob("capture.json"))) == analysis.get("manifests") and
                   analysis.get("engine_frame_steps") == [1], f"{directory.name}: incomplete/failed native Cloud transport")
        gates = analysis.get("gates", {})
        key_gates = ("current_motion_dependency", "sky_lut_bound", "tile_history_executed", "ping_pong_observed",
                     "seed_resize_toggle_cut", "single_ping_pong_per_frame")
        self.Check(all(gates.get(name) is True for name in key_gates) and analysis.get("reprojection_frames", 0) > 0 and
                   analysis.get("cloud_write_resources") == ["CloudTexA", "CloudTexB"],
                   f"{directory.name}: Cloud motion/producer/history/native-allocation contract failed")
        self.Check(isinstance(analysis.get("acceptance_pass"), bool), f"{directory.name}: full image acceptance result unrecorded")
        failed_quality_gates = [name for name, passed in gates.items() if name not in key_gates and passed is not True]
        if analysis.get("acceptance_pass") is False:
            comparison = self.Load(self._root / "cloud-frozen-before-after.json")
            if comparison is not None:
                self.Check(comparison.get("status") == "PASS" and comparison.get("bitwise_equal") is True and
                           comparison.get("observations_equal") is True and comparison.get("native_outputs") == analysis.get("manifests") and
                           comparison.get("after") == directory.name and comparison.get("engine_sha256", [None])[-1] == self._engine_hash and
                           comparison.get("full_acceptance_pass") == [False, False],
                           f"{directory.name}: retained Cloud quality FAIL needs a matching controlled before/after disposition")
            self._quality_followups.append({"directory": directory.name, "full_acceptance_pass": False,
                                            "failed_image_gates": failed_quality_gates,
                                            "baseline_comparison": comparison,
                                            "decision": "Thresholds unchanged; raw quality FAIL retained; controlled old/final native output equality checked separately"})
        key_contract_pass = failure_count == len(self._failures) and blocker_count == len(self._blockers)
        self._runs.append({"directory": directory.name, "category": "cloud_scene", "run": run, "key_contract_pass": key_contract_pass,
                           "status": "FAIL_OR_INCOMPLETE" if not key_contract_pass else
                                     "PASS_FULL_ACCEPTANCE" if analysis.get("acceptance_pass") else "PASS_KEY_CONTRACT_QUALITY_FAIL_RETAINED",
                           "full_acceptance_pass": analysis.get("acceptance_pass"), "transport_pass": analysis.get("transport_pass"),
                           "samples": analysis.get("samples"), "manifests": analysis.get("manifests"), "gates": gates,
                           "reprojection_frames": analysis.get("reprojection_frames"),
                           "scope": "Explicit Renderer.AddFeature fixture; default Editor Cloud remains NOT_REGISTERED",
                           "validation_scope": "Legacy per-frame InfoQueue polling; not scoped complete-message evidence or GBV",
                           "analysis_sha256": Digest(directory / "captures" / "analysis.json")})

    def Capture(self, directory, replay_directory, backend):
        run = self.Load(directory / "run-summary.json")
        self.Integrity(directory, restored=True)
        if run is None:
            return
        self.Version(run, directory.name)
        self.Check(run.get("ExitCode") == 0 and run.get("TimedOut") is False and run.get("RequestConfirmed") is True and
                   run.get("RuntimeComplete") is True and run.get("Backend", "").lower() == backend,
                   f"{directory.name}: actual capture transport failed/incomplete")
        captures = run.get("Captures", [])
        self.Check(bool(captures), f"{directory.name}: no actual capture files")
        hashes = set()
        for capture in captures:
            path = Path(capture.get("Path", ""))
            if not path.is_file():
                self._blockers.append(f"{directory.name}: capture file absent: {path}")
                continue
            actual = Digest(path)
            self.Check(actual == str(capture.get("SHA256", "")).upper() and path.stat().st_size == capture.get("Bytes") and
                       path.stat().st_size > 0, f"{directory.name}: capture file hash/size mismatch")
            hashes.add(actual)
        replay = self.Load(replay_directory / "run-summary.json") if replay_directory else None
        if replay is not None:
            self.Check(replay.get("ExitCode", replay.get("exit_code")) == 0, f"{backend}: replay failed/unrecorded")
            replay_hash = replay.get("CaptureSHA256", replay.get("capture_sha256", ""))
            self.Check(str(replay_hash).upper() in hashes, f"{backend}: replay not bound to an actual capture file")
        self._runs.append({"directory": directory.name, "category": backend + "_capture", "run": run, "replay": replay,
                           "debug_message_evidence": run.get("ValidationStatus", "UNRECORDED")})


def Summarize(root, engine):
    evidence = Evidence(root, Digest(engine))
    evidence.Guard("Version boundary", evidence.ConfigureVersionBoundary)
    index_path = root / "evidence-index.json"
    index = ReadJson(index_path) if index_path.is_file() else {}
    runtime_specs = [
        ("rg-contract-debug", "rg-contract-final-*debug*", "RG-CONTRACT", False, ("rendergraph-summary.json",), False),
        ("rg-contract-gbv", "rg-contract-final-*gbv*", "RG-CONTRACT", True, ("rendergraph-summary.json",), False),
        ("business-bridge", "business-bridge-final-*", "BUSINESS-BRIDGE", True, ("business-bridge-summary.json",), False),
        ("rg-import", "rg-import-final-*", "RG-IMPORT", True, (), True),
        ("rg-uav", "rg-uav-final-*", "RG-UAV", True, (), True),
        ("state-debug", "state-correctness-final-*debug*", "STATE-CORRECTNESS", False, (), True),
        ("state-gbv", "state-correctness-final-*gbv*", "STATE-CORRECTNESS", True, (), True),
        ("texture-pool", "texture-pool-final-*", "TEXTURE-POOL", True, ("texture-pool-summary.json",), False),
        ("frame-pool", "frame-pool-final-*", "FRAME-POOL", True, (), True),
        ("cmd-worker", "cmd-worker-final-*", "CMD-WORKER", True, (), True),
        ("desc-worker", "desc-worker-final-*", "DESC-WORKER", True, (), True),
        ("desc-imgui", "desc-imgui-final-*", "DESC-IMGUI", True, (), True),
        ("buffer-readback", "buffer-readback-final-*", "BUFFER-READBACK", True, ("buffer-readback-summary.json",), False),
    ]
    for label, pattern, case_id, gbv, details, numeric in runtime_specs:
        directory = evidence.Select(label, pattern, index)
        if directory is not None:
            detail = evidence.Guard(directory.name, lambda: evidence.Runtime(directory, case_id, gbv, details, numeric,
                                                                             allow_core=label != "rg-contract-gbv"))
            if case_id == "BUSINESS-BRIDGE":
                evidence.Guard(directory.name, lambda: evidence.Business(directory, detail))
            elif case_id == "RG-CONTRACT" and detail is not None:
                cases = evidence.Csv(directory, "rendergraph-cases.csv")
                evidence.Check(detail.get("gpu_subresources") == 12 and detail.get("exact_updated_subresources") == 1 and
                               detail.get("immediate_interleave") is True and bool(detail.get("native_callback")),
                               f"{directory.name}: RG subresource/Immediate/native coverage incomplete")
                evidence.Check(len(cases) == detail.get("checks") and all(row.get("passed") == "1" for row in cases),
                               f"{directory.name}: RG contract assertion inventory failed/incomplete")
    for mode, count in (("debug", 100000), ("gbv", 10000)):
        label = "state-lifetime-" + mode
        directory = evidence.Select(label, f"state-lifetime-final-*{mode}*", index)
        if directory is not None:
            evidence.Guard(directory.name, lambda: evidence.Runtime(directory, "STATE-LIFETIME", mode == "gbv",
                                                                     numeric=True, minimum_iterations=count, allow_core=True))
    supplementary = (
        ("binding", "binding-final-*", "BIND-INTEGRATION", ("binding-integration.json",), "binding-analysis.json"),
        ("view", "view-integration-final-*", "VIEW-INTEGRATION", ("view-integration.json",), None),
        ("cmd-resize-stop", "cmd-resize-stop-final-*", "CMD-RESIZE-STOP", (), "numeric_analysis.json"),
    )
    for label, pattern, case_id, details, analysis_name in supplementary:
        if label not in index and not evidence.FinalDirectories(pattern):
            continue
        directory = evidence.Select(label, pattern, index)
        if directory is not None:
            evidence.Guard(directory.name, lambda: evidence.Runtime(directory, case_id, True, details, allow_core=True))
            if analysis_name:
                analysis = evidence.Load(directory / analysis_name)
                if analysis is not None:
                    evidence.Check(analysis.get("status") == "PASS" and not analysis.get("failures"),
                                   f"{directory.name}: independent supplementary oracle failed")
    static = evidence.Select("rg-static", "rg-static-final-*", index)
    if static is not None:
        detail = evidence.Guard(static.name, lambda: evidence.Runtime(static, "RG-STATIC", True, ("rendergraph-static-summary.json",),
                                                                     minimum_iterations=1000, allow_core=True))
        evidence.Guard(static.name, lambda: evidence.Static(static, detail))
    for label, pattern, method in (("cpu", "cpu-final-*", evidence.Cpu), ("editor", "editor-final-*", evidence.Editor),
                                   ("dxr", "dxr-editor-final-*", evidence.Dxr),
                                   ("rg-editor", "rg-editor-final-*", evidence.RenderGraphEditor),
                                   ("cloud-scene", "cloud-scene-final-*", evidence.CloudScene)):
        directory = evidence.Select(label, pattern, index)
        if directory is not None:
            evidence.Guard(directory.name, lambda: method(directory))
    for backend in ("pix", "renderdoc"):
        directory = evidence.Select("capture-" + backend, f"capture-{backend}-final-*", index)
        replay = evidence.Select("replay-" + backend, f"replay-{backend}-final-*", index)
        if directory is not None:
            evidence.Guard(directory.name, lambda: evidence.Capture(directory, replay, backend))
    build_exit = root / "build-debug-final.exit"
    if build_exit.is_file():
        evidence.Check(build_exit.read_text(encoding="utf-8-sig").strip() == "0", "complete Debug build failed")
    else:
        evidence._blockers.append("complete Debug build exit evidence missing: build-debug-final.exit")
    sdk_status = {}
    cache = Path("F:/AiluEngine/build/debug/CMakeCache.txt")
    if cache.is_file():
        cache_text = cache.read_text(encoding="utf-8-sig")
        for sdk, flag in (("FSR", "FSR"), ("Streamline", "STREAMLINE"), ("OIDN_GPU", "OIDN_GPU")):
            value = re.search(rf"^AILU_WITH_{flag}:BOOL=(ON|OFF)$", cache_text, re.MULTILINE)
            sdk_status[sdk] = "NOT_CONFIGURED" if value and value[1] == "OFF" else "ENABLED_REQUIRES_RUNTIME_EVIDENCE" if value else "UNRECORDED"
            if sdk_status[sdk] != "NOT_CONFIGURED":
                evidence._blockers.append(f"{sdk}: configuration requires an explicit SDK runtime evidence decision")
    else:
        evidence._blockers.append("SDK build configuration evidence missing")
    status = "FAIL" if evidence._failures else "BLOCKED_BY_REMAINING_ACCEPTANCE" if evidence._blockers else "PASSED_KEY_CORRECTNESS"
    summary = {"milestone": "M14", "status": status, "engine_sha256": evidence._engine_hash, "failures": evidence._failures,
               "blockers": evidence._blockers, "runs": evidence._runs, "performance": "DEFERRED_D036_NOT_MEASURED_PASS",
               "version_boundary": evidence._version_boundary, "evidence_versions": evidence._version_evidence,
               "quality_followups": evidence._quality_followups,
               "optional_sdks": sdk_status, "sdk_configuration_source": str(cache),
               "m15_started": False}
    (root / "validation-summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(status, "failures=", len(evidence._failures), "blockers=", len(evidence._blockers))
    for message in evidence._failures + evidence._blockers:
        print(message)
    return 1 if evidence._failures else 2 if evidence._blockers else 0


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path("F:/AiluEngine/TestArtifacts/RHI_Rebuild/M14/2026-11-02"))
    parser.add_argument("--engine", type=Path, required=True)
    args = parser.parse_args()
    return Summarize(args.root, args.engine)


if __name__ == "__main__":
    raise SystemExit(Main())
