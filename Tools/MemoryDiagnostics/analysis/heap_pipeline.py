"""Shared L2 heap analysis, snapshot metrics builder, and offline top/report formatting."""

import json
import re
from pathlib import Path

from analysis.heap_accounting import (
    BuildUmdhRecords,
    ParseFrozenWalk,
    ParseUmdh,
    ReconcileFrozenAndUmdh,
)
from analysis.heap_attribution import AttributeAllocations, LoadRules, WriteHeapOutputs
from vmmap import DecodeVmmap

kMiB = 1024 ** 2
kHeapSummaryMetricKeys = (
    ("commit", "heap_backing_commit_bytes"),
    ("live_requested", "live_block_bytes"),
    ("live_slots", "live_slot_bytes"),
    ("free_committed", "free_committed_bytes"),
    ("busy_overhead", "busy_slot_overhead_bytes"),
    ("accounting_overhead", "accounting_overhead_bytes"),
    ("structural_remainder", "structural_remainder_bytes"),
    ("residual", "residual_bytes"),
)


def _Measure(name, value, source, evidence, domain="heap", scope="heap", unit="bytes", confidence="exact", reason=None):
    if value is not None and unit in ("bytes", "count"):
        val_int = int(value)
        if val_int < 0:
            # Negative residuals cannot be represented as uint64; preserve anomaly as null+reason and keep signed value in heap_accounting.json.
            return {
                "id": f"{domain}.{scope}.{name}", "domain": domain, "metric": name, "scope": scope,
                "unit": unit, "value": None, "availability": "partial",
                "reason": reason or f"Signed anomaly value {val_int} stored in heap_accounting.json",
                "source": source, "evidence_id": evidence, "line": None, "confidence": "unknown",
            }
        value = str(val_int)
    return {
        "id": f"{domain}.{scope}.{name}", "domain": domain, "metric": name, "scope": scope,
        "unit": unit, "value": value, "availability": "available" if value is not None else "unavailable",
        "reason": None if value is not None else (reason or "Counter absent from source"),
        "source": source, "evidence_id": evidence, "line": None,
        "confidence": confidence if value is not None else "unknown",
    }


def _VmmapHeapCommit(vmmap_path, heap_base):
    vmmap = DecodeVmmap(vmmap_path)
    commit = 0
    matched = False
    for region in vmmap["regions"]:
        if region["is_child"]:
            continue
        if region["details"].startswith("Heap ID: 1 "):
            commit += int(region["bytes"]["commit"] or 0)
            if int(region["address"], 16) == heap_base:
                matched = True
    return commit if matched else None


