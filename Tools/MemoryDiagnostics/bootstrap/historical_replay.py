"""Recompute the four independent November 25 investigations from local evidence."""

import argparse
import bisect
import csv
import importlib.util
import json
import re
import shutil
import subprocess
import sys
from collections import Counter
from pathlib import Path, PureWindowsPath

sys.dont_write_bytecode = True

kMiB = 1024 ** 2
kBaseline = Path("heap-reconcile/tracy-on-demand-63s.vmmap.csv")
kFrozen = Path("heap-accounting/frozen")
kWddm = Path("writecombine/vad-origin-140525")
kPrivate = Path("writecombine/private-rw-origin-142358")
kAddress = re.compile(r"[a-f0-9]{16}", re.IGNORECASE)


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def ReadRows(path):
    with path.open(encoding="utf-8-sig", newline="") as file:
        yield from csv.DictReader(file)


def Require(condition, reason):
    if not condition:
        raise ValueError(reason)


def VmmapBytes(cell):
    return int(cell.replace(",", "") or 0) * 1024


def ReplayVmmap(path):
    fields = {"commit": 2, "private": 3, "working_set": 4}
    rows, write_combine = {}, Counter()
    pid, detail = None, False
    with path.open(encoding="utf-8-sig", newline="") as file:
        for row in csv.reader(file):
            if not row:
                continue
            if row[0] == "PID:":
                pid = int(row[1])
            if row[0] == "Address":
                detail = True
                continue
            if not detail and len(row) > 8 and row[0] not in ("Type", "Free"):
                rows[row[0]] = {key: VmmapBytes(row[index]) for key, index in fields.items()}
            if detail and len(row) > 12 and kAddress.fullmatch(row[0]) and row[1] == "Private Data" and "WriteCombine" in row[11]:
                write_combine.update({key: VmmapBytes(row[index + 1]) for key, index in fields.items()})
    Require(pid is not None and "Total" in rows and "Private Data" in rows, f"Incomplete VMMap CSV: {path}")
    total = rows.pop("Total")
    for key in fields:
        Require(sum(row[key] for row in rows.values()) == total[key], f"VMMap summary does not reconcile: {key}")
    private = rows.pop("Private Data")
    Require(all(write_combine[key] <= private[key] for key in fields), "WriteCombine exceeds Private Data")
    rows["WriteCombine"] = {key: write_combine[key] for key in fields}
    rows["Other Private Data"] = {key: private[key] - write_combine[key] for key in fields}
    return {"pid": pid, "total_bytes": total, "classes_bytes": rows}


def ModuleOwner(pc_list, images, starts, allocators):
    for pc in pc_list:
        index = bisect.bisect_right(starts, pc - 1) - 1
        if index >= 0:
            base, size, name = images[index]
            if pc - 1 < base + size:
                module = PureWindowsPath(name).name.lower()
                if module not in allocators:
                    return module
    return "(OS/CRT only)"


