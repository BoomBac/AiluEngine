"""Compare three serialized Debug repetitions and a statistics-off control with frozen M0 bounds."""
import argparse
import csv
import json
import statistics
from pathlib import Path


def Compare(baseline_path, candidate_root):
    baseline = json.loads(baseline_path.read_text(encoding="utf-8-sig"))
    groups = {
        "empty_editor": "perf-empty",
        "raster_3d": "perf-3d",
        "compute_65_pass": "perf-compute",
        "resize_churn_65_pass": "perf-resize",
    }
    failures, rows, results = [], [], {}
    if baseline["status"] != "PASS":
        failures.append("The frozen baseline did not pass")
    for group, prefix in groups.items():
        frozen = baseline["groups"][group]
        names = [prefix + "-" + suffix for suffix in ("01", "02", "03", "off")]
        reports = []
        for index, name in enumerate(names):
            directory = candidate_root / name
            report = json.loads((directory / "performance-analysis.json").read_text(encoding="utf-8-sig"))
            reports.append(report)
            if report["status"] != "PASS" or report["samples"] != 120 or report["warmup"] != frozen["warmup"]:
                failures.append(name + ": incomplete/failed performance analysis")
            if report["statistics_enabled"] != (index < 3):
                failures.append(name + ": incorrect statistics mode")
            if report["golden"]["payload_sha256"] != frozen["golden_sha256"]:
                failures.append(name + ": native golden changed from M0")
            counts = report["metrics"]["pso_compiles_total"]
            if counts and counts["minimum"] != counts["maximum"]:
                failures.append(name + ": PSO compilation continued after warmup")
            checks = json.loads((directory / "workspace-integrity.json").read_text(encoding="utf-8-sig"))
            if not all(row.get("Restored", row.get("Unchanged", False)) for row in checks):
                failures.append(name + ": workspace restoration failed")
            log = (directory / "FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
            if any(marker in log for marker in ("D3D12 debug layer immediate: severity=0", "D3D12 debug layer immediate: severity=1", "ASSERT FAILED")):
                failures.append(name + ": native validation/assertion error")
        comparisons = {}
        for metric, bound in frozen["metrics"].items():
            scope = bound["scope"]
            values = [report["metrics"][metric][scope] for report in reports[:3]]
            measured = statistics.median(values)
            passed = measured <= bound["upper_limit"] + 1e-9
            if not passed:
                failures.append(f"{group}: {metric} {measured} exceeds {bound['upper_limit']}")
            item = dict(group=group, metric=metric, scope=scope, baseline=bound["median"], upper_limit=bound["upper_limit"],
                        run_1=values[0], run_2=values[1], run_3=values[2], median=measured, passed=passed)
            comparisons[metric] = item
            rows.append(item)
        if frozen["cpu_profiler"][0]:
            previous = [item["cpu_render_p50_ms"] for item in frozen["cpu_profiler"]]
            upper = max(previous) + max(previous) - min(previous)
            current = [report["cpu_profiler"]["cpu_render_p50_ms"] for report in reports[:3]]
            measured = statistics.median(current)
            if measured > upper:
                failures.append(f"{group}: profiled Application::Render {measured} exceeds {upper}")
            comparisons["profiled_render"] = dict(runs=current, median=measured, upper_limit=upper, passed=measured <= upper)
        results[group] = dict(runs=names, golden_sha256=reports[0]["golden"]["payload_sha256"], metrics=comparisons)
    result = dict(status="FAIL" if failures else "PASS", baseline=str(baseline_path), groups=results, failures=failures,
                  rule=baseline["freeze_rule"], limitations=baseline["limitations"])
    (candidate_root / "performance-comparison.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    with (candidate_root / "performance-comparison.csv").open("w", newline="", encoding="utf-8") as output:
        writer = csv.DictWriter(output, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    print(json.dumps(dict(status=result["status"], failures=failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate_root", type=Path)
    arguments = parser.parse_args()
    raise SystemExit(Compare(arguments.baseline, arguments.candidate_root))
