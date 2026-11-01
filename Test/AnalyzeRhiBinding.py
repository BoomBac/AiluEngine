"""Validate one production binding run; performance comparison and Editor/DXR acceptance remain separate evidence."""
import csv
import json
import sys
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Analyze(directory):
    failures = []

    def Check(condition, description):
        if not condition:
            failures.append(description)

    run = ReadJson(directory / "run-summary.json")
    result = ReadJson(directory / "result.json")
    integration = ReadJson(directory / "binding-integration.json")
    allocation = ReadJson(directory / "binding-allocation.json")
    native_counts = ReadJson(directory / "binding-native-counts.json")
    fullscreen = ReadJson(directory / "binding-fullscreen-input.json")
    proxy = ReadJson(directory / "binding-struct-proxy.json")
    with (directory / "binding-integration.csv").open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    with (directory / "binding-reflection.csv").open(encoding="utf-8-sig", newline="") as stream:
        reflection = list(csv.DictReader(stream))
    with (directory / "binding-gpu-samples.csv").open(encoding="utf-8-sig", newline="") as stream:
        gpu_samples = list(csv.DictReader(stream))
    with (directory / "binding-large-constants.csv").open(encoding="utf-8-sig", newline="") as stream:
        large_samples = list(csv.DictReader(stream))
    with (directory / "binding-struct-proxy.csv").open(encoding="utf-8-sig", newline="") as stream:
        proxy_samples = list(csv.DictReader(stream))
    Check(run["ExitCode"] == 0 and not run["TimedOut"], "run completed successfully")
    Check(result["case_id"] == "BIND-INTEGRATION" and result["status"] == integration["status"] == "PASS", "production fixture passed")
    Check(result["validation"]["debug_layer"] and result["validation"]["errors"] == 0, "native Debug layer has no errors")
    Check(integration["checks"] == len(rows) and len(rows) >= 133, "complete assertion count including struct proxy regression")
    Check(all(row["result"] == "PASS" and int(row["check"]) == index + 1 for index, row in enumerate(rows)), "every assertion passed in order")
    expected = {f"BIND-{index:02}" for index in (1, 2, 3, 4, 5, 6, 7, 9, 10)}
    Check(set(integration["coverage"]) == expected, "integration coverage recorded without claiming DXR/ImGui")
    Check(integration["gpu_cases"] >= 7 and integration["draws"] >= 1027, "actual compute and graphics numeric oracles")
    Check(proxy == {"status": "PASS", "gpu_cases": 1, "constant_buffer_bytes": 32, "binding": 1, "space": 3, "root_preserved": True},
          "same-name reflected struct proxy preserves the external constant-buffer root")
    Check(len(proxy_samples) == 4 and all(int(row["channel"]) == index and
          float(row["actual"]) == float(row["expected"]) == (1.125, 2.25, 3.5, 4.75)[index] for index, row in enumerate(proxy_samples)),
          "independent float4/uint4 typed struct CBV GPU oracle")
    Check(native_counts == {"draws": 1025, "draw_commands": 1025, "dispatches": 1}, "native execution counts confirm all repeated draws and dispatch")
    Check(fullscreen["index_ready"] and fullscreen["vertex_ready"] and fullscreen["gpu_indices"] == [0, 1, 2], "actual fullscreen native geometry is ready and exact")
    Check(len(gpu_samples) == 20 and all(float(row["actual"]) == float(row["expected"]) for row in gpu_samples), "logged independent GPU samples match exactly")
    Check(len(large_samples) == 4 and all(float(row["actual"]) == float(row["expected"]) for row in large_samples), "large external CBV reads complete tail")
    for phase in ("repeated", "typed"):
        with (directory / ("binding-raster-" + phase + ".csv")).open(encoding="utf-8-sig", newline="") as stream:
            raster = list(csv.DictReader(stream))
        Check(len(raster) == 64 and all(float(row["actual"]) == float(row["expected"]) for row in raster), "all independent raster texels " + phase)
    phases = {"compiled-compute", "compiled-graphics", "hydrated-compute", "hydrated-graphics"}
    Check({row["phase"] for row in reflection} == phases and len(reflection) >= 14, "actual compiled and disk-hydrated reflection mapping recorded")
    for pipeline in ("compute", "graphics"):
        fields = ("shader_path", "stage_flags", "type", "count", "register", "space", "root_slot", "kind", "push_offset", "push_size")
        compiled = {tuple(row[field] for field in fields) for row in reflection if row["phase"] == "compiled-" + pipeline}
        hydrated = {tuple(row[field] for field in fields) for row in reflection if row["phase"] == "hydrated-" + pipeline}
        Check(compiled == hydrated, "actual reflection native mapping survives disk hydration " + pipeline)
    Check(integration["concurrent_publications"] >= 256 and integration["gated_fences"] >= 1, "concurrency and actual queue Fence cases")
    Check(all(row["Unchanged"] for row in ReadJson(directory / "workspace-integrity.json")), "workspace files unchanged")
    Check(all(len(run[name]) == 64 for name in ("ExecutableSHA256", "EngineSHA256")), "binary hashes captured")
    Check(all(all(character in "0123456789abcdefABCDEF" for character in run[name]) for name in ("ExecutableSHA256", "EngineSHA256")),
          "binary hashes use SHA256 encoding")
    Check(allocation["draws"] >= 1025 and allocation["dispatches"] >= 1, "repeated actual draws and pipeline switching")
    Check(allocation["descriptor_copies"] <= 8 and allocation["ring_allocations"] <= 8 and allocation["ring_overflow"] == 0,
          "descriptor allocation is bounded independently of draw count")
    Check(allocation["frontend_record_ms"] >= 0 and allocation["m0_performance_comparison"] == "NOT_RUN_D036", "timing recorded with comparison limitation")
    for observation in (
        "compute and graphics hydrate serialized disk artifacts without recompilation",
        "actual typed view sampler and root CBV replace legacy bindings",
        "actual typed graphics view replaces legacy material binding",
        "allocators created across executable and Engine module have unique owner identity",
        "same shader index receives a distinct publication generation",
        "stale typed release cannot retire the replacement publication",
        "native same-type root slot swap rejects despite valid abstract layout",
        "native static sampler palette address tampering rejects",
        "native push constant DWORD mismatch rejects",
        "scalar float setter rejects external tail beyond CPU shadow",
        "explicit full-size external CBV replaces internal CPU-shadow fallback",
    ):
        Check(any(observation in row["case"] for row in rows), observation)
    summary = {
        "status": "FAIL" if failures else "PASS",
        "failures": failures,
        "checks": len(rows),
        "gpu_cases": integration["gpu_cases"],
        "engine_sha256": run["EngineSHA256"],
        "gpu_based_validation": result["validation"]["gpu_based_validation"],
        "allocation": allocation,
        "limitations": ["M0 performance matrix deferred under D036", "DXR/ImGui and Editor visual acceptance require separate evidence"],
    }
    (directory / "binding-analysis.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    return summary


if __name__ == "__main__":
    report = Analyze(Path(sys.argv[1]))
    print(json.dumps(report, indent=2))
    raise SystemExit(report["status"] != "PASS")