def ReplayHeap(root):
    frozen = root / kFrozen
    path = frozen / "recover_missing_stacks.py"
    spec = importlib.util.spec_from_file_location("historic_heap", path)
    historic = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(historic)
    accounting = ReadJson(frozen / "heap-accounting-frozen.json")
    heap = int(accounting["heap_base"], 16)
    totals, blocks = historic.ACCOUNT.read_frozen(frozen / "cdb-full-walk.txt", heap)
    before_path = frozen / "before-dump.umdh.txt"
    before, stacks = historic.load_umdh_blocks(before_path, heap)
    after, _ = historic.load_umdh_blocks(frozen / "after-dump.umdh.txt", heap)
    after = set(after)
    images, _, _ = historic.UMDH.parse_umdh(before_path)
    image_starts = [image[0] for image in images]
    allocators = historic.UMDH.ALLOCATOR_MODULES
    regular = sorted(row for row in blocks if row[3] != "lfh")
    starts = [row[0] for row in regular]
    covered, markers, calibration = set(), set(), Counter()
    modules = Counter()
    memory = historic.MinidumpMemory(frozen / "editor.dmp")
    for address, requested, overhead, trace in before:
        if (address, requested, overhead, trace) not in after:
            continue
        index = bisect.bisect_right(starts, address) - 1
        if index < 0 or index in covered:
            continue
        start, size, block_requested, kind = regular[index]
        if not start <= address < start + size or requested != block_requested or size != requested + overhead:
            continue
        covered.add(index)
        stack = tuple(stacks[trace])
        modules[ModuleOwner(stack, images, image_starts, allocators)] += requested
        record = memory.stack_record(start + (0x40 if kind == "virtual" else 0x10))
        if record is not None and stack and record[1][:len(stack)] == stack:
            calibration[kind] += 1
            markers.add(record[1][0])
    direct = accounting["common_before_after_umdh_matched_to_dump"]
    Require(len(covered) == direct["matched_count"] and sum(modules.values()) == direct["matched_requested"], "UMDH/frozen join differs")
    Require(sum(calibration.values()) * 100 >= len(covered) * 98, "Stack layout calibration below 98%")
    missing_bytes = missing_count = recovered_bytes = 0
    candidates = [row for row in blocks if row[3] == "lfh"]
    candidates.extend(row for index, row in enumerate(regular) if index not in covered)
    seen_stacks = {}
    for address, _, requested, kind in candidates:
        record = memory.stack_record(address + (0x40 if kind == "virtual" else 0x10))
        if record is None or record[1][0] not in markers:
            missing_bytes += requested
            missing_count += 1
            continue
        stack = record[1]
        if stack not in seen_stacks:
            seen_stacks[stack] = ModuleOwner(stack, images, image_starts, allocators)
        modules[seen_stacks[stack]] += requested
        recovered_bytes += requested
    coverage = ReadJson(frozen / "recovered-missing/coverage.json")
    Require(recovered_bytes == coverage["recovered_bytes"], "Recovered payload differs")
    Require((missing_bytes, missing_count) == tuple(sum(item[key] for item in coverage["unrecovered"].values())
                                                  for key in ("live_bytes", "live_blocks")), "Missing stack counts differ")
    live = sum(modules.values()) + missing_bytes
    free = totals["nt_free"] + totals["lfh_free"]
    kinds = ("nt", "lfh", "virtual")
    overhead = sum(totals[f"{kind}_busy_overhead"] for kind in kinds) + totals["structural_remainder"]
    Require(live == sum(totals[f"{kind}_requested"] for kind in kinds) and live + free + overhead == totals["commit"],
            "Frozen heap does not reconcile")
    adjacent = historic.ACCOUNT.vmmap_heap1(frozen / "frozen-adjacent.vmmap.csv", heap)
    Require(adjacent == accounting["vmmap_adjacent_commit"], "Adjacent VMMap commit differs from the archive")
    return {"commit_bytes": totals["commit"], "live_bytes": live, "free_bytes": free, "overhead_bytes": overhead,
            "vmmap_adjacent_delta_bytes": totals["commit"] - adjacent,
            "recovered_bytes": recovered_bytes, "missing_bytes": missing_bytes, "missing_blocks": missing_count,
            "top_modules_bytes": dict(modules.most_common(5))}


def ReplayWddm(root, out):
    source = root / kWddm
    staging = out / "wddm-replay"
    stage = staging / "continued"
    stage.mkdir(parents=True, exist_ok=True)
    (staging / "run").mkdir(exist_ok=True)
    shutil.copyfile(source / "run/attribute_vads.py", staging / "run/attribute_vads.py")
    for name in ("attribute_spans.py", "capture.json", "trace.log", "same-pid.vmmap.csv"):
        shutil.copyfile(source / "continued" / name, stage / name)
    subprocess.run([sys.executable, "-B", str(stage / "attribute_spans.py")], check=True, capture_output=True, text=True)
    summary = ReadJson(stage / "summary.json")
    Require(summary == ReadJson(source / "continued/summary.json"), "WDDM replay differs from archived summary")
    rows = list(ReadRows(stage / "live-commit-spans.csv"))
    missed = {row["base"] for row in ReadRows(stage / "region-origins.csv") if not row["prior_match"]}
    classified = Counter()
    for row in rows:
        if row["region_base"] not in missed:
            continue
        engine = row["engine"]
        for match, label in (("ShadowSystem::ShadowSystem", "shadow"), ("FrameResource::GetScenePrimitive", "primitive_and_gi"),
                             ("D3DTexture3D::UploadImpl", "texture_3d")):
            if match in engine:
                classified[label] += int(row["bytes"])
                break
        else:
            classified["other_engine" if engine else "driver_only"] += int(row["bytes"])
    Require(sum(classified.values()) == int(summary["unmatched_by_original_trace"]["commit_mib"] * kMiB), "WDDM owner partition differs")
    return {"commit_bytes": int(summary["committed_mib"] * kMiB), "working_set_bytes": int(summary["working_set_mib"] * kMiB),
            "original_unmatched_subset_bytes": sum(classified.values()),
            "subset_working_set_bytes": int(summary["unmatched_by_original_trace"]["ws_mib"] * kMiB),
            "subset_origin_bytes": dict(classified), "mismatch_bytes": int(summary["total_disagreement_mib"] * kMiB)}


def ReconcileRw(rows, base, report):
    total, stages = 0, Counter()
    for row in rows:
        before, after, added = (int(row[key]) for key in ("committed_before", "committed_after", "added_bytes"))
        Require(row["base"].lower() == base and total == before and after - before == added, "Read/write commit chronology differs")
        total = after
        stages[row["stage"]] += added
    Require(total == report["commit"] and len(rows) > 0, "Read/write commit differs from VMMap")
    return {**report, "events": len(rows), "origin_bytes": dict(stages),
            "queue_bytes": sum(n for name, n in stages.items() if "queue" in name.lower())}


