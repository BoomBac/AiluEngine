"""Single-snapshot exact accounting reconciliation and cross-domain negative guards."""

from analysis.gpu_ledger import InventoryNativeIdentity, ManagedPhysicalBytes
import json
from pathlib import Path

from analysis.comparability import CheckSameSampleIdentity, UnwrapValue

kMiB = 1024 ** 2


def _MetricLookup(snapshot):
    by_id = {}
    for metric in snapshot.get("metrics", ()):
        by_id[metric["id"]] = metric
    return by_id


def _FormatIntOrNone(val):
    return str(int(val)) if val is not None else None


def _ReconcileProcess(bundle):
    snap = bundle["snapshot"]
    by_id = _MetricLookup(snap)
    proc = snap.get("process", {})
    coll = snap.get("collection", {})

    vmmap_commit = by_id.get("os_process.process.commit")
    vmmap_ws = by_id.get("os_process.process.working_set")
    vmmap_priv = by_id.get("os_process.process.private_commit")
    counter_priv = by_id.get("os_process.counter_sample.private_commit")
    counter_ws = by_id.get("os_process.counter_sample.working_set")

    region_metrics = [
        m for m in snap.get("metrics", ())
        if m.get("domain") == "os_region" and m.get("source") == "vmmap"
        and "parent_scope" not in m and m.get("scope") not in ("free", "total", "writecombine")
    ]

    ledgers = []
    non_additive = []
    anomalies = []
    ev_ids = set()

    if vmmap_commit and vmmap_commit.get("value") is not None:
        ev_ids.add(vmmap_commit["evidence_id"])
        for metric_name, denom_metric in (("commit", vmmap_commit), ("working_set", vmmap_ws)):
            if not denom_metric or denom_metric.get("value") is None:
                continue
            denom = int(denom_metric["value"])
            parts = []
            sum_parts = 0
            for m in sorted(region_metrics, key=lambda x: x["scope"]):
                if m.get("metric") != metric_name or m.get("value") is None:
                    continue
                val = int(m["value"])
                parts.append({
                    "label": m["scope"],
                    "value": str(val),
                    "unit": "bytes",
                    "source": m["source"],
                    "evidence_id": m["evidence_id"],
                })
                sum_parts += val
                ev_ids.add(m["evidence_id"])
            residual = denom - sum_parts
            if residual < 0:
                anomalies.append(f"Negative VMMap {metric_name} residual: {residual} B")
            # Also check parent vs child region partition from regions.jsonl if present.
            reg_cov = (snap.get("tables", {}).get("regions") or {}).get("coverage") or {}
            delta_map = reg_cov.get("summary_minus_parent_bytes") or {}
            parent_delta = delta_map.get(metric_name)
            ledger_status = "reconciled" if (residual == 0 and (parent_delta in (None, "0"))) else ("anomaly" if residual < 0 else "partial")
            ledgers.append({
                "ledger": f"vmmap_{metric_name}",
                "status": ledger_status,
                "consistency": "exact_within_vmmap_snapshot" if ledger_status == "reconciled" else "partial",
                "denominator": {
                    "id": denom_metric["id"],
                    "metric": metric_name,
                    "unit": "bytes",
                    "value": str(denom),
                    "source": "vmmap",
                    "evidence_id": denom_metric["evidence_id"],
                },
                "parts": parts,
                "sum_parts_bytes": str(sum_parts),
                "residual_bytes": str(residual),
                "unknown_bytes": "0",
                "tolerance_bytes": "0",
                "tolerance_reason": "Exact integer KiB-aligned VMMap summary-to-category partition; zero tolerance.",
                "parent_region_summary_delta_bytes": parent_delta,
                "evidence_ids": sorted(ev_ids),
            })

        # Private Data subset check: Private Data = write_combine + private_data_other (never add onto Private Data).
        priv_data_commit = by_id.get("os_region.private_data.commit")
        wc_commit = by_id.get("os_region.write_combine.commit")
        other_commit = by_id.get("os_region.private_data_other.commit")
        if priv_data_commit and priv_data_commit.get("value") is not None and wc_commit and wc_commit.get("value") is not None and other_commit and other_commit.get("value") is not None:
            pd_val = int(priv_data_commit["value"])
            wc_val = int(wc_commit["value"])
            oth_val = int(other_commit["value"])
            pd_res = pd_val - (wc_val + oth_val)
            if pd_res < 0:
                anomalies.append(f"Negative Private Data subset residual: {pd_res} B")
            ledgers.append({
                "ledger": "vmmap_private_data_subset_commit",
                "status": "reconciled" if pd_res == 0 else ("anomaly" if pd_res < 0 else "partial"),
                "consistency": "exact_within_vmmap_snapshot",
                "denominator": {
                    "id": priv_data_commit["id"],
                    "metric": "commit",
                    "unit": "bytes",
                    "value": str(pd_val),
                    "source": "vmmap",
                    "evidence_id": priv_data_commit["evidence_id"],
                },
                "parts": [
                    {"label": "write_combine (subset)", "value": str(wc_val), "unit": "bytes", "source": "vmmap", "evidence_id": wc_commit["evidence_id"]},
                    {"label": "private_data_other (subset)", "value": str(oth_val), "unit": "bytes", "source": "vmmap", "evidence_id": other_commit["evidence_id"]},
                ],
                "sum_parts_bytes": str(wc_val + oth_val),
                "residual_bytes": str(pd_res),
                "unknown_bytes": "0",
                "tolerance_bytes": "0",
                "tolerance_reason": "WriteCombine + private_data_other is a mutually exclusive sub-partition of Private Data; never add onto Private Data.",
                "evidence_ids": [priv_data_commit["evidence_id"]],
            })

        # VMMap Total.private_commit vs category Private column (note VMMap classification quirk).
        if vmmap_priv and vmmap_priv.get("value") is not None:
            priv_total = int(vmmap_priv["value"])
            priv_sum = sum(
                int(m["value"]) for m in region_metrics
                if m.get("metric") == "private_commit" and m.get("value") is not None
            )
            non_additive.append({
                "label": "vmmap_private_commit_summary_vs_category_sum",
                "additive": False,
                "summary_bytes": str(priv_total),
                "category_sum_bytes": str(priv_sum),
                "delta_bytes": str(priv_total - priv_sum),
                "note": "VMMap summary Private vs category Private column may differ due to VMMap COW/shareable classification; not forced to zero.",
            })

    if counter_priv and counter_priv.get("value") is not None:
        ev_ids.add(counter_priv["evidence_id"])
        obs = {
            "label": "get_process_memory_info_counters",
            "additive": False,
            "consistency": "non_atomic",
            "private_commit_bytes": counter_priv["value"],
            "working_set_bytes": counter_ws["value"] if counter_ws else None,
            "evidence_id": counter_priv["evidence_id"],
            "note": "GetProcessMemoryInfo counter sample; distinct timestamp from VMMap and never summed with VMMap or Engine metrics.",
        }
        if vmmap_priv and vmmap_priv.get("value") is not None:
            obs["vmmap_minus_counter_private_commit_bytes"] = str(int(vmmap_priv["value"]) - int(counter_priv["value"]))
        non_additive.append(obs)

    if not ledgers and counter_priv and counter_priv.get("value") is not None:
        status = "partial"
        note = "L0 counter sample only; category breakdown requires L1 VMMap."
    elif anomalies:
        status = "anomaly"
        note = "; ".join(anomalies)
    elif ledgers and all(l["status"] == "reconciled" for l in ledgers):
        status = "reconciled"
        note = "VMMap process commit, working set, and Private Data subset reconciled with zero residual."
    elif ledgers:
        status = "partial"
        note = "One or more VMMap ledgers have non-zero residual or partial detail coverage."
    else:
        status = "unavailable"
        note = "No process memory metrics available in snapshot."

    return {
        "domain": "process",
        "status": status,
        "consistency": coll.get("consistency", "non_atomic"),
        "sample_identity": {
            "run_id": bundle["run_id"],
            "snapshot_id": bundle["snapshot_id"],
            "pid": proc.get("pid"),
            "creation_time_utc": UnwrapValue(proc.get("creation_time_utc")),
            "legacy_identity": bool(bundle["manifest"].get("legacy_identity")),
        },
        "ledgers": ledgers,
        "non_additive_observations": non_additive,
        "anomalies": anomalies,
        "evidence_ids": sorted(ev_ids),
        "note": note,
    }


