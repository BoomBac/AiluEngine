"""Aggregate final M10 evidence without relabelling earlier failures or deferred M0 performance comparisons."""
import hashlib
import json
import re
import sys
from pathlib import Path

sys.dont_write_bytecode = True
from AnalyzeRhiBinding import Analyze
from AnalyzeRhiGraphicsUav import AnalyzeGraphicsUav
from AnalyzeRhiBindingLibrary import AnalyzeBindingLibrary


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest().upper()


def Summarize(root, baseline):
    failures = []

    def Check(condition, description):
        if not condition:
            failures.append(description)

    manifest = ReadJson(root / "delivery-manifest.json")
    engine_hash = manifest["engine_sha256"].upper()
    repository = Path(manifest["repository"])
    Check(manifest["configuration"] == "Debug" and manifest["profiler"] == "ON", "Debug profiler configuration")
    Check((root / manifest.get("debug_build_exit", "build-debug-final.exit")).read_text().strip() == "0", "final complete Debug build")
    cpu = (root / manifest.get("cpu_types_log", "cpu-types-final.log")).read_text(encoding="utf-8-sig")
    match = re.search(r"PASS checks=(\d+) failures=0\b", cpu)
    Check(match is not None and int(match[1]) >= 149, "public binding contract CPU assertions")
    native = {}
    for mode in ("debug", "gbv"):
        directory = root / manifest.get("binding_runs", {}).get(mode, "binding-final-" + mode)
        result, run = ReadJson(directory / "result.json"), ReadJson(directory / "run-summary.json")
        analysis = Analyze(directory)
        Check(analysis["status"] == "PASS" and not analysis["failures"], "complete binding assertions " + mode)
        Check(result["validation"]["gpu_based_validation"] == (mode == "gbv"), "native validation mode " + mode)
        Check(run["EngineSHA256"].upper() == engine_hash, "binding binary identity " + mode)
        native[mode] = analysis

    suite = ReadJson(root / "final-functional-suite.json")
    cases = {entry["Case"] for entry in suite}
    required = {"DESC-BINDLESS", "DESC-IMGUI", "VIEW-INTEGRATION", "RG-UAV", "CMD-WORKER", "BUFFER-DYNAMIC", "BIND-GRAPHICS-UAV", "BIND-LIBRARY"}
    Check(len(cases) == len(suite) and required <= cases, "critical production regression coverage")
    for entry in suite:
        directory = Path(entry["Directory"])
        run, result = ReadJson(directory / "run-summary.json"), ReadJson(directory / "result.json")
        Check(entry["ExitCode"] == run["ExitCode"] == 0 and not run["TimedOut"] and result["status"] == "PASS",
              "production run " + entry["Case"])
        Check(result["case_id"] == entry["Case"] and result["validation"]["errors"] == 0 and
              result["validation"]["debug_layer"] and result["validation"]["gpu_based_validation"], "production Debug/GBV " + entry["Case"])
        Check(run["EngineSHA256"].upper() == engine_hash, "production final binary " + entry["Case"])
        Check(all(row["Unchanged"] for row in ReadJson(directory / "workspace-integrity.json")), "production workspace " + entry["Case"])
        if entry["Case"] == "BIND-GRAPHICS-UAV":
            Check(AnalyzeGraphicsUav(directory)["status"] == "PASS", "graphics storage adapter independent 2D/3D/color oracles")
        if entry["Case"] == "BIND-LIBRARY":
            Check(AnalyzeBindingLibrary(directory)["status"] == "PASS", "actual DXC library owner filtering and strict ray bindings")
        numeric = directory / "numeric_analysis.json"
        if numeric.exists():
            Check(ReadJson(numeric)["status"] == "PASS", "production independent numeric oracle " + entry["Case"])
        for name in ("view-integration.json", "buffer-dynamic.json", "buffer-readback.json"):
            detail = directory / name
            if detail.exists():
                Check(ReadJson(detail)["status"] == "PASS", "production assertion detail " + entry["Case"])

    cook_directory = root / manifest.get("shader_cook_run", "shader-cook-delivery")
    cook = ReadJson(cook_directory / "run-summary.json")
    Check(cook["ExitCode"] == 0 and cook["EngineSHA256"].upper() == engine_hash, "Shader cook regression on final Engine binary")
    Check("ShaderCookSmoke PASS" in (cook_directory / "stdout.log").read_text(encoding="utf-8-sig", errors="replace"),
          "Shader cook package/artifact assertions passed")

    editor_directory = root / manifest.get("editor_run", "editor-delivery-3d")
    editor = ReadJson(editor_directory / "run-summary.json")
    editor_analysis = ReadJson(editor_directory / "performance-analysis.json")
    Check(editor["ExitCode"] == 0 and not editor["TimedOut"] and editor["ForegroundVerified"] and editor["Screenshot"] and
          editor["ScreenshotForegroundBefore"] and editor["ScreenshotForegroundAfter"], "actual foreground Editor presentation")
    Check(editor["EngineSHA256"].upper() == engine_hash, "Editor binary identity")
    Check(editor_analysis["status"] == "PASS" and editor_analysis["golden"] == ReadJson(baseline / "performance-analysis.json")["golden"],
          "strict M0 3D native golden payload")
    Check((editor_directory / "editor-presented.png").is_file() and bool(manifest["editor_visual_review"]), "actual Editor visual review evidence")
    editor_integrity = ReadJson(editor_directory / "workspace-integrity.json")
    Check(len(editor_integrity) == 9 and all(row["Restored"] for row in editor_integrity), "Editor nine-file workspace restoration")
    editor_log = (editor_directory / "FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
    Check(not re.search(r"D3D12 debug layer immediate: severity=[01]|ASSERT FAILED|device removal detected", editor_log, re.IGNORECASE),
          "Editor native validation")

    dxr_directory = root / "editor-runtime" / "dxr-state-session"
    dxr, dxr_run = ReadJson(dxr_directory / "numeric_analysis.json"), ReadJson(dxr_directory / "run-summary.json")
    Check(dxr["status"] == "PASS" and not dxr["failures"] and dxr["native_frames"] == 12 and len(dxr["frames"]) == 12,
          "actual DXR/Compute/DXR native numerical outputs")
    Check(dxr_run["NodeExit"] == dxr_run["EditorExit"] == 0 and not dxr_run["ForcedStop"] and dxr_run["RenderThread"],
          "real render worker and graceful DXR shutdown")
    Check(dxr_run["EngineSHA256"].upper() == engine_hash, "DXR binary identity")
    Check(all(row["Restored"] for row in ReadJson(dxr_directory / "workspace-integrity.json")), "DXR workspace/runtime restoration")
    Check(ReadJson(dxr_directory / "original_settings.json") == ReadJson(dxr_directory / "restored_settings.json"), "DXR render settings restored")
    Check(bool(manifest["dxr_visual_review"]), "DXR display/native visual review recorded")

    initial, final = ReadJson(root / "initial-workspace.json"), ReadJson(root / "final-workspace.json")
    Check(len(initial) == len(final) == 9, "initial and final protected-file inventory")
    initial_map, final_map = {row["Path"]: row for row in initial}, {row["Path"]: row for row in final}
    Check(initial_map == final_map, "nine protected files match exact starting hashes")
    for relative, entry in initial_map.items():
        path = repository / relative
        Check(path.exists() == entry["Existed"] and (Digest(path) if path.exists() else None) == entry["SHA256"], "current protected file " + relative)
    runtime = ReadJson(root / "final-runtime-state.json")
    Check(runtime["remaining_task_processes"] == manifest["remaining_task_processes"] == 0, "task process cleanup")
    Check(manifest["protected_files_restored"] == 9, "restoration count")
    Check(Digest(Path(manifest["engine_binary"])) == engine_hash, "current Engine binary")
    Check(len(manifest["source_files"]) >= 10, "source manifest completeness")
    for relative, digest in manifest["source_files"].items():
        Check(Digest(repository / relative) == digest.upper(), "source identity " + relative)
    report = {
        "status": "FAIL" if failures else "PASSED", "milestone": "M10", "next_milestone_started": False,
        "engine_sha256": engine_hash, "cpu_checks": int(match[1]) if match else 0,
        "binding": native, "production_gbv": sorted(cases), "editor_golden": editor_analysis["golden"],
        "shader_cook_run": str(cook_directory),
        "dxr_native_frames": dxr["native_frames"],
        "performance": "Deferred by D036; 1025-draw bounded descriptor observations retained; full M0 timing/heap matrix not rerun",
        "failures": failures,
    }
    (root / "validation-summary.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(Summarize(Path(sys.argv[1]), Path(sys.argv[2])))
