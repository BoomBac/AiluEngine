"""Independently check UPLOAD-PAGE native evidence and all compute CBV sentinel words."""
import argparse
from array import array
import csv
import json
from pathlib import Path
import sys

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
    expected_counts = {"cases": 8, "guard_allocations": 2048, "concurrent_allocations": 4096,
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
    large = page['large_upload']
    expected_large_counts = {'current_retire_released_bytes': 6291712, 'completed_released_bytes': 3146240,
                             'payload_bytes_checked': 12583680, 'payload_cases': 4}
    if any(large.get(key) != count for key, count in expected_large_counts.items()):
        raise ValueError('Incomplete large upload/release byte counters')
    if any(large.get(key) is not True for key in ('open_retained', 'closed_retained', 'inflight_retained', 'idle_released',
                                                'cancel_released', 'started_retained', 'drained_retained', 'small_preserved')):
        raise ValueError('A large upload completion/abandonment boundary is missing')
    expected_large_cases = {'generic_current_a': (3145728, 3145728), 'generic_current_b': (3145984, 3145984),
                            'command_completed': (3146240, 0xC0810000), 'started_unfenced': (3145728, 0xC0820000)}
    with (directory / 'page-large-payloads.csv').open(encoding='utf-8-sig', newline='') as source:
        payloads = list(csv.DictReader(source))
    if len(payloads) != len(expected_large_cases) or {row['case'] for row in payloads} != set(expected_large_cases):
        raise ValueError('Missing or duplicate full large payload cases')
    for row in payloads:
        byte_count, identity = expected_large_cases[row['case']]
        words = array('I', (identity ^ ((index * 997) & 0xffffffff) for index in range(byte_count // 4)))
        if sys.byteorder != 'little':
            words.byteswap()
        expected_hash = 14695981039346656037
        for value in words.tobytes():
            expected_hash = ((expected_hash ^ value) * 1099511628211) & 0xffffffffffffffff
        if (int(row['bytes']) != byte_count or int(row['seed']) != identity or int(row['expected_fnv64']) != expected_hash or
                int(row['actual_fnv64']) != expected_hash or int(row['first_word']) != identity or
                int(row['last_word']) != identity ^ (((byte_count // 4 - 1) * 997) & 0xffffffff)):
            raise ValueError('Large payload byte range, seed or complete checksum mismatch: ' + row['case'])
    return {"status": "PASS", "directory": str(directory), "gpu_words_checked": len(rows), "max_integer_error": 0,
            "large_payload_cases_checked": len(payloads), "large_payload_bytes_checked": large['payload_bytes_checked'],
            "gpu_based_validation": validation["gpu_based_validation"], "page": page,
            "executable_sha256": run["ExecutableSHA256"], "engine_sha256": run["EngineSHA256"],
            "scope": "Six compute root-CBV outputs plus four complete large payload fingerprints and actual Fence/abandonment/reuse/shutdown reports"}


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