def _ReconcileHeap(bundle):
    snap = bundle["snapshot"]
    proc = snap.get("process", {})
    coll = snap.get("collection", {})
    acct = bundle.get("heap_accounting")
    cov = bundle.get("heap_coverage")

    if not acct:
        return {
            "domain": "heap",
            "status": "unavailable",
            "consistency": coll.get("consistency", "unknown"),
            "sample_identity": {"run_id": bundle["run_id"], "snapshot_id": bundle["snapshot_id"], "pid": proc.get("pid")},
            "ledgers": [],
            "non_additive_observations": [],
            "anomalies": [],
            "evidence_ids": [],
            "note": "No heap_accounting.json in run directory (requires L2 heap capture/import).",
        }

    ledgers = []
    non_additive = []
    anomalies = list(acct.get("anomalies") or ())
    ev_ids = [
        item["id"] for item in bundle["manifest"].get("evidence", ())
        if item["id"].startswith(("umdh", "heap_walk", "target_dmp", "adjacent_vmmap"))
    ]

    for hkey, hval in sorted(acct.get("heaps", {}).items()):
        scope = hval.get("accounting_scope")
        if scope == "frozen_heap":
            commit = int(hval["heap_backing_commit_bytes"])
            live = int(hval["live_block_bytes"])
            free = int(hval["free_committed_bytes"])
            overhead = int(hval["accounting_overhead_bytes"])
            residual = int(hval["residual_bytes"])
            computed_res = commit - (live + free + overhead)
            if computed_res != residual:
                anomalies.append(f"Heap {hkey} stored residual ({residual}) != computed ({computed_res})")
            if residual < 0:
                anomalies.append(f"Heap {hkey} negative residual: {residual} B")
            ledgers.append({
                "ledger": f"frozen_heap_{hkey}",
                "status": "anomaly" if residual < 0 or computed_res != residual else ("reconciled" if residual == 0 else "partial"),
                "consistency": "frozen",
                "denominator": {
                    "id": f"heap.{hkey}.commit",
                    "metric": "heap_backing_commit_bytes",
                    "unit": "bytes",
                    "value": str(commit),
                    "source": "cdb_frozen_heap_walk",
                    "evidence_id": ev_ids[0] if ev_ids else "heap_walk",
                },
                "parts": [
                    {"label": "live_block_bytes", "value": str(live), "unit": "bytes", "source": "cdb_frozen_heap_walk"},
                    {"label": "free_committed_bytes", "value": str(free), "unit": "bytes", "source": "cdb_frozen_heap_walk"},
                    {"label": "accounting_overhead_bytes", "value": str(overhead), "unit": "bytes", "source": "cdb_frozen_heap_walk"},
                ],
                "sum_parts_bytes": str(live + free + overhead),
                "residual_bytes": str(computed_res),
                "unknown_bytes": "0",
                "tolerance_bytes": "0",
                "tolerance_reason": "Exact frozen minidump !heap walk integer byte accounting; zero arbitrary tolerance.",
                "evidence_ids": ev_ids,
            })
            adj = hval.get("adjacent_vmmap_observation") or {}
            if adj.get("vmmap_heap1_commit_bytes") is not None:
                non_additive.append({
                    "label": f"adjacent_vmmap_heap1_vs_frozen_{hkey}",
                    "additive": False,
                    "consistency": "non_atomic",
                    "vmmap_heap1_commit_bytes": adj["vmmap_heap1_commit_bytes"],
                    "frozen_commit_bytes": str(commit),
                    "delta_bytes": adj.get("delta_bytes"),
                    "note": adj.get("note") or "Cross-sample observation only; never equate non-frozen VMMap and frozen heap walk.",
                })
        else:
            live = int(hval["live_block_bytes"])
            ledgers.append({
                "ledger": f"umdh_only_{hkey}",
                "status": "partial",
                "consistency": "non_atomic",
                "denominator": {
                    "id": f"heap.{hkey}.live_requested",
                    "metric": "live_block_bytes",
                    "unit": "bytes",
                    "value": str(live),
                    "source": "umdh",
                    "evidence_id": ev_ids[0] if ev_ids else "umdh",
                },
                "parts": [],
                "sum_parts_bytes": None,
                "residual_bytes": None,
                "unknown_bytes": None,
                "tolerance_bytes": None,
                "tolerance_reason": "UMDH-only capture has no heap_backing_commit_bytes, free_committed, or overhead.",
                "evidence_ids": ev_ids,
            })

    if cov:
        denom_live = int(cov["denominator_live_bytes"])
        bmap = cov["bytes"]
        parts = [
            {"label": k, "value": bmap[k], "unit": "bytes", "source": "heap_attribution"}
            for k in ("business_attributed", "third_party_or_driver", "os_crt_only", "missing_stack", "unmapped")
            if k in bmap
        ]
        attr_sum = sum(int(p["value"]) for p in parts)
        attr_res = denom_live - attr_sum
        missing_b = int(bmap.get("missing_stack", 0))
        unmapped_b = int(bmap.get("unmapped", 0))
        if attr_res != 0:
            anomalies.append(f"Heap attribution coverage partition mismatch: {attr_res} B")
        ledgers.append({
            "ledger": "heap_live_attribution_coverage",
            "status": "reconciled" if attr_res == 0 else "anomaly",
            "consistency": acct.get("consistency", "non_atomic"),
            "denominator": {
                "id": "heap.all.live_requested",
                "metric": "denominator_live_bytes",
                "unit": "bytes",
                "value": str(denom_live),
                "source": "heap_attribution",
                "evidence_id": "heap_coverage",
            },
            "parts": parts,
            "sum_parts_bytes": str(attr_sum),
            "residual_bytes": str(attr_res),
            "unknown_bytes": str(missing_b + unmapped_b),
            "coverage_pct": cov.get("stack_coverage_pct"),
            "tolerance_bytes": "0",
            "tolerance_reason": "Exact integer sum over mutually exclusive exclusive-attribution buckets; missing_stack remains in unknown_bytes.",
            "evidence_ids": ev_ids,
        })

    if anomalies:
        status = "anomaly"
    elif any(l["ledger"].startswith("frozen_heap_") for l in ledgers) and all(l["status"] == "reconciled" for l in ledgers):
        status = "reconciled"
    else:
        status = "partial"

    return {
        "domain": "heap",
        "status": status,
        "consistency": acct.get("consistency", coll.get("consistency", "non_atomic")),
        "sample_identity": {
            "run_id": bundle["run_id"],
            "snapshot_id": bundle["snapshot_id"],
            "pid": proc.get("pid"),
            "creation_time_utc": UnwrapValue(proc.get("creation_time_utc")),
            "legacy_identity": bool(bundle["manifest"].get("legacy_identity")),
        },
        "ledgers": ledgers,
        "non_additive_observations": non_additive,
        "anomalies": anomalies,
        "evidence_ids": ev_ids,
        "note": "Frozen heap walk closed exact commit ledger." if status == "reconciled" else "Partial or anomalous heap ledger; inspect residual and unknown_bytes.",
    }