def ReplayPrivate(root):
    folder = root / kPrivate
    rows = list(ReadRows(folder / "target-commit-origins.csv"))
    base = rows[0]["base"].lower()
    with (folder / "same-pid.vmmap.csv").open(encoding="utf-8-sig", newline="") as file:
        region, = (row for row in csv.reader(file) if len(row) > 12 and row[0].lower() == base and row[1] == "Private Data")
    values = {key: VmmapBytes(region[index]) for key, index in (("reserve", 2), ("commit", 3), ("working_set", 5))}
    trace = (folder / "trace.log").read_text(encoding="utf-8", errors="replace")
    lock = re.search(rf"\bWC_LOCK2 {base} ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+)", trace)
    Require(lock is not None, "Private Data address absent from Lock2")
    handle, device, thread = lock.groups()
    Require(re.search(rf"\bRW_CREATE {thread} {device} [0-9a-f]+ 1 {handle}\b", trace) is not None, "Lock2 handle has no CreateAllocation match")
    for row in rows:
        Require(re.search(rf"\bWC_VAD \d+ {row['sequence']} [0-9a-f]+ {base} [0-9a-f]+ {row['committed_before']} "
                          rf"{row['committed_after']} \d+ CreateAllocation\.return", trace) is not None, "Private Data row absent from raw trace")
    return ReconcileRw(rows, base, values)


def WriteReport(out, results):
    def mib(value):
        return f"{value / kMiB:.3f}"

    vm, heap, wddm, rw = (results[name] for name in ("baseline_vmmap", "frozen_heap", "wddm_replay", "private_rw"))
    lines = ["# Historical memory replay", "", "Rows compare independent samples. Byte values are preserved in `historical_replay.json`.", "",
             "## VMMap baseline", "", f"Source `{kBaseline.as_posix()}`. PID {vm['pid']}.", "",
             "| Class | Commit MiB | Private MiB | Working set MiB |", "|---|---:|---:|---:|"]
    for name, values in [("Total", vm["total_bytes"]), *vm["classes_bytes"].items()]:
        lines.append(f"| {name} | {mib(values['commit'])} | {mib(values['private'])} | {mib(values['working_set'])} |")
    lines.extend(["", "## Frozen Heap ID 1", "", f"Inputs under `{kFrozen.as_posix()}`.", "",
                  f"Commit {mib(heap['commit_bytes'])} MiB, live {mib(heap['live_bytes'])} MiB, free {mib(heap['free_bytes'])} MiB, "
                  f"overhead {mib(heap['overhead_bytes'])} MiB. Unrecovered stack payload {heap['missing_bytes']} bytes in {heap['missing_blocks']} blocks. "
                  f"The adjacent VMMap heap figure differs by {heap['vmmap_adjacent_delta_bytes']} bytes.", "",
                  "| Module | Live MiB |", "|---|---:|"])
    lines.extend(f"| `{name}` | {mib(value)} |" for name, value in heap["top_modules_bytes"].items())
    lines.extend(["", "## WriteCombine", "", f"Replayed exact VMMap and debugger trace from `{kWddm.as_posix()}/continued`.", "",
                  f"{mib(wddm['commit_bytes'])} MiB committed, {mib(wddm['working_set_bytes'])} MiB resident, "
                  f"region mismatch {wddm['mismatch_bytes']} bytes. The formerly unmatched {mib(wddm['original_unmatched_subset_bytes'])} MiB "
                  f"is a subset with zero working set.", "", "| Owner in subset | MiB |", "|---|---:|"])
    lines.extend(f"| {label} | {mib(value)} |" for label, value in wddm["subset_origin_bytes"].items())
    lines.extend(["", "## Ordinary Private Data", "", f"Replayed `Lock2` address and `CreateAllocation` deltas from `{kPrivate.as_posix()}`.", "",
                  f"{mib(rw['commit'])} MiB committed and resident, {rw['events']} commit events, {mib(rw['queue_bytes'])} MiB under queue creation. "
                  "This trace addresses one allocation base. The remaining ordinary Private Data is outside this attribution.", ""])
    (out / "historical_replay.md").write_text("\n".join(lines), encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--evidence-root", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    root, out = args.evidence_root.resolve(), args.out.resolve()
    Require(not out.is_relative_to(root), "Output must be outside the read-only evidence root")
    out.mkdir(parents=True, exist_ok=True)
    results = {"baseline_vmmap": ReplayVmmap(root / kBaseline), "frozen_heap": ReplayHeap(root),
               "wddm_replay": ReplayWddm(root, out), "private_rw": ReplayPrivate(root)}
    (out / "historical_replay.json").write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")
    WriteReport(out, results)
    print(out / "historical_replay.md")


if __name__ == "__main__":
    main()
