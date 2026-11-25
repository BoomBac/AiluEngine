"""Offline virtual memory / VAD / WDDM region normalization, interval splitting, and origin attribution."""

import bisect
import csv
import json
import re
from collections import Counter, defaultdict
from pathlib import Path

from vmmap import DecodeVmmap

kMiB = 1024 ** 2

kVpOpenRe = re.compile(r"\bVP_PROBE_OPEN pid=(\d+)\b")
kVpEventRe = re.compile(r"\b(?:VP_EVENT|WC_EVENT) (\d+) (\d+) ([0-9a-f]+) ([\w.]+)")
kVpDeltaRe = re.compile(r"\b(VP_ADD|VP_DEL|VP_RES_ADD|VP_RES_DEL|WC_ADD|WC_DEL) (\d+) ([0-9a-f]{16}) ([0-9a-f]{16}) ([0-9a-f]{16})")
kVpStackStartRe = re.compile(r"\b(?:VP_VAD_STACK|WC_VAD_STACK) (\d+)")
kVpStackEndRe = re.compile(r"\b(?:VP_VAD_END|WC_VAD_END) ")
kFrameRe = re.compile(r"^(?:\(Inline Function\)\s+)?[-0-9a-f`]{8,17}\s+[-0-9a-f`]{8,17}\s+(.+)$", re.IGNORECASE)
kWcReqRe = re.compile(r"\bWC_REQ (\w+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+)")
kWcPointerRe = re.compile(r"\bWC_(LOCK2|CHEAP) ([0-9a-f]{16})(?: ([0-9a-f]+))?(?: ([0-9a-f]+))?(?: ([0-9a-f]+))?")
kRwCreateRe = re.compile(r"\bRW_CREATE ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+) ([0-9a-f]+)")
kLossRe = re.compile(r"\b(?:LOST_EVENTS|EVENTS_LOST|OVERFLOW)[=:\s]+(\d+)\b", re.IGNORECASE)

kDriverModules = ("nvwgf2umx", "nvgpucomp64", "nvldumdx", "d3d12core", "d3d12", "win32u", "dxgkrnl", "dxgi")
kSystemModules = {
    "ntdll", "kernelbase", "kernel32", "win32u", "ucrtbase", "ucrtbased",
    "vcruntime140", "vcruntime140d", "vcruntime140_1", "vcruntime140_1d",
    "msvcp140", "msvcp140d", "msvcrt", "apphelp", "combase", "rpcrt4", "sechost", "advapi32",
    "d3d12sdklayers", "winpixgpucapturer", "winpixeventruntime",
}


def StandardizeVmmapRegions(vmmap_data, evidence_id="vmmap_csv", sample_utc=None, type_filter=None, only_writecombine=False):
    """Build mutually exclusive sub-regions from VMMap without parent/child double counting."""
    by_parent = defaultdict(list)
    for row in vmmap_data["regions"]:
        by_parent[row["parent"]].append(row)

    out = []
    for group in by_parent.values():
        parent = group[0]
        if parent["type"] == "Free":
            continue
        if type_filter and parent["type"] != type_filter:
            continue
        children = group[1:]
        # If child rows carry protections/commit, emit children only; otherwise emit the parent row.
        use_rows = children if children else [parent]
        for row in use_rows:
            commit = int(row["bytes"]["commit"] or 0)
            size = int(row["bytes"]["size"] or 0)
            priv = int(row["bytes"]["private_commit"] or 0)
            ws = row["bytes"]["working_set"]
            is_wc = "WriteCombine" in row["protection"]
            if only_writecombine and (not is_wc or commit == 0):
                continue
            state = "commit" if commit > 0 else "reserve"
            type_lower = row["type"].lower()
            norm_type = "private" if "private" in type_lower else ("image" if "image" in type_lower else "mapped")
            out.append({
                "address": row["address"],
                "end": row["end"],
                "allocation_base": parent["address"],
                "size_bytes": str(size),
                "state": state,
                "type": norm_type,
                "protection": row["protection"] or "None",
                "is_write_combine": is_wc,
                "commit_bytes": str(commit),
                "private_bytes": str(priv),
                "working_set_bytes": ws,
                "working_set_reason": None if ws is not None else "Working set absent in VMMap row",
                "evidence_id": evidence_id,
                "sample_utc": sample_utc,
                "details": row.get("details", ""),
            })
    return sorted(out, key=lambda r: int(r["address"], 16))