def _ReconcileVirtualMemory(bundle):
    snap = bundle["snapshot"]
    proc = snap.get("process", {})
    coll = snap.get("collection", {})
    cov = bundle.get("vad_coverage")
    if not cov:
        return {
            "domain": "virtual_memory",
            "status": "unavailable",
            "consistency": coll.get("consistency", "unknown"),
            "sample_identity": {"run_id": bundle["run_id"], "snapshot_id": bundle["snapshot_id"], "pid": proc.get("pid")},
            "ledgers": [],
            "non_additive_observations": [],
            "anomalies": [],
            "evidence_ids": [],
            "note": "No vad_coverage.json in run directory (requires L3 virtual_memory capture/import).",
        }

    ev_ids = [item["id"] for item in bundle["manifest"].get("evidence", ()) if item["id"] in ("vmmap_csv", "vad_scan", "vad_trace_log", "derived_origins_csv")]
    commit = int(cov["committed_bytes"])
    exact = int(cov["attributed_exact_bytes"])
    corr = int(cov["attributed_correlated_bytes"])
    unk = int(cov["unknown_bytes"])
    ambig = int(cov.get("ambiguous_bytes", 0))
    sum_parts = exact + corr + unk
    residual = commit - sum_parts
    anomalies = []
    if residual < 0:
        anomalies.append(f"Negative VAD origin residual: {residual} B")
    elif residual != 0:
        anomalies.append(f"Non-zero VAD origin residual: {residual} B")

    ledgers = [{
        "ledger": "vad_committed_attribution",
        "status": "anomaly" if residual != 0 else ("reconciled" if cov.get("replay_depth") == "raw_events" else "partial"),
        "consistency": coll.get("consistency", "trace_window"),
        "denominator": {
            "id": "os_region.vad.committed",
            "metric": "committed_bytes",
            "unit": "bytes",
            "value": str(commit),
            "source": "vad_attribution",
            "evidence_id": ev_ids[0] if ev_ids else "vad_scan",
        },
        "parts": [
            {"label": "attributed_exact_bytes", "value": str(exact), "unit": "bytes", "source": "vad_attribution"},
            {"label": "attributed_correlated_bytes", "value": str(corr), "unit": "bytes", "source": "vad_attribution"},
            {"label": "unknown_bytes", "value": str(unk), "unit": "bytes", "source": "vad_attribution"},
        ],
        "sum_parts_bytes": str(sum_parts),
        "residual_bytes": str(residual),
        "unknown_bytes": str(unk),
        "coverage_pct": cov.get("exact_coverage_pct"),
        "tolerance_bytes": "0",
        "tolerance_reason": "Exact integer sub-interval split; ambiguous_bytes is a subset of attributed_correlated_bytes and is not added separately.",
        "evidence_ids": ev_ids,
    }]

    non_additive = [
        {
            "label": "vad_subsets_and_residency",
            "additive": False,
            "reserved_only_uncommitted_bytes": cov.get("reserved_only_bytes"),
            "working_set_bytes": cov.get("working_set_bytes"),
            "non_resident_commit_bytes": cov.get("non_resident_commit_bytes"),
            "writecombine_commit_bytes": cov.get("writecombine_commit_bytes"),
            "writecombine_ws_bytes": cov.get("writecombine_ws_bytes"),
            "ambiguous_subset_of_correlated_bytes": str(ambig),
            "note": "Reserved-only, working set, WriteCombine, and ambiguous subsets MUST NOT be summed onto committed_bytes.",
        }
    ]
    if subset := cov.get("formerly_unmatched_subset"):
        non_additive.append({
            "label": "formerly_unmatched_writecombine_subset",
            "additive": False,
            **subset,
        })

    if cov.get("working_set_bytes") is not None and cov.get("non_resident_commit_bytes") is not None:
        ws = int(cov["working_set_bytes"])
        non_res = int(cov["non_resident_commit_bytes"])
        ws_res = commit - (ws + non_res)
        if ws_res < 0:
            anomalies.append(f"Negative VAD residency residual: {ws_res} B")
        ledgers.append({
            "ledger": "vad_commit_residency_partition",
            "status": "reconciled" if ws_res == 0 else "anomaly",
            "consistency": coll.get("consistency", "trace_window"),
            "denominator": {
                "id": "os_region.vad.committed",
                "metric": "committed_bytes",
                "unit": "bytes",
                "value": str(commit),
                "source": "vad_scan",
                "evidence_id": ev_ids[0] if ev_ids else "vad_scan",
            },
            "parts": [
                {"label": "working_set_bytes", "value": str(ws), "unit": "bytes", "source": "vad_scan"},
                {"label": "non_resident_commit_bytes", "value": str(non_res), "unit": "bytes", "source": "vad_scan"},
            ],
            "sum_parts_bytes": str(ws + non_res),
            "residual_bytes": str(ws_res),
            "unknown_bytes": "0",
            "tolerance_bytes": "0",
            "tolerance_reason": "Exact integer commit = resident_ws + non_resident_commit.",
            "evidence_ids": ev_ids,
        })

    status = "anomaly" if anomalies else ("reconciled" if cov.get("replay_depth") == "raw_events" and unk == 0 else "partial")
    return {
        "domain": "virtual_memory",
        "status": status,
        "consistency": coll.get("consistency", "trace_window"),
        "sample_identity": {
            "run_id": bundle["run_id"],
            "snapshot_id": bundle["snapshot_id"],
            "pid": proc.get("pid"),
            "creation_time_utc": UnwrapValue(proc.get("creation_time_utc")),
            "legacy_identity": bool(bundle["manifest"].get("legacy_identity")),
        },
        "ledgers": ledgers,
        "non_additive_observations": non_additive,
        "anomalies": anomalies,
        "evidence_ids": ev_ids,
        "note": f"Replay depth: {cov.get('replay_depth')}; unknown={unk} B, ambiguous={ambig} B.",
    }


