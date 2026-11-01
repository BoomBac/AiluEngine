"""Close M8 only from actual build exits, CPU/native checks, production GBV and one Editor golden regression."""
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

    for name in ("build-focused-06", "build-resize-tests", "build-debug-resize-final"):
        Check((root / (name + ".exit")).read_text().strip() == "0", name)
    for name, count in (("types", 222), ("legacy", 119)):
        text = (root / ("cpu-delivery-" + name + ".log")).read_text(encoding="utf-8-sig")
        Check(re.search(rf"checks={count} failures=0\b", text) is not None, "CPU " + name)
    native = {}
    for mode in ("debug", "gbv"):
        directory = root / ("native-delivery-" + mode)
        result = ReadJson(directory / "result.json")
        lines = (directory / "tests.log").read_text().splitlines()
        Check(result["status"] == "PASS" and result["checks"] == 2136 and result["gpu_cases"] == 160 and
              result["failures"] == result["debug_errors"] == 0 and not result["runtime_failed"] and
              result["gbv"] == (mode == "gbv"), "native " + mode)
        Check(len(lines) == result["checks"] and all(line.startswith("PASS ") for line in lines), "native complete checks " + mode)
        native[mode] = result
    expected = {"BUFFER-DYNAMIC", "BUFFER-READBACK", "BUFFER-POOL", "FRAME-POOL", "RG-UAV", "BASE-01",
                "DESC-BINDLESS", "CMD-WORKER", "RESIZE-CHURN"}
    suite = ReadJson(root / "final-functional-suite.json")
    Check(len(suite) == len(expected) and {entry["Case"] for entry in suite} == expected, "production suite coverage")
    engine_hashes = set()
    for entry in suite:
        directory = Path(entry["Directory"])
        result = ReadJson(directory / "result.json")
        run = ReadJson(directory / "run-summary.json")
        Check(entry["ExitCode"] == run["ExitCode"] == 0 and not run["TimedOut"] and result["status"] == "PASS" and
              result["validation"]["errors"] == 0 and result["validation"]["gpu_based_validation"], entry["Case"])
        engine_hashes.add(run["EngineSHA256"])
        Check(all(row["Unchanged"] for row in ReadJson(directory / "workspace-integrity.json")), "workspace " + entry["Case"])
        if entry["Case"].startswith("BUFFER-"):
            name, count = {"BUFFER-DYNAMIC": ("buffer-dynamic.csv", 46), "BUFFER-READBACK": ("buffer-readback.csv", 190),
                           "BUFFER-POOL": ("buffer-pool-observations.csv", 39)}[entry["Case"]]
            with (directory / name).open() as stream:
                rows = list(csv.DictReader(stream))
            Check(len(rows) == count and all(row["result"] == "PASS" and int(row.get("checks", index + 1)) == index + 1
                                            for index, row in enumerate(rows)), "independent buffer assertions " + entry["Case"])
        else:
            Check(ReadJson(directory / "numeric_analysis.json")["status"] == "PASS", "numeric oracle " + entry["Case"])
    pool = ReadJson(root / "final-pool-gbv/buffer-pool-summary.json")
    Check(pool["slot_wait_observed"] and pool["blocked_completed"] < pool["submitted"] <= pool["completed_on_slot_return"] and
          pool["forced_hash"] == 17 and pool["gpu_words"] == 64 and pool["gpu_constant_byte"] == 165, "real slot Fence and payload")
    dynamic = ReadJson(root / "final-dynamic-gbv/buffer-dynamic.json")
    Check(dynamic["status"] == "PASS" and dynamic["gated_rebuilds"] == 2, "dynamic actual native retirement")
    editor_dir = root / "editor-3d-critical"
    editor = ReadJson(editor_dir / "run-summary.json")
    golden = ReadJson(editor_dir / "performance-analysis.json")
    old_golden = ReadJson(baseline / "performance-analysis.json")
    Check(editor["ExitCode"] == 0 and not editor["TimedOut"] and editor["ForegroundVerified"] and editor["Screenshot"] and
          editor["ScreenshotForegroundBefore"] and editor["ScreenshotForegroundAfter"], "actual Editor presentation")
    Check(golden["status"] == "PASS" and golden["golden"] == old_golden["golden"], "strict M0 Editor golden payload")
    Check(all(row["Restored"] for row in ReadJson(editor_dir / "workspace-integrity.json")), "Editor restoration")
    manifest = ReadJson(root / "delivery-manifest.json")
    Check(engine_hashes == {manifest["suite_engine_sha256"]}, "nine-case suite has one exact Engine DLL")
    delta_dir = root / "delta-dynamic-gbv"
    delta_run = ReadJson(delta_dir / "run-summary.json")
    delta_result = ReadJson(delta_dir / "result.json")
    delta = ReadJson(delta_dir / "buffer-dynamic.json")
    with (delta_dir / "buffer-dynamic.csv").open() as stream:
        delta_rows = list(csv.DictReader(stream))
    Check(delta_result["status"] == delta["status"] == "PASS" and delta_run["ExitCode"] == 0 and not delta_run["TimedOut"] and
          delta_result["validation"]["errors"] == 0 and delta_result["validation"]["gpu_based_validation"] and
          delta["checks"] == len(delta_rows) and delta["checks"] >= 49 and all(row["result"] == "PASS" for row in delta_rows),
          "final pending Resize increment and full dynamic fixture")
    Check(all(row["Unchanged"] for row in ReadJson(delta_dir / "workspace-integrity.json")), "delta workspace")
    before = (root / "D3DBuffer.before-pending-resize.cpp").read_text(encoding="utf-8")
    after = (Path(manifest["repository"]) / "Engine/Src/RHI/DX12/D3DBuffer.cpp").read_text(encoding="utf-8")
    old_line = "Vector<u8> initial_data(static_cast<size_t>(retained_bytes));"
    new_line = "Vector<u8> initial_data(static_cast<size_t>(new_size) * sizeof(u32));"
    Check(before.count(old_line) == 1 and before.replace(old_line, new_line) == after, "production delta is exactly the verified Resize allocation")
    Check(delta_run["EngineSHA256"] == editor["EngineSHA256"] == manifest["engine_sha256"] and
          manifest["remaining_task_processes"] == 0, "final delta, Editor and process cleanup")
    Check(hashlib.sha256(Path(manifest["engine_binary"]).read_bytes()).hexdigest().upper() == manifest["engine_sha256"], "current Engine binary")
    for relative, digest in manifest["source_files"].items():
        Check(hashlib.sha256((Path(manifest["repository"]) / relative).read_bytes()).hexdigest().upper() == digest, "source " + relative)
    report = dict(status="FAIL" if failures else "PASSED", milestone="M8", next_milestone_started=False,
                  engine_sha256=manifest["engine_sha256"], native=native, production_gbv=len(suite),
                  cpu_checks=dict(types=222, legacy=119), buffer_checks=dict(dynamic=46, dynamic_final=delta["checks"], readback=190, pool=39),
                  editor_golden=golden["golden"], performance="Deferred by D036/D061; no full threshold comparison claimed",
                  failures=failures)
    (root / "validation-summary.json").write_text(json.dumps(report, indent=2))
    print(json.dumps(report, indent=2))
    return bool(failures)


if __name__ == "__main__":
    sys.exit(Summarize(Path(sys.argv[1]), Path(sys.argv[2])))
