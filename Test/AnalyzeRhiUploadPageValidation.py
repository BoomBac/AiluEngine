"""Independently check UPLOAD-PAGE native evidence and all compute CBV sentinel words."""
import argparse
import csv
import json
from pathlib import Path

kSeeds = {"early_record_A": 0xB2001000, "reverse_submit_B": 0xB2002000, "wrapper_old": 0xB2003000,
          "wrapper_new": 0xB2004000, "pre_execute_retry": 0xB2007000, "after_execute_failure": 0xB2008000}


def Read(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Analyze(directory):
    result, run, page = (Read(directory / name) for name in ("result.json", "run-summary.json", "page-summary.json"))
    validation = result["validation"]
    if result["case_id"] != "UPLOAD-PAGE" or result["status"] != "PASS" or run["ExitCode"] != 0 or run["TimedOut"]:
        raise ValueError("Native case/process failed or timed out")
    if not validation["complete_message_evidence"] or validation["errors"] != 0 or not validation["debug_layer"]:
        raise ValueError("Incomplete or failed Debug evidence through teardown")
    if not all(row["Unchanged"] for row in Read(directory / "workspace-integrity.json")):
        raise ValueError("Protected workspace changed")
    expected_counts = {"cases": 7, "guard_allocations": 2048, "concurrent_allocations": 4096,
                       "released_large_bytes": 2097152, "gpu_words": 384, "injected_allocation_failures": 3}
    if page["status"] != "PASS" or any(page.get(key) != count for key, count in expected_counts.items()):
        raise ValueError("Incomplete page workload counters")
    if not (page["blocked_completed"] < page["gated_first"] < page["gated_last"]):
        raise ValueError("Real blocked/submitted Fence ordering invalid")
    if not page["reused_after_completion"] or not page["unfenced_pinned_before_shutdown"] or not Read(directory / "page-shutdown.json")["lease_expired"]:
        raise ValueError("Missing exact reuse, unfenced pin or normal shutdown expiration")
    with (directory / "page-gpu-words.csv").open(encoding="utf-8-sig", newline="") as source:
        rows = list(csv.DictReader(source))
    if len(rows) != 384:
        raise ValueError("Incomplete GPU word payload")
    seen = set()
    for row in rows:
        label, word = row["case"], int(row["word"])
        if label not in kSeeds or not 0 <= word < 64 or (label, word) in seen:
            raise ValueError("Unknown/duplicate GPU sample")
        expected = kSeeds[label] + word
        if int(row["actual"]) != expected or int(row["expected"]) != expected:
            raise ValueError(f"{label} word{word}: actual={row['actual']} expected={expected}")
        seen.add((label, word))
    if len(seen) != len(kSeeds) * 64:
        raise ValueError("Missing GPU case/word")
    return {"status": "PASS", "directory": str(directory), "gpu_words_checked": len(rows), "max_integer_error": 0,
            "gpu_based_validation": validation["gpu_based_validation"], "page": page,
            "executable_sha256": run["ExecutableSHA256"], "engine_sha256": run["EngineSHA256"],
            "scope": "Independent fixed CPU sentinel oracle, six compute root-CBV outputs, actual Fence/reuse/shutdown reports"}


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        result = Analyze(args.directory.resolve(strict=True))
    except (OSError, ValueError, KeyError, TypeError) as error:
        result = {"status": "FAIL", "error": str(error)}
    payload = json.dumps(result, indent=2)
    print(payload)
    if args.output:
        args.output.write_text(payload + "\n", encoding="utf-8")
    return 0 if result["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(Main())
