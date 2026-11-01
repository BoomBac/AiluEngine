"""Freeze M0 submit p50/p95 noise bounds before M3 sampling, then compare the same workloads."""
import argparse
import csv
import hashlib
import json
import statistics
from pathlib import Path

kGroups = {"empty_editor": "perf-empty", "raster_3d": "perf-3d", "compute_65_pass": "perf-compute", "resize_churn_65_pass": "perf-resize"}
kMetrics = ("submit_cpu_ms", "queue_resolve_cpu_ms")


def Percentile(values, fraction):
    values = sorted(values)
    position = (len(values) - 1) * fraction
    first = int(position)
    return values[first] + (values[min(first + 1, len(values) - 1)] - values[first]) * (position - first)


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def BaseSamples(root, prefix):
    groups = {}
    for trial in range(1, 4):
        directory = root / (prefix + str(trial))
        result = ReadJson(directory / "result.json")
        if result["status"] != "BASELINE" or result["validation"]["errors"]:
            raise ValueError("Invalid BASE-07 run: " + str(directory))
        rows = list(csv.DictReader((directory / "submit-samples.csv").open()))
        if len(rows) != 400:
            raise ValueError("BASE-07 needs four groups of 100 post-warmup samples")
        for history in (1000, 10000):
            for touched in (1, 4):
                selected = [row for row in rows if int(row["history_resources"]) == history and int(row["touched"]) == touched]
                if len(selected) != 100 or {int(row["sample"]) for row in selected} != set(range(100)):
                    raise ValueError("Incomplete fixed-touched sample group")
                if "unique_touched" in selected[0] and any(int(row["unique_touched"]) != touched or int(row["new_states"]) for row in selected):
                    raise ValueError("Unique touched count/new state cardinality mismatch")
                for metric in kMetrics:
                    column = "resolve_cpu_ms" if metric == "queue_resolve_cpu_ms" else metric
                    values = [float(row[column]) for row in selected]
                    for scope, value in (("p50", statistics.median(values)), ("p95", Percentile(values, .95))):
                        groups.setdefault((f"base07-{history}-{touched}", metric, scope), []).append(value)
    return groups


def Freeze(root):
    original = ReadJson(root / "performance-summary.json")
    if original["status"] != "PASS":
        raise ValueError("M0 baseline did not pass")
    rows = []
    for group in kGroups:
        frozen = original["groups"][group]
        reports = [ReadJson(root / name / "performance-analysis.json") for name in frozen["runs"]]
        for metric in kMetrics:
            for scope in ("p50", "p95"):
                values = [report["metrics"][metric][scope] for report in reports]
                upper = frozen["metrics"][metric]["upper_limit"] if scope == "p50" else max(values) + max(values) - min(values)
                rows.append(dict(workload=group, metric=metric, scope=scope, baseline_runs=values,
                                 baseline_median=statistics.median(values), upper_limit=upper))
    for (workload, metric, scope), values in sorted(BaseSamples(root, "final-base-07-").items()):
        rows.append(dict(workload=workload, metric=metric, scope=scope, baseline_runs=values,
                         baseline_median=statistics.median(values), upper_limit=max(values) + max(values) - min(values)))
    return dict(baseline=str(root), original_sha256=hashlib.sha256((root / "performance-summary.json").read_bytes()).hexdigest(),
                rule="Keep existing frozen p50 limits; derive previously unlisted p95/BASE-07 limits from M0 max + observed three-run range, before sampling M3",
                limitations="Debug, serialized queue timing (not GPU busy); BASE-07 profiler configuration differs historically; no randomized A/B attribution",
                comparisons=rows)


def Compare(baseline, candidate, freeze_only):
    frozen = Freeze(baseline)
    path = candidate / "submit-baseline.json"
    if path.exists():
        if ReadJson(path) != frozen:
            raise ValueError("Previously frozen M3 submit bounds changed")
    else:
        path.write_text(json.dumps(frozen, indent=2))
    if freeze_only:
        print(json.dumps(dict(status="FROZEN", comparisons=len(frozen["comparisons"]), path=str(path))))
        return 0
    values = BaseSamples(candidate, "final-base-07-")
    for group, prefix in kGroups.items():
        reports = [ReadJson(candidate / "formal" / (prefix + "-" + suffix) / "performance-analysis.json") for suffix in ("01", "02", "03")]
        if any(report["status"] != "PASS" or report["samples"] != 120 for report in reports):
            raise ValueError("Missing or invalid scene performance samples")
        for metric in kMetrics:
            for scope in ("p50", "p95"):
                values[group, metric, scope] = [report["metrics"][metric][scope] for report in reports]
    rows = []
    for bound in frozen["comparisons"]:
        measured = values[bound["workload"], bound["metric"], bound["scope"]]
        median = statistics.median(measured)
        rows.append(dict(workload=bound["workload"], metric=bound["metric"], scope=bound["scope"], baseline_median=bound["baseline_median"],
                         upper_limit=bound["upper_limit"], run_1=measured[0], run_2=measured[1], run_3=measured[2], median=median,
                         passed=median <= bound["upper_limit"]))
    report = dict(status="PASS" if all(row["passed"] for row in rows) else "FAIL", comparisons=rows, rule=frozen["rule"], limitations=frozen["limitations"])
    (candidate / "submit-performance-comparison.json").write_text(json.dumps(report, indent=2))
    with (candidate / "submit-performance-comparison.csv").open("w", newline="") as output:
        writer = csv.DictWriter(output, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    print(json.dumps(dict(status=report["status"], failures=[row for row in rows if not row["passed"]])))
    return int(report["status"] != "PASS")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("baseline", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("--freeze-only", action="store_true")
    arguments = parser.parse_args()
    raise SystemExit(Compare(arguments.baseline, arguments.candidate, arguments.freeze_only))
