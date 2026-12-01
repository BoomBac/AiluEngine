"""T5.5 report builder: 6-section summary.md, JSON mirror, and non-additive multi-run reports."""

from analysis.gpu_ledger import InventoryNativeIdentity
from collections import defaultdict
from pathlib import Path

from analysis.comparability import ExtractDimensions
from analysis.heap_pipeline import FormatHeapReportSection
from analysis.reconcile import ReconcileRun
from analysis.rules import EvaluateSnapshotRules, FormatRulesMarkdown
from analysis.run_loader import LoadRunBundle, ReadOptionalJson, kMiB
from analysis.vad_pipeline import FormatVirtualMemoryReportSection

kMetricNames = {"size": "Virtual size", "commit": "Commit", "private_commit": "Private commit", "working_set": "Working set", "peak_working_set": "Peak working set"}


def _BundleFromSnapshotAndDir(snapshot, run_dir=None):
    if run_dir is not None and (Path(run_dir) / "manifest.json").is_file() and (Path(run_dir) / "memory.json").is_file():
        return LoadRunBundle(run_dir)
    run_path = Path(run_dir) if run_dir is not None else Path(".")
    manifest = ReadOptionalJson(run_path / "manifest.json") or {
        "schema_version": 1, "parser_version": 1, "run_id": snapshot.get("run_id", "unknown"),
        "build": {}, "workload": {}, "host": {}, "evidence": [],
    }
    return {
        "run_dir": run_path,
        "snapshot_dir": run_path,
        "snapshot_id": snapshot.get("snapshot_id", "s001"),
        "run_id": snapshot.get("run_id", "unknown"),
        "manifest": manifest,
        "snapshot": snapshot,
        "evidence_by_id": {e["id"]: e for e in manifest.get("evidence", ())},
        "heap_accounting": ReadOptionalJson(run_path / "heap_accounting.json") if run_dir is not None else None,
        "heap_coverage": ReadOptionalJson(run_path / "coverage.json") if run_dir is not None else None,
        "heap_top": ReadOptionalJson(run_path / "heap_top.json") if run_dir is not None else None,
        "vad_coverage": ReadOptionalJson(run_path / "vad_coverage.json") if run_dir is not None else None,
        "vad_origins": ReadOptionalJson(run_path / "vad_origins.json") if run_dir is not None else None,
        "vad_regions": ReadOptionalJson(run_path / "vad_regions.json") if run_dir is not None else None,
        "engine_stats": ReadOptionalJson(run_path / "raw/engine_stats.json") if run_dir is not None else None,
        "engine_inventory": ReadOptionalJson(run_path / "raw/engine_inventory.json") if run_dir is not None else None,
        "process_samples": ReadOptionalJson(run_path / "raw/process.json") if run_dir is not None else None,
        "capture_meta": ReadOptionalJson(run_path / "raw/capture.json") if run_dir is not None else None,
        "source_manifest": ReadOptionalJson(run_path / "raw/import-manifest.json") if run_dir is not None else None,
    }