def _ReconcileEngine(bundle):
    stats = bundle.get("engine_stats")
    inv = bundle.get("engine_inventory")
    proc = bundle["snapshot"].get("process", {})
    if not stats and not inv:
        return {
            "domain": "engine",
            "status": "unavailable",
            "consistency": "unknown",
            "sample_identity": {"run_id": bundle["run_id"], "snapshot_id": bundle["snapshot_id"], "pid": proc.get("pid")},
            "ledgers": [],
            "non_additive_observations": [],
            "anomalies": [],
            "evidence_ids": [],
            "note": "No engine_stats.json or engine_inventory.json in run directory.",
        }

    ledgers = []
    non_additive = []
    anomalies = []
    ev_ids = []
    if stats:
        ev_ids.append("engine_stats_json")
        pools = stats.get("pools") or []
        unique_cap = 0
        unique_used = 0
        shared_views = 0
        for p in pools:
            if p.get("shares_backing"):
                shared_views += 1
                continue
            unique_cap += int(p.get("capacity_bytes") or 0)
            unique_used += int(p.get("used_bytes") or 0)
        ledgers.append({
            "ledger": "engine_pool_unique_capacity_utilization",
            "status": "correlated_only",
            "consistency": "non_atomic",
            "denominator": {
                "id": "engine_pool.unique.capacity_bytes",
                "metric": "unique_pool_capacity_bytes",
                "unit": "bytes",
                "value": str(unique_cap),
                "source": "engine_stats",
                "evidence_id": "engine_stats_json",
            },
            "parts": [
                {"label": "unique_pool_used_bytes", "value": str(unique_used), "unit": "bytes", "source": "engine_stats"},
                {"label": "unique_pool_unused_or_cached_bytes", "value": str(max(unique_cap - unique_used, 0)), "unit": "bytes", "source": "engine_stats"},
            ],
            "sum_parts_bytes": str(max(unique_cap, unique_used)),
            "residual_bytes": str(unique_cap - unique_used),
            "unknown_bytes": "0",
            "tolerance_bytes": "0",
            "tolerance_reason": f"Excludes {shared_views} shares_backing sub-view pools; engine pools are logical/correlated and never summed with OS or DXGI.",
            "evidence_ids": ["engine_stats_json"],
        })
        dxgi = stats.get("dxgi") or {}
        if dxgi.get("available"):
            non_additive.append({
                "label": "dxgi_vidmm_usage_vs_budget",
                "additive": False,
                "consistency": "non_atomic",
                "adapter_name": dxgi.get("adapter_name"),
                "local_current_usage_bytes": str(dxgi.get("local_current_usage_bytes")),
                "local_budget_bytes": str(dxgi.get("local_budget_bytes")),
                "non_local_current_usage_bytes": str(dxgi.get("non_local_current_usage_bytes")),
                "note": "DXGI VidMm usage is driver/adapter-reported and MUST NOT be summed with Engine logical bytes or OS working set.",
            })

    if inv:
        ev_ids.append("engine_inventory_json")
        resources = inv.get("gpu_resources") or []
        seen_shared = set()
        dedup_native = 0
        unmanaged_native = 0
        raw_native_sum = 0
        logical_sum = 0
        retiring_native = 0
        for res in resources:
            logical_sum += int(res.get("logical_bytes") or 0)
            nat = res.get("native_allocation_bytes")
            if nat is None:
                continue
            nat_i = int(nat)
            raw_native_sum += nat_i
            sb_id = InventoryNativeIdentity(res, "0x0")
            if sb_id != "0x0":
                if sb_id in seen_shared:
                    continue
                seen_shared.add(sb_id)
            if not (res.get("allocation") or {}).get("managed"):
                unmanaged_native += nat_i
            dedup_native += nat_i
            if res.get("state") == "retiring":
                retiring_native += nat_i
        physical_ledger = inv.get("gpu_memory") or {}
        managed_physical = None
        try:
            managed_physical = ManagedPhysicalBytes(physical_ledger)
        except (KeyError, TypeError, ValueError) as error:
            anomalies.append(str(error))
        requirements_native = dedup_native
        if managed_physical is not None:
            dedup_native = managed_physical + unmanaged_native
        reported_unique = int((inv.get("summary") or {}).get("unique_native_backing_bytes") or dedup_native)
        if managed_physical is None and not (inv.get("summary") or {}).get("truncated") and reported_unique != dedup_native:
            anomalies.append(f"Inventory unique_native_backing_bytes ({reported_unique}) != deduplicated sum ({dedup_native})")
        non_additive.append({
            "label": "engine_gpu_inventory_deduplicated_backing",
            "additive": False,
            "consistency": "non_atomic",
            "unique_native_backing_bytes": str(reported_unique),
            "recomputed_dedup_native_bytes": str(dedup_native),
            "raw_non_dedup_native_sum_bytes": str(raw_native_sum),
            "inventory_native_requirements_bytes": str(requirements_native),
            "managed_physical_backing_bytes": str(managed_physical) if managed_physical is not None else None,
            "summary_vs_ledger_sample_delta_bytes": str(reported_unique - dedup_native),
            "total_logical_bytes": str(logical_sum),
            "retiring_unique_native_bytes": str(retiring_native),
            "note": "Managed capacity comes from complete ledger; inventory requirements deduplicate allocation IDs, unmanaged parents deduplicate backing IDs. Summary/ledger sampling is non-atomic; partial inventory cannot reconcile unmanaged totals.",
        })

    return {
        "domain": "engine",
        "status": "anomaly" if anomalies else "correlated_only",
        "consistency": "non_atomic",
        "sample_identity": {
            "run_id": bundle["run_id"],
            "snapshot_id": bundle["snapshot_id"],
            "pid": proc.get("pid"),
            "creation_time_utc": UnwrapValue(proc.get("creation_time_utc")),
        },
        "ledgers": ledgers,
        "non_additive_observations": non_additive,
        "anomalies": anomalies,
        "evidence_ids": ev_ids,
        "note": "Engine telemetry is logical/driver-correlated; never summed with OS VMMap or heap allocations.",
    }


