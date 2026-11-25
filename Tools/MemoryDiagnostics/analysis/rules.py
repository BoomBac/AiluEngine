"""Deterministic diagnostic rules engine (T5.4). Suggests next CLI commands without auto-mutating."""

from analysis.comparability import ExtractDimensions
from analysis.reconcile import ReconcileRun

kRuleVersion = "1.0"
kMiB = 1024 ** 2


def _RuleResult(
    rule_id,
    status,
    pressure_domain,
    priority,
    confidence,
    required_metrics,
    comparability_status,
    explanation,
    evidence,
    falsification,
    next_command,
):
    return {
        "rule_id": rule_id,
        "version": kRuleVersion,
        "status": status,
        "pressure_domain": pressure_domain,
        "priority": priority,
        "confidence": confidence,
        "required_metrics": required_metrics,
        "comparability_status": comparability_status,
        "explanation": explanation,
        "evidence": evidence,
        "falsification_conditions": falsification,
        "next_command": next_command,
    }


def _FindMetric(bundle, metric_id):
    for m in bundle["snapshot"].get("metrics", ()):
        if m["id"] == metric_id:
            return m
    return None


def _MetricInt(bundle, metric_id):
    m = _FindMetric(bundle, metric_id)
    if m and m.get("value") is not None and m["unit"] in ("bytes", "count"):
        return int(m["value"])
    return None


def _IsHighResidentOrCommit(ws_bytes, commit_bytes):
    return (ws_bytes is not None and ws_bytes >= 256 * kMiB) or (commit_bytes is not None and commit_bytes >= 512 * kMiB)