def BuildRunReportData(snapshot, top=20, run_dir=None, domain=None, label=None):
    """Build structured JSON data backing both summary.md and --json output."""
    bundle = _BundleFromSnapshotAndDir(snapshot, run_dir=run_dir)
    dim = ExtractDimensions(bundle)
    if label is not None:
        dim["phase"] = label
    reconcile_dom = domain if domain in ("process", "heap", "virtual_memory", "engine") else "all"
    reconciled = ReconcileRun(bundle, domain=reconcile_dom)
    findings = EvaluateSnapshotRules(bundle)

    totals = {
        metric["metric"]: metric for metric in snapshot["metrics"]
        if metric["domain"] == "os_process" and metric["scope"] in ("process", "counter_sample")
    }
    categories = [
        metric for metric in snapshot["metrics"]
        if metric["domain"] == "os_region" and metric["metric"] == "working_set"
        and metric["value"] is not None and metric["scope"] != "free" and metric["source"] == "vmmap"
    ]
    categories.sort(key=lambda row: (-int(row["value"]), row["scope"]))
    commit_cats = {
        m["scope"]: m["value"] for m in snapshot["metrics"]
        if m["domain"] == "os_region" and m["metric"] == "commit" and m["value"] is not None and m["source"] == "vmmap"
    }

    engine_summary = None
    if bundle.get("engine_stats") or bundle.get("engine_inventory"):
        stats = bundle.get("engine_stats") or {}
        inv = bundle.get("engine_inventory") or {}
        owner_totals = defaultdict(lambda: {"count": 0, "logical_bytes": 0, "shared": {}})
        for r in inv.get("gpu_resources") or ():
            tag = r.get("owner_tag") or "unknown"
            entry = owner_totals[tag]
            entry["count"] += 1
            entry["logical_bytes"] += int(r.get("logical_bytes") or 0)
            if r.get("native_allocation_bytes") is not None:
                sb = InventoryNativeIdentity(r, f"anon_{entry['count']}")
                entry["shared"].setdefault(sb, int(r["native_allocation_bytes"]))
        top_owners = [
            {
                "owner_tag": tag,
                "count": str(val["count"]),
                "logical_bytes": str(val["logical_bytes"]),
                "unique_native_bytes": str(sum(val["shared"].values())),
            }
            for tag, val in sorted(owner_totals.items(), key=lambda kv: (-sum(kv[1]["shared"].values()), -kv[1]["logical_bytes"], kv[0]))[:top]
        ]
        engine_summary = {
            "frame": stats.get("frame") if stats else inv.get("frame"),
            "build_config": stats.get("build_config") if stats else inv.get("build_config"),
            "dxgi": stats.get("dxgi"),
            "allocator": stats.get("allocator"),
            "cpu_assets": stats.get("cpu_assets"),
            "pools": stats.get("pools") or [],
            "gpu_summary": inv.get("summary") or stats.get("gpu_summary"),
            "top_gpu_owners": top_owners,
            "native_bytes_scope": "Inventory native requirements per owner; non-additive across shared owners. Complete managed heap capacity is in gpu_memory.",
        }

    return {
        "schema_version": 1,
        "identity": dim,
        "domain_filter": domain or "all",
        "primary_process_metrics": {
            k: {
                "value": totals[k]["value"],
                "source": totals[k]["source"],
                "evidence_id": totals[k]["evidence_id"],
            } if k in totals else {"value": None, "source": None, "evidence_id": None}
            for k in ("commit", "private_commit", "working_set", "peak_working_set")
        },
        "vmmap_region_categories": [
            {
                "scope": m["scope"],
                "is_subset": "parent_scope" in m,
                "parent_scope": m.get("parent_scope"),
                "working_set_bytes": m["value"],
                "commit_bytes": commit_cats.get(m["scope"]),
            }
            for m in categories[:top]
        ],
        "engine_summary": engine_summary,
        "reconciliation": reconciled,
        "findings": findings,
        "evidence": bundle["manifest"].get("evidence", []),
        "tables": snapshot.get("tables", {}),
    }


