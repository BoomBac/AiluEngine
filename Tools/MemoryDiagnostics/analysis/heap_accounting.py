"""Parse UMDH logs, CDB frozen heap walks, and minidump heap stack records."""

import bisect
import mmap
import re
import struct
from collections import Counter, defaultdict
from pathlib import Path, PureWindowsPath

kUmdhPidRe = re.compile(r"PID=(\d+)", re.IGNORECASE)
kUmdhImageRe = re.compile(r"^//\s+([0-9a-f]+)\s+([0-9a-f]+)\s+(.+)$", re.IGNORECASE)
kUmdhHeapRe = re.compile(r"(Start|End) of data for heap @ ([0-9a-f]+)", re.IGNORECASE)
kUmdhBlockRe = re.compile(r"^([0-9a-f]+) bytes \+ ([0-9a-f]+) at ([0-9a-f]+) by (BackTrace[0-9a-f]+)$", re.IGNORECASE)
kUmdhFrameRe = re.compile(r"^\s+([0-9a-f]{8,16})\s*$", re.IGNORECASE)

kHeapSummaryRe = re.compile(r"^([0-9a-f]{8,})\s+[0-9a-f]+\s+\d+\s+(\d+)\s+\d+\s+(\d+)\s", re.IGNORECASE)
kSegmentStartRe = re.compile(r"\bSegment at ([0-9a-f]{8,})", re.IGNORECASE)
kNtEntryRe = re.compile(r"^\s+([0-9a-f]{8,}):\s+[0-9a-f]+\s+\.\s+([0-9a-f]+)\s+\[([0-9a-f]+)\](.*)$", re.IGNORECASE)
kLfhEntryRe = re.compile(r"^\s+([0-9a-f]{8,}):\s+([0-9a-f]+)\s+-\s+(busy|free)(?:\s+\(([0-9a-f]+)\))?", re.IGNORECASE)
kVirtualEntryRe = re.compile(r"^\s+([0-9a-f]{8,}):\s+([0-9a-f]+)\s+\[commit+ed ([0-9a-f]+), unused ([0-9a-f]+)\]\s+- busy", re.IGNORECASE)
kRequestedRe = re.compile(r"\bbusy\s+\(([0-9a-f]+)\)", re.IGNORECASE)


class MinidumpMemory:
    """Read-only random-access reader for Windows MDMP Memory64List streams."""

    def __init__(self, path):
        self._file = Path(path).open("rb")
        self._data = mmap.mmap(self._file.fileno(), 0, access=mmap.ACCESS_READ)
        try:
            signature, _, stream_count, directory = struct.unpack_from("<4sIII", self._data)
            if signature != b"MDMP":
                raise ValueError("Invalid minidump signature")
            memory64 = [
                rva for index in range(stream_count)
                for kind, _, rva in [struct.unpack_from("<III", self._data, directory + index * 12)]
                if kind == 9
            ]
            if len(memory64) != 1:
                raise ValueError("Expected exactly one Memory64List stream")
            stream = memory64[0]
            count, offset = struct.unpack_from("<QQ", self._data, stream)
            self._ranges = []
            for index in range(count):
                start, size = struct.unpack_from("<QQ", self._data, stream + 16 + index * 16)
                self._ranges.append((start, start + size, offset))
                offset += size
            self._ranges.sort()
            self._starts = [start for start, _, _ in self._ranges]
            if offset > len(self._data):
                raise ValueError("Truncated minidump memory stream")
        except BaseException:
            self.close()
            raise

    def close(self):
        try:
            self._data.close()
        finally:
            self._file.close()

    def __enter__(self):
        return self

    def __exit__(self, *args):
        self.close()

    def Offset(self, address, size):
        index = bisect.bisect_right(self._starts, address) - 1
        if index >= 0:
            start, end, offset = self._ranges[index]
            if address + size <= end:
                return offset + address - start
        return None

    def StackRecord(self, pointer_address):
        offset = self.Offset(pointer_address, 8)
        if offset is None:
            return None
        pointer, = struct.unpack_from("<Q", self._data, offset)
        if not pointer or pointer & 7:
            return None
        header = self.Offset(pointer, 16)
        if header is None:
            return None
        depth, = struct.unpack_from("<I", self._data, header + 12)
        if not 1 <= depth <= 32:
            return None
        full_record = self.Offset(pointer, 16 + depth * 8)
        if full_record is None:
            return None
        return pointer, struct.unpack_from(f"<{depth}Q", self._data, full_record + 16)


