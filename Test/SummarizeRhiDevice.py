"""Summarize M13 correctness evidence without promoting missing environment/UI checks to passes."""
import argparse
import hashlib
import json
from pathlib import Path


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--engine", type=Path, required=True)
    args = parser.parse_args()
    failures, runs = [], []
    engine_hash = hashlib.sha256(args.engine.read_bytes()).hexdigest().upper()
    required = ["device-debug-05", "device-gbv-05"]
    required += [name + "-04-gbv" for name in (
        "cmd-worker", "buffer-readback", "cmd-resize-stop", "state-overlay", "state-submit-failure", "desc-worker", "state-lifetime")]
    for name in required:
        directory = args.root / name
        try:
            result = read_json(directory / "result.json")
            run = read_json(directory / "run-summary.json")
            validation = result["validation"]
            if result["status"] != "PASS" or run["ExitCode"] != 0 or run["TimedOut"]:
                failures.append(f"{name}: failed/timeout")
            if validation["errors"] != 0 or not validation["complete_message_evidence"]:
                failures.append(f"{name}: incomplete or failing debug evidence")
            if run["EngineSHA256"] != engine_hash:
                failures.append(f"{name}: engine version mismatch")
            if any(not item["Unchanged"] for item in read_json(directory / "workspace-integrity.json")):
                failures.append(f"{name}: workspace changed")
            runs.append({"directory": name, "case_id": result["case_id"], "status": result["status"], "validation": validation})
            if name.startswith("device-"):
                device = read_json(directory / "device-integration.json")
                if device["result"] != "PASS" or device["checks"] < 350 or device["words_checked"] < 384:
                    failures.append(f"{name}: insufficient device checks/data oracle")
                if device["texture_boundary_cases"] < 7 or device["window_cycles"] < 18 or device["resizes"] < 36:
                    failures.append(f"{name}: missing texture/window boundaries")
                if max(device["handle_final"], device["handle_peak"]) > device["handle_baseline"] + 4:
                    failures.append(f"{name}: unbounded window handles")
                if not device["async_compile_exercised"]:
                    failures.append(f"{name}: asynchronous compile not exercised")
        except (OSError, KeyError, ValueError, TypeError) as error:
            failures.append(f"{name}: {error}")

    try:
        cpu = read_json(args.root / "cpu-final04" / "cpu-summary.json")
        if len(cpu) != 5 or any(item["exit_code"] != 0 for item in cpu):
            failures.append("CPU regression failed/incomplete")
        if "errors=0" not in (args.root / "cpu-final04" / "headers.log").read_text(encoding="utf-8-sig"):
            failures.append("public header dependency check failed")
    except (OSError, ValueError, KeyError) as error:
        failures.append(f"CPU evidence: {error}")

    native_runs = []
    for mode in ("debug", "gbv"):
        try:
            result = read_json(args.root / f"native-queue-05-{mode}" / "result.json")
            if result["status"] != "PASS" or result["checks"] < 13 or result["failures"] or result["debug_errors"] or result["runtime_failed"]:
                failures.append(f"native queue {mode}: failing/incomplete evidence")
            if result["gbv"] != (mode == "gbv"):
                failures.append(f"native queue {mode}: validation mode mismatch")
            native_runs.append({"mode": mode, **result})
        except (OSError, ValueError, KeyError) as error:
            failures.append(f"native queue {mode}: {error}")

    blockers = [
        "BND-08: no supported-DXR hardware run; unsupported-device gate is covered, not a substitute for real AS/DispatchRays",
        "BND-05: actual PIX/RenderDoc capture and Editor menu interaction are unverified",
        "DEV-04/BND-06: hidden multiwindow churn is covered; visible Editor/focus/background acceptance is separate",
    ]
    editor = None
    try:
        editor = read_json(args.root / "editor-05" / "run-summary.json")
        if editor["EngineSHA256"] != engine_hash:
            failures.append("Editor engine version mismatch")
        if any(not item["Restored"] for item in read_json(args.root / "editor-05" / "workspace-integrity.json")):
            failures.append("Editor workspace restoration failed")
        if editor["ExitCode"] != 0 or not editor["Screenshot"]:
            blockers.append("Actual Editor run failed or has no presented screenshot; see editor-05 logs/crash evidence")
            log = args.root / "editor-05" / "FileAppender_log.txt"
            if log.exists():
                for line in log.read_text(encoding="utf-8-sig", errors="replace").splitlines():
                    if "Editor execution failed:" in line:
                        blockers.append(line.split("Editor execution failed:", 1)[1].strip())
    except (OSError, ValueError, KeyError) as error:
        blockers.append(f"Actual Editor evidence incomplete: {error}")
    summary = {
        "milestone": "M13", "status": "FAIL" if failures else "BLOCKED_BY_REMAINING_ACCEPTANCE",
        "engine_sha256": engine_hash, "failures": failures, "blockers": blockers, "runs": runs, "native_runs": native_runs, "editor": editor,
        "performance": "DEFERRED_D036_KEY_CORRECTNESS_ONLY_NOT_MEASURED_PASS",
        "m14_started": False,
    }
    (args.root / "validation-summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=2), encoding="utf-8")
    print(summary["status"], "failures=", len(failures), "blockers=", len(blockers))
    for failure in failures:
        print("FAIL", failure)
    return 1 if failures else 2


if __name__ == "__main__":
    raise SystemExit(main())