def BuildRunReportMarkdown(snapshot, top=20, run_dir=None, domain=None, label=None):
    """Build T5.5 compliant summary.md (< 3000 words) consistent with JSON output."""
    data = BuildRunReportData(snapshot, top=top, run_dir=run_dir, domain=domain, label=label)
    dim = data["identity"]
    eff_domain = domain or "all"
    run_path = Path(run_dir) if run_dir is not None else None

    lines = [
        "# Memory snapshot",
        "",
        "## 1. Run identity & collection conditions",
        "",
        f"- Run: `{dim['run_id']}` · Snapshot: `{dim['snapshot_id']}` · PID `{dim['pid']}` · {dim['mode']} · L{dim['level']} · Consistency: `{dim['consistency']}`",
        f"- Executable: `{dim['exe_path'] or 'unknown'}` · Build: `{dim['build_configuration'] or 'unknown'}` · Case: `{dim['case_id'] or 'unknown'}` · Phase/Label: `{dim['phase'] or 'none'}`",
        f"- Instrumentation: `{', '.join(dim['instrumentation']) or 'none'}` · Legacy identity: `{dim['legacy_identity']}`",
        "",
        "## 2. Primary metrics",
        "",
        "| Process metric | MiB | Bytes | Source |",
        "|---|---:|---:|---|",
    ]
    for key in ("commit", "private_commit", "working_set", "peak_working_set"):
        entry = data["primary_process_metrics"][key]
        val = entry["value"]
        disp_mib = f"{int(val) / kMiB:.3f}" if val is not None else "unavailable"
        disp_b = val if val is not None else "–"
        lines.append(f"| {kMetricNames.get(key, key)} | {disp_mib} | {disp_b} | {entry['source'] or '–'} |")

    if es := data.get("engine_summary"):
        lines.append("")
        dxgi = es.get("dxgi") or {}
        if dxgi.get("available"):
            lines.append(
                f"- DXGI (`{dxgi.get('adapter_name')}`): Local usage {int(dxgi['local_current_usage_bytes']) / kMiB:.3f} MiB / "
                f"budget {int(dxgi['local_budget_bytes']) / kMiB:.3f} MiB; Non-local {int(dxgi['non_local_current_usage_bytes']) / kMiB:.3f} MiB."
            )
        gs = es.get("gpu_summary") or {}
        if gs.get("available"):
            lines.append(
                f"- Engine GPU Registry: alive={gs.get('alive_count')}, retiring={gs.get('retiring_count')}, "
                f"unique native={int(gs.get('unique_native_backing_bytes') or 0) / kMiB:.3f} MiB, "
                f"logical={int(gs.get('total_logical_bytes') or 0) / kMiB:.3f} MiB (distinct domain; do not sum with OS)."
            )
        ca = es.get("cpu_assets") or {}
        if ca.get("available"):
            lines.append(
                f"- Engine CPU Assets: {ca.get('asset_count')} assets, tracked {int(ca.get('total_tracked_cpu_bytes') or 0) / kMiB:.3f} MiB."
            )

    lines.extend(["", "## 3. Top categories, callsites & owners"])
    if eff_domain in ("all", "process") and data["vmmap_region_categories"]:
        ws_val = data["primary_process_metrics"]["working_set"]["value"]
        denom = int(ws_val) if ws_val is not None else 0
        lines.extend(["", "| Region class | Working set MiB | Commit MiB | Share of process WS |", "|---|---:|---:|---:|"])
        for row in data["vmmap_region_categories"][:top]:
            ws = int(row["working_set_bytes"])
            com_s = f"{int(row['commit_bytes']) / kMiB:.3f}" if row["commit_bytes"] is not None else "–"
            frac = f"{ws * 100 / denom:.2f}%" if denom else "unavailable"
            lbl = row["scope"] + (" (subset)" if row["is_subset"] else "")
            lines.append(f"| {lbl} | {ws / kMiB:.3f} | {com_s} | {frac} |")

    if eff_domain in ("all", "heap") and run_path is not None and (run_path / "heap_accounting.json").is_file():
        lines.append(FormatHeapReportSection(run_path, top=min(top, 15)))
    if eff_domain in ("all", "virtual_memory") and run_path is not None and (run_path / "vad_origins.json").is_file():
        lines.append(FormatVirtualMemoryReportSection(run_path, top=min(top, 15)))

    if eff_domain in ("all", "engine") and data.get("engine_summary") and data["engine_summary"].get("top_gpu_owners"):
        lines.extend(["", "| Top Engine GPU owner_tag | Count | Unique Native MiB | Logical MiB |", "|---|---:|---:|---:|"])
        for row in data["engine_summary"]["top_gpu_owners"][:min(top, 15)]:
            lines.append(
                f"| `{row['owner_tag']}` | {row['count']} | {int(row['unique_native_bytes']) / kMiB:.3f} | {int(row['logical_bytes']) / kMiB:.3f} |"
            )

    lines.extend(["", "## 4. Reconciliation, coverage & limitations", ""])
    for dom_name, dom_doc in data["reconciliation"]["domains"].items():
        if dom_doc["status"] == "unavailable":
            continue
        lines.append(f"- **`{dom_name}`** (`{dom_doc['status']}`, `{dom_doc['consistency']}`): {dom_doc['note']}")
        for ldg in dom_doc.get("ledgers", ()):
            res_s = ldg.get("residual_bytes")
            res_txt = f"{res_s} B" if res_s is not None else "unavailable"
            lines.append(
                f"  - Ledger `{ldg['ledger']}`: denominator={int(ldg['denominator']['value']) / kMiB:.3f} MiB, "
                f"residual={res_txt}, unknown={ldg.get('unknown_bytes') or '0'} B."
            )
    lines.append("- Cross-collector and cross-sample values are correlated observations only and MUST NOT be summed.")

    lines.extend(["", "## 5. Diagnostic findings & next commands", ""])
    lines.append(FormatRulesMarkdown(data["findings"]).rstrip())

    lines.extend(["", "## 6. Raw evidence index", ""])
    if data["evidence"]:
        lines.extend(["| Evidence ID | Path | Bytes | SHA-256 (prefix) |", "|---|---|---:|---|"])
        for ev in data["evidence"]:
            lines.append(f"| `{ev['id']}` | `{ev['path']}` | {ev['length_bytes']} | `{ev['sha256'][:12]}` |")
    else:
        lines.append("No raw evidence entries recorded in manifest.")
    if data["tables"]:
        lines.append("")
        lines.append("Derived tables: " + ", ".join(f"`{k}` (`{v['path']}`)" for k, v in sorted(data["tables"].items())))
    lines.extend(["", "Run `memory_diag.py report --run <run_dir>` to regenerate this view.", ""])
    return "\n".join(lines)


