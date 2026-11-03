"""Summarize M11 correctness evidence while preserving an unavailable original M0 golden as an external acceptance blocker."""
import hashlib
import json
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from AnalyzeRhiPipeline import Analyze


kCpuMarkers = {
    "RhiPipelineTypesSmoke": r"RhiPipelineTypesSmoke checks=(\d+) failures=0\b",
    "RhiPipelineLegacySmoke": r"PASS: legacy pipeline vertex and attachment bounds; registry exhaustion remains explicit\.",
    "PsoKeySmoke": r"PsoKeySmoke PASS\b",
    "PsoRecipeSmoke": r"PsoRecipeSmoke PASS\b",
    "PsoRecipeCacheSmoke": r"PsoRecipeCacheSmoke PASS\b",
    "PsoRuntimeLifecycleSmoke": r"PsoRuntimeLifecycleSmoke PASS\b",
}
kProductionCases = {"BIND-INTEGRATION", "BIND-GRAPHICS-UAV", "RG-UAV", "DESC-IMGUI", "CMD-WORKER"}
kProtectedFiles = {"Editor/EngineConfig.json", "Editor/EditorConfig.json", "Editor/dock_layout.json",
                   "Engine/Res/Materials/StandardPBR.alasset", "FileAppender_log.txt", "imgui.ini", "render_graph.dot",
                   "render_graph_timeline.dot", "Editor/Res/UI/main_widget.json"}
kSourceFiles = {"Engine/Inc/RHI/Types/PipelineDesc.h", "Engine/Src/RHI/DX12/D3DPipelineDesc.cpp",
                "Engine/Src/RHI/DX12/D3DGraphicsPipelineState.cpp", "Engine/Src/Render/PipelineState.cpp",
                "Engine/Src/Render/PsoKey.cpp", "Engine/Inc/Render/PsoRecipeArtifact.h", "Test/AnalyzeRhiPipeline.py"}


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()


