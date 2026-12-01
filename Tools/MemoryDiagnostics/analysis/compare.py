"""Snapshot diffing across metrics, VMMap categories, callsites, modules, owners, pools, and GPU resources."""

from analysis.gpu_ledger import InventoryNativeIdentity
import re
from pathlib import PureWindowsPath

from analysis.comparability import AssessComparability, CheckSameSampleIdentity
from analysis.run_loader import LoadRunBundle, kMiB

kRvaRe = re.compile(r"\+0x[0-9a-fA-F]+\b")
kLocRe = re.compile(r"\s*\[([^\[\]:]+?)(?::\d+)?\]$")


def NormalizeCallsiteIdentity(callsite_label):
    """Strip build-volatile RVA offsets and line numbers while preserving module, symbol, and source file."""
    text = str(callsite_label or "").strip()
    if not text or text.startswith("("):
        return text
    file_name = ""
    if m := kLocRe.search(text):
        file_name = PureWindowsPath(m.group(1)).name.lower()
        text = text[:m.start()].strip()
    text = kRvaRe.sub("", text).strip()
    return f"{text} [{file_name}]" if file_name else text


def _BuildMetricIndex(bundle):
    out = {}
    for m in bundle["snapshot"].get("metrics", ()):
        out[m["id"]] = m
    return out


def _NumericMetricValue(metric):
    if not metric or metric.get("value") is None:
        return None
    if metric["unit"] in ("bytes", "count"):
        return int(metric["value"])
    return float(metric["value"])


def _DiffMetrics(before_bundle, after_bundle, top=20):
    bm = _BuildMetricIndex(before_bundle)
    am = _BuildMetricIndex(after_bundle)
    all_ids = sorted(set(bm) | set(am))
    rows = []
    for mid in all_ids:
        b, a = bm.get(mid), am.get(mid)
        ref = a or b
        unit = ref["unit"]
        bv = _NumericMetricValue(b)
        av = _NumericMetricValue(a)
        delta = (av - bv) if (bv is not None and av is not None) else None
        pct = round(delta * 100.0 / bv, 4) if (delta is not None and bv) else None
        rows.append({
            "id": mid,
            "domain": ref["domain"],
            "scope": ref["scope"],
            "metric": ref["metric"],
            "unit": unit,
            "before": str(bv) if (bv is not None and unit in ("bytes", "count")) else bv,
            "after": str(av) if (av is not None and unit in ("bytes", "count")) else av,
            "delta": str(delta) if (delta is not None and unit in ("bytes", "count")) else delta,
            "pct_change": pct,
            "availability_before": b["availability"] if b else "absent",
            "availability_after": a["availability"] if a else "absent",
            "evidence_before": b["evidence_id"] if b else None,
            "evidence_after": a["evidence_id"] if a else None,
            "parent_scope": ref.get("parent_scope"),
        })
    rows.sort(key=lambda r: (-abs(int(r["delta"])) if (r["delta"] is not None and r["unit"] in ("bytes", "count")) else 0, r["id"]))
    return rows[:top] if top else rows


def _DiffCategory(before_bundle, after_bundle, top=20):
    def _Cats(bundle):
        out = {}
        for m in bundle["snapshot"].get("metrics", ()):
            if m.get("domain") == "os_region" and m.get("metric") in ("commit", "working_set"):
                entry = out.setdefault(m["scope"], {"category": m["scope"], "parent_scope": m.get("parent_scope"), "commit": None, "working_set": None})
                entry[m["metric"]] = int(m["value"]) if m.get("value") is not None else None
        return out

    bc, ac = _Cats(before_bundle), _Cats(after_bundle)
    if not bc or not ac:
        return {"available": False, "reason": "Category diff requires VMMap os_region category metrics in both snapshots", "rows": []}
    rows = []
    for key in sorted(set(bc) | set(ac)):
        b = bc.get(key, {})
        a = ac.get(key, {})
        b_com, a_com = b.get("commit"), a.get("commit")
        b_ws, a_ws = b.get("working_set"), a.get("working_set")
        d_com = (a_com - b_com) if (b_com is not None and a_com is not None) else None
        d_ws = (a_ws - b_ws) if (b_ws is not None and a_ws is not None) else None
        rows.append({
            "key": key,
            "parent_scope": (a.get("parent_scope") or b.get("parent_scope")),
            "status": "added" if key not in bc else ("removed" if key not in ac else ("changed" if (d_com or d_ws) else "unchanged")),
            "commit_before": str(b_com) if b_com is not None else None,
            "commit_after": str(a_com) if a_com is not None else None,
            "commit_delta": str(d_com) if d_com is not None else None,
            "working_set_before": str(b_ws) if b_ws is not None else None,
            "working_set_after": str(a_ws) if a_ws is not None else None,
            "working_set_delta": str(d_ws) if d_ws is not None else None,
        })
    rows.sort(key=lambda r: (-max(abs(int(r["commit_delta"] or 0)), abs(int(r["working_set_delta"] or 0))), r["key"]))
    return {"available": True, "group": "category", "rows": rows[:top]}