def ParseUmdh(path):
    """Parse UMDH output into PID, module descriptors with PDB identities, per-heap blocks, and stacks."""
    path = Path(path)
    pid = None
    modules_by_base = {}
    heaps = {}
    stacks = {}
    active_heap = None
    active_stack = None
    open_heaps = set()
    closed_heaps = set()
    anomalies = []

    with path.open(encoding="utf-8-sig", errors="replace") as file:
        for line in file:
            if pid is None and line.startswith("//") and "PID=" in line:
                if match := kUmdhPidRe.search(line):
                    pid = int(match.group(1))
            if match := kUmdhImageRe.match(line):
                parts = match.group(3).strip().split("*")
                mod_path = parts[0].strip()
                if not mod_path or mod_path.lower() in ("modulename", "module"):
                    continue
                base = int(match.group(1), 16)
                size = int(match.group(2), 16)
                ts = int(parts[1], 16) if len(parts) > 1 and parts[1] else None
                pdb_name = parts[2].strip() if len(parts) > 2 and parts[2] else None
                pdb_guid = parts[3].strip().lower() if len(parts) > 3 and parts[3] else None
                pdb_age = int(parts[4], 16) if len(parts) > 4 and parts[4] else None
                prev = modules_by_base.get(base)
                # UMDH emits both "Loaded modules and symbol info" (with *) and "Loaded modules" (without *); never overwrite PDB identity.
                if prev is None or (pdb_guid is not None and prev.get("pdb_guid") is None):
                    modules_by_base[base] = {
                        "base": base,
                        "size": size,
                        "path": mod_path,
                        "name": PureWindowsPath(mod_path).name.lower(),
                        "timestamp": ts,
                        "pdb_name": pdb_name,
                        "pdb_guid": pdb_guid,
                        "pdb_age": pdb_age,
                    }
            elif match := kUmdhHeapRe.search(line):
                kind = match.group(1).lower()
                heap_base = int(match.group(2), 16)
                if kind == "start":
                    active_heap = heap_base
                    open_heaps.add(heap_base)
                    heaps.setdefault(heap_base, [])
                else:
                    closed_heaps.add(heap_base)
                    active_heap = None
                active_stack = None
            elif active_heap is not None and (match := kUmdhBlockRe.match(line)):
                req, overhead, addr = (int(v, 16) for v in match.groups()[:3])
                trace_id = match.group(4)
                heaps[active_heap].append({
                    "address": addr,
                    "requested_bytes": req,
                    "overhead_bytes": overhead,
                    "slot_bytes": req + overhead,
                    "trace_id": trace_id,
                })
                if trace_id not in stacks:
                    active_stack = []
                    stacks[trace_id] = active_stack
                else:
                    active_stack = None
            elif active_stack is not None and (match := kUmdhFrameRe.match(line)):
                active_stack.append(int(match.group(1), 16))

    modules = sorted(modules_by_base.values(), key=lambda item: item["base"])
    if open_heaps != closed_heaps:
        anomalies.append("unclosed_umdh_heap_section")
    for heap_base, entries in heaps.items():
        seen_addrs = set()
        for entry in entries:
            if entry["address"] in seen_addrs:
                anomalies.append(f"duplicate_umdh_address_heap_{heap_base:#x}")
                break
            seen_addrs.add(entry["address"])

    return {
        "pid": pid,
        "modules": modules,
        "heaps": heaps,
        "stacks": {k: tuple(v) for k, v in stacks.items()},
        "ust_stacks_present": bool(stacks),
        "anomalies": anomalies,
    }