def ReconcileRun(bundle, domain="all"):
    """Reconcile ledgers within a single snapshot bundle for the requested domain."""
    valid_domains = ("process", "heap", "virtual_memory", "engine", "all")
    if domain not in valid_domains:
        raise ValueError(f"Unsupported reconcile domain {domain!r}; expected one of {valid_domains}")
    if domain == "all":
        domains = ("process", "heap", "virtual_memory", "engine")
    else:
        domains = (domain,)
    results = {}
    for dom in domains:
        if dom == "process":
            results[dom] = _ReconcileProcess(bundle)
        elif dom == "heap":
            results[dom] = _ReconcileHeap(bundle)
        elif dom == "virtual_memory":
            results[dom] = _ReconcileVirtualMemory(bundle)
        elif dom == "engine":
            results[dom] = _ReconcileEngine(bundle)
    return {
        "schema_version": 1,
        "run_id": bundle["run_id"],
        "snapshot_id": bundle["snapshot_id"],
        "pid": bundle["snapshot"]["process"]["pid"],
        "domains": results,
    }


def ReconcileExactAcrossBundles(bundles, domain="process"):
    """Negative-guard entrypoint: refuses exact reconciliation across distinct samples/PIDs/modes."""
    if not bundles:
        raise ValueError("At least one bundle is required for reconciliation")
    if len(bundles) > 1:
        anchor = bundles[0]
        for other in bundles[1:]:
            ok, reason = CheckSameSampleIdentity(anchor, other)
            if not ok:
                return {
                    "schema_version": 1,
                    "status": "rejected",
                    "domain": domain,
                    "reason": reason,
                    "additive": False,
                }
    return ReconcileRun(bundles[0], domain=domain)