def _DiffHeapGroup(before_bundle, after_bundle, group, top=20):
    bh, ah = before_bundle.get("heap_top"), after_bundle.get("heap_top")
    if not bh or not ah:
        return {"available": False, "reason": "Both runs require L2 heap_top.json for heap diff", "rows": []}
    b_rows = bh.get("exclusive", {}).get(group)
    a_rows = ah.get("exclusive", {}).get(group)
    if b_rows is None or a_rows is None:
        return {"available": False, "reason": f"Group {group!r} missing in heap_top.json", "rows": []}

    def _Key(row):
        return row.get("callsite_key") if group == "callsite" else row.get(group)

    b_map = {_Key(r): r for r in b_rows}
    a_map = {_Key(r): r for r in a_rows}
    matched_b = set()
    matched_a = set()
    pairs = []

    # First pass: exact key match.
    for key in sorted(set(b_map) & set(a_map)):
        matched_b.add(key)
        matched_a.add(key)
        pairs.append((key, b_map[key], a_map[key], "exact_key"))

    # Second pass (callsite only): normalized symbol + source filename across builds (RVA/line shift).
    if group == "callsite":
        b_norm = {}
        for k, row in b_map.items():
            if k in matched_b:
                continue
            nk = NormalizeCallsiteIdentity(row.get("callsite") or k)
            b_norm.setdefault(nk, []).append((k, row))
        a_norm = {}
        for k, row in a_map.items():
            if k in matched_a:
                continue
            nk = NormalizeCallsiteIdentity(row.get("callsite") or k)
            a_norm.setdefault(nk, []).append((k, row))
        for nk in sorted(set(b_norm) & set(a_norm)):
            if len(b_norm[nk]) == 1 and len(a_norm[nk]) == 1:
                bk, brow = b_norm[nk][0]
                ak, arow = a_norm[nk][0]
                matched_b.add(bk)
                matched_a.add(ak)
                pairs.append((nk, brow, arow, "symbol_normalized"))

    for bk in sorted(set(b_map) - matched_b):
        pairs.append((bk, b_map[bk], None, "removed"))
    for ak in sorted(set(a_map) - matched_a):
        pairs.append((ak, None, a_map[ak], "added"))

    rows = []
    for key, brow, arow, quality in pairs:
        bb = int(brow["requested_bytes"]) if brow else 0
        ab = int(arow["requested_bytes"]) if arow else 0
        b_blk = int(brow["live_blocks"]) if brow else 0
        a_blk = int(arow["live_blocks"]) if arow else 0
        delta_b = ab - bb
        delta_blk = a_blk - b_blk
        status = "removed" if arow is None else ("added" if brow is None else ("changed" if (delta_b or delta_blk) else "unchanged"))
        label = (arow or brow).get("callsite") if group == "callsite" else key
        rows.append({
            "key": label,
            "match_quality": quality,
            "status": status,
            "before_bytes": str(bb),
            "after_bytes": str(ab),
            "delta_bytes": str(delta_b),
            "before_blocks": str(b_blk),
            "after_blocks": str(a_blk),
            "delta_blocks": str(delta_blk),
            "module": (arow or brow).get("module"),
            "subsystem": (arow or brow).get("subsystem"),
        })
    rows.sort(key=lambda r: (-abs(int(r["delta_bytes"])), r["key"]))
    return {
        "available": True,
        "group": group,
        "denominator_before_bytes": bh["denominator_live_bytes"],
        "denominator_after_bytes": ah["denominator_live_bytes"],
        "rows": rows[:top],
    }