def ParseVadProbeTrace(trace_path):
    """Parse CDB vad_probe.dll or M0 wcprobe.dll trace logs into normalized events and interval deltas."""
    trace_path = Path(trace_path)
    pid = None
    raw_events = {}
    stacks = defaultdict(list)
    deltas = []
    pointers = []
    d3d_requests = {}
    request_at_event = {}
    rw_creates = []
    lost_events = 0
    active_stack_seq = None

    with trace_path.open(encoding="utf-8", errors="replace") as file:
        for line in file:
            if pid is None and (m := kVpOpenRe.search(line)):
                pid = int(m.group(1))
            if loss_m := kLossRe.search(line):
                lost_events += int(loss_m.group(1))
            for req_m in kWcReqRe.finditer(line):
                call, tid, *values = req_m.groups()
                d3d_requests[(tid.lower(), call)] = tuple(int(v, 16) for v in values)
            if ev_m := kVpEventRe.search(line):
                tick, seq_str, tid, api = ev_m.groups()
                seq = int(seq_str)
                raw_events[seq] = {"seq": seq, "tick": int(tick), "tid": tid.lower(), "api": api, "pid": pid}
                for (req_tid, call), values in d3d_requests.items():
                    if req_tid == tid.lower() and any(f"CDevice::{call}+" in f for f in stacks.get(seq, ())):
                        request_at_event[seq] = {"d3d_request": call, "values": values}
                        break
            if ptr_m := kWcPointerRe.search(line):
                kind, addr = ptr_m.group(1), int(ptr_m.group(2), 16)
                pointers.append({
                    "kind": f"WC_{kind}",
                    "address": addr,
                    "handle": ptr_m.group(3),
                    "device": ptr_m.group(4),
                    "tid": (ptr_m.group(5) or "").lower(),
                    "pid": pid,
                })
            if rw_m := kRwCreateRe.search(line):
                tid, device, flags, count, handle, alloc_flags = rw_m.groups()
                rw_creates.append({
                    "tid": tid.lower(), "device": device.lower(), "flags": flags,
                    "count": int(count, 16), "handle": handle.lower(), "alloc_flags": alloc_flags,
                    "pid": pid,
                })
            if d_m := kVpDeltaRe.search(line):
                action, seq_str, base, start, end = d_m.groups()
                seq = int(seq_str)
                deltas.append({
                    "action": action,
                    "seq": seq,
                    "base": int(base, 16),
                    "start": int(start, 16),
                    "end": int(end, 16),
                })
            if st_m := kVpStackStartRe.search(line):
                active_stack_seq = int(st_m.group(1))
            elif kVpStackEndRe.search(line):
                active_stack_seq = None
            elif active_stack_seq is not None and (fr_m := kFrameRe.fullmatch(line.strip())):
                stacks[active_stack_seq].append(fr_m.group(1).strip())

    events_out = []
    for delta in deltas:
        seq = delta["seq"]
        ev = raw_events.get(seq, {"seq": seq, "tick": 0, "tid": "", "api": "unknown", "pid": pid})
        prev = raw_events.get(seq - 1)
        api = ev["api"]
        paired = bool(
            prev is not None and api.endswith(".return")
            and prev["tid"] == ev["tid"]
            and prev["api"] == api.replace(".return", ".enter")
        )
        act_raw = delta["action"]
        if act_raw in ("VP_ADD", "WC_ADD"):
            action = "commit"
        elif act_raw in ("VP_DEL", "WC_DEL"):
            action = "decommit"
        elif act_raw == "VP_RES_ADD":
            action = "reserve"
        else:
            action = "release"
        stack = stacks.get(seq, [])
        req_info = request_at_event.get(seq)
        events_out.append({
            "seq": seq,
            "tick": ev["tick"],
            "tid": ev["tid"],
            "pid": ev["pid"],
            "api": api,
            "paired": paired,
            "action": action,
            "base": delta["base"],
            "start": delta["start"],
            "end": delta["end"],
            "stack": stack,
            "d3d_request": req_info["d3d_request"] if req_info else None,
            "d3d_params": req_info["values"] if req_info else None,
        })

    return {
        "pid": pid,
        "events": events_out,
        "raw_event_count": len(raw_events),
        "pointers": pointers,
        "rw_creates": rw_creates,
        "lost_events": lost_events,
    }


