"""Verify actual DXC mixed-library reflection and the separation of DXR roots from independent Compute entries."""
import csv
import json
import sys
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def ReadCsv(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def AnalyzeBindingLibrary(directory):
    failures = []

    def Check(condition, description):
        if not condition:
            failures.append(description)

    run, result = ReadJson(directory / "run-summary.json"), ReadJson(directory / "result.json")
    detail = ReadJson(directory / "binding-library.json")
    assertions = ReadCsv(directory / "binding-library.csv")
    native = ReadCsv(directory / "binding-library-functions.csv")
    Check(run["ExitCode"] == 0 and not run["TimedOut"], "actual DXC library run completed")
    Check(result["case_id"] == "BIND-LIBRARY" and result["status"] == detail["status"] == "PASS", "library fixture passed")
    Check(result["validation"]["debug_layer"] and result["validation"]["errors"] == 0, "native Debug layer has no errors")
    Check(detail["checks"] == len(assertions) and len(assertions) >= 28 and
          all(row["result"] == "PASS" and int(row["check"]) == index + 1 for index, row in enumerate(assertions)), "complete ordered library assertions")
    compute = [row for row in native if int(row["shader_type"]) == 5 and row["resource"] == "_M10ComputeOnly"]
    ray = [row for row in native if int(row["shader_type"]) == 7]
    Check(compute and all(int(row["register"]) == 0xFFFFFFFF or int(row["space"]) == 0xFFFFFFFF for row in compute),
          "actual standalone Compute owner has unassigned native register sentinel")
    Check(any(row["resource"] == "_M10RayConstants" and int(row["register"]) == 1 and int(row["space"]) == 3 and
              int(row["count"]) == 1 for row in ray), "actual ray constant-buffer register mapping")
    Check(any(row["resource"] == "_M10RayOutput" and int(row["register"]) == 0 and int(row["space"]) == 2 and
              int(row["count"]) == 1 for row in ray), "actual ray output UAV register mapping")
    Check(detail["native_functions"] >= 2 and detail["compute_entry_reflected"] and detail["compute_resource_unregistered"] and
          detail["compute_resource_excluded"] and detail["ray_roots"] == 2 and 0 < detail["ray_layout_hash"] < 1 << 64,
          "portable DXR layout and canonical hash exclude the unrelated Compute owner")
    actual_unregistered_ray = any(row["resource"] == "_M10UnregisteredRay" and
                                  (int(row["register"]) == 0xFFFFFFFF or int(row["space"]) == 0xFFFFFFFF) for row in ray)
    Check(detail["unregistered_ray_observed"] == actual_unregistered_ray and detail["ray_sentinel_rejected"],
          "real ray sentinel behavior is recorded and strict parser rejection remains enabled")
    Check(detail["gpu_dispatches"] == 0, "reflection-only fixture does not claim GPU dispatch validation")
    Check(all(row["Unchanged"] for row in ReadJson(directory / "workspace-integrity.json")), "workspace unchanged")
    for marker in (
        "portable register mapping matches independent ray-only schema",
        "canonical hash excludes unrelated compute entry resources",
        "genuine ray invalid register remains rejected",
        "strict resource parser never accepts a genuine ray/helper invalid register sentinel",
    ):
        Check(any(marker in row["case"] for row in assertions), marker)
    report = {"status": "FAIL" if failures else "PASS", "failures": failures, "checks": len(assertions),
              "native_functions": detail["native_functions"], "compute_resource_excluded": detail["compute_resource_excluded"],
              "unregistered_ray_observed": actual_unregistered_ray, "gpu_dispatches": 0,
              "engine_sha256": run["EngineSHA256"], "gpu_based_validation": result["validation"]["gpu_based_validation"]}
    (directory / "binding-library-analysis.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return report


if __name__ == "__main__":
    raise SystemExit(AnalyzeBindingLibrary(Path(sys.argv[1]))["status"] != "PASS")