def _DiffPools(before_bundle, after_bundle, top=20):
    bs, as_ = before_bundle.get("engine_stats"), after_bundle.get("engine_stats")
    if not bs or not as_:
        return {"available": False, "reason": "Both runs require raw/engine_stats.json for pool diff", "rows": []}
    bp = {(p["name"], p.get("domain"), p.get("slot_index")): p for p in bs.get("pools") or ()}
    ap = {(p["name"], p.get("domain"), p.get("slot_index")): p for p in as_.get("pools") or ()}
    rows = []
    for key in sorted(set(bp) | set(ap)):
        b, a = bp.get(key), ap.get(key)
        bu, au = int((b or {}).get("used_bytes") or 0), int((a or {}).get("used_bytes") or 0)
        bc, ac = int((b or {}).get("capacity_bytes") or 0), int((a or {}).get("capacity_bytes") or 0)
        br, ar = int((b or {}).get("retired_bytes") or 0), int((a or {}).get("retired_bytes") or 0)
        ref = a or b
        rows.append({
            "key": f"{key[0]}",
            "domain": key[1],
            "slot_index": key[2],
            "shares_backing": bool(ref.get("shares_backing")),
            "backing_group": ref.get("backing_group") or "",
            "status": "added" if b is None else ("removed" if a is None else ("changed" if (au != bu or ac != bc) else "unchanged")),
            "used_before": str(bu),
            "used_after": str(au),
            "used_delta": str(au - bu),
            "capacity_before": str(bc),
            "capacity_after": str(ac),
            "capacity_delta": str(ac - bc),
            "retired_before": str(br),
            "retired_after": str(ar),
            "fence_pending_after": bool((a or {}).get("fence_pending")),
        })
    rows.sort(key=lambda r: (-max(abs(int(r["capacity_delta"])), abs(int(r["used_delta"]))), r["key"]))
    return {"available": True, "group": "pool", "rows": rows[:top]}


def _ResourceIdentity(res, same_process=False):
    # Cross-process raw native_resource_id / handle pointers are NEVER valid identity!
    semantic = (
        res.get("owner_tag") or "",
        res.get("kind") or "",
        res.get("name") or "",
        res.get("dimension") or "",
        res.get("format") or "",
        int(res.get("width") or 0),
        int(res.get("height") or 0),
        int(res.get("depth") or 0),
        int(res.get("mip_levels") or 0),
        int(res.get("array_size") or 0),
        int(res.get("buffer_size") or 0),
    )
    if same_process:
        return ("handle", int(res.get("handle_index") or 0), int(res.get("handle_generation") or 0), res.get("name") or "")
    return semantic


def _DiffResources(before_bundle, after_bundle, top=20):
    bi, ai = before_bundle.get("engine_inventory"), after_bundle.get("engine_inventory")
    if not bi or not ai:
        return {"available": False, "reason": "Both runs require raw/engine_inventory.json for resource diff", "rows": []}
    bp, ap = before_bundle["snapshot"]["process"], after_bundle["snapshot"]["process"]
    same_proc = bool(
        isinstance(bp.get("creation_time_utc"), str)
        and bp.get("pid") == ap.get("pid")
        and bp.get("creation_time_utc") == ap.get("creation_time_utc")
    )

    def _GroupByKey(inv):
        grouped = {}
        for r in inv.get("gpu_resources") or ():
            key = _ResourceIdentity(r, same_process=same_proc)
            entry = grouped.setdefault(key, {
                "name": r.get("name") or "",
                "owner_tag": r.get("owner_tag") or "",
                "kind": r.get("kind") or "",
                "count": 0,
                "logical_bytes": 0,
                "shared_backings": {},
                "retiring_count": 0,
            })
            entry["count"] += 1
            entry["logical_bytes"] += int(r.get("logical_bytes") or 0)
            if r.get("state") == "retiring":
                entry["retiring_count"] += 1
            nat = r.get("native_allocation_bytes")
            if nat is not None:
                sb = InventoryNativeIdentity(r, f"idx_{entry['count']}")
                if sb == "0x0":
                    sb = f"anon_{entry['count']}"
                # Deduplicate native allocations; multiple placed ranges may share one heap.
                entry["shared_backings"].setdefault(sb, int(nat))
        for entry in grouped.values():
            entry["unique_native_bytes"] = sum(entry["shared_backings"].values())
        return grouped

    bg = _GroupByKey(bi)
    ag = _GroupByKey(ai)
    rows = []
    added_count = removed_count = changed_count = 0
    for key in set(bg) | set(ag):
        b, a = bg.get(key), ag.get(key)
        bl, al = (b or {}).get("logical_bytes", 0), (a or {}).get("logical_bytes", 0)
        bn, an = (b or {}).get("unique_native_bytes", 0), (a or {}).get("unique_native_bytes", 0)
        bc, ac = (b or {}).get("count", 0), (a or {}).get("count", 0)
        if b is None:
            status = "added"
            added_count += ac
        elif a is None:
            status = "removed"
            removed_count += bc
        elif al != bl or an != bn or ac != bc:
            status = "changed"
            changed_count += 1
        else:
            status = "unchanged"
        ref = a or b
        rows.append({
            "key": f"{ref['owner_tag']}:{ref['name']}",
            "owner_tag": ref["owner_tag"],
            "kind": ref["kind"],
            "status": status,
            "count_before": str(bc),
            "count_after": str(ac),
            "count_delta": str(ac - bc),
            "logical_before": str(bl),
            "logical_after": str(al),
            "logical_delta": str(al - bl),
            "unique_native_before": str(bn),
            "unique_native_after": str(an),
            "unique_native_delta": str(an - bn),
            "retiring_after": str(a.get("retiring_count", 0) if a else 0),
        })
    rows.sort(key=lambda r: (-max(abs(int(r["logical_delta"])), abs(int(r["unique_native_delta"]))), r["key"]))
    return {
        "available": True,
        "group": "resource",
        "identity_mode": "handle_and_name" if same_proc else "semantic_signature_cross_process",
        "added_objects": added_count,
        "removed_objects": removed_count,
        "changed_groups": changed_count,
        "summary_before": bi.get("summary"),
        "summary_after": ai.get("summary"),
        "rows": rows[:top],
    }