def _ClassifyStack(stack):
    if not stack:
        return {
            "driver_origin": "unknown",
            "engine_owner": "unknown (missing stack)",
            "has_stack": False,
        }
    driver = "unknown"
    for frame in stack:
        mod = frame.split("!", 1)[0].split("+", 1)[0].lower()
        if mod in kDriverModules:
            driver = mod
            break
    engine_frames = []
    for frame in stack:
        if "!" not in frame:
            continue
        mod, sym = frame.split("!", 1)
        mod_base = mod.lower().removesuffix(".exe").removesuffix(".dll")
        if mod_base in ("engine_d", "editor"):
            engine_frames.append(frame.split("+", 1)[0])
        elif mod_base not in kDriverModules and mod_base not in kSystemModules:
            fn = sym.split("+", 1)[0]
            if not fn.startswith(("__scrt_", "__dcrt_", "__vcrt_", "__crt_", "pre_c", "_initterm")):
                engine_frames.append(frame.split("+", 1)[0])
    engine_owner = " | ".join(engine_frames[:3]) if engine_frames else ("driver_only" if driver != "unknown" else "unknown")
    return {
        "driver_origin": driver,
        "engine_owner": engine_owner,
        "has_stack": True,
    }


def _SubtractOrUpdateIntervals(spans, start, end, new_entry=None, merge_ambiguous=False):
    """Maintain mutually exclusive sub-intervals over [start, end) without losing overlapping candidate ambiguity."""
    result = []
    for lo, hi, payload in spans:
        if hi <= start or lo >= end:
            result.append((lo, hi, payload))
            continue
        if lo < start:
            result.append((lo, start, payload))
        if hi > end:
            result.append((end, hi, payload))
        if new_entry is not None and merge_ambiguous:
            overlap_lo, overlap_hi = max(lo, start), min(hi, end)
            merged_candidates = list(payload["candidates"])
            if new_entry not in merged_candidates:
                merged_candidates.append(new_entry)
            result.append((overlap_lo, overlap_hi, {"candidates": merged_candidates}))
            # Cover any newly introduced sub-segments outside [lo, hi)
            if start < overlap_lo:
                result.append((start, overlap_lo, {"candidates": [new_entry]}))
            if overlap_hi < end:
                result.append((overlap_hi, end, {"candidates": [new_entry]}))
            return sorted(result, key=lambda item: item[0])

    if new_entry is not None:
        result.append((start, end, {"candidates": [new_entry]}))
    return sorted(result, key=lambda item: item[0])


def _ApplyEventToSpans(spans, start, end, entry, preserve_overlap=False):
    if not preserve_overlap:
        spans = _SubtractOrUpdateIntervals(spans, start, end, new_entry=entry, merge_ambiguous=False)
        return spans
    # Split existing spans where [start, end) overlaps and append candidate without discarding prior active candidate.
    out = []
    cursor = start
    for lo, hi, payload in sorted(spans, key=lambda item: item[0]):
        if hi <= cursor or lo >= end:
            out.append((lo, hi, payload))
            continue
        if lo < cursor:
            out.append((lo, cursor, payload))
        if cursor < lo:
            out.append((cursor, lo, {"candidates": [entry]}))
        ov_lo, ov_hi = max(lo, cursor), min(hi, end)
        cands = list(payload["candidates"]) + [entry]
        out.append((ov_lo, ov_hi, {"candidates": cands}))
        cursor = ov_hi
        if ov_hi < hi:
            out.append((ov_hi, hi, payload))
    if cursor < end:
        out.append((cursor, end, {"candidates": [entry]}))
    return sorted(out, key=lambda item: item[0])


def _ResourceFromParams(event, resource_inventory=None):
    # Only report native resource descriptors when explicit API metadata or inventory exists; never guess by byte size.
    if event.get("native_resource"):
        return event["native_resource"]
    if resource_inventory:
        key = event.get("handle") or event.get("base")
        if key in resource_inventory:
            return resource_inventory[key]
    params = event.get("d3d_params")
    if params and len(params) >= 8:
        heap_type, _, dim, w, h, d, mip, fmt = params[:8]
        return f"D3D12(heap_type={heap_type},dim={dim},size={w}x{h}x{d},mips={mip},fmt={fmt})"
    return None