def ParseFrozenWalk(path, heap_base=None, require_complete=True):
    """Parse CDB !heap -s / !heap -hl output into blocks and exact commit accounting."""
    path = Path(path)
    lines = path.read_text(encoding="utf-8-sig", errors="replace").splitlines()
    if require_complete and not any(line.strip() == "quit:" for line in lines):
        raise ValueError(f"Incomplete CDB frozen heap walk (missing quit:): {path}")

    summary_rows = {}
    for line in lines:
        if match := kHeapSummaryRe.match(line):
            addr = int(match.group(1), 16)
            summary_rows.setdefault(addr, {
                "regular_commit_bytes": int(match.group(2)) * 1024,
                "nt_free_from_summary_bytes": int(match.group(3)) * 1024,
            })

    if heap_base is None:
        if not summary_rows:
            raise ValueError(f"No heap summary found in CDB walk: {path}")
        # Select the walked heap matching a segment header or the largest committed heap in summary.
        walked_bases = [int(m.group(1), 16) for line in lines if (m := kSegmentStartRe.search(line))]
        heap_base = next((b for b in walked_bases if b in summary_rows), max(summary_rows, key=lambda b: summary_rows[b]["regular_commit_bytes"]))
    if heap_base not in summary_rows:
        raise ValueError(f"Heap {heap_base:#x} missing from CDB !heap -s summary")

    regular_commit = summary_rows[heap_base]["regular_commit_bytes"]
    segment_starts = {heap_base}
    index_banner_re = re.compile(r"^\s*Index\s+Address\s+Name\b", re.IGNORECASE)
    index_header_re = re.compile(r"^\s*\d{1,4}:\s+([0-9a-f]{8,})\s*$", re.IGNORECASE)
    saw_index_headers = False
    expect_index_line = False
    for line in lines:
        if index_banner_re.match(line):
            expect_index_line = True
            continue
        if expect_index_line:
            expect_index_line = False
            if index_header_re.match(line):
                saw_index_headers = True
                break

    in_target_heap = not saw_index_headers
    expect_index_line = False
    for line in lines:
        if saw_index_headers:
            if index_banner_re.match(line):
                expect_index_line = True
                continue
            if expect_index_line:
                expect_index_line = False
                if idx_match := index_header_re.match(line):
                    in_target_heap = int(idx_match.group(1), 16) == heap_base
                    continue
        if in_target_heap and (match := kSegmentStartRe.search(line)):
            segment_starts.add(int(match.group(1), 16))

    blocks = []
    seen_addresses = set()
    anomalies = []
    totals = Counter()
    totals["nt_free_from_summary"] = summary_rows[heap_base]["nt_free_from_summary_bytes"]

    in_target_heap = not saw_index_headers
    expect_index_line = False
    for line in lines:
        if saw_index_headers:
            if index_banner_re.match(line):
                expect_index_line = True
                continue
            if expect_index_line:
                expect_index_line = False
                if idx_match := index_header_re.match(line):
                    in_target_heap = int(idx_match.group(1), 16) == heap_base
                    continue
        if not in_target_heap:
            continue
        if match := kVirtualEntryRe.match(line):
            address, req, size, unused = (int(v, 16) for v in match.groups())
            if req + unused != size:
                anomalies.append(f"virtual_size_mismatch:{address:#x}")
            if address in seen_addresses:
                anomalies.append(f"duplicate_block_address:{address:#x}")
            seen_addresses.add(address)
            blocks.append((address, size, req, "virtual"))
            totals["virtual_commit"] += size
        elif match := kNtEntryRe.match(line):
            address, size, flags = (int(v, 16) for v in match.groups()[:3])
            tail = match.group(4)
            if flags & 1:
                req_match = kRequestedRe.search(tail)
                if req_match is None:
                    raise ValueError(f"Missing CDB requested size: {line}")
                if "Internal" not in tail and address not in segment_starts:
                    req = int(req_match.group(1), 16)
                    if address in seen_addresses:
                        anomalies.append(f"duplicate_block_address:{address:#x}")
                    seen_addresses.add(address)
                    blocks.append((address, size, req, "nt"))
                else:
                    totals["nt_internal_container_bytes"] += size
            else:
                totals["nt_free"] += size
        elif match := kLfhEntryRe.match(line):
            address, size = int(match.group(1), 16), int(match.group(2), 16)
            if match.group(3).lower() == "busy":
                if not match.group(4):
                    raise ValueError(f"Missing LFH requested size: {line}")
                req = int(match.group(4), 16)
                if address in seen_addresses:
                    anomalies.append(f"duplicate_block_address:{address:#x}")
                seen_addresses.add(address)
                blocks.append((address, size, req, "lfh"))
            else:
                totals["lfh_free"] += size
        elif "uncommitted bytes." in line:
            # Reserved-but-uncommitted ranges must not be added to commit totals.
            totals["uncommitted_range_lines"] += 1

    totals.setdefault("virtual_commit", 0)
    totals["regular_commit"] = regular_commit
    totals["commit"] = regular_commit + totals["virtual_commit"]
    for address, size, req, kind in blocks:
        if size < req:
            anomalies.append(f"slot_smaller_than_requested:{kind}:{address:#x}")
        totals[f"{kind}_busy_count"] += 1
        totals[f"{kind}_busy_slots"] += size
        totals[f"{kind}_requested"] += req
        totals[f"{kind}_busy_overhead"] += size - req

    totals["requested_total"] = sum(totals[f"{k}_requested"] for k in ("nt", "lfh", "virtual"))
    totals["free_slot_total"] = totals["nt_free"] + totals["lfh_free"]
    totals["busy_slot_overhead_total"] = sum(totals[f"{k}_busy_overhead"] for k in ("nt", "lfh", "virtual"))
    totals["structural_remainder"] = (
        totals["commit"] - totals["requested_total"] - totals["free_slot_total"] - totals["busy_slot_overhead_total"]
    )
    if totals["structural_remainder"] < 0:
        anomalies.append("negative_residual")
        totals["accounting_overhead_total"] = totals["busy_slot_overhead_total"]
        totals["residual_bytes"] = totals["structural_remainder"]
    else:
        totals["accounting_overhead_total"] = totals["busy_slot_overhead_total"] + totals["structural_remainder"]
        totals["residual_bytes"] = 0

    return {
        "heap_base": heap_base,
        "summary_heaps": sorted(summary_rows),
        "totals": dict(totals),
        "blocks": blocks,
        "anomalies": anomalies,
    }