def EvaluateSnapshotRules(bundle):
    """Evaluate diagnostic rules against a single snapshot bundle."""
    run_dir = str(bundle["snapshot_dir"])
    pid = bundle["snapshot"]["process"]["pid"]
    dim = ExtractDimensions(bundle)
    reconciled = ReconcileRun(bundle, domain="all")
    findings = []

    # 1. SYMBOL_OR_COVERAGE_GAP
    heap_cov = bundle.get("heap_coverage")
    vad_cov = bundle.get("vad_coverage")
    stats = bundle.get("engine_stats") or {}
    alloc_stats = stats.get("allocator") or {}
    gaps = []
    gap_ev = []
    if heap_cov:
        stack_pct = heap_cov.get("stack_coverage_pct", 100.0)
        sym_pct = heap_cov.get("symbol_coverage_pct", 100.0)
        missing_b = int(heap_cov["bytes"].get("missing_stack", 0))
        if stack_pct < 95.0 or sym_pct < 85.0 or missing_b > 0:
            gaps.append(f"heap stack={stack_pct:.2f}%, symbol={sym_pct:.2f}%, missing_stack={missing_b} B")
            gap_ev.append("coverage.json")
    if vad_cov:
        depth = vad_cov.get("replay_depth")
        exact_pct = vad_cov.get("exact_coverage_pct", 100.0)
        unk_b = int(vad_cov.get("unknown_bytes", 0))
        if depth != "raw_events" or exact_pct < 80.0 or unk_b > 0:
            gaps.append(f"vad depth={depth}, exact={exact_pct:.2f}%, unknown={unk_b} B")
            gap_ev.append("vad_coverage.json")
    if alloc_stats and alloc_stats.get("detailed_tracking_available") is False:
        gaps.append(f"allocator detailed tracking disabled ({alloc_stats.get('detailed_unavailable_reason')})")
        gap_ev.append("raw/engine_stats.json")

    if gaps:
        # Non-resident unknown should not be P0 automatically; elevate only if resident WS dominates or large missing share.
        is_resident_gap = bool(heap_cov and heap_cov.get("stack_coverage_pct", 100.0) < 50.0)
        findings.append(_RuleResult(
            "SYMBOL_OR_COVERAGE_GAP",
            "triggered",
            "coverage_quality",
            "P1" if is_resident_gap else "P2",
            "high",
            ["coverage.json", "vad_coverage.json", "engine_stats.allocator.detailed_tracking_available"],
            "single_snapshot",
            "Attribution or symbol coverage is incomplete; do not guess owners for unknown/unsymbolized bytes: " + "; ".join(gaps),
            gap_ev,
            "Providing matching PDBs / startup UST / raw L3 trace events eliminates unknown/missing_stack.",
            f"memory_diag.py run --exe <target.exe> --level 2 --target heap --out <next_run_dir>"
            if (heap_cov and not (bundle.get("heap_accounting") or {}).get("ust_stacks_present", True))
            else f"memory_diag.py report --run \"{run_dir}\" --top 30",
        ))
    elif heap_cov or vad_cov or alloc_stats:
        findings.append(_RuleResult(
            "SYMBOL_OR_COVERAGE_GAP", "not_triggered", "coverage_quality", "info", "high",
            ["coverage.json", "vad_coverage.json"], "single_snapshot",
            "Stack and symbol coverage within expected bounds.", [], "", "",
        ))
    else:
        findings.append(_RuleResult(
            "SYMBOL_OR_COVERAGE_GAP", "insufficient_data", "coverage_quality", "info", "none",
            ["coverage.json", "vad_coverage.json"], "single_snapshot",
            "L0/L1 snapshot has no L2 heap or L3 VAD attribution tables.", [],
            "Capture L2 heap or L3 virtual_memory to measure stack/symbol coverage.",
            f"memory_diag.py capture --pid {pid} --level 2 --target heap --out <next_run_dir>",
        ))

    # 2. WC_UNEXPLAINED (Single snapshot: large WriteCombine without L3 attribution or unexplained by Engine inventory/upload pools)
    wc_commit = _MetricInt(bundle, "os_region.write_combine.commit")
    wc_ws = _MetricInt(bundle, "os_region.write_combine.working_set")
    if wc_commit is not None and wc_commit > 0:
        if vad_cov:
            vad_unk = int(vad_cov.get("unknown_bytes", 0))
            if vad_unk > 0:
                prio = "P1" if (wc_ws is not None and wc_ws > 64 * kMiB) else "P2"
                findings.append(_RuleResult(
                    "WC_UNEXPLAINED", "triggered", "private_commit", prio, "medium",
                    ["os_region.write_combine.commit", "vad_coverage.unknown_bytes"], "single_snapshot",
                    f"WriteCombine commit={wc_commit} B (WS={wc_ws} B) with {vad_unk} B unattributed in VAD coverage; non-resident WriteCombine is not necessarily a leak.",
                    ["memory.json", "vad_coverage.json"],
                    "Full L3 trace from process startup or driver allocation events attribute remaining intervals.",
                    f"memory_diag.py top --run \"{run_dir}\" --domain virtual_memory --group driver_origin --limit 30",
                ))
            else:
                findings.append(_RuleResult(
                    "WC_UNEXPLAINED", "not_triggered", "private_commit", "info", "high",
                    ["os_region.write_combine.commit", "vad_coverage.unknown_bytes"], "single_snapshot",
                    "WriteCombine regions are covered by L3 VAD/WDDM attribution.", ["vad_coverage.json"], "", "",
                ))
        else:
            # L1 VMMap without L3: compare heuristically against engine upload/inventory non-additively.
            inv_unique = int((bundle.get("engine_inventory") or {}).get("summary", {}).get("unique_native_backing_bytes") or 0)
            is_low_ws = wc_ws is not None and wc_ws * 2 < wc_commit
            findings.append(_RuleResult(
                "WC_UNEXPLAINED", "triggered", "private_commit", "P2", "medium",
                ["os_region.write_combine.commit", "os_region.write_combine.working_set"], "single_snapshot",
                f"WriteCombine commit={wc_commit / kMiB:.1f} MiB (WS={wc_ws / kMiB:.1f} MiB) lacks L3 WDDM/VAD origin attribution"
                + ("; low working-set ratio indicates largely non-resident commit" if is_low_ws else "")
                + (f"; engine inventory unique native backing is {inv_unique / kMiB:.1f} MiB (distinct domain)" if inv_unique else "."),
                ["memory.json"],
                "L3 writecombine trace attributes regions to NVIDIA/D3D12/Engine callstacks; stable engine inventory does not rule out driver allocations.",
                f"memory_diag.py run --case <case_id> --level 3 --target writecombine --out <next_run_dir>",
            ))

    # 3. POOL_HIGH_WATER / OVER_CAPACITY (from engine_stats pools & cpu_assets)
    pools = stats.get("pools") or []
    if pools:
        hw_pools = []
        over_cap = []
        for p in pools:
            if p.get("shares_backing"):
                continue
            used = int(p.get("used_bytes") or 0)
            cap = int(p.get("capacity_bytes") or 0)
            retired = int(p.get("retired_bytes") or 0)
            if cap >= 1024 * 1024 and used * 4 <= cap and retired == 0:
                hw_pools.append(f"{p['name']} (used={used} B, cap={cap} B)")
            if cap >= 4 * kMiB and used * 10 <= cap:
                over_cap.append(f"{p['name']} ({used}/{cap} B)")
        if hw_pools:
            findings.append(_RuleResult(
                "POOL_HIGH_WATER", "triggered", "pool_capacity", "P2", "medium",
                ["engine_stats.pools[].used_bytes", "engine_stats.pools[].capacity_bytes"], "single_snapshot",
                "One or more backing pools hold high-water capacity well above active used_bytes (not proof of a leak): " + ", ".join(hw_pools[:5]),
                ["raw/engine_stats.json"],
                "Capture before/after idle cycles to check whether pool capacity stabilizes or shrinks under trim.",
                f"memory_diag.py diff --before \"{run_dir}\" --after <next_run_dir> --group pool",
            ))
        if over_cap:
            findings.append(_RuleResult(
                "OVER_CAPACITY", "triggered", "pool_capacity", "P2", "medium",
                ["engine_stats.pools[].used_bytes", "engine_stats.pools[].capacity_bytes"], "single_snapshot",
                "Pool capacity exceeds 10x active usage (candidate for capacity audit only; do not alter caps automatically): " + ", ".join(over_cap[:5]),
                ["raw/engine_stats.json"],
                "Peak transient demand within the frame may require the reserved slab size.",
                f"memory_diag.py report --run \"{run_dir}\" --domain engine",
            ))

    # 4. Heap negative residual or high free/overhead check
    heap_rec = reconciled["domains"].get("heap", {})
    if heap_rec.get("status") == "anomaly":
        findings.append(_RuleResult(
            "HEAP_BACKING_GROWTH", "triggered", "private_commit", "P1", "high",
            ["heap.primary_heap.commit", "heap.primary_heap.residual"], "single_snapshot",
            "Frozen heap accounting detected anomalies: " + "; ".join(heap_rec.get("anomalies", ())),
            ["heap_accounting.json"],
            "Re-verify !heap walk coverage and heap_base selection.",
            f"memory_diag.py reconcile --run \"{run_dir}\" --domain heap",
        ))

    # Summarize dominant resident pressure for L1/L2 guidance if no specific rule triggered higher.
    ws_cats = [
        (int(m["value"]), m["scope"])
        for m in bundle["snapshot"].get("metrics", ())
        if m.get("domain") == "os_region" and m.get("metric") == "working_set" and m.get("value") is not None
        and "parent_scope" not in m and m.get("scope") != "free"
    ]
    if ws_cats and not bundle.get("heap_accounting"):
        top_ws, top_scope = max(ws_cats)
        if top_scope == "heap" and top_ws >= 64 * kMiB:
            findings.append(_RuleResult(
                "HEAP_LIVE_GROWTH", "triggered", "resident_ws", "P1", "medium",
                ["os_region.heap.working_set"], "single_snapshot",
                f"OS Heap dominates resident working set ({top_ws / kMiB:.1f} MiB) without L2 heap callsite breakdown.",
                ["memory.json"],
                "L2 frozen heap dump / UMDH determines whether resident heap is live allocations, free committed pages, or debug tooling.",
                f"memory_diag.py run --exe <target.exe> --level 2 --target heap --freeze --authorize-freeze --out <next_run_dir>",
            ))

    return findings