def AttributeVirtualMemoryRegions(
    process_identity,
    regions,
    events,
    pointers=(),
    cutoff_tick=None,
    lost_events=0,
    resource_inventory=None,
    replay_depth="raw_events",
):
    """Pure offline attribution joining standardized regions with chronological virtual-memory/WDDM events."""
    target_pid = process_identity["pid"]
    target_created = process_identity.get("creation_time_utc")
    rejected_events = []
    # Track generation counter per address base to isolate reused addresses across lifetimes.
    generations = Counter()
    commit_spans = []
    reserve_spans = []

    for ev in sorted(events, key=lambda item: (item.get("seq", 0), item.get("tick", 0))):
        ev_pid = ev.get("pid")
        ev_created = ev.get("creation_time_utc")
        if ev_pid is not None and ev_pid != target_pid:
            rejected_events.append({"event": ev.get("seq"), "reason": f"pid_mismatch:{ev_pid}!={target_pid}"})
            continue
        if isinstance(target_created, str) and isinstance(ev_created, str) and ev_created != target_created:
            rejected_events.append({"event": ev.get("seq"), "reason": "creation_time_mismatch"})
            continue
        if cutoff_tick is not None and ev.get("tick", 0) > cutoff_tick:
            continue
        start, end = int(ev["start"]), int(ev["end"])
        if end <= start:
            continue
        action = ev.get("action", "commit")
        if action in ("decommit", "release"):
            commit_spans = _SubtractOrUpdateIntervals(commit_spans, start, end, new_entry=None)
            if action == "release":
                reserve_spans = _SubtractOrUpdateIntervals(reserve_spans, start, end, new_entry=None)
                generations[ev.get("base", start)] += 1
            continue

        gen = generations[ev.get("base", start)]
        stack_info = _ClassifyStack(ev.get("stack") or ())
        entry = {
            "seq": ev.get("seq"),
            "tick": ev.get("tick", 0),
            "tid": ev.get("tid", ""),
            "api": ev.get("api", "unknown"),
            "paired": bool(ev.get("paired", False)),
            "generation": gen,
            "handle": ev.get("handle"),
            "device": ev.get("device"),
            "driver_origin": stack_info["driver_origin"],
            "engine_owner": stack_info["engine_owner"],
            "has_stack": stack_info["has_stack"],
            "native_resource": _ResourceFromParams(ev, resource_inventory=resource_inventory),
            "stack": ev.get("stack") or (),
            "d3d_request": ev.get("d3d_request"),
        }
        if action == "reserve":
            reserve_spans = _ApplyEventToSpans(reserve_spans, start, end, entry, preserve_overlap=bool(ev.get("ambiguous_overlap")))
        else:
            commit_spans = _ApplyEventToSpans(commit_spans, start, end, entry, preserve_overlap=bool(ev.get("ambiguous_overlap")))

    # Index pointer hits (Lock2 / CHeap::Map) strictly by address containment inside [r_start, r_end).
    pointer_hits = defaultdict(list)
    region_ranges = [(int(r["address"], 16), int(r["end"], 16), idx) for idx, r in enumerate(regions)]
    region_starts = [item[0] for item in region_ranges]
    for ptr in pointers:
        if ptr.get("pid") is not None and ptr["pid"] != target_pid:
            continue
        addr = int(ptr["address"])
        i = bisect.bisect_right(region_starts, addr) - 1
        if i >= 0:
            r_lo, r_hi, r_idx = region_ranges[i]
            if r_lo <= addr < r_hi:
                pointer_hits[r_idx].append(ptr)

    subintervals = []
    region_summaries = []
    totals = Counter()
    ws_all_known = True
    ws_total = 0

    by_engine = defaultdict(lambda: [0, 0])
    by_driver = defaultdict(lambda: [0, 0])
    by_api = defaultdict(lambda: [0, 0])
    by_confidence = Counter()

    for r_idx, reg in enumerate(regions):
        r_lo = int(reg["address"], 16)
        r_hi = int(reg["end"], 16)
        r_size = int(reg["size_bytes"])
        r_commit = int(reg["commit_bytes"])
        r_priv = int(reg["private_bytes"])
        r_ws = int(reg["working_set_bytes"]) if reg.get("working_set_bytes") is not None else None
        is_reserve_only = reg["state"] == "reserve"

        if is_reserve_only:
            totals["reserved_only_bytes"] += r_size
        else:
            totals["committed_bytes"] += r_commit
            totals["private_commit_bytes"] += r_priv
            if reg.get("is_write_combine"):
                totals["writecombine_commit_bytes"] += r_commit
            if r_ws is None:
                ws_all_known = False
            else:
                ws_total += r_ws
                totals["non_resident_commit_bytes"] += max(r_commit - r_ws, 0)
                if reg.get("is_write_combine"):
                    totals["writecombine_ws_bytes"] += r_ws

        active_source = reserve_spans if is_reserve_only else commit_spans
        cuts = {r_lo, r_hi}
        overlaps = []
        for s_lo, s_hi, payload in active_source:
            if s_hi <= r_lo or s_lo >= r_hi:
                continue
            ov_lo, ov_hi = max(r_lo, s_lo), min(r_hi, s_hi)
            cuts.add(ov_lo)
            cuts.add(ov_hi)
            overlaps.append((ov_lo, ov_hi, payload["candidates"]))

        sorted_cuts = sorted(cuts)
        reg_sub_count = len(sorted_cuts) - 1
        reg_traced_commit = 0
        reg_exact_commit = 0
        reg_apis = Counter()
        reg_owners = set()
        reg_drivers = set()

        for a, b in zip(sorted_cuts, sorted_cuts[1:]):
            span_bytes = b - a
            matching_cands = []
            for ov_lo, ov_hi, cands in overlaps:
                if ov_lo <= a and b <= ov_hi:
                    for cand in cands:
                        if cand not in matching_cands:
                            matching_cands.append(cand)

            if not matching_cands:
                ptrs = pointer_hits.get(r_idx, [])
                if ptrs:
                    confidence = "correlated"
                    ambiguous = len({p["kind"] for p in ptrs}) > 1
                    api_caller = " | ".join(sorted({p["kind"] for p in ptrs}))
                    driver_origin = "unknown"
                    engine_owner = "unknown (pointer_only)"
                    native_resource = None
                else:
                    confidence = "unknown"
                    ambiguous = False
                    api_caller = "unattributed"
                    driver_origin = "unknown"
                    engine_owner = "unknown"
                    native_resource = None
            elif len(matching_cands) > 1:
                # Preserve ambiguity across overlapping candidates rather than picking closest timestamp.
                confidence = "correlated"
                ambiguous = True
                api_caller = " | ".join(sorted({c["api"] for c in matching_cands}))
                driver_origin = " | ".join(sorted({c["driver_origin"] for c in matching_cands}))
                engine_owner = " | ".join(sorted({c["engine_owner"] for c in matching_cands}))
                native_resource = next((c["native_resource"] for c in matching_cands if c["native_resource"]), None)
            else:
                cand = matching_cands[0]
                ambiguous = False
                api_caller = cand["api"]
                driver_origin = cand["driver_origin"]
                engine_owner = cand["engine_owner"]
                native_resource = cand["native_resource"]
                if not cand["has_stack"]:
                    confidence = "unknown" if driver_origin == "unknown" else "inferred"
                elif lost_events > 0:
                    confidence = "correlated"
                elif cand["paired"] and not is_reserve_only:
                    confidence = "exact"
                else:
                    confidence = "correlated"

            sub_ws = None
            sub_ws_reason = "Split region does not have per-subinterval working set"
            if reg_sub_count == 1:
                sub_ws = str(r_ws) if r_ws is not None else None
                sub_ws_reason = reg.get("working_set_reason")

            subintervals.append({
                "region_address": reg["address"],
                "allocation_base": reg["allocation_base"],
                "start": f"0x{a:016x}",
                "end": f"0x{b:016x}",
                "bytes": str(span_bytes),
                "state": reg["state"],
                "type": reg["type"],
                "protection": reg["protection"],
                "is_write_combine": reg["is_write_combine"],
                "working_set_bytes": sub_ws,
                "working_set_reason": sub_ws_reason,
                "confidence": confidence,
                "ambiguous": ambiguous,
                "candidate_count": len(matching_cands),
                "api_caller": api_caller,
                "driver_origin": driver_origin,
                "engine_owner": engine_owner,
                "native_resource": native_resource,
                "evidence_id": reg["evidence_id"],
            })

            if not is_reserve_only:
                by_confidence[confidence] += span_bytes
                if ambiguous:
                    totals["ambiguous_bytes"] += span_bytes
                if matching_cands:
                    reg_traced_commit += span_bytes
                    if confidence == "exact":
                        reg_exact_commit += span_bytes
                    reg_apis[api_caller] += span_bytes
                reg_owners.add(engine_owner)
                reg_drivers.add(driver_origin)
                by_engine[engine_owner][0] += span_bytes
                by_engine[engine_owner][1] += 1
                by_driver[driver_origin][0] += span_bytes
                by_driver[driver_origin][1] += 1
                by_api[api_caller][0] += span_bytes
                by_api[api_caller][1] += 1

        region_summaries.append({
            **reg,
            "traced_commit_bytes": str(reg_traced_commit),
            "exact_commit_bytes": str(reg_exact_commit),
            "untraced_commit_bytes": str(max(r_commit - reg_traced_commit, 0)) if not is_reserve_only else "0",
            "subinterval_count": reg_sub_count,
            "api_callers": sorted(reg_apis),
            "driver_origins": sorted(reg_drivers),
            "engine_owners": sorted(reg_owners),
            "pointer_hits": sorted({p["kind"] for p in pointer_hits.get(r_idx, [])}),
        })

    committed_total = totals["committed_bytes"]
    coverage = {
        "replay_depth": replay_depth,
        "lost_events": lost_events,
        "rejected_events": len(rejected_events),
        "committed_bytes": str(committed_total),
        "reserved_only_bytes": str(totals["reserved_only_bytes"]),
        "working_set_bytes": str(ws_total) if ws_all_known else None,
        "working_set_reason": None if ws_all_known else "Working set missing on one or more regions",
        "non_resident_commit_bytes": str(totals["non_resident_commit_bytes"]) if ws_all_known else None,
        "writecombine_commit_bytes": str(totals["writecombine_commit_bytes"]),
        "writecombine_ws_bytes": str(totals["writecombine_ws_bytes"]) if ws_all_known else None,
        "attributed_exact_bytes": str(by_confidence["exact"]),
        "attributed_correlated_bytes": str(by_confidence["correlated"]),
        "attributed_inferred_bytes": str(by_confidence["inferred"]),
        "unknown_bytes": str(by_confidence["unknown"]),
        "ambiguous_bytes": str(totals["ambiguous_bytes"]),
        "exact_coverage_pct": round(by_confidence["exact"] * 100.0 / committed_total, 4) if committed_total else 0.0,
        "any_attribution_pct": round((committed_total - by_confidence["unknown"]) * 100.0 / committed_total, 4) if committed_total else 0.0,
    }

    def _TopList(mapping, key_name):
        return [
            {key_name: k, "committed_bytes": str(v[0]), "subintervals": str(v[1]),
             "share_pct": round(v[0] * 100.0 / committed_total, 4) if committed_total else 0.0}
            for k, v in sorted(mapping.items(), key=lambda kv: (-kv[1][0], kv[0]))
        ]

    return {
        "process": process_identity,
        "coverage": coverage,
        "regions": region_summaries,
        "subintervals": subintervals,
        "rejected_events": rejected_events,
        "by_engine_owner": _TopList(by_engine, "engine_owner"),
        "by_driver_origin": _TopList(by_driver, "driver_origin"),
        "by_api_caller": _TopList(by_api, "api_caller"),
    }