def SumMetricsStrict(metrics):
    """Negative-guard helper: only sums mutually exclusive metrics with identical domain, metric, unit, and evidence."""
    if not metrics:
        return {"status": "rejected", "reason": "Empty metric set", "value": None}
    domains = {m["domain"] for m in metrics}
    metric_names = {m["metric"] for m in metrics}
    units = {m["unit"] for m in metrics}
    evidences = {m["evidence_id"] for m in metrics}
    if len(units) > 1:
        return {"status": "rejected", "reason": f"Incompatible units cannot be summed: {sorted(units)}", "value": None}
    if len(metric_names) > 1:
        return {"status": "rejected", "reason": f"Distinct metric semantics cannot be summed: {sorted(metric_names)}", "value": None}
    if len(domains) > 1:
        return {"status": "rejected", "reason": f"Distinct statistical domains cannot be summed: {sorted(domains)}", "value": None}
    if len(evidences) > 1:
        return {"status": "rejected", "reason": f"Distinct collector evidences cannot be summed: {sorted(evidences)}", "value": None}
    scopes = {m["scope"] for m in metrics}
    if any("parent_scope" in m and m["parent_scope"] in scopes for m in metrics):
        return {"status": "rejected", "reason": "Cannot sum parent scope together with its child subset scope", "value": None}
    if any(m.get("value") is None for m in metrics):
        return {"status": "rejected", "reason": "Cannot sum null/unavailable metrics", "value": None}
    total = sum(int(m["value"]) for m in metrics)
    return {"status": "ok", "reason": None, "value": str(total), "unit": next(iter(units))}