def EvaluateDiffRules(diff_doc, before_bundle, after_bundle):
    """Evaluate diagnostic rules against a diff between two snapshots."""
    comp = diff_doc["comparability"]
    comp_status = comp["status"]
    before_ref = str(before_bundle["snapshot_dir"])
    after_ref = str(after_bundle["snapshot_dir"])
    findings = []

    if comp_status == "incomparable":
        findings.append(_RuleResult(
            "SYMBOL_OR_COVERAGE_GAP", "insufficient_data", "coverage_quality", "info", "low",
            ["comparability.status"], "incomparable",
            "Snapshots are incomparable across blocking dimensions; side-by-side values only, cannot conclude regression or leak.",
            [f"mismatches={len(comp['mismatches'])}"],
            "Capture matching workload, build configuration, and collection level.",
            f"memory_diag.py report --run \"{after_ref}\"",
        ))
        return findings

    metrics_by_id = {r["id"]: r for r in diff_doc.get("metrics_diff", ())}

    # CONFIG_OVERHEAD (A/B single variable)
    cfg_mismatches = [m for m in comp["mismatches"] if m["dimension"].startswith("config.")]
    non_cfg_blocking = [m for m in comp["mismatches"] if not m["dimension"].startswith("config.") and m["severity"] in ("blocking", "conditional") and m["dimension"] != "process_identity"]
    if comp["mode"] == "config_ab" or (len(cfg_mismatches) == 1 and not non_cfg_blocking):
        priv_d = metrics_by_id.get("os_process.process.private_commit") or metrics_by_id.get("os_process.counter_sample.private_commit")
        ws_d = metrics_by_id.get("os_process.process.working_set") or metrics_by_id.get("os_process.counter_sample.working_set")
        if cfg_mismatches:
            dim_name = cfg_mismatches[0]["dimension"]
            delta_txt = f"private_commit Δ={priv_d['delta']} B, ws Δ={ws_d['delta']} B" if (priv_d and ws_d and priv_d["delta"] is not None) else "see diff metrics"
            findings.append(_RuleResult(
                "CONFIG_OVERHEAD", "triggered", "private_commit", "P2", "high" if comp_status == "comparable" else "medium",
                ["comparability.config", "os_process.process.private_commit"], comp_status,
                f"Single configuration toggle `{dim_name}` changed ({cfg_mismatches[0]['before']} -> {cfg_mismatches[0]['after']}); observed {delta_txt} (experimental perturbation).",
                [dim_name],
                "Verify with repeated A/B runs and L2 per-module heap diff to isolate module overhead.",
                f"memory_diag.py diff --before \"{before_ref}\" --after \"{after_ref}\" --group module --mode config_ab --allow-change {dim_name.removeprefix('config.')}",
            ))

    # HEAP_LIVE_GROWTH & HEAP_BACKING_GROWTH
    live_m = metrics_by_id.get("heap.primary_heap.live_requested") or metrics_by_id.get("heap.all_heaps.live_requested")
    commit_m = metrics_by_id.get("heap.primary_heap.commit")
    if live_m and live_m.get("delta") is not None:
        live_delta = int(live_m["delta"])
        if live_delta > 0:
            findings.append(_RuleResult(
                "HEAP_LIVE_GROWTH", "triggered", "resident_ws", "P1" if live_delta >= 1024 * 1024 else "P2",
                "medium" if comp_status == "comparable" else "low",
                [live_m["id"]], comp_status,
                f"Heap live requested bytes increased by {live_delta:+} B; suspected leak or retained cache (check lifetime/phase and coverage drift).",
                [live_m["id"]],
                "Run 5-10 repeated cycles to confirm whether live bytes plateau after warmup or continue growing linearly.",
                f"memory_diag.py diff --before \"{before_ref}\" --after \"{after_ref}\" --group callsite --top 20",
            ))
        if commit_m and commit_m.get("delta") is not None:
            com_delta = int(commit_m["delta"])
            if com_delta > 0 and live_delta <= 0:
                findings.append(_RuleResult(
                    "HEAP_BACKING_GROWTH", "triggered", "private_commit", "P2", "medium",
                    [commit_m["id"], live_m["id"]], comp_status,
                    f"Heap backing commit grew by {com_delta:+} B while live_requested did not grow ({live_delta:+} B); check free committed blocks and heap overhead.",
                    [commit_m["id"], live_m["id"]],
                    "Inspect heap_accounting free_committed_bytes vs accounting_overhead_bytes.",
                    f"memory_diag.py reconcile --run \"{after_ref}\" --domain heap",
                ))

    # RESOURCE_GROWTH & POOL_HIGH_WATER
    bi, ai = before_bundle.get("engine_inventory"), after_bundle.get("engine_inventory")
    if bi and ai:
        b_nat = int((bi.get("summary") or {}).get("unique_native_backing_bytes") or 0)
        a_nat = int((ai.get("summary") or {}).get("unique_native_backing_bytes") or 0)
        b_cnt = int((bi.get("summary") or {}).get("alive_count") or 0)
        a_cnt = int((ai.get("summary") or {}).get("alive_count") or 0)
        a_ret = int((ai.get("summary") or {}).get("retiring_count") or 0)
        if a_nat > b_nat or a_cnt > b_cnt:
            findings.append(_RuleResult(
                "RESOURCE_GROWTH", "triggered", "gpu_budget", "P1" if (a_nat - b_nat) >= 16 * kMiB else "P2",
                "high" if comp_status == "comparable" else "medium",
                ["engine_inventory.summary.unique_native_backing_bytes", "engine_inventory.summary.alive_count"], comp_status,
                f"Unique native GPU backing grew {b_nat} -> {a_nat} B ({a_nat - b_nat:+} B), alive_count {b_cnt} -> {a_cnt} (retiring={a_ret}).",
                ["raw/engine_inventory.json"],
                "Check retiring_count and pending fences; verify whether growth stabilizes after fence completion.",
                f"memory_diag.py diff --before \"{before_ref}\" --after \"{after_ref}\" --group resource --top 20",
            ))

    bs, as_ = before_bundle.get("engine_stats"), after_bundle.get("engine_stats")
    if bs and as_:
        bp = {(p["name"], p.get("slot_index")): p for p in (bs.get("pools") or ()) if not p.get("shares_backing")}
        for ap in (as_.get("pools") or ()):
            if ap.get("shares_backing"):
                continue
            prev = bp.get((ap["name"], ap.get("slot_index")))
            if not prev:
                continue
            if int(ap.get("used_bytes") or 0) <= int(prev.get("used_bytes") or 0) and int(ap.get("capacity_bytes") or 0) > int(prev.get("capacity_bytes") or 0):
                findings.append(_RuleResult(
                    "POOL_HIGH_WATER", "triggered", "pool_capacity", "P2", "high",
                    ["engine_stats.pools[].used_bytes", "engine_stats.pools[].capacity_bytes"], comp_status,
                    f"Pool `{ap['name']}` capacity grew {prev['capacity_bytes']} -> {ap['capacity_bytes']} B while used_bytes dropped/held ({prev['used_bytes']} -> {ap['used_bytes']} B); high-water cache retention (not leak proof).",
                    ["raw/engine_stats.json"],
                    "Confirm pool cap policy and repeat idle frames.",
                    f"memory_diag.py diff --before \"{before_ref}\" --after \"{after_ref}\" --group pool",
                ))
                break

    # WC_UNEXPLAINED in diff
    wc_m = metrics_by_id.get("os_region.write_combine.commit")
    if wc_m and wc_m.get("delta") is not None and int(wc_m["delta"]) > 0:
        wc_delta = int(wc_m["delta"])
        inv_delta = 0
        if bi and ai:
            inv_delta = int((ai.get("summary") or {}).get("unique_native_backing_bytes") or 0) - int((bi.get("summary") or {}).get("unique_native_backing_bytes") or 0)
        if not (bi and ai) or wc_delta > max(inv_delta, 0) + 4 * kMiB:
            wc_ws_m = metrics_by_id.get("os_region.write_combine.working_set")
            ws_delta = int(wc_ws_m["delta"]) if (wc_ws_m and wc_ws_m.get("delta") is not None) else 0
            findings.append(_RuleResult(
                "WC_UNEXPLAINED", "triggered", "resident_ws" if ws_delta > 0 else "private_commit",
                "P1" if ws_delta > 16 * kMiB else "P2", "medium",
                ["os_region.write_combine.commit", "engine_inventory.summary.unique_native_backing_bytes"], comp_status,
                f"WriteCombine commit increased by {wc_delta:+} B (WS Δ={ws_delta:+} B) beyond engine inventory change ({inv_delta:+} B).",
                ["memory.json"],
                "Stable engine resources do not rule out driver allocations; capture L3 writecombine to attribute.",
                f"memory_diag.py capture --pid {after_bundle['snapshot']['process']['pid']} --level 3 --target writecombine --out <next_run_dir>",
            ))

    # SCENE_RELOAD_RETAINED
    phase_b = ExtractDimensions(before_bundle)["phase"]
    phase_a = ExtractDimensions(after_bundle)["phase"]
    if phase_b in ("unloaded", "scene_unloaded", "cycle_end") and phase_a == phase_b:
        priv_m = metrics_by_id.get("os_process.process.private_commit") or metrics_by_id.get("os_process.counter_sample.private_commit")
        if priv_m and priv_m.get("delta") is not None and int(priv_m["delta"]) > 0:
            findings.append(_RuleResult(
                "SCENE_RELOAD_RETAINED", "triggered", "private_commit", "P1" if int(priv_m["delta"]) >= 8 * kMiB else "P2",
                "medium",
                [priv_m["id"]], comp_status,
                f"Post-unload baseline at phase `{phase_a}` rose by {int(priv_m['delta']):+} B across reload.",
                [priv_m["id"]],
                "Run 5-10 reload cycles with fence/settle and inspect `growth --phase unloaded` + resource diff.",
                f"memory_diag.py diff --before \"{before_ref}\" --after \"{after_ref}\" --group resource",
            ))

    return findings


