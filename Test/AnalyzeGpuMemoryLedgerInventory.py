"""Reconcile exported physical ledger layouts independently of logical wrapper inventory."""
import argparse
import json
import math
from pathlib import Path


def Require(condition, message):
    if not condition:
        raise ValueError(message)


def Analyze(path):
    data = json.loads(Path(path).read_text(encoding="utf-8-sig"))
    summary = data["summary"]
    Require(summary["available"] and not summary["truncated"], "inventory export unavailable or truncated")
    Require(summary["returned_count"] == summary["total_count"] == len(data["gpu_resources"]), "incomplete paged inventory export")
    ledger = data["gpu_memory"]
    Require(ledger["available"] and ledger["details_included"], "complete physical ledger unavailable")
    allocations, heaps = ledger["allocations"], ledger["heaps"]
    ids = {a["allocation_id"] for a in allocations}
    Require(len(ids) == len(allocations) and all(ids), "duplicate or zero native allocation identity")
    heap_ids = {h["heap_id"] for h in heaps}
    Require(len(heap_ids) == len(heaps), "duplicate physical heap identity")
    by_class = {}
    for h in heaps:
        c = by_class.setdefault(h["heap_class"], dict(reserved=0, free=0, live=0, retiring=0, committed=0, largest=0, heaps=0))
        c["reserved"] += h["capacity"]; c["free"] += h["free_bytes"]; c["live"] += h["live_bytes"]; c["retiring"] += h["retiring_bytes"]
        c["largest"] = max(c["largest"], h["largest_free_range"]); c["heaps"] += 1
        Require(h["capacity"] == h["live_bytes"] + h["retiring_bytes"] + h["free_bytes"], "heap byte conservation failed")
        free = h["free_ranges"]
        Require(sum(r["size"] for r in free) == h["free_bytes"] and len(free) == h["free_range_count"], "free interval totals failed")
        Require(max((r["size"] for r in free), default=0) == h["largest_free_range"], "largest free range mismatch")
        if h["free_bytes"]:
            Require(math.isclose(h["fragmentation"], 1 - h["largest_free_range"] / h["free_bytes"], abs_tol=1e-9), "fragmentation mismatch")
        else:
            Require(h["fragmentation"] is None, "full heap fragmentation must be unavailable")
        owned = [a for a in allocations if a["kind"] == "placed" and a["heap_id"] == h["heap_id"]]
        intervals = [(r["offset"], r["size"]) for r in free] + [(a["heap_offset"], a["allocation_size"]) for a in owned]
        cursor, gaps = 0, 0
        for offset, size in sorted(intervals):
            Require(size > 0 and offset >= cursor and offset + size <= h["capacity"], "range overlap or overflow")
            gaps += offset - cursor; cursor = offset + size
        gaps += h["capacity"] - cursor
        Require(gaps <= h["creating_bytes"], "unexplained missing physical range")
        for a in owned:
            Require(a["alignment"] > 0 and a["heap_offset"] % a["alignment"] == 0 and a["heap_capacity"] == h["capacity"], "native placement mismatch")
    for a in allocations:
        Require(a["managed"] and a["kind"] in ("placed", "committed"), "unexpected allocator record")
        if a["kind"] == "placed":
            Require(a["heap_id"] in heap_ids, "placed native missing its heap")
        else:
            c = by_class.setdefault(a["heap_class"], dict(reserved=0, free=0, live=0, retiring=0, committed=0, largest=0, heaps=0))
            c["committed"] += a["allocation_size"]
    class_names = [c["heap_class"] for c in ledger["classes"]]
    Require(len(class_names) == len(set(class_names)) and set(by_class).issubset(class_names), "missing or duplicate ledger class")
    for c in ledger["classes"]:
        expected = by_class.get(c["heap_class"], dict(reserved=0, free=0, live=0, retiring=0, committed=0, largest=0, heaps=0))
        for key, field in (("reserved", "reserved_bytes"), ("free", "free_bytes"), ("live", "live_bytes"),
                           ("retiring", "retiring_bytes"), ("committed", "committed_bytes"), ("largest", "largest_free_range"), ("heaps", "heap_count")):
            Require(expected[key] == c[field], "class aggregate mismatch: " + field)
        if c["creating_count"] == 0:
            records = [a for a in allocations if a["heap_class"] == c["heap_class"]]
            Require(c["committed_count"] == sum(a["kind"] == "committed" for a in records), "committed count mismatch")
            for retiring, field in ((False, "live_allocation_count"), (True, "retiring_allocation_count")):
                Require(c[field] == sum(a["kind"] == "placed" and a["retiring"] == retiring for a in records), "placed count mismatch")
            Require(c["free_range_count"] == sum(h["free_range_count"] for h in heaps if h["heap_class"] == c["heap_class"]), "free count mismatch")
            Require(c["empty_heap_count"] == sum(h["live_bytes"] + h["retiring_bytes"] == 0 for h in heaps
                                                if h["heap_class"] == c["heap_class"]), "empty heap count mismatch")
    Require(ledger["create_attempt_count"] >= ledger["create_success_count"] + ledger["create_failure_count"], "creation counters inconsistent")
    for f in ledger["fallbacks"]:
        matches = [a for a in allocations if a["kind"] == "committed" and a["fallback_reason"] == f["reason"]]
        Require(f["current_managed_count"] == len(matches) and f["current_managed_bytes"] == sum(a["allocation_size"] for a in matches),
                "current committed reason aggregate mismatch")
    managed_rows = [r for r in data.get("gpu_resources", []) if (r.get("allocation") or {}).get("managed")]
    for r in managed_rows:
        a = r["allocation"]
        Require(r["native_allocation_bytes"] == a["allocation_size"], "inventory range size changed into backing capacity")
    native_physical = sum(h["capacity"] for h in heaps) + sum(a["allocation_size"] for a in allocations if a["kind"] == "committed")
    return dict(status="PASS", heaps=len(heaps), managed_natives=len(allocations), inventory_managed_ids=len({r["allocation"]["allocation_id"] for r in managed_rows}),
                managed_backing_bytes=native_physical, inventory_rows=len(data.get("gpu_resources", [])), summary=data.get("summary"),
                note="Logical inventory/summary and ledger may be sampled at different instants; managed ledger layout itself reconciles atomically.")


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument("inventory", type=Path)
    options = parser.parse_args()
    result = Analyze(options.inventory)
    options.inventory.with_name("physical-ledger-analysis.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result))


if __name__ == "__main__":
    Main()
