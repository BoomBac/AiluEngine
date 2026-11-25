"""Shared L3 virtual memory / WDDM metric builder and offline top/report formatting."""

import json
from pathlib import Path

from analysis.virtual_memory import WriteVirtualMemoryOutputs

kMiB = 1024 ** 2


def _Measure(name, value, source, evidence, domain="os_region", scope="virtual_memory", unit="bytes", confidence="exact", reason=None):
    val_str = str(int(value)) if value is not None else None
    return {
        "id": f"{domain}.{scope}.{name}", "domain": domain, "metric": name, "scope": scope,
        "unit": unit, "value": val_str, "availability": "available" if val_str is not None else "unavailable",
        "reason": None if val_str is not None else (reason or "Counter absent from source"),
        "source": source, "evidence_id": evidence, "line": None,
        "confidence": confidence if val_str is not None else "unknown",
    }


def FinalizeVirtualMemoryRun(run_dir, attribution, source_name, evidence_id, scope="virtual_memory"):
    """Write L3 output files and produce Snapshot v1 metrics/tables."""
    WriteVirtualMemoryOutputs(run_dir, attribution)
    cov = attribution["coverage"]
    metrics = [
        _Measure("committed", cov["committed_bytes"], source_name, evidence_id, scope=scope),
        _Measure("reserved_only", cov["reserved_only_bytes"], source_name, evidence_id, scope=scope),
        _Measure("working_set", cov["working_set_bytes"], source_name, evidence_id, scope=scope,
                 reason=cov.get("working_set_reason")),
        _Measure("non_resident_commit", cov["non_resident_commit_bytes"], source_name, evidence_id, scope=scope,
                 reason=cov.get("working_set_reason")),
        _Measure("writecombine_commit", cov["writecombine_commit_bytes"], source_name, evidence_id, scope=scope),
        _Measure("writecombine_working_set", cov["writecombine_ws_bytes"], source_name, evidence_id, scope=scope,
                 reason=cov.get("working_set_reason")),
        _Measure("attributed_exact", cov["attributed_exact_bytes"], source_name, evidence_id, scope=f"{scope}_origin"),
        _Measure("attributed_correlated", cov["attributed_correlated_bytes"], source_name, evidence_id,
                 scope=f"{scope}_origin", confidence="correlated"),
        _Measure("ambiguous", cov["ambiguous_bytes"], source_name, evidence_id, scope=f"{scope}_origin", confidence="correlated"),
        _Measure("unknown", cov["unknown_bytes"], source_name, evidence_id, scope=f"{scope}_origin"),
    ]
    tables = {
        "vad_regions": {"path": "vad_regions.json", "rows": len(attribution["regions"]), "source_evidence_id": evidence_id},
        "vad_coverage": {"path": "vad_coverage.json", "source_evidence_id": evidence_id},
        "vad_origins": {"path": "vad_origins.json", "source_evidence_id": evidence_id},
        "vad_subintervals": {"path": "vad_subintervals.jsonl", "rows": len(attribution["subintervals"]), "source_evidence_id": evidence_id},
    }
    return metrics, tables


def FormatVirtualMemoryTop(run_dir, group="engine_owner", limit=30):
    run_dir = Path(run_dir)
    origins = json.loads((run_dir / "vad_origins.json").read_text(encoding="utf-8-sig"))
    cov = origins["coverage"]
    key_map = {"engine_owner": "by_engine_owner", "driver_origin": "by_driver_origin", "api_caller": "by_api_caller"}
    if group not in key_map:
        raise ValueError(f"Unsupported virtual_memory top group {group!r}")
    rows = origins[key_map[group]][:limit]
    denom = int(cov["committed_bytes"])
    lines = [
        f"# Virtual Memory Top {limit} ({group})",
        "",
        f"Committed: {denom / kMiB:.3f} MiB ({denom} B) | Reserved-only: {int(cov['reserved_only_bytes']) / kMiB:.3f} MiB | "
        f"Exact attribution: {cov['exact_coverage_pct']:.2f}% | Replay depth: {cov['replay_depth']}",
        "",
        f"| {group} | Commit MiB | Bytes | Subintervals | Share |",
        "|---|---:|---:|---:|---:|",
    ]
    for row in rows:
        b = int(row["committed_bytes"])
        lines.append(f"| `{row[group]}` | {b / kMiB:.3f} | {b} | {row['subintervals']} | {row['share_pct']:.2f}% |")
    lines.append("")
    return "\n".join(lines)


