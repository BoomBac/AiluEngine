"""Check M2 ordered native barriers independently of queue/local tracker state."""
import csv
import json
import sys
from pathlib import Path


def Analyze(directory):
    result = json.loads((directory / "result.json").read_text())
    cases = list(csv.DictReader((directory / "state-cases.csv").open()))
    trace = list(csv.DictReader((directory / "ordered-barriers.csv").open()))
    required = {"ST01", "ST02", "ST01-native", "ST02-native", "ST03-local-wide", "ST03-read-chain", "ST04", "ST05-partial", "ST05-other-mip", "ST05-full",
                "ST05-partial-then-full", "ST05-full-then-partial", "ST05-partial-entry", "ST06", "ST07", "ST08", "ST09-resource", "ST09-global",
                "ST09-aliasing", "ST10", "ST-HEAPS", "ST-BUFFER-OWNED", "ST-STATE-INVALID-FIRST", "ST-STATE-INVALID-SATISFIED", "ST-AS"}
    failures = []
    if {row["test"] for row in cases} != required or len(cases) != len(required) or any(row["passed"] != "1" for row in cases):
        failures.append("Missing, duplicate or failed state case")
    if result["status"] != "PASS" or result["validation"]["errors"] or not result["validation"]["debug_layer"]:
        failures.append("Runtime/debug layer failed")
    if not trace or any(row["before"] != row["oracle_before"] or row["matches"] != "1" for row in trace):
        failures.append("Native StateBefore differs from physical oracle")
    for test in ("ST01", "ST02"):
        pairs = [(int(row["before"]), int(row["after"])) for row in trace if row["test"] == test]
        if pairs != [(2755, 128), (128, 8)]:
            failures.append(f"{test}: wrong exact-boundary/local sequence {pairs}")
    analysis = dict(status="FAIL" if failures else "PASS", cases=len(cases), transition_subresources=len(trace),
                    gpu_based_validation=result["validation"]["gpu_based_validation"], failures=failures)
    (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
    print(json.dumps(analysis))
    return bool(failures)


if __name__ == "__main__":
    sys.exit(Analyze(Path(sys.argv[1])))