def AnalyzeHeapArtifacts(
    run_dir,
    run_id,
    snapshot_id,
    umdh_before_path,
    umdh_after_path=None,
    frozen_walk_paths=None,
    dmp_path=None,
    adjacent_vmmap_path=None,
    heap_base=None,
    rules_path=None,
    symbol_paths=(),
    extra_dirs=(),
    llvm_symbolizer=None,
    llvm_pdbutil=None,
    offline=True,
    umdh_evidence_id="umdh_before",
    walk_evidence_id="heap_walk",
    capture_notes=None,
):
    """Run heap accounting + symbolization + attribution from raw UMDH / frozen walk artifacts."""
    run_dir = Path(run_dir)
    umdh_before = ParseUmdh(umdh_before_path) if umdh_before_path else {
        "pid": None, "modules": [], "heaps": {}, "stacks": {}, "ust_stacks_present": False, "anomalies": [],
    }
    umdh_after = ParseUmdh(umdh_after_path) if umdh_after_path else None
    if umdh_after and umdh_before["pid"] and umdh_after["pid"] and umdh_before["pid"] != umdh_after["pid"]:
        raise ValueError(f"UMDH PID mismatch: before={umdh_before['pid']}, after={umdh_after['pid']}")

    rules = LoadRules(rules_path)
    all_records = []
    heaps_accounting = {}
    anomalies = list(umdh_before["anomalies"])
    if umdh_after:
        anomalies.extend(umdh_after["anomalies"])

    if frozen_walk_paths:
        source_name = "cdb_frozen_heap_walk"
        evidence_id = walk_evidence_id[0] if isinstance(walk_evidence_id, (list, tuple)) else walk_evidence_id
        consistency = "frozen"
        for idx, walk_item in enumerate(frozen_walk_paths, 1):
            if isinstance(walk_item, tuple):
                walk_path, walk_base = walk_item
            else:
                walk_path, walk_base = walk_item, heap_base
            walk_ev_id = walk_evidence_id[idx - 1] if isinstance(walk_evidence_id, (list, tuple)) else walk_evidence_id
            frozen = ParseFrozenWalk(walk_path, heap_base=walk_base)
            anomalies.extend(frozen["anomalies"])
            records, recovery = ReconcileFrozenAndUmdh(
                frozen, umdh_before, dmp_path=dmp_path, umdh_after=umdh_after, evidence_id=walk_ev_id, heap_id=idx
            )
            all_records.extend(records)
            totals = frozen["totals"]
            hbase = frozen["heap_base"]
            adj_commit = _VmmapHeapCommit(adjacent_vmmap_path, hbase) if adjacent_vmmap_path else None
            adj_delta = (totals["commit"] - adj_commit) if adj_commit is not None else None
            heaps_accounting[f"0x{hbase:x}"] = {
                "heap_base": f"0x{hbase:x}",
                "accounting_scope": "frozen_heap",
                "formula": "heap_backing_commit_bytes = live_block_bytes + free_committed_bytes + accounting_overhead_bytes + residual_bytes",
                "heap_backing_commit_bytes": str(totals["commit"]),
                "regular_commit_bytes": str(totals["regular_commit"]),
                "virtual_commit_bytes": str(totals.get("virtual_commit", 0)),
                "live_block_bytes": str(totals["requested_total"]),
                "live_slot_bytes": str(totals["requested_total"] + totals["busy_slot_overhead_total"]),
                "free_committed_bytes": str(totals["free_slot_total"]),
                "busy_slot_overhead_bytes": str(totals["busy_slot_overhead_total"]),
                "structural_remainder_bytes": str(totals["structural_remainder"]),
                "accounting_overhead_bytes": str(totals["accounting_overhead_total"]),
                "residual_bytes": str(totals["residual_bytes"]),
                "uncommitted_range_lines": totals.get("uncommitted_range_lines", 0),
                "kinds": {
                    kind: {
                        "live_blocks": str(totals.get(f"{kind}_busy_count", 0)),
                        "requested_bytes": str(totals.get(f"{kind}_requested", 0)),
                        "slot_bytes": str(totals.get(f"{kind}_busy_slots", 0)),
                        "busy_overhead_bytes": str(totals.get(f"{kind}_busy_overhead", 0)),
                    }
                    for kind in ("nt", "lfh", "virtual")
                },
                "nt_free_bytes": str(totals.get("nt_free", 0)),
                "lfh_free_bytes": str(totals.get("lfh_free", 0)),
                "nt_internal_container_bytes": str(totals.get("nt_internal_container_bytes", 0)),
                "adjacent_vmmap_observation": {
                    "vmmap_heap1_commit_bytes": str(adj_commit) if adj_commit is not None else None,
                    "delta_bytes": str(adj_delta) if adj_delta is not None else None,
                    "note": "Cross-sample observation only; non-frozen VMMap and frozen heap dump are not required to match.",
                },
                "stack_recovery": recovery,
                "anomalies": frozen["anomalies"],
            }
    else:
        source_name = "umdh"
        evidence_id = umdh_evidence_id
        consistency = "non_atomic"
        umdh_target = umdh_after or umdh_before
        all_records, umdh_heaps = BuildUmdhRecords(umdh_target, evidence_id=umdh_evidence_id)
        for hkey, hinfo in umdh_heaps.items():
            heaps_accounting[hkey] = {
                "heap_base": hkey,
                "accounting_scope": "umdh_only",
                "note": "UMDH records allocations with captured stacks only; LFH/free/structural heap commit require a frozen walk.",
                "heap_backing_commit_bytes": None,
                "live_block_bytes": str(hinfo["requested_bytes"]),
                "live_slot_bytes": str(hinfo["slot_bytes"]),
                "busy_slot_overhead_bytes": str(hinfo["busy_overhead_bytes"]),
                "live_blocks": str(hinfo["live_blocks"]),
                "free_committed_bytes": None,
                "accounting_overhead_bytes": None,
                "residual_bytes": None,
                "anomalies": [],
            }

    cache_dir = run_dir / "symcache"
    attribution = AttributeAllocations(
        run_id=run_id,
        snapshot_id=snapshot_id,
        records=all_records,
        modules=umdh_before["modules"],
        cache_dir=cache_dir,
        rules=rules,
        symbol_paths=symbol_paths,
        extra_dirs=extra_dirs,
        llvm_symbolizer=llvm_symbolizer,
        llvm_pdbutil=llvm_pdbutil,
        offline=offline,
    )

    accounting_doc = {
        "schema_version": 1,
        "run_id": run_id,
        "snapshot_id": snapshot_id,
        "pid": umdh_before["pid"],
        "ust_stacks_present": umdh_before["ust_stacks_present"],
        "consistency": consistency,
        "heaps": heaps_accounting,
        "anomalies": sorted(set(anomalies)),
        "notes": capture_notes or [],
    }
    WriteHeapOutputs(run_dir, accounting_doc, attribution)

    metrics = []
    if len(heaps_accounting) == 1:
        sole = next(iter(heaps_accounting.values()))
        for metric_name, field in kHeapSummaryMetricKeys:
            val = sole.get(field)
            reason = None if val is not None else "Unavailable in UMDH-only mode (requires frozen heap walk)"
            metrics.append(_Measure(metric_name, int(val) if val is not None else None, source_name, evidence_id,
                                    scope="primary_heap", reason=reason))
        metrics.append(_Measure("live_blocks", int(attribution["coverage"]["denominator_live_blocks"]), source_name,
                                evidence_id, scope="primary_heap", unit="count"))
    else:
        total_req = sum(int(h["live_block_bytes"]) for h in heaps_accounting.values())
        metrics.append(_Measure("live_requested", total_req, source_name, evidence_id, scope="all_heaps"))
        metrics.append(_Measure("live_blocks", int(attribution["coverage"]["denominator_live_blocks"]), source_name,
                                evidence_id, scope="all_heaps", unit="count"))
        for idx, (hkey, hval) in enumerate(sorted(heaps_accounting.items()), 1):
            scope = f"heap_{idx}_{re.sub(r'[^a-z0-9]+', '_', hkey.lower())}"
            metrics.append(_Measure("live_requested", int(hval["live_block_bytes"]), source_name, evidence_id, scope=scope))

    cov = attribution["coverage"]
    metrics.append(_Measure("stack_covered_bytes", int(cov["bytes"]["has_stack"]), source_name, evidence_id, scope="coverage"))
    metrics.append(_Measure("missing_stack_bytes", int(cov["bytes"]["missing_stack"]), source_name, evidence_id, scope="coverage"))
    metrics.append(_Measure("symbolized_exact_pdb_bytes", int(cov["bytes"]["symbolized_exact_pdb"]), source_name, evidence_id, scope="coverage"))
    metrics.append(_Measure("business_attributed_bytes", int(cov["bytes"]["business_attributed"]), source_name, evidence_id, scope="coverage"))

    tables = {
        "heap_accounting": {"path": "heap_accounting.json", "heaps": len(heaps_accounting), "source_evidence_id": evidence_id},
        "heap_coverage": {"path": "coverage.json", "source_evidence_id": evidence_id},
        "heap_top": {"path": "heap_top.json", "source_evidence_id": evidence_id},
        "heap_allocations": {"path": "heap_allocations.jsonl", "rows": len(attribution["allocations"]), "source_evidence_id": evidence_id},
        "heap_stacks": {"path": "heap_stacks.json", "rows": len(attribution["stacks"]), "source_evidence_id": evidence_id},
    }
    return {
        "pid": umdh_before["pid"],
        "ust_stacks_present": umdh_before["ust_stacks_present"],
        "consistency": consistency,
        "accounting": accounting_doc,
        "coverage": cov,
        "heap_top": attribution["heap_top"],
        "metrics": metrics,
        "tables": tables,
    }


