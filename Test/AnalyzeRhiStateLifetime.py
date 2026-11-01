"""Check real native destruction, resident counts and unchanged queue validation evidence."""
import csv
import json
import sys
from pathlib import Path


def Analyze(directory):
    result = json.loads((directory / "result.json").read_text())
    rows = list(csv.DictReader((directory / "lifetime-churn.csv").open()))
    checks = list(csv.DictReader((directory / "lifetime.csv").open()))
    resize = list(csv.DictReader((directory / "async-resize.csv").open()))
    expected = {"LIFE-01", "LIFE-02-recording", "LIFE-02-inflight", "LIFE-02-gate", "LIFE-02-retired", "LIFE-03-held",
                "LIFE-03-replaced", "LIFE-03-rewrap", "LIFE-03-final", "LIFE-05-external-pending", "LIFE-05-external-retired", "LIFE-04",
                "LIFE-invalid-id", "LIFE-collect-pending", "LIFE-collect-fence", "LIFE-late-notification", "LIFE-02-before-cancel", "LIFE-02-canceled"}
    failures = []
    if result["status"] != "PASS" or result["validation"]["errors"]:
        failures.append("Runtime/D3D12 validation failed")
    checkpoints = [count for count in (1000, 10000, 100000) if count <= result["iterations"]]
    if (result["iterations"] not in (10000, 100000) or {row["test"] for row in checks} != expected
            or len(checks) != len(expected) + len(checkpoints) - 1 or any(row["passed"] != "1" for row in checks)):
        failures.append("Missing or failed lifetime branches")
    if [int(row["created"]) for row in rows] != checkpoints:
        failures.append("Missing requested real native churn checkpoints")
    for row in rows:
        if not (int(row["active"]) == int(row["pending"]) == 0 and int(row["state_entries"]) == int(row["resident"])
                and int(row["retired"]) >= int(row["created"]) and int(row["completed"]) >= int(row["submitted"])):
            failures.append("Historical state entries remain after native release and GPU drain")
    if len(resize) != 4:
        failures.append("Missing pending-readback/Resize coverage")
    for row in resize:
        if not (int(row["blocked_completed"]) < int(row["submitted"]) <= int(row["completed"])
                and int(row["pixels_checked"]) == int(row["old_width"]) * int(row["old_height"])):
            failures.append("Resize Fence/pixel oracle failed")
    summary = dict(case_id="STATE-LIFETIME", status="FAIL" if failures else "PASS", failures=failures, checkpoints=rows)
    (directory / "numeric_analysis.json").write_text(json.dumps(summary, indent=2))
    print(json.dumps(summary))
    return bool(failures)


if __name__ == "__main__":
    raise SystemExit(Analyze(Path(sys.argv[1])))