def _DiffOwners(before_bundle, after_bundle, top=20):
    # Try VAD engine_owner first, then engine_inventory owner_tag, then heap subsystem.
    bv, av = before_bundle.get("vad_origins"), after_bundle.get("vad_origins")
    if bv and av:
        b_map = {r["engine_owner"]: int(r["committed_bytes"]) for r in bv.get("by_engine_owner", ())}
        a_map = {r["engine_owner"]: int(r["committed_bytes"]) for r in av.get("by_engine_owner", ())}
        rows = []
        for k in sorted(set(b_map) | set(a_map)):
            b_val, a_val = b_map.get(k, 0), a_map.get(k, 0)
            rows.append({
                "key": k,
                "source_domain": "virtual_memory.engine_owner",
                "status": "added" if k not in b_map else ("removed" if k not in a_map else ("changed" if a_val != b_val else "unchanged")),
                "before_bytes": str(b_val),
                "after_bytes": str(a_val),
                "delta_bytes": str(a_val - b_val),
            })
        rows.sort(key=lambda r: (-abs(int(r["delta_bytes"])), r["key"]))
        return {"available": True, "group": "owner", "source_domain": "virtual_memory", "rows": rows[:top]}

    bi, ai = before_bundle.get("engine_inventory"), after_bundle.get("engine_inventory")
    if bi and ai:
        def _ByOwner(inv):
            owners = {}
            for r in inv.get("gpu_resources") or ():
                tag = r.get("owner_tag") or "unknown"
                entry = owners.setdefault(tag, {"logical": 0, "count": 0, "shared": {}})
                entry["logical"] += int(r.get("logical_bytes") or 0)
                entry["count"] += 1
                if r.get("native_allocation_bytes") is not None:
                    sb = InventoryNativeIdentity(r, f"anon_{entry['count']}")
                    entry["shared"].setdefault(sb, int(r["native_allocation_bytes"]))
            return owners

        bo, ao = _ByOwner(bi), _ByOwner(ai)
        rows = []
        for k in sorted(set(bo) | set(ao)):
            b_e = bo.get(k, {"logical": 0, "count": 0, "shared": {}})
            a_e = ao.get(k, {"logical": 0, "count": 0, "shared": {}})
            bn, an = sum(b_e["shared"].values()), sum(a_e["shared"].values())
            rows.append({
                "key": k,
                "source_domain": "engine_inventory.owner_tag",
                "status": "added" if k not in bo else ("removed" if k not in ao else ("changed" if (a_e["logical"] != b_e["logical"] or an != bn) else "unchanged")),
                "before_logical_bytes": str(b_e["logical"]),
                "after_logical_bytes": str(a_e["logical"]),
                "delta_logical_bytes": str(a_e["logical"] - b_e["logical"]),
                "before_unique_native_bytes": str(bn),
                "after_unique_native_bytes": str(an),
                "delta_unique_native_bytes": str(an - bn),
                "count_before": str(b_e["count"]),
                "count_after": str(a_e["count"]),
            })
        rows.sort(key=lambda r: (-max(abs(int(r["delta_logical_bytes"])), abs(int(r["delta_unique_native_bytes"]))), r["key"]))
        return {"available": True, "group": "owner", "source_domain": "engine_inventory", "rows": rows[:top]}

    return _DiffHeapGroup(before_bundle, after_bundle, "subsystem", top=top)


