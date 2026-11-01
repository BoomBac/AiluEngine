"""Check differential traces, fixed-touched complexity and actual concurrent submissions."""
import csv
import json
import math
import statistics
import sys
from pathlib import Path


def Percentile(values, fraction):
    ordered = sorted(values)
    position = (len(ordered) - 1) * fraction
    left = math.floor(position)
    return ordered[left] + (ordered[math.ceil(position)] - ordered[left]) * (position - left)


def Analyze(directory):
    result = json.loads((directory / "result.json").read_text())
    failures = []
    if result["status"] != "PASS" or result["validation"]["errors"]:
        failures.append("Runtime/D3D12 validation failed")
    if result["case_id"] == "STATE-SUBMIT-FAILURE":
        finding = json.loads((directory / "submission-failure.json").read_text())
        if finding != dict(before_execute_rejected=True, retry_passed=True, after_execute_stopped=True,
                           unfenced_recording_pinned=True, gpu_words_checked=64):
            failures.append("Missing pre-execute retry / unfenced GPU execution / stop evidence")
        report = dict(case_id=result["case_id"], status="FAIL" if failures else "PASS", failures=failures, evidence=finding)
    else:
        rows = list(csv.DictReader((directory / "overlay-differential.csv").open()))
        names = {row["test"] for row in rows}
        if (len(rows) != 133 or names != {"empty", "random", "repeat-100", "large-256", "two-recorders", "discard"}
                or sum(row["test"] == "random" for row in rows) != 128):
            failures.append("Missing empty/random/100-repeat/large-batch/two-recorder/discard coverage")
        for row in rows:
            if row["passed"] != "1" or int(row["touched"]) != int(row["overlay_entries"]):
                failures.append("Barrier/final-state/delta cardinality differed")
        concurrent = json.loads((directory / "concurrent-submit.json").read_text())
        if not (concurrent["workers"] == 2 and concurrent["completed"] == concurrent["submits"] == concurrent["touches"] == 64
                and concurrent["new_states"] == 1 and concurrent["transitions"] >= 1
                and concurrent["last_fence"] - concurrent["first_fence"] == 64 and concurrent["completed_fence"] >= concurrent["last_fence"]):
            failures.append("Actual concurrent queue requests lost submissions/touches/Fences")
        samples = list(csv.DictReader((directory / "overlay-timing.csv").open()))
        expected = {(history, touched, trial) for history in (4, 16, 1000, 10000) for touched in (1, 4) for trial in range(3)}
        groups = {}
        for row in samples:
            key = tuple(int(row[name]) for name in ("history", "touched", "round"))
            groups.setdefault(key, []).append(row)
            if (int(row["overlay_entries"]) != int(row["touched"]) or int(row["new_states"]) != 0
                    or not all(math.isfinite(float(row[name])) and float(row[name]) >= 0
                               for name in ("full_copy_ms", "full_submit_ms", "overlay_submit_ms"))):
                failures.append("Overlay scaled with untouched history or invalid timing")
        if set(groups) != expected or any(len(group) != 100 or {int(row["sample"]) for row in group} != set(range(100)) for group in groups.values()):
            failures.append("Missing three trials / 100 post-warmup samples per load")
        summaries = []
        for key, group in sorted(groups.items()):
            item = dict(zip(("history", "touched", "round"), key))
            for metric in ("full_copy_ms", "full_submit_ms", "overlay_submit_ms"):
                values = [float(row[metric]) for row in group]
                item[metric] = dict(p50=statistics.median(values), p95=Percentile(values, .95), maximum=max(values))
            summaries.append(item)
        report = dict(case_id=result["case_id"], status="FAIL" if failures else "PASS", failures=failures,
                      differential_cases=len(rows), timing_samples=len(samples), concurrent=concurrent, timing=summaries)
    (directory / "numeric_analysis.json").write_text(json.dumps(report, indent=2))
    print(json.dumps(report))
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(Analyze(Path(sys.argv[1])))
