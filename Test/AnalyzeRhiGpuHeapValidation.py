"""Independently reconcile native GPU heap acceptance artifacts (no GPU/API calls)."""
import argparse
import csv
import itertools
import json
from pathlib import Path


def Require(condition, message):
    if not condition:
        raise ValueError(message)


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def ReadRows(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def CheckPayload(directory, filename, count, oracle, index_columns=("index",)):
    values = ReadRows(directory / filename)
    Require(len(values) == count, f"{filename}: missing/extra payload rows")
    seen = set()
    for row in values:
        key = tuple(int(row[column]) for column in index_columns)
        Require(key not in seen, f"{filename}: duplicate payload index {key}")
        Require((len(key) == 1 and 0 <= key[0] < count) or
                (len(key) == 2 and 0 <= key[0] < count // 4 and 0 <= key[1] < 4),
                f"{filename}: payload index outside oracle domain {key}")
        seen.add(key)
        expected = oracle(*key)
        actual = float(row["actual"]) if isinstance(expected, float) else int(row["actual"])
        exported_expected = float(row["expected"]) if isinstance(expected, float) else int(row["expected"])
        Require(exported_expected == expected and actual == expected, f"{filename}: independent sentinel mismatch at {key}")
    return len(values)


def Analyze(directory, gbv):
    result = ReadJson(directory / "result.json")
    run = ReadJson(directory / "run-summary.json")
    fixture = ReadJson(directory / "gpu-heap-results.json")
    Require(run["ExitCode"] == 0 and not run["TimedOut"], "Native process failed or timed out")
    Require(result["status"] == "PASS" and result["build_config"] == "Debug", "Expected Debug native PASS")
    validation = result["validation"]
    Require(validation["debug_layer"] and validation["complete_message_evidence"] and validation["errors"] == 0,
            "Incomplete teardown Debug Layer evidence or native errors")
    Require(validation["gpu_based_validation"] == gbv, "GBV mode differs from expected cohort")
    Require(fixture["status"] == "PASS" and fixture["full_trim_heap_count"] == 0 and fixture["heap_class_count"] == 3,
            "Incomplete heap fixture/Trim result")
    Require(fixture["content_fence"] > 0 and fixture["rtds_fence"] > fixture["content_fence"], "Missing actual GPU submission fences")
    Require(fixture["retirement_checks"] > 0 and fixture["concurrency_checks"] > 0, "Missing retirement/concurrent checks")
    Require(fixture["buffer_word_count"] == 3072 and fixture["texture_pixel_count"] == 32, "GPU payload coverage differs")
    seed = int(result["seed"])
    kUint32Mask = (1 << 32) - 1
    payload_rows = CheckPayload(directory, "gpu-heap-buffer-readback.csv", 3072,
                                 lambda index: (seed * 17 + index * 13) & kUint32Mask)
    payload_rows += CheckPayload(directory, "gpu-heap-survivor-readback.csv", 3072,
                                  lambda index: (seed * 17 + index * 13) & kUint32Mask)
    for suffix, increment in (("a", 31), ("b", 97)):
        payload_rows += CheckPayload(directory, f"gpu-heap-texture-{suffix}-readback.csv", 64,
                                      lambda index, delta=increment: (seed + delta) & 255)
    kClearBytes = (64, 128, 191, 255)
    payload_rows += CheckPayload(directory, "gpu-heap-rtds-color-readback.csv", 64,
                                  lambda pixel, channel: kClearBytes[channel], ("pixel", "channel"))
    payload_rows += CheckPayload(directory, "gpu-heap-rtds-depth-readback.csv", 16,
                                  lambda pixel: 1.0, ("pixel",))
    payload_rows += CheckPayload(directory, "gpu-heap-gated-readback.csv", 16384,
                                  lambda index: seed ^ 0xA37C91)
    payload_rows += CheckPayload(directory, "gpu-heap-reused-readback.csv", 16384,
                                  lambda index: seed ^ 0x51D002)

    allocations = ReadRows(directory / "gpu-heap-observations.csv")
    Require(len(allocations) == 74, "Missing live allocation matrix rows")
    identities, heaps, heap_classes = set(), {}, {}
    for row in allocations:
        allocation_id, heap_id, offset, size, alignment, kind = (int(row[column]) for column in
            ("allocation_id", "heap_id", "offset", "allocation_size", "alignment", "kind"))
        Require(0 < allocation_id < 1 << 64 and allocation_id not in identities and 0 < heap_id < 1 << 64,
                "Duplicate/invalid allocation or backing identity")
        identities.add(allocation_id)
        Require(kind == 0 and alignment > 0 and alignment & (alignment - 1) == 0 and offset % alignment == 0,
                "Expected placed aligned native allocation")
        Require(0 <= offset < 8 * 1024 * 1024 and 0 < size <= 8 * 1024 * 1024 - offset, "Native range exceeds fixture Heap")
        heap_class = "buffer" if row["case"].startswith("buffer") else "texture" if row["case"].startswith("texture") else "rtds"
        Require(heap_classes.setdefault(heap_id, heap_class) == heap_class, "Incompatible Heap Classes share a backing")
        heaps.setdefault(heap_id, []).append((offset, offset + size))
    for heap_id, ranges in heaps.items():
        ordered = sorted(ranges)
        Require(all(left[1] <= right[0] for left, right in itertools.pairwise(ordered)), f"Overlapping live allocations in Heap {heap_id}")
    Require(set(heap_classes.values()) == {"buffer", "texture", "rtds"}, "Missing physical Heap Class")
    return {"status": "PASS", "directory": str(directory), "gbv": gbv, "seed": seed,
            "independent_payload_values": payload_rows, "live_allocation_rows": len(allocations), "live_heap_count": len(heaps),
            "checks": fixture["checks"], "resource_heap_tier": fixture["resource_heap_tier"], "uma": fixture["uma"],
            "adapter_luid_low": fixture["adapter_luid_low"], "adapter_luid_high": fixture["adapter_luid_high"]}


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    parser.add_argument("--gbv", action="store_true")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    try:
        report = Analyze(args.directory, args.gbv)
    except (OSError, ValueError, KeyError, TypeError) as error:
        report = {"status": "FAIL", "error": str(error)}
    text = json.dumps(report, indent=2)
    print(text)
    if args.output:
        args.output.write_text(text + "\n", encoding="utf-8")
    return 0 if report["status"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(Main())