def EvaluateGrowthRules(growth_doc, run_ref="<run_dir>"):
    """Evaluate diagnostic rules against a Growth analysis document."""
    cls = growth_doc["classification"]
    metric = growth_doc["metric"]
    phase = growth_doc.get("phase_filter")
    findings = []

    if cls == "insufficient_evidence":
        findings.append(_RuleResult(
            "HEAP_LIVE_GROWTH" if "heap" in metric else "RESOURCE_GROWTH",
            "insufficient_data",
            "private_commit",
            "info",
            "none",
            [metric],
            "insufficient_evidence",
            f"Growth trend cannot be concluded: {growth_doc['reason']}",
            [f"valid_points={growth_doc['valid_points']}"],
            "Collect 5-10 comparable same-phase cycles.",
            f"memory_diag.py growth --run \"{run_ref}\" --metric {metric}" + (f" --phase {phase}" if phase else ""),
        ))
        return findings

    summary = growth_doc["summary"]
    net_delta = int(summary["net_delta"])
    if cls == "linear_growth":
        if phase in ("unloaded", "scene_unloaded", "cycle_end"):
            findings.append(_RuleResult(
                "SCENE_RELOAD_RETAINED", "triggered", "private_commit", "P1", "high",
                [metric], "comparable",
                f"Post-unload baseline `{metric}` at phase `{phase}` rises linearly ({summary['slope_per_step']:+.1f} {growth_doc['unit']}/step, R^2={summary['r_squared']:.3f}, net={net_delta:+}).",
                [f"start={summary['start_value']}", f"end={summary['end_value']}"],
                "Verify fence settle and inspect retained allocations/resources via diff.",
                f"memory_diag.py diff --before <cycle_1> --after <cycle_last> --group resource",
            ))
        elif "heap" in metric or "allocator" in metric:
            findings.append(_RuleResult(
                "HEAP_LIVE_GROWTH", "triggered", "resident_ws", "P1", "high",
                [metric], "comparable",
                f"Sustained linear growth in `{metric}` ({summary['slope_per_step']:+.1f} {growth_doc['unit']}/step, R^2={summary['r_squared']:.3f}); suspected leak or unbounded cache.",
                [f"start={summary['start_value']}", f"end={summary['end_value']}"],
                "Verify with L2 callsite diff across same phase.",
                f"memory_diag.py diff --before <cycle_1> --after <cycle_last> --group callsite --top 30",
            ))
        else:
            findings.append(_RuleResult(
                "RESOURCE_GROWTH", "triggered", "private_commit", "P1", "high",
                [metric], "comparable",
                f"Sustained linear growth in `{metric}` ({summary['slope_per_step']:+.1f} {growth_doc['unit']}/step, R^2={summary['r_squared']:.3f}, net={net_delta:+}).",
                [f"start={summary['start_value']}", f"end={summary['end_value']}"],
                "Determine whether heap, GPU resource inventory, or WriteCombine drives the slope.",
                f"memory_diag.py diff --before <cycle_1> --after <cycle_last> --group category",
            ))
    elif cls == "warmup_plateau":
        findings.append(_RuleResult(
            "POOL_HIGH_WATER", "not_triggered", "pool_capacity", "info", "high",
            [metric], "comparable",
            f"Normal warmup plateau observed in `{metric}` (early ramp settled to flat tail; tail_slope={summary['tail_slope']:.1f}). Not a leak.",
            [f"start={summary['start_value']}", f"end={summary['end_value']}"],
            "Extend cycles if tail drift reappears.",
            f"memory_diag.py report --run \"{run_ref}\"",
        ))
    elif cls == "release_lag":
        findings.append(_RuleResult(
            "RESOURCE_GROWTH", "not_triggered", "gpu_budget", "info", "medium",
            [metric], "comparable",
            f"Transient rise / release lag in `{metric}` (peak={summary['max_value']} receded to end={summary['end_value']}). Not sustained leak growth.",
            [f"max={summary['max_value']}", f"end={summary['end_value']}"],
            "Wait for GPU fence completion and re-sample.",
            f"memory_diag.py report --run \"{run_ref}\"",
        ))
    elif cls in ("noise_oscillation", "stable"):
        findings.append(_RuleResult(
            "HEAP_LIVE_GROWTH", "not_triggered", "resident_ws", "info", "high",
            [metric], "comparable",
            f"`{metric}` classified as `{cls}` ({growth_doc['reason']}); no leak signal.",
            [f"stddev={summary['stddev']}"],
            "",
            f"memory_diag.py report --run \"{run_ref}\"",
        ))
    return findings


def FormatRulesMarkdown(findings):
    if not findings:
        return "No diagnostic findings triggered.\n"
    lines = ["| Rule ID | Status | Priority | Domain | Confidence | Explanation | Next Command |", "|---|---|---|---|---|---|---|"]
    prio_rank = {"P0": 0, "P1": 1, "P2": 2, "info": 3}
    for f in sorted(findings, key=lambda x: (0 if x["status"] == "triggered" else 1, prio_rank.get(x["priority"], 9), x["rule_id"])):
        cmd = f"`{f['next_command']}`" if f["next_command"] else "–"
        lines.append(f"| `{f['rule_id']}` | {f['status']} | {f['priority']} | {f['pressure_domain']} | {f['confidence']} | {f['explanation']} | {cmd} |")
    return "\n".join(lines) + "\n"