def BuildMultiRunReportData(run_refs, top=20):
    """Build an independent, non-additive multi-sample summary across distinct runs (e.g. historical replay)."""
    bundles = [LoadRunBundle(ref) for ref in run_refs]
    samples = []
    for b in bundles:
        rep = BuildRunReportData(b["snapshot"], top=top, run_dir=b["snapshot_dir"])
        samples.append({
            "path": str(b["snapshot_dir"]),
            "identity": rep["identity"],
            "primary_process_metrics": rep["primary_process_metrics"],
            "vmmap_region_categories": rep["vmmap_region_categories"],
            "reconciliation": rep["reconciliation"],
            "heap_top_modules": (b.get("heap_top") or {}).get("exclusive", {}).get("module", [])[:top],
            "vad_by_driver": (b.get("vad_origins") or {}).get("by_driver_origin", [])[:top],
            "vad_by_owner": (b.get("vad_origins") or {}).get("by_engine_owner", [])[:top],
            "vad_coverage": b.get("vad_coverage"),
            "findings": rep["findings"],
            "evidence": rep["evidence"],
        })
    return {
        "schema_version": 1,
        "additive_across_runs": False,
        "note": "Independent samples across distinct PIDs/timestamps/collection levels MUST NOT be summed.",
        "sample_count": len(samples),
        "samples": samples,
    }


def BuildMultiRunReportMarkdown(run_refs, top=20):
    """Render non-additive multi-sample report without hardcoding sample numbers or names."""
    doc = BuildMultiRunReportData(run_refs, top=top)
    lines = [
        "# Multi-Sample Memory Diagnostics Summary (Non-Additive)",
        "",
        f"> **Non-Additivity Guard**: {doc['note']} ({doc['sample_count']} independent samples).",
        "",
    ]
    for idx, s in enumerate(doc["samples"], 1):
        dim = s["identity"]
        lines.extend([
            f"## Sample {idx}: `{dim['run_id']}` (PID `{dim['pid']}`, L{dim['level']} `{dim['mode']}`, `{dim['consistency']}`)",
            "",
            f"- Source path: `{s['path']}` · Legacy identity: `{dim['legacy_identity']}`",
        ])
        pm = s["primary_process_metrics"]
        if pm["commit"]["value"] is not None:
            lines.append(
                f"- Process: commit {int(pm['commit']['value']) / kMiB:.3f} MiB, "
                f"private_commit {int(pm['private_commit']['value']) / kMiB:.3f} MiB, "
                f"working_set {int(pm['working_set']['value']) / kMiB:.3f} MiB."
            )
        if s["vmmap_region_categories"]:
            ws_cats = [c for c in s["vmmap_region_categories"] if not c["is_subset"]]
            if ws_cats:
                top_cat = ws_cats[0]
                lines.append(f"- Dominant VMMap Working Set class: `{top_cat['scope']}` ({int(top_cat['working_set_bytes']) / kMiB:.3f} MiB WS).")
            for c in s["vmmap_region_categories"]:
                if c["scope"] == "write_combine" and c["commit_bytes"] is not None:
                    wc_c = int(c["commit_bytes"])
                    wc_w = int(c["working_set_bytes"])
                    ratio = (wc_w * 100.0 / wc_c) if wc_c else 0.0
                    lines.append(
                        f"- WriteCombine subset: commit {wc_c / kMiB:.3f} MiB vs working_set {wc_w / kMiB:.3f} MiB ({ratio:.1f}% resident)."
                    )
        if s["heap_top_modules"]:
            lines.extend(["", "| Heap Top Module | MiB | Share |", "|---|---:|---:|"])
            for row in s["heap_top_modules"][:min(top, 10)]:
                lines.append(f"| `{row['module']}` | {int(row['requested_bytes']) / kMiB:.3f} | {row['share_pct']:.2f}% |")
        if s["vad_coverage"]:
            vc = s["vad_coverage"]
            ws_b = vc.get("working_set_bytes")
            ws_disp = f"{int(ws_b) / kMiB:.3f} MiB" if ws_b is not None else "unavailable"
            lines.append(
                f"- Virtual memory (`{vc['replay_depth']}`): committed {int(vc['committed_bytes']) / kMiB:.3f} MiB, "
                f"WS {ws_disp}, exact {vc['exact_coverage_pct']:.2f}%."
            )
            if s["vad_by_driver"]:
                lines.append("  - Driver origins: " + ", ".join(f"`{r['driver_origin']}` ({int(r['committed_bytes']) / kMiB:.1f} MiB)" for r in s["vad_by_driver"][:5]))
            if s["vad_by_owner"]:
                lines.append("  - Engine owners: " + ", ".join(f"`{r['engine_owner']}` ({int(r['committed_bytes']) / kMiB:.1f} MiB)" for r in s["vad_by_owner"][:5]))
        lines.append("")
    return "\n".join(lines)
