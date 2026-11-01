"""Verify M9 evidence without treating deferred performance or capture transport as correctness acceptance."""
import csv
import hashlib
import json
import re
import sys
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Summarize(root, baseline):
    failures = []

    def Check(condition, name):
        if not condition:
            failures.append(name)

    manifest = ReadJson(root / "delivery-manifest.json")
    engine_hash = manifest["engine_sha256"]
    Check((root / "build-debug-final.exit").read_text().strip() == "0", "final full Debug build")
    types = (root / "cpu-types.log").read_text(encoding="utf-8-sig")
    match = re.search(r"PASS checks=(\d+) failures=0\b", types)
    Check(match is not None and int(match[1]) >= 253, "public types and invalid combinations")
    native = {}
    for mode in ("debug", "gbv"):
        directory = root / ("native-mipmap-" + mode)
        result, run = ReadJson(directory / "result.json"), ReadJson(directory / "run-summary.json")
        tests = (directory / "tests.log").read_text().splitlines()
        Check(result["status"] == "PASS" and result["failures"] == result["debug_errors"] == 0 and
              not result["runtime_failed"] and result["gbv"] == (mode == "gbv") and result["gpu_cases"] > 0,
              "native " + mode)
        Check(len(tests) == result["checks"] and all(line.startswith("PASS ") for line in tests), "native assertion completeness " + mode)
        Check(set(result["coverage"]) == {f"VIEW-{index:02}" for index in range(1, 9)}, "native VIEW coverage " + mode)
        Check(run["ExitCode"] == 0 and not run["TimedOut"] and run["EngineSHA256"] == engine_hash, "native binary identity " + mode)
        native[mode] = result
    expected = {"VIEW-INTEGRATION", "TEXTURE-INTEGRATION", "TEXTURE-CPU", "RG-UAV", "RESIZE-CHURN", "CMD-WORKER",
                "DESC-IMGUI", "DESC-BINDLESS", "BUFFER-DYNAMIC", "BASE-01", "FRAME-POOL"}
    suite = ReadJson(root / "final-functional-suite.json")
    Check(len(suite) == len(expected) and {entry["Case"] for entry in suite} == expected, "production regression coverage")
    for entry in suite:
        directory = Path(entry["Directory"])
        result, run = ReadJson(directory / "result.json"), ReadJson(directory / "run-summary.json")
        Check(entry["ExitCode"] == run["ExitCode"] == 0 and not run["TimedOut"] and result["status"] == "PASS" and
              result["validation"]["errors"] == 0 and result["validation"]["gpu_based_validation"], entry["Case"])
        Check(run["EngineSHA256"] == manifest["suite_engine_sha256"], "production binary identity " + entry["Case"])
        Check(all(row["Unchanged"] for row in ReadJson(directory / "workspace-integrity.json")), "workspace " + entry["Case"])
        if entry["Case"] == "VIEW-INTEGRATION":
            integration = ReadJson(directory / "view-integration.json")
            with (directory / "view-integration.csv").open() as stream:
                rows = list(csv.DictReader(stream))
            Check(integration["status"] == "PASS" and integration["checks"] == len(rows) and len(rows) >= 266 and
                  all(row["result"] == "PASS" and int(row["check"]) == index + 1 for index, row in enumerate(rows)),
                  "production View assertions")
            Check(integration["threads_per_resource"] == 8 and integration["concurrent_hits_per_resource"] == 1024 and
                  integration["gated_recreates"] >= 3 and integration["gpu_cases"] >= 4 and integration["native_retired"],
                  "actual view concurrency/Fence/native retirement")
            Check(set(integration["coverage"]) == {f"VIEW-{index:02}" for index in range(9, 13)}, "production VIEW coverage")
            Check(sum("same descriptor cache slot without unbounded entries" in row["case"] for row in rows) == 32 and
                  sum("advances slot generation and invalidates preceding handle" in row["case"] for row in rows) == 32,
                  "32 counter recreations keep cache bounded and invalidate handles")
        elif entry["Case"] != "BUFFER-DYNAMIC":
            Check(ReadJson(directory / "numeric_analysis.json")["status"] == "PASS", "numeric oracle " + entry["Case"])
        else:
            Check(ReadJson(directory / "buffer-dynamic.json")["status"] == "PASS", "immutable Upload and dynamic buffer regression")
    delta_dir = root / "delta-view-gbv"
    delta_run, delta_result = ReadJson(delta_dir / "run-summary.json"), ReadJson(delta_dir / "result.json")
    delta = ReadJson(delta_dir / "view-integration.json")
    with (delta_dir / "view-integration.csv").open() as stream:
        delta_rows = list(csv.DictReader(stream))
    Check(delta_run["ExitCode"] == 0 and not delta_run["TimedOut"] and delta_run["EngineSHA256"] == engine_hash and
          delta_result["status"] == delta["status"] == "PASS" and delta_result["validation"]["errors"] == 0 and
          delta_result["validation"]["gpu_based_validation"] and delta["checks"] == len(delta_rows) and delta["checks"] >= 266 and
          all(row["result"] == "PASS" for row in delta_rows), "final complete View/Fence integration")
    Check(all(row["Unchanged"] for row in ReadJson(delta_dir / "workspace-integrity.json")), "delta integration restoration")
    mip_dir = root / "mipmap-green-gbv"
    mip, mip_run, mip_result = ReadJson(mip_dir / "view-mipmap.json"), ReadJson(mip_dir / "run-summary.json"), ReadJson(mip_dir / "result.json")
    with (mip_dir / "view-mipmap.csv").open() as stream:
        mip_rows = list(csv.DictReader(stream))
    verified_mips = [row for row in mip_rows if row["kind"] != "undispatched-existing-floor-policy"]
    Check(mip_run["ExitCode"] == 0 and not mip_run["TimedOut"] and mip_run["EngineSHA256"] == engine_hash and
          mip_result["status"] == mip["status"] == "PASS" and mip_result["validation"]["errors"] == 0 and
          mip_result["validation"]["gpu_based_validation"] and mip["checks"] >= 81 and mip["cases"] == 8 and
          mip["numerically_verified_generated_mips"] == 17 and mip["verified_texels"] == 2445094 and
          mip["undispatched_tail_mips"] == 10 and len(verified_mips) == 25 and all(row["result"] == "PASS" and
          int(row["completed"]) >= int(row["submitted"]) for row in verified_mips), "final mipgen adapter and independent GPU oracle")
    Check(all(row["Unchanged"] for row in ReadJson(mip_dir / "workspace-integrity.json")), "mipgen restoration")
    red_dir = root / "mipmap-red-gbv"
    red, red_run = ReadJson(red_dir / "result.json"), ReadJson(red_dir / "run-summary.json")
    Check(red["status"] == "FAIL" and red_run["ExitCode"] != 0 and not red_run["TimedOut"] and
          red_run["EngineSHA256"] == manifest["suite_engine_sha256"], "old DLL reproduces missing mip selector regression")
    Check((root / "build-mipmap-02.exit").read_text().strip() == "0", "mipgen Debug/Player and smoke build")
    editor_dir = root / "editor-delivery-3d"
    editor, golden = ReadJson(editor_dir / "run-summary.json"), ReadJson(editor_dir / "performance-analysis.json")
    Check(editor["ExitCode"] == 0 and not editor["TimedOut"] and editor["ForegroundVerified"] and editor["Screenshot"] and
          editor["ScreenshotForegroundBefore"] and editor["ScreenshotForegroundAfter"], "actual Editor presentation")
    Check(editor["EngineSHA256"] == engine_hash, "Editor binary identity")
    Check(golden["status"] == "PASS" and golden["golden"] == ReadJson(baseline / "performance-analysis.json")["golden"],
          "strict M0 3D native golden payload")
    Check(all(row["Restored"] for row in ReadJson(editor_dir / "workspace-integrity.json")), "Editor workspace restoration")
    log = (editor_dir / "FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
    Check(not any(marker in log for marker in ("D3D12 debug layer immediate: severity=0", "D3D12 debug layer immediate: severity=1", "ASSERT FAILED")),
          "Editor native validation")
    Check(manifest["remaining_task_processes"] == 0, "task process cleanup")
    Check(hashlib.sha256(Path(manifest["engine_binary"]).read_bytes()).hexdigest().upper() == engine_hash, "current Engine binary")
    for relative, digest in manifest["source_files"].items():
        Check(hashlib.sha256((Path(manifest["repository"]) / relative).read_bytes()).hexdigest().upper() == digest, "source " + relative)
    report = dict(status="FAIL" if failures else "PASSED", milestone="M9", next_milestone_started=False, engine_sha256=engine_hash,
                  cpu_checks=int(match[1]) if match else 0, native=native, production_gbv=len(suite),
                  suite_engine_sha256=manifest["suite_engine_sha256"], final_view_checks=delta["checks"], mipmap=mip,
                  editor_golden=golden["golden"], performance="Deferred by D036; no full performance comparison claimed", failures=failures)
    (root / "validation-summary.json").write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))
    return bool(failures)


if __name__ == "__main__":
    sys.exit(Summarize(Path(sys.argv[1]), Path(sys.argv[2])))
