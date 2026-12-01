"""Independent heap layout, descriptor-stream and GPU token oracle (standard library only)."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path


def Rows(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def Require(condition, message):
    if not condition:
        raise ValueError(message)


def Quantile(values, q):
    ordered = sorted(values)
    p = (len(ordered) - 1) * q
    lo, hi = math.floor(p), math.ceil(p)
    return ordered[lo] + (ordered[hi] - ordered[lo]) * (p - lo)


def Metric(values):
    Require(values and all(math.isfinite(v) and v >= 0 for v in values), "invalid metric samples")
    return dict(count=len(values), p50=Quantile(values, .5), p95=Quantile(values, .95), minimum=min(values), maximum=max(values))


def CheckRuntime(directory):
    result = json.loads((directory / "result.json").read_text(encoding="utf-8-sig"))
    run = json.loads((directory / "run-summary.json").read_text(encoding="utf-8-sig"))
    Require(result["status"] == "PASS" and result["validation"]["complete_message_evidence"] and result["validation"]["errors"] == 0,
            "incomplete or failed native validation")
    Require(run["ExitCode"] == 0 and not run["TimedOut"], "abnormal process termination")
    integrity = json.loads((directory / "workspace-integrity.json").read_text(encoding="utf-8-sig"))
    Require(all(row["Unchanged"] for row in integrity), "workspace changed")
    pair = directory / "binaries-pair.json"
    if pair.exists():
        binary = json.loads(pair.read_text())
        Require(binary["unchanged"] and binary["before"] == binary["after"], "binaries changed")


def VerifyTelemetry(directory):
    summary = json.loads((directory / "gpu-heap-telemetry.json").read_text())
    Require(summary["status"] == "PASS" and summary["shared_live_resources"] == 20 and summary["concurrent_samples"] > 0,
            "invalid telemetry summary")
    expected = {"known": (20, 0, 1), "notified": (17, 3, 1), "fragmented": (17, 0, 4)}
    for label, (live_count, retiring_count, free_count) in expected.items():
        heaps = Rows(directory / f"{label}-heaps.csv")
        ranges = Rows(directory / f"{label}-ranges.csv")
        Require(len(heaps) == 1, "known 20 resources did not share one heap")
        heap = heaps[0]
        Require(int(heap["capacity"]) == 4 * 1024 * 1024 and int(heap["live"]) == live_count * 65536 and
                int(heap["retiring"]) == retiring_count * 65536 and int(heap["creating"]) == 0, "known byte oracle mismatch")
        placed = [r for r in ranges if r["kind"] == "placed"]
        free = [r for r in ranges if r["kind"] == "free"]
        Require(len(placed) == live_count + retiring_count and len(free) == free_count, "known count oracle mismatch")
        Require(len({r["allocation_id"] for r in placed}) == len(placed), "duplicate allocation identity")
        Require(sum(int(r["retiring"]) for r in placed) == retiring_count, "retirement state oracle mismatch")
        Require(all(not r["retire_fence"] for r in placed), "unobserved fence fabricated")
        cursor = 0
        for row in sorted(ranges, key=lambda r: int(r["offset"])):
            offset, size = int(row["offset"]), int(row["size"])
            Require(offset == cursor and size > 0, "range overlap/hole")
            cursor += size
        Require(cursor == int(heap["capacity"]), "layout capacity mismatch")
        free_bytes = sum(int(r["size"]) for r in free)
        largest = max(int(r["size"]) for r in free)
        Require(free_bytes == int(heap["free"]) and largest == int(heap["largest"]), "free-range aggregation mismatch")
        Require(abs(float(heap["fragmentation"]) - (1 - largest / free_bytes)) <= 1e-5, "fragmentation formula mismatch")
    return dict(status="PASS", independent_layouts=3, shared_resources=20, concurrent_samples=summary["concurrent_samples"])


def VerifyStress(directory):
    summary = json.loads((directory / "gpu-heap-stress.json").read_text())
    rounds, seed, mode = summary["rounds"], summary["seed"], summary["mode"]
    Require(summary["status"] == "PASS" and summary["final_heap_count"] == summary["final_allocation_count"] == 0, "final ledger not empty")
    creates, values, batches = (Rows(directory / name) for name in ("stress-creates.csv", "stress-values.csv", "stress-batches.csv"))
    Require(len(creates) == len(values) == rounds * 192 == summary["resources"] and len(batches) == rounds, "incomplete stress evidence")
    Require(summary["retirement_count"] == rounds * 192, "not every exact native retired")
    state = seed
    def Next():
        nonlocal state
        state ^= (state << 13) & 0xffffffff
        state ^= state >> 17
        state ^= (state << 5) & 0xffffffff
        return state
    ids, by_round, descriptors = set(), {}, []
    for ordinal, row in enumerate(creates):
        round_index, index = divmod(ordinal, 192)
        Require((int(row["round"]), int(row["index"])) == (round_index, index), "descriptor sequence missing or duplicated")
        texture = index >= 128
        width = 32 << (Next() % 5) if texture else 0
        size = width * width * 4 if texture else 4096 + Next() % (1048576 - 4096 + 1)
        Require(int(row["texture"]) == texture and int(row["size"]) == size and int(row["width"]) == int(row["height"]) == width,
                "independent xorshift descriptor oracle mismatch")
        allocation_id = int(row["id"])
        Require(allocation_id > 0 and allocation_id not in ids, "duplicate native identity")
        ids.add(allocation_id)
        Require(row["kind"] == ("placed" if mode == "placed-enabled" else "committed"), "silent unexpected allocation fallback")
        Require(int(row["allocation_size"]) >= size and int(row["offset"]) % 65536 == 0, "invalid allocation requirements")
        descriptors.append([round_index, index, texture, size, width])
        by_round.setdefault(round_index, []).append(row)
    max_shared_allocations = 0
    if mode == "placed-enabled":
        Require(summary["activation_barriers"] == rounds * 192 and summary["peak_reserved_bytes"] > 0, "missing activations/backing")
        for round_index in range(rounds):
            active = by_round[round_index] + by_round.get(round_index - 1, [])
            heaps = {}
            for row in active:
                heaps.setdefault(int(row["heap_id"]), []).append((int(row["offset"]), int(row["allocation_size"])))
            for ranges in heaps.values():
                max_shared_allocations = max(max_shared_allocations, len(ranges))
                cursor = 0
                for offset, size in sorted(ranges):
                    Require(offset >= cursor, "live generation ranges overlap")
                    cursor = offset + size
        Require(max_shared_allocations >= 16, "small-resource fixture did not demonstrate real shared heaps")
    else:
        Require(summary["activation_barriers"] == summary["peak_reserved_bytes"] == 0, "committed control created placed backing")
    seen = set()
    for row in values:
        round_index, index = int(row["round"]), int(row["index"])
        Require(0 <= round_index < rounds and 0 <= index < 192 and (round_index, index) not in seen, "duplicate/missing value identity")
        seen.add((round_index, index))
        expected = (seed ^ ((round_index * 0x9E3779B9) & 0xffffffff) ^ ((index * 0x85EBCA6B) & 0xffffffff)) & 0xffffffff
        Require(int(row["expected"]) == int(row["actual"]) == expected, "independent GPU token oracle mismatch")
    Require({int(r["round"]) for r in batches} == set(range(rounds)), "batch samples missing")
    for row in batches:
        Require(int(row["reserved"]) == int(row["live"]) + int(row["retiring"]) + int(row["free"]), "batch conservation failed")
        Require((int(row["heaps"]) > 0) == (mode == "placed-enabled"), "batch policy mismatch")
    dxgi_samples = []
    for row in batches:
        available = row.get("dxgi_available", "1") == "1"
        if available:
            Require(int(row["dxgi_budget"]) > 0, "available DXGI budget missing")
            dxgi_samples.append(int(row["dxgi_usage"]))
        else:
            Require(row["dxgi_usage"] == row["dxgi_budget"] == "", "unavailable DXGI sample was reported as measured bytes")
    return dict(status="PASS", mode=mode, rounds=rounds, independent_values=len(seen), max_shared_live_allocations=max_shared_allocations,
                descriptor_sha256=hashlib.sha256(json.dumps(descriptors).encode()).hexdigest(),
                create_cpu_ms=Metric([float(r["create_ms"]) for r in creates]),
                submit_cpu_ms=Metric([float(r["submit_ms"]) for r in batches]),
                gpu_batch_ms=Metric([float(r["gpu_ms"]) for r in batches]),
                max_reserved_bytes=max(int(r["reserved"]) for r in batches),
                max_committed_bytes=max(int(r["committed_bytes"]) for r in batches),
                max_dxgi_usage=max(dxgi_samples) if dxgi_samples else None, dxgi_available_samples=len(dxgi_samples),
                peak_reserved_bytes=summary["peak_reserved_bytes"], peak_allocated_bytes=summary["peak_allocated_bytes"])


def VerifyProductionTelemetry(directory):
    summary = json.loads((directory / "production-results.json").read_text())
    allocations = Rows(directory / "production-allocation-records.csv")
    physical = Rows(directory / "production-ledger-ranges.csv")
    heaps = Rows(directory / "production-ledger-heaps.csv")
    inventory = Rows(directory / "production-inventory.csv")
    ledger = {int(r["allocation_id"]): r for r in physical if r["kind"] != "free"}
    Require(len(ledger) == len([r for r in physical if r["kind"] != "free"]), "duplicate managed native ID")
    for row in allocations:
        allocation = ledger.get(int(row["id"]))
        Require(allocation is not None and int(row["size"]) == int(allocation["size"]) and
                int(row["offset"]) == int(allocation["offset"]) and
                {"0": "placed", "1": "committed"}.get(row["kind"]) == allocation["kind"],
                "production native absent from complete physical ledger")
    observed = set()
    for row in inventory:
        if row["managed"] != "1":
            continue
        key = int(row["allocation_id"])
        observed.add(key)
        Require(key in ledger and int(row["allocation_size"]) == int(ledger[key]["size"]), "inventory range size mismatch")
        if row["placed"] == "1":
            heap = next(h for h in heaps if h["heap_id"] == row["heap_id"])
            Require(int(row["heap_capacity"]) == int(heap["capacity"]), "inventory confuses range size with heap capacity")
    counter = next(row for row in allocations if row["name"] == "legacy_counter_native")
    Require(int(counter["id"]) not in observed and int(counter["id"]) in ledger,
            "counter native coverage did not distinguish logical inventory from physical ledger")
    for h in heaps:
        rows = sorted([r for r in physical if r["heap_id"] == h["heap_id"]], key=lambda r: int(r["offset"]))
        cursor = 0
        for row in rows:
            Require(int(row["offset"]) == cursor and int(row["size"]) > 0, "production heap partition overlap/hole")
            cursor += int(row["size"])
        Require(cursor == int(h["capacity"]), "production heap partition incomplete")
    return dict(status="PASS", tested_production_natives=len(allocations), managed_ledger_natives=len(ledger),
                inventory_managed_natives=len(observed), counter_absent_from_logical_inventory=True,
                managed_backing_bytes=sum(int(h["capacity"]) for h in heaps) +
                    sum(int(a["size"]) for a in ledger.values() if a["kind"] == "committed"))


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=Path)
    args = parser.parse_args()
    CheckRuntime(args.directory)
    if (args.directory / "gpu-heap-telemetry.json").exists():
        report = VerifyTelemetry(args.directory)
    elif (args.directory / "production-results.json").exists():
        report = VerifyProductionTelemetry(args.directory)
    else:
        report = VerifyStress(args.directory)
    (args.directory / "independent-m5-analysis.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(json.dumps(report))


if __name__ == "__main__":
    main()