def ReconcileFrozenAndUmdh(frozen_result, umdh_before, dmp_path=None, umdh_after=None, evidence_id="heap_walk", heap_id=1):
    """Join frozen live blocks with UMDH stacks and recover missing LFH/NT stacks from the minidump."""
    heap_base = frozen_result["heap_base"]
    blocks = frozen_result["blocks"]
    before_entries = umdh_before["heaps"].get(heap_base, [])
    after_entries = umdh_after["heaps"].get(heap_base, []) if umdh_after else None

    if after_entries is not None:
        after_set = {(e["address"], e["requested_bytes"], e["overhead_bytes"], e["trace_id"]) for e in after_entries}
        control_entries = [e for e in before_entries if (e["address"], e["requested_bytes"], e["overhead_bytes"], e["trace_id"]) in after_set]
    else:
        control_entries = list(before_entries)

    normal = sorted((addr, size, req, kind) for addr, size, req, kind in blocks if kind != "lfh")
    starts = [addr for addr, _, _, _ in normal]
    matched_indices = {}
    umdh_miss_count = 0
    for entry in control_entries:
        idx = bisect.bisect_right(starts, entry["address"]) - 1
        if idx >= 0:
            start, size, block_req, _ = normal[idx]
            if start <= entry["address"] < start + size and entry["requested_bytes"] == block_req and size == entry["slot_bytes"]:
                matched_indices[idx] = umdh_before["stacks"].get(entry["trace_id"], ())
                continue
        umdh_miss_count += 1

    calibration = defaultdict(lambda: {"matched_blocks": 0, "exact_stack_prefix_matches": 0})
    markers = set()
    memory = MinidumpMemory(dmp_path) if dmp_path else None
    try:
        if memory is not None:
            for idx, stack_pcs in matched_indices.items():
                start, _, _, kind = normal[idx]
                calibration[kind]["matched_blocks"] += 1
                ptr_off = 0x40 if kind == "virtual" else 0x10
                rec = memory.StackRecord(start + ptr_off)
                if rec is not None and stack_pcs and rec[1][:len(stack_pcs)] == stack_pcs:
                    calibration[kind]["exact_stack_prefix_matches"] += 1
                    markers.add(rec[1][0])

        total_matched = sum(v["matched_blocks"] for v in calibration.values())
        total_exact = sum(v["exact_stack_prefix_matches"] for v in calibration.values())
        calibration_ok = (memory is None) or (total_matched == 0) or (total_exact * 100 >= total_matched * 98)

        records = []
        recovery_stats = {
            "mode": "frozen_with_minidump_recovery" if memory is not None else "frozen_umdh_only",
            "calibration_passed": calibration_ok,
            "calibration": dict(calibration),
            "umdh_matched_blocks": len(matched_indices),
            "umdh_miss_count": umdh_miss_count,
            "recovered_blocks": 0,
            "recovered_bytes": 0,
            "missing_blocks": 0,
            "missing_bytes": 0,
        }

        for idx, (start, size, req, kind) in enumerate(normal):
            if idx in matched_indices and matched_indices[idx]:
                records.append({
                    "heap_id": heap_id,
                    "heap_base": f"0x{heap_base:x}",
                    "address": f"0x{start:016x}",
                    "generation": 0,
                    "requested_bytes": req,
                    "actual_bytes": size,
                    "overhead_bytes": size - req,
                    "block_kind": kind,
                    "stack_pcs": matched_indices[idx],
                    "stack_source": "umdh_control",
                    "evidence_id": evidence_id,
                })
                continue
            recovered_pcs = ()
            if memory is not None and calibration_ok and markers:
                rec = memory.StackRecord(start + (0x40 if kind == "virtual" else 0x10))
                if rec is not None and rec[1][0] in markers:
                    recovered_pcs = rec[1]
            if recovered_pcs:
                recovery_stats["recovered_blocks"] += 1
                recovery_stats["recovered_bytes"] += req
                stack_source = "minidump_recovered"
            else:
                recovery_stats["missing_blocks"] += 1
                recovery_stats["missing_bytes"] += req
                stack_source = "missing_stack"
            records.append({
                "heap_id": heap_id,
                "heap_base": f"0x{heap_base:x}",
                "address": f"0x{start:016x}",
                "generation": 0,
                "requested_bytes": req,
                "actual_bytes": size,
                "overhead_bytes": size - req,
                "block_kind": kind,
                "stack_pcs": recovered_pcs,
                "stack_source": stack_source,
                "evidence_id": evidence_id,
            })

        for start, size, req, kind in blocks:
            if kind != "lfh":
                continue
            recovered_pcs = ()
            if memory is not None and calibration_ok and markers:
                rec = memory.StackRecord(start + 0x10)
                if rec is not None and rec[1][0] in markers:
                    recovered_pcs = rec[1]
            if recovered_pcs:
                recovery_stats["recovered_blocks"] += 1
                recovery_stats["recovered_bytes"] += req
                stack_source = "minidump_recovered"
            else:
                recovery_stats["missing_blocks"] += 1
                recovery_stats["missing_bytes"] += req
                stack_source = "missing_stack"
            records.append({
                "heap_id": heap_id,
                "heap_base": f"0x{heap_base:x}",
                "address": f"0x{start:016x}",
                "generation": 0,
                "requested_bytes": req,
                "actual_bytes": size,
                "overhead_bytes": size - req,
                "block_kind": kind,
                "stack_pcs": recovered_pcs,
                "stack_source": stack_source,
                "evidence_id": evidence_id,
            })
    finally:
        if memory is not None:
            memory.close()

    return records, recovery_stats