def FormatReconcileMarkdown(reconcile_doc):
    """Render deterministic Markdown summary of reconciliation results."""
    lines = [
        f"# Reconciliation Report (`{reconcile_doc['run_id']}:{reconcile_doc['snapshot_id']}`)",
        "",
        f"PID: `{reconcile_doc['pid']}`",
    ]
    for dom, doc in reconcile_doc["domains"].items():
        if doc["status"] == "unavailable" and len(reconcile_doc["domains"]) > 1:
            continue
        lines.extend(["", f"## Domain: `{dom}` — {doc['status']} (`{doc['consistency']}`)", "", doc["note"]])
        for ledger in doc.get("ledgers", ()):
            denom = ledger["denominator"]
            d_val = int(denom["value"])
            res_str = ledger.get("residual_bytes")
            res_disp = f"{int(res_str)} B" if res_str is not None else "unavailable"
            lines.extend([
                "",
                f"### Ledger `{ledger['ledger']}` ({ledger['status']})",
                f"- Denominator `{denom['metric']}`: {d_val / kMiB:.3f} MiB ({d_val} B) [`{denom['evidence_id']}`]",
                f"- Residual: {res_disp} | Unknown: {ledger.get('unknown_bytes') or '0'} B | Tolerance: {ledger.get('tolerance_bytes')} B ({ledger.get('tolerance_reason')})",
            ])
            if ledger.get("parts"):
                lines.extend(["", "| Subset | MiB | Bytes |", "|---|---:|---:|"])
                for p in ledger["parts"]:
                    pv = int(p["value"])
                    lines.append(f"| {p['label']} | {pv / kMiB:.3f} | {pv} |")
        for obs in doc.get("non_additive_observations", ()):
            lines.append(f"- Non-additive observation `{obs['label']}`: {obs.get('note')}")
        if doc.get("anomalies"):
            lines.append(f"- Anomalies: {'; '.join(doc['anomalies'])}")
    lines.append("")
    return "\n".join(lines)