def Summarize(root):
    root = root.resolve()
    failures, incomplete, blockers = [], [], []
    native, cpu, production, production_blocked = {}, {}, [], {}
    editor_golden, engine_hash = None, None
    strict_golden = {"status": "UNAVAILABLE", "baseline_directory": None, "reason": "Original M0 golden evidence has not been supplied"}

    def Check(condition, message):
        if not condition:
            failures.append(message)

    def LocalPath(value):
        path = Path(value)
        return path if path.is_absolute() else root / path

    def RunSection(name, operation):
        try:
            operation()
        except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
            incomplete.append(f"{name}: incomplete or malformed evidence: {error}")

    def RunCompleted(run, name):
        Check(run["ExitCode"] == 0 and run["TimedOut"] is False, name + " process completed without timeout")
        Check(run["EngineSHA256"].upper() == engine_hash, name + " uses final Engine binary")

    try:
        manifest = ReadJson(root / "delivery-manifest.json")
        engine_hash = manifest["engine_sha256"].upper()
        repository = Path(manifest["repository"])
        Check(re.fullmatch(r"[0-9A-F]{64}", engine_hash), "manifest has a complete Engine SHA256")
        Check(manifest["schema_version"] == 1 and manifest["milestone"] == "M11", "manifest schema and milestone identity")
        Check(manifest["configuration"] == "Debug" and manifest["profiler"] == "ON", "Debug profiler configuration")
    except (OSError, ValueError, KeyError, TypeError, AttributeError) as error:
        incomplete.append(f"delivery manifest: {error}")
        manifest, repository = {}, None

    if repository is not None:
        def Build():
            Check(LocalPath(manifest["debug_build_exit"]).read_text(encoding="utf-8-sig").strip() == "0", "final complete Debug build exited zero")
            Check(Digest(Path(manifest["engine_binary"])) == engine_hash, "current Engine binary matches final acceptance version")
            sources = manifest["source_files"]
            Check(kSourceFiles <= set(sources), "source manifest includes all canonical pipeline implementation boundaries")
            for relative, expected in sources.items():
                Check(Digest(repository / relative) == expected.upper(), "source identity " + relative)
        RunSection("build and source identity", Build)

        def Cpu():
            entries = manifest["cpu_runs"]
            names = [entry["name"] for entry in entries]
            Check(len(names) == len(set(names)) and set(kCpuMarkers) <= set(names), "complete nonduplicate CPU smoke inventory")
            for entry in entries:
                name = entry["name"]
                log = LocalPath(entry["log"]).read_text(encoding="utf-8-sig", errors="replace")
                Check(LocalPath(entry["exit_file"]).read_text(encoding="utf-8-sig").strip() == "0", "CPU exit " + name)
                marker = kCpuMarkers.get(name, re.escape(name) + r" PASS\b")
                match = re.search(marker, log)
                Check(match is not None and not re.search(r"\bFAIL(?:ED|URE|URES)?\b|failures=[1-9]", log), "CPU assertions " + name)
                count = int(match[1]) if name == "RhiPipelineTypesSmoke" and match else None
                if name == "RhiPipelineTypesSmoke":
                    Check(count is not None and count >= 184, "portable pipeline checks include complete M11 cases")
                cpu[name] = {"log": entry["log"], "checks": count}
        RunSection("CPU smoke", Cpu)

        for mode in ("debug", "gbv"):
            def Native(mode=mode):
                directory = LocalPath(manifest["pipeline_runs"][mode])
                run, result = ReadJson(directory / "run-summary.json"), ReadJson(directory / "result.json")
                RunCompleted(run, "native " + mode)
                analysis = Analyze(directory, engine_hash)
                Check(analysis["status"] == "PASS" and not analysis["failures"], "native independent raw-state/GPU oracles " + mode)
                Check(result["gbv"] is (mode == "gbv"), "native validation mode " + mode)
                native[mode] = analysis
            RunSection("pipeline native " + mode, Native)

        def Shader():
            entry = manifest["shader_run"]
            directory = LocalPath(entry["directory"])
            RunCompleted(ReadJson(directory / entry.get("run_summary", "run-summary.json")), "Shader snapshot GPU run")
            log = (directory / entry.get("log", "stdout.log")).read_text(encoding="utf-8-sig", errors="replace")
            for marker in ("ShaderPsoIdentitySmoke PASS", "Shader snapshot GPU checks PASS", "M11 public pipeline requests PASS"):
                Check(marker in log, "real GPU shader/public pipeline assertions: " + marker)
            Check(not re.search(r"\bFAIL(?:ED)?\b|device removal detected", log, re.IGNORECASE), "Shader snapshot run has no failure marker")
        RunSection("Shader snapshot native/GPU regression", Shader)

        def Production():
            suite = ReadJson(LocalPath(manifest["production_suite"]))
            names = [entry["Case"] for entry in suite]
            Check(len(names) == len(set(names)) and kProductionCases <= set(names), "critical five-case production regression inventory")
            verified_prerequisites = set()
            # Validate the actual attempted run first, independent of manifest order. A declared blocker alone proves nothing.
            for entry in suite:
                if entry.get("Status") != "BLOCKED_EXTERNAL_CAPABILITY":
                    continue
                name, directory = entry["Case"], LocalPath(entry["Directory"])
                run, result = ReadJson(directory / "run-summary.json"), ReadJson(directory / "result.json")
                reason = (directory / "failure.txt").read_text(encoding="utf-8-sig").strip()
                stderr = (directory / "stderr.log").read_text(encoding="utf-8-sig").strip()
                stdout = (directory / "stdout.log").read_text(encoding="utf-8-sig")
                validation = result["validation"]
                integrity = ReadJson(directory / "workspace-integrity.json")
                genuine_blocker = (
                    name == "BIND-INTEGRATION" and entry["ExitCode"] == run["ExitCode"] == 1 and run["TimedOut"] is False and
                    run["EngineSHA256"].upper() == engine_hash and result["status"] == "FAIL" and result["case_id"] == name and
                    validation["errors"] == 0 and validation["debug_layer"] is True and validation["gpu_based_validation"] is True and
                    reason == stderr == "D3D12 validation callback unavailable" and "RhiValidation FAIL errors=0" in stdout and
                    not re.search(r"ASSERT FAILED|device removal detected|errors=[1-9]", stdout + stderr, re.IGNORECASE) and
                    bool(integrity) and all(row["Unchanged"] is True and row["Before"] == row["After"] for row in integrity))
                Check(genuine_blocker, "production external capability has exact final-version callback-unavailable proof " + name)
                if genuine_blocker:
                    verified_prerequisites.add(name)
                    production_blocked[name] = {"status": "BLOCKED_EXTERNAL_CAPABILITY", "directory": str(directory), "reason": reason}
                    incomplete.append("production " + name + ": verified external InfoQueue1/callback prerequisite is unavailable")
                    blockers.append({"kind": "EXTERNAL_CAPABILITY", "gate": "production_" + name, "reason": reason,
                                     "proof_directory": str(directory)})
            for entry in suite:
                name, status = entry["Case"], entry.get("Status", "PASS")
                if status == "BLOCKED_EXTERNAL_CAPABILITY":
                    continue
                if status == "BLOCKED_BY_SHARED_PREREQUISITE":
                    prerequisite = entry.get("BlockedBy")
                    genuine_shared = (name in kProductionCases - {"BIND-INTEGRATION"} and prerequisite in verified_prerequisites and
                                      not entry.get("Directory") and entry.get("ExitCode") is None and entry.get("Executed", False) is False)
                    Check(genuine_shared, "production shared prerequisite has independently verified primary proof " + name)
                    if genuine_shared:
                        production_blocked[name] = {"status": status, "blocked_by": prerequisite, "executed": False}
                        incomplete.append("production " + name + ": blocked by verified shared prerequisite " + prerequisite)
                    continue
                Check(status in ("PASS", "PASSED"), "recognized production evidence status " + name)
                directory = LocalPath(entry["Directory"])
                run, result = ReadJson(directory / "run-summary.json"), ReadJson(directory / "result.json")
                RunCompleted(run, "production " + name)
                Check(entry["ExitCode"] == 0 and result["status"] == "PASS" and result["case_id"] == name, "production result " + name)
                validation = result["validation"]
                Check(validation["errors"] == 0 and validation["debug_layer"] is True and validation["gpu_based_validation"] is True,
                      "production Debug/GBV " + name)
                Check(validation.get("complete_message_evidence") is True and
                      validation.get("message_transport") in ("info_queue_callback", "info_queue_poll"),
                      "production complete scoped debug message capture " + name)
                Check(validation.get("complete_message_evidence") is True and
                      validation.get("message_transport") in ("info_queue_callback", "info_queue_poll"),
                      "production complete scoped debug message capture " + name)
                integrity = ReadJson(directory / "workspace-integrity.json")
                Check(bool(integrity) and all(row["Unchanged"] is True and row["Before"] == row["After"] for row in integrity),
                      "production workspace hashes " + name)
                if name == "BIND-GRAPHICS-UAV":
                    from AnalyzeRhiGraphicsUav import AnalyzeGraphicsUav
                    Check(AnalyzeGraphicsUav(directory)["status"] == "PASS", "graphics UAV independent numeric oracle")
                if name == "BIND-INTEGRATION":
                    from AnalyzeRhiBinding import Analyze as AnalyzeBinding
                    Check(AnalyzeBinding(directory)["status"] == "PASS", "production binding independent assertions")
                numeric = directory / "numeric_analysis.json"
                if numeric.exists():
                    analysis = ReadJson(numeric)
                    Check(analysis["status"] == "PASS" and not analysis.get("failures"), "production numeric analysis " + name)
                production.append(name)
        RunSection("production regressions", Production)

        def Editor():
            nonlocal editor_golden
            directory = LocalPath(manifest["editor_run"])
            run = ReadJson(directory / "run-summary.json")
            RunCompleted(run, "actual Editor")
            Check(all(run[key] is True for key in ("ForegroundVerified", "Screenshot", "ScreenshotForegroundBefore", "ScreenshotForegroundAfter")),
                  "actual foreground Editor presentation")
            Check((directory / "editor-presented.png").is_file() and bool(manifest["editor_visual_review"]), "actual Editor visual review")
            from AnalyzeRhiPerformance import Analyze as AnalyzePerformance
            Check(AnalyzePerformance(directory) == 0, "Editor fresh native capture and frame analysis")
            analysis = ReadJson(directory / "performance-analysis.json")
            editor_golden = analysis["golden"]
            Check(analysis["status"] == "PASS" and not analysis["failures"] and editor_golden is not None,
                  "Editor fresh native numeric analysis; independent of unavailable historical M0 comparison")
            integrity = ReadJson(directory / "workspace-integrity.json")
            Check(len(integrity) == 9 and all(row["Restored"] is True for row in integrity), "Editor nine-file restoration")
            log = (directory / "FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
            Check(not re.search(r"D3D12 debug layer immediate: severity=[01]|ASSERT FAILED|device removal detected", log, re.IGNORECASE),
                  "Editor native validation has no errors")
        RunSection("actual Editor and fresh capture", Editor)

        def Restoration():
            def Inventory(path):
                rows = ReadJson(path)
                entries = {row["Path"].replace("\\", "/"): row.get("Hash", row.get("SHA256")) for row in rows}
                Check(len(rows) == len(entries) == 9 and set(entries) == kProtectedFiles, "complete nonduplicate protected-file inventory " + str(path))
                return {key: value.upper() if value is not None else None for key, value in entries.items()}
            initial = Inventory(LocalPath(manifest["initial_workspace"]))
            final = Inventory(LocalPath(manifest["final_workspace"]))
            Check(initial == final, "final nine-file hashes match this task's initial state")
            for relative, expected in initial.items():
                path = repository / relative
                Check((Digest(path) if path.exists() else None) == expected, "current protected file restored " + relative)
            runtime = ReadJson(LocalPath(manifest["final_runtime_state"]))
            Check(runtime["remaining_task_processes"] == 0, "no remaining task-owned processes")
        RunSection("workspace and process restoration", Restoration)

        def StrictGolden():
            nonlocal strict_golden
            declaration = manifest["strict_golden"]
            baseline = declaration.get("baseline_directory")
            if not baseline or not LocalPath(baseline).is_dir():
                strict_golden = {"status": "UNAVAILABLE", "baseline_directory": baseline,
                                 "reason": declaration.get("reason") or "Original M0 golden directory is unavailable"}
                return
            baseline = LocalPath(baseline).resolve()
            original_provenance = any(part.upper() == "M0" for part in baseline.parts) and root not in baseline.parents
            Check(original_provenance, "strict baseline provenance belongs to original M0, not a new M11 capture")
            original = ReadJson(baseline / "performance-analysis.json")
            original_run = ReadJson(baseline / "run-summary.json")
            passed = (original_provenance and original["status"] == "PASS" and not original["failures"] and original_run["ExitCode"] == 0 and
                      original_run["TimedOut"] is False and original["golden"] is not None and editor_golden == original["golden"])
            strict_golden = {"status": "PASSED" if passed else "FAILED", "baseline_directory": str(baseline),
                             "baseline_golden": original["golden"], "current_golden": editor_golden}
            Check(passed, "strict original M0 payload, dimensions and format comparison")
        RunSection("strict M0 golden comparison", StrictGolden)

    if strict_golden["status"] == "UNAVAILABLE":
        blockers.append({"kind": "EXTERNAL_EVIDENCE", "gate": "strict_m0_golden", "reason": strict_golden["reason"]})
    functional_status = "FAILED" if failures else "IN_PROGRESS" if incomplete else "PASSED"
    status = "FAIL" if failures else "IN_PROGRESS" if incomplete else "BLOCKED_EXTERNAL_EVIDENCE" if blockers else "PASSED"
    report = {"status": status, "milestone": "M11", "milestone_status": "PASSED" if status == "PASSED" else "IN_PROGRESS",
              "next_milestone_started": False, "engine_sha256": engine_hash,
              "key_functional": {"status": functional_status, "failures": failures, "incomplete": incomplete},
              "strict_golden": strict_golden, "blockers": blockers, "cpu": cpu, "pipeline_native": native,
              "production_gbv": production, "production_blocked": production_blocked, "editor_fresh_golden": editor_golden,
              "performance": {"status": "DEFERRED_D036", "full_frozen_matrix_rerun": False,
                              "note": "Historical M0 thresholds and FAIL remain; no performance acceptance claim"},
              "failures": failures, "incomplete": incomplete}
    (root / "validation-summary.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return report


if __name__ == "__main__":
    raise SystemExit(Summarize(Path(sys.argv[1]))["status"] != "PASSED")