def FormatHeapTop(run_dir, group="callsite", limit=30, inclusive=False):
    """Render offline TopN heap attribution table from published run artifacts."""
    run_dir = Path(run_dir)
    heap_top = json.loads((run_dir / "heap_top.json").read_text(encoding="utf-8-sig"))
    coverage = json.loads((run_dir / "coverage.json").read_text(encoding="utf-8-sig"))
    accounting = json.loads((run_dir / "heap_accounting.json").read_text(encoding="utf-8-sig"))

    mode_key = "inclusive" if inclusive else "exclusive"
    section = heap_top[mode_key]
    if group not in section:
        raise ValueError(f"Group {group!r} is unavailable for {mode_key} view. Available: {', '.join(k for k in section if k not in ('additive', 'note'))}")
    rows = section[group][:limit]
    denom_bytes = int(heap_top["denominator_live_bytes"])
    denom_blocks = int(heap_top["denominator_live_blocks"])

    lines = [
        f"# Heap Top {limit} ({group}, {mode_key})",
        "",
        f"Denominator: {denom_bytes / kMiB:.3f} MiB ({denom_bytes} bytes) across {denom_blocks} live blocks.",
        f"Stack coverage: {coverage['stack_coverage_pct']:.2f}% | Symbol coverage: {coverage['symbol_coverage_pct']:.2f}% | Exact PDB: {coverage['exact_pdb_coverage_pct']:.2f}%",
    ]
    if inclusive:
        lines.append("Note: Inclusive figures are deduplicated per stack and MUST NOT be summed across rows.")
    if accounting.get("anomalies"):
        lines.append(f"Anomalies: {', '.join(accounting['anomalies'])}")

    bytes_field = "inclusive_requested_bytes" if inclusive else "requested_bytes"
    blocks_field = "inclusive_live_blocks" if inclusive else "live_blocks"
    lines.extend(["", f"| {group} | MiB | Bytes | Blocks | Share |", "|---|---:|---:|---:|---:|"])
    for row in rows:
        label = row.get(group) or row.get("callsite") or row.get("module") or "(unknown)"
        req = int(row[bytes_field])
        blk = int(row[blocks_field])
        lines.append(f"| {label} | {req / kMiB:.3f} | {req} | {blk} | {row['share_pct']:.2f}% |")
    lines.append("")
    return "\n".join(lines)