def BuildUmdhRecords(umdh_data, evidence_id="umdh_txt"):
    """Build allocation records across all heaps from a UMDH capture when no frozen dump exists."""
    records = []
    heap_summaries = {}
    for heap_index, (heap_base, entries) in enumerate(sorted(umdh_data["heaps"].items()), 1):
        req_total = 0
        overhead_total = 0
        for entry in entries:
            pcs = umdh_data["stacks"].get(entry["trace_id"], ())
            req_total += entry["requested_bytes"]
            overhead_total += entry["overhead_bytes"]
            records.append({
                "heap_id": heap_index,
                "heap_base": f"0x{heap_base:x}",
                "address": f"0x{entry['address']:016x}",
                "generation": 0,
                "requested_bytes": entry["requested_bytes"],
                "actual_bytes": entry["slot_bytes"],
                "overhead_bytes": entry["overhead_bytes"],
                "block_kind": "umdh",
                "stack_pcs": pcs,
                "stack_source": "umdh" if pcs else "missing_stack",
                "evidence_id": evidence_id,
            })
        heap_summaries[f"0x{heap_base:x}"] = {
            "heap_id": heap_index,
            "live_blocks": len(entries),
            "requested_bytes": req_total,
            "busy_overhead_bytes": overhead_total,
            "slot_bytes": req_total + overhead_total,
        }
    return records, heap_summaries