def _DetectCoverageDriftWarning(comparability, group_diff):
    drift = comparability.get("coverage_drift") or {}
    warnings = []
    if heap_d := drift.get("heap"):
        if heap_d.get("significant_drift"):
            warnings.append(
                f"Heap coverage shifted (stack {heap_d['stack_coverage_pct_before']:.2f}% -> {heap_d['stack_coverage_pct_after']:.2f}%, "
                f"symbol {heap_d['symbol_coverage_pct_before']:.2f}% -> {heap_d['symbol_coverage_pct_after']:.2f}%, "
                f"missing_stack delta {heap_d['missing_stack_bytes_delta']:+d} B); attributed bucket growth may reflect improved symbol/stack visibility rather than physical allocation growth."
            )
    if vad_d := drift.get("virtual_memory"):
        if vad_d.get("significant_drift"):
            warnings.append(
                f"VAD attribution coverage shifted (exact {vad_d['exact_coverage_pct_before']:.2f}% -> {vad_d['exact_coverage_pct_after']:.2f}%, "
                f"unknown delta {vad_d['unknown_bytes_delta']:+d} B); compare total committed_bytes alongside owner rows."
            )
    return warnings


def DiffRuns(before_ref, after_ref, group="auto", top=20, mode="standard", allow_change=()):
    """Compare two snapshots with explicit comparability checking and domain-aware grouping."""
    before = LoadRunBundle(before_ref)
    after = LoadRunBundle(after_ref)
    comp = AssessComparability(before, after, mode=mode, allow_change=allow_change)

    if group == "auto":
        if before.get("heap_top") and after.get("heap_top"):
            eff_group = "callsite"
        elif before.get("engine_inventory") and after.get("engine_inventory"):
            eff_group = "resource"
        elif before.get("vad_origins") and after.get("vad_origins"):
            eff_group = "owner"
        else:
            eff_group = "category"
    else:
        eff_group = group

    if eff_group == "metric":
        group_diff = {"available": True, "group": "metric", "rows": _DiffMetrics(before, after, top=top)}
    elif eff_group == "category":
        group_diff = _DiffCategory(before, after, top=top)
    elif eff_group in ("module", "callsite", "subsystem"):
        group_diff = _DiffHeapGroup(before, after, eff_group, top=top)
    elif eff_group == "pool":
        group_diff = _DiffPools(before, after, top=top)
    elif eff_group == "resource":
        group_diff = _DiffResources(before, after, top=top)
    elif eff_group == "owner":
        group_diff = _DiffOwners(before, after, top=top)
    else:
        raise ValueError(f"Unsupported diff group {group!r}")

    metric_rows = _DiffMetrics(before, after, top=top)
    coverage_warnings = _DetectCoverageDriftWarning(comp, group_diff)

    return {
        "schema_version": 1,
        "before": {"run_id": before["run_id"], "snapshot_id": before["snapshot_id"], "path": str(before["snapshot_dir"])},
        "after": {"run_id": after["run_id"], "snapshot_id": after["snapshot_id"], "path": str(after["snapshot_dir"])},
        "comparability": comp,
        "coverage_drift_warnings": coverage_warnings,
        "group_diff": group_diff,
        "metrics_diff": metric_rows,
    }