def WriteVirtualMemoryOutputs(run_dir, attribution):
    """Write vad_regions.json, vad_coverage.json, vad_origins.json, and vad_subintervals.jsonl."""
    run_dir = Path(run_dir)
    (run_dir / "vad_coverage.json").write_text(json.dumps(attribution["coverage"], indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    (run_dir / "vad_regions.json").write_text(json.dumps(attribution["regions"], indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    origins_doc = {
        "coverage": attribution["coverage"],
        "by_engine_owner": attribution["by_engine_owner"],
        "by_driver_origin": attribution["by_driver_origin"],
        "by_api_caller": attribution["by_api_caller"],
        "rejected_events": attribution["rejected_events"],
    }
    (run_dir / "vad_origins.json").write_text(json.dumps(origins_doc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    with (run_dir / "vad_subintervals.jsonl").open("w", encoding="utf-8", newline="\n") as file:
        for row in attribution["subintervals"]:
            file.write(json.dumps(row, ensure_ascii=False) + "\n")


def ReplayHistoricalWriteCombine(folder, vmmap_evidence_id="vmmap_csv"):
    """Replay M0 writecombine/vad-origin-140525/continued raw trace + VMMap + subset reconciliation."""
    folder = Path(folder)
    capture_meta = json.loads((folder / "capture.json").read_text(encoding="utf-8-sig"))
    vmmap_data = DecodeVmmap(folder / "same-pid.vmmap.csv")
    pid = vmmap_data["pid"]
    if capture_meta.get("PID") not in (None, pid):
        raise ValueError(f"capture.json PID {capture_meta.get('PID')} differs from VMMap PID {pid}")
    regions = StandardizeVmmapRegions(vmmap_data, evidence_id=vmmap_evidence_id, type_filter="Private Data", only_writecombine=True)
    trace = ParseVadProbeTrace(folder / "trace.log")
    for ev in trace["events"]:
        ev["pid"] = pid
    for ptr in trace["pointers"]:
        ptr["pid"] = pid
    identity = {"pid": pid, "creation_time_utc": capture_meta.get("Started")}
    attribution = AttributeVirtualMemoryRegions(
        identity, regions, trace["events"], pointers=trace["pointers"],
        cutoff_tick=capture_meta.get("VMMapStartTick"), lost_events=trace["lost_events"],
        replay_depth="raw_events",
    )
    # Preserve the 444.4 MiB formerly-unmatched subset annotation if region-origins.csv is present, without summing it onto 809.6 MiB.
    origins_csv = folder / "region-origins.csv"
    if origins_csv.is_file():
        with origins_csv.open(encoding="utf-8-sig", newline="") as file:
            rows = list(csv.DictReader(file))
        missed_bases = {f"0x{int(r['base'], 16):016x}" for r in rows if not r.get("prior_match")}
        subset_commit = sum(int(r["commit_bytes"]) for r in regions if r["address"] in missed_bases)
        subset_ws = sum(int(r["working_set_bytes"] or 0) for r in regions if r["address"] in missed_bases)
        attribution["coverage"]["formerly_unmatched_subset"] = {
            "regions": len(missed_bases),
            "committed_bytes": str(subset_commit),
            "working_set_bytes": str(subset_ws),
            "note": "Subset of WriteCombine regions; never add to total WriteCombine commit.",
        }
    return vmmap_data, capture_meta, attribution


def ReplayHistoricalPrivateRw(folder, vmmap_evidence_id="vmmap_csv"):
    """Replay M0 writecombine/private-rw-origin-142358 raw trace + target-commit-origins.csv."""
    folder = Path(folder)
    capture_meta = json.loads((folder / "capture.json").read_text(encoding="utf-8-sig"))
    vmmap_data = DecodeVmmap(folder / "same-pid.vmmap.csv")
    pid = vmmap_data["pid"]
    if capture_meta.get("PID") not in (None, pid):
        raise ValueError(f"capture.json PID {capture_meta.get('PID')} differs from VMMap PID {pid}")
    with (folder / "target-commit-origins.csv").open(encoding="utf-8-sig", newline="") as file:
        commit_rows = list(csv.DictReader(file))
    if not commit_rows:
        raise ValueError("Empty target-commit-origins.csv")
    target_base = f"0x{int(commit_rows[0]['base'], 16):016x}"
    all_regions = StandardizeVmmapRegions(vmmap_data, evidence_id=vmmap_evidence_id, type_filter="Private Data")
    target_regions = [r for r in all_regions if r["allocation_base"] == target_base and int(r["commit_bytes"]) > 0]
    trace = ParseVadProbeTrace(folder / "trace.log")
    for ev in trace["events"]:
        ev["pid"] = pid
    identity = {"pid": pid, "creation_time_utc": capture_meta.get("Started")}
    attribution = AttributeVirtualMemoryRegions(
        identity, target_regions, trace["events"], pointers=trace["pointers"],
        cutoff_tick=capture_meta.get("VMMapStartTick"), lost_events=trace["lost_events"],
        replay_depth="raw_events",
    )
    # Cross-check per-stage commit chronology from target-commit-origins.csv.
    stages = Counter()
    total = 0
    for row in commit_rows:
        before, after, added = int(row["committed_before"]), int(row["committed_after"]), int(row["added_bytes"])
        if before != total or after - before != added:
            raise ValueError("Private RW target-commit-origins.csv chronology mismatch")
        total = after
        stages[row["stage"]] += added
    attribution["coverage"]["target_allocation_base"] = target_base
    attribution["coverage"]["target_stage_breakdown_bytes"] = {k: str(v) for k, v in stages.most_common()}
    attribution["coverage"]["target_chronology_total_bytes"] = str(total)
    return vmmap_data, capture_meta, attribution


def ImportDerivedOriginCsv(csv_path, pid, evidence_id="derived_csv"):
    """Import derived-only origin CSV when raw trace logs are absent, marking replay_depth='derived_only'."""
    csv_path = Path(csv_path)
    with csv_path.open(encoding="utf-8-sig", newline="") as file:
        rows = list(csv.DictReader(file))
    if not rows:
        raise ValueError(f"Empty derived origin CSV: {csv_path}")
    regions = []
    subintervals = []
    by_engine = defaultdict(lambda: [0, 0])
    total_commit = 0
    total_ws = 0
    ws_known = True
    for row in rows:
        base = int(row["base"], 16)
        size = int(row.get("reserved") or row.get("committed") or (int(row["end"], 16) - base))
        commit = int(row.get("committed") or row.get("added_bytes") or 0)
        ws = int(row["ws"]) if row.get("ws") not in (None, "") else None
        if ws is None:
            ws_known = False
        else:
            total_ws += ws
        total_commit += commit
        addr_hex = f"0x{base:016x}"
        end_hex = f"0x{base + size:016x}"
        owner = row.get("engine") or row.get("stage") or "unknown"
        regions.append({
            "address": addr_hex, "end": end_hex, "allocation_base": addr_hex,
            "size_bytes": str(size), "state": "commit" if commit > 0 else "reserve",
            "type": "private", "protection": "Unknown (derived CSV)", "is_write_combine": False,
            "commit_bytes": str(commit), "private_bytes": str(commit),
            "working_set_bytes": str(ws) if ws is not None else None,
            "working_set_reason": None if ws is not None else "Absent in derived CSV",
            "evidence_id": evidence_id, "sample_utc": None,
            "traced_commit_bytes": str(commit), "exact_commit_bytes": "0", "untraced_commit_bytes": "0",
            "subinterval_count": 1, "api_callers": [row.get("first_add_api") or "derived"],
            "driver_origins": ["unknown"], "engine_owners": [owner], "pointer_hits": [],
        })
        subintervals.append({
            "region_address": addr_hex, "allocation_base": addr_hex, "start": addr_hex, "end": end_hex,
            "bytes": str(commit), "state": "commit", "type": "private", "protection": "Unknown (derived CSV)",
            "is_write_combine": False, "working_set_bytes": str(ws) if ws is not None else None,
            "working_set_reason": None if ws is not None else "Absent in derived CSV",
            "confidence": "correlated", "ambiguous": False, "candidate_count": 1,
            "api_caller": row.get("first_add_api") or "derived", "driver_origin": "unknown",
            "engine_owner": owner, "native_resource": None, "evidence_id": evidence_id,
        })
        by_engine[owner][0] += commit
        by_engine[owner][1] += 1
    return {
        "process": {"pid": pid, "creation_time_utc": None},
        "coverage": {
            "replay_depth": "derived_only",
            "lost_events": 0, "rejected_events": 0,
            "committed_bytes": str(total_commit), "reserved_only_bytes": "0",
            "working_set_bytes": str(total_ws) if ws_known else None,
            "working_set_reason": None if ws_known else "Working set absent in derived CSV",
            "non_resident_commit_bytes": str(max(total_commit - total_ws, 0)) if ws_known else None,
            "writecombine_commit_bytes": "0", "writecombine_ws_bytes": None,
            "attributed_exact_bytes": "0", "attributed_correlated_bytes": str(total_commit),
            "attributed_inferred_bytes": "0", "unknown_bytes": "0", "ambiguous_bytes": "0",
            "exact_coverage_pct": 0.0, "any_attribution_pct": 100.0 if total_commit else 0.0,
        },
        "regions": regions,
        "subintervals": subintervals,
        "rejected_events": [],
        "by_engine_owner": [
            {"engine_owner": k, "committed_bytes": str(v[0]), "subintervals": str(v[1]),
             "share_pct": round(v[0] * 100.0 / total_commit, 4) if total_commit else 0.0}
            for k, v in sorted(by_engine.items(), key=lambda kv: (-kv[1][0], kv[0]))
        ],
        "by_driver_origin": [],
        "by_api_caller": [],
    }