def FormatVirtualMemoryReportSection(run_dir, top=20):
    run_dir = Path(run_dir)
    origins = json.loads((run_dir / "vad_origins.json").read_text(encoding="utf-8-sig"))
    cov = origins["coverage"]
    commit = int(cov["committed_bytes"])
    res_only = int(cov["reserved_only_bytes"])
    ws = int(cov["working_set_bytes"]) if cov.get("working_set_bytes") is not None else None
    non_res = int(cov["non_resident_commit_bytes"]) if cov.get("non_resident_commit_bytes") is not None else None
    wc_commit = int(cov["writecombine_commit_bytes"])
    wc_ws = int(cov["writecombine_ws_bytes"]) if cov.get("writecombine_ws_bytes") is not None else None

    lines = [
        "",
        "## Virtual memory / VAD / WDDM attribution",
        "",
        f"- Replay depth: `{cov['replay_depth']}` | Lost events: {cov['lost_events']} | Rejected cross-identity events: {cov['rejected_events']}",
        f"- Committed: {commit / kMiB:.3f} MiB ({commit} B) | Reserved-only (uncommitted): {res_only / kMiB:.3f} MiB ({res_only} B)",
    ]
    if ws is not None:
        lines.append(f"- Working set: {ws / kMiB:.3f} MiB ({ws} B) | Non-resident commit: {non_res / kMiB:.3f} MiB ({non_res} B)")
    if wc_commit:
        wc_ws_str = f"{wc_ws / kMiB:.3f} MiB" if wc_ws is not None else "unavailable"
        lines.append(f"- WriteCombine subset: {wc_commit / kMiB:.3f} MiB ({wc_commit} B) | WriteCombine WS: {wc_ws_str}")
    if subset := cov.get("formerly_unmatched_subset"):
        sub_c = int(subset["committed_bytes"])
        sub_ws = int(subset["working_set_bytes"])
        lines.append(f"- Formerly unmatched subset ({subset['regions']} regions): {sub_c / kMiB:.3f} MiB ({sub_c} B), WS {sub_ws / kMiB:.3f} MiB (subset of total WriteCombine; not additive)")
    if stage_map := cov.get("target_stage_breakdown_bytes"):
        lines.extend(["", "| Stage (target allocation chronology) | MiB | Bytes |", "|---|---:|---:|"])
        for stage, val in stage_map.items():
            b = int(val)
            lines.append(f"| {stage} | {b / kMiB:.3f} | {b} |")

    lines.extend([
        "",
        f"Attribution coverage: exact {cov['exact_coverage_pct']:.2f}% ({cov['attributed_exact_bytes']} B), "
        f"correlated {cov['attributed_correlated_bytes']} B (ambiguous {cov['ambiguous_bytes']} B), "
        f"unknown {cov['unknown_bytes']} B.",
        "",
        "| Engine owner | Commit MiB | Subintervals | Share |",
        "|---|---:|---:|---:|",
    ])
    for row in origins["by_engine_owner"][:top]:
        b = int(row["committed_bytes"])
        lines.append(f"| `{row['engine_owner']}` | {b / kMiB:.3f} | {row['subintervals']} | {row['share_pct']:.2f}% |")

    lines.extend(["", "| Driver origin | Commit MiB | Subintervals | Share |", "|---|---:|---:|---:|"])
    for row in origins["by_driver_origin"][:top]:
        b = int(row["committed_bytes"])
        lines.append(f"| `{row['driver_origin']}` | {b / kMiB:.3f} | {row['subintervals']} | {row['share_pct']:.2f}% |")

    lines.append("")
    lines.append("Note: Virtual memory commit, working set, WDDM allocation bytes, and engine logical bytes belong to distinct domains and MUST NOT be summed.")
    return "\n".join(lines)