def FormatHeapReportSection(run_dir, top=20):
    """Build heap accounting, coverage, top modules/callsites, and next-step guidance for summary.md."""
    run_dir = Path(run_dir)
    accounting = json.loads((run_dir / "heap_accounting.json").read_text(encoding="utf-8-sig"))
    coverage = json.loads((run_dir / "coverage.json").read_text(encoding="utf-8-sig"))
    heap_top = json.loads((run_dir / "heap_top.json").read_text(encoding="utf-8-sig"))

    lines = ["", "## Heap accounting & attribution", ""]
    for hkey, hval in accounting["heaps"].items():
        if hval["accounting_scope"] == "frozen_heap":
            commit = int(hval["heap_backing_commit_bytes"])
            live = int(hval["live_block_bytes"])
            free = int(hval["free_committed_bytes"])
            ovh = int(hval["accounting_overhead_bytes"])
            res = int(hval["residual_bytes"])
            lines.append(
                f"- Heap `{hkey}` (frozen): commit {commit / kMiB:.3f} MiB ({commit} B) = "
                f"live {live / kMiB:.3f} MiB + free {free / kMiB:.3f} MiB + overhead {ovh / kMiB:.3f} MiB + residual {res} B."
            )
            rec = hval.get("stack_recovery") or {}
            if rec:
                lines.append(
                    f"  - Stack recovery: UMDH matched {rec.get('umdh_matched_blocks', 0)}, "
                    f"minidump recovered {rec.get('recovered_blocks', 0)} blocks ({rec.get('recovered_bytes', 0)} B), "
                    f"missing {rec.get('missing_blocks', 0)} blocks ({rec.get('missing_bytes', 0)} B)."
                )
        else:
            live = int(hval["live_block_bytes"])
            lines.append(f"- Heap `{hkey}` (UMDH only): live requested {live / kMiB:.3f} MiB ({live} B) across {hval['live_blocks']} blocks.")

    lines.extend([
        "",
        f"Coverage: stack {coverage['stack_coverage_pct']:.2f}%, symbol {coverage['symbol_coverage_pct']:.2f}%, "
        f"exact PDB {coverage['exact_pdb_coverage_pct']:.2f}% (missing stack {coverage['bytes']['missing_stack']} B).",
        "",
        "| Top module (exclusive) | MiB | Blocks | Share |",
        "|---|---:|---:|---:|",
    ])
    for row in heap_top["exclusive"]["module"][:top]:
        req = int(row["requested_bytes"])
        lines.append(f"| `{row['module']}` | {req / kMiB:.3f} | {row['live_blocks']} | {row['share_pct']:.2f}% |")

    lines.extend(["", "| Top callsite (exclusive) | Subsystem | MiB | Blocks | Share |", "|---|---|---:|---:|---:|"])
    for row in heap_top["exclusive"]["callsite"][:top]:
        req = int(row["requested_bytes"])
        lines.append(f"| `{row['callsite']}` | {row['subsystem']} | {req / kMiB:.3f} | {row['live_blocks']} | {row['share_pct']:.2f}% |")

    if accounting.get("anomalies"):
        lines.extend(["", f"Anomalies detected: `{', '.join(accounting['anomalies'])}`"])
    if not accounting.get("ust_stacks_present", True):
        lines.extend(["", "Next step: Re-run via `memory_diag.py run --exe <target> --level 2 --target heap --out <dir>` so UST is armed at startup."])
    else:
        lines.extend(["", "Run `memory_diag.py top --run <run_dir> --domain heap --group callsite --limit 30` for full callsite breakdown."])
    return "\n".join(lines)