def FormatDiffMarkdown(diff_doc):
    """Render deterministic Markdown diff report."""
    comp = diff_doc["comparability"]
    lines = [
        f"# Memory Diff (`{diff_doc['before']['run_id']}:{diff_doc['before']['snapshot_id']}` -> `{diff_doc['after']['run_id']}:{diff_doc['after']['snapshot_id']}`)",
        "",
        f"- Comparability: **{comp['status']}** (mode=`{comp['mode']}`, legacy_identity=`{comp['legacy_identity']}`)",
        f"- Side-by-side only: `{comp['side_by_side_only']}` | Regression PASS eligible: `{comp['can_claim_regression_pass']}`",
    ]
    if comp["mismatches"]:
        lines.extend(["", "## Comparability mismatches", "", "| Dimension | Severity | Before | After | Reason |", "|---|---|---|---|---|"])
        for m in comp["mismatches"]:
            lines.append(f"| `{m['dimension']}` | {m['severity']} | `{m['before']}` | `{m['after']}` | {m['reason']} |")
    for warn in diff_doc.get("coverage_drift_warnings", ()):
        lines.extend(["", f"> **Coverage Drift Guard**: {warn}"])

    lines.extend(["", "## Key metric comparison", "", "| Metric ID | Before | After | Delta | Unit |", "|---|---:|---:|---:|---|"])
    for r in diff_doc.get("metrics_diff", ())[:20]:
        def _Fmt(val):
            if val is None:
                return "unavailable"
            if r["unit"] == "bytes":
                return f"{int(val) / kMiB:.3f} MiB ({val} B)"
            return str(val)
        delta_disp = "–" if comp["side_by_side_only"] and r["delta"] is not None else _Fmt(r["delta"])
        if comp["side_by_side_only"] and r["delta"] is not None:
            delta_disp = f"(incomparable: {_Fmt(r['delta'])})"
        lines.append(f"| `{r['id']}` | {_Fmt(r['before'])} | {_Fmt(r['after'])} | {delta_disp} | {r['unit']} |")

    gd = diff_doc["group_diff"]
    if gd.get("available") and gd.get("rows"):
        lines.extend(["", f"## Group diff (`{gd['group']}`)"])
        if gd["group"] in ("module", "callsite", "subsystem"):
            lines.extend(["", "| Key | Match | Status | Before MiB | After MiB | Delta MiB | Delta Blocks |", "|---|---|---|---:|---:|---:|---:|"])
            for r in gd["rows"]:
                lines.append(
                    f"| `{r['key']}` | {r['match_quality']} | {r['status']} | {int(r['before_bytes']) / kMiB:.3f} | "
                    f"{int(r['after_bytes']) / kMiB:.3f} | {int(r['delta_bytes']) / kMiB:+.3f} | {int(r['delta_blocks']):+d} |"
                )
        elif gd["group"] == "category":
            lines.extend(["", "| Category | Status | Commit Before MiB | Commit After MiB | Commit Delta MiB | WS Delta MiB |", "|---|---|---:|---:|---:|---:|"])
            for r in gd["rows"]:
                cb = f"{int(r['commit_before']) / kMiB:.3f}" if r["commit_before"] is not None else "–"
                ca = f"{int(r['commit_after']) / kMiB:.3f}" if r["commit_after"] is not None else "–"
                cd = f"{int(r['commit_delta']) / kMiB:+.3f}" if r["commit_delta"] is not None else "–"
                wd = f"{int(r['working_set_delta']) / kMiB:+.3f}" if r["working_set_delta"] is not None else "–"
                lines.append(f"| `{r['key']}` | {r['status']} | {cb} | {ca} | {cd} | {wd} |")
        elif gd["group"] == "resource":
            lines.extend(["", f"Identity mode: `{gd['identity_mode']}` | Added: {gd['added_objects']} | Removed: {gd['removed_objects']} | Changed groups: {gd['changed_groups']}", "", "| Owner:Name | Status | Count Δ | Logical Δ MiB | Unique Native Δ MiB |", "|---|---|---:|---:|---:|"])
            for r in gd["rows"]:
                lines.append(
                    f"| `{r['key']}` | {r['status']} | {int(r['count_delta']):+d} | "
                    f"{int(r['logical_delta']) / kMiB:+.3f} | {int(r['unique_native_delta']) / kMiB:+.3f} |"
                )
        elif gd["group"] == "pool":
            lines.extend(["", "| Pool | Domain | Shares Backing | Status | Used Δ MiB | Capacity Δ MiB |", "|---|---|---|---|---:|---:|"])
            for r in gd["rows"]:
                lines.append(
                    f"| `{r['key']}` | {r['domain']} | {r['shares_backing']} | {r['status']} | "
                    f"{int(r['used_delta']) / kMiB:+.3f} | {int(r['capacity_delta']) / kMiB:+.3f} |"
                )
        elif gd["group"] == "owner":
            lines.extend(["", "| Owner | Status | Delta MiB |", "|---|---|---:|"])
            for r in gd["rows"]:
                d_val = r.get("delta_bytes") or r.get("delta_unique_native_bytes") or r.get("delta_logical_bytes") or "0"
                lines.append(f"| `{r['key']}` | {r['status']} | {int(d_val) / kMiB:+.3f} |")
    elif not gd.get("available"):
        lines.extend(["", f"Group diff unavailable: {gd.get('reason')}"])
    lines.append("")
    return "\n".join(lines)
