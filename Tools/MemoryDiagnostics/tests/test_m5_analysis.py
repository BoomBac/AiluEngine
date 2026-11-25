import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

kToolRoot = Path(__file__).resolve().parents[1]
if str(kToolRoot) not in sys.path:
    sys.path.insert(0, str(kToolRoot))

from analysis.compare import DiffRuns, NormalizeCallsiteIdentity
from analysis.growth import AnalyzeGrowth
from analysis.reconcile import ReconcileExactAcrossBundles, ReconcileRun, SumMetricsStrict
from analysis.report_builder import BuildMultiRunReportData, BuildMultiRunReportMarkdown, BuildRunReportData, BuildRunReportMarkdown
from analysis.rules import EvaluateDiffRules, EvaluateGrowthRules, EvaluateSnapshotRules
from analysis.run_loader import LoadRunBundle, ParseRunRef
from memory_diag import ValidateSnapshot

kCli = kToolRoot / "memory_diag.py"
kMiB = 1024 ** 2


def _WriteJson(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def _MakeMetric(domain, scope, metric, value, evidence_id="ev1", unit="bytes", source="vmmap", parent_scope=None):
    out = {
        "id": f"{domain}.{scope}.{metric}",
        "domain": domain,
        "metric": metric,
        "scope": scope,
        "unit": unit,
        "value": str(value) if value is not None and unit in ("bytes", "count") else value,
        "availability": "available" if value is not None else "unavailable",
        "reason": None if value is not None else "Unavailable in fixture",
        "source": source,
        "evidence_id": evidence_id,
        "line": None,
        "confidence": "exact" if value is not None else "unknown",
    }
    if parent_scope:
        out["parent_scope"] = parent_scope
    return out


def _CreateSyntheticRun(
    root,
    run_id="run_a",
    snapshot_id="s001",
    pid=1001,
    creation_time="2026-11-25T10:00:00Z",
    level=1,
    mode="live",
    consistency="non_atomic",
    build_config="Debug",
    git_sha="abc1234",
    case_id="Baseline3D",
    label="cycle_end",
    end_utc="2026-11-25T10:01:00Z",
    config_toggles=None,
    metrics=None,
    heap_accounting=None,
    heap_coverage=None,
    heap_top=None,
    vad_coverage=None,
    vad_origins=None,
    engine_stats=None,
    engine_inventory=None,
):
    run_dir = Path(root)
    run_dir.mkdir(parents=True, exist_ok=True)
    raw_dir = run_dir / "raw"
    raw_dir.mkdir(exist_ok=True)
    evidence = [{"id": "ev1", "path": "raw/process.json", "sha256": "0" * 64, "length_bytes": "10"}]
    _WriteJson(raw_dir / "process.json", [{"pid": pid, "sample_utc": end_utc, "bytes": {"private_commit": "0", "working_set": "0"}}])
    if engine_stats is not None:
        _WriteJson(raw_dir / "engine_stats.json", engine_stats)
        evidence.append({"id": "engine_stats_json", "path": "raw/engine_stats.json", "sha256": "1" * 64, "length_bytes": "10"})
    if engine_inventory is not None:
        _WriteJson(raw_dir / "engine_inventory.json", engine_inventory)
        evidence.append({"id": "engine_inventory_json", "path": "raw/engine_inventory.json", "sha256": "2" * 64, "length_bytes": "10"})
    if heap_accounting is not None:
        _WriteJson(run_dir / "heap_accounting.json", heap_accounting)
    if heap_coverage is not None:
        _WriteJson(run_dir / "coverage.json", heap_coverage)
    if heap_top is not None:
        _WriteJson(run_dir / "heap_top.json", heap_top)
    if vad_coverage is not None:
        _WriteJson(run_dir / "vad_coverage.json", vad_coverage)
    if vad_origins is not None:
        _WriteJson(run_dir / "vad_origins.json", vad_origins)

    manifest = {
        "schema_version": 1,
        "parser_version": 1,
        "run_id": run_id,
        "status": "success",
        "start_utc": creation_time,
        "end_utc": end_utc,
        "label": label if label is not None else {"value": None, "reason": "No label"},
        "build": {"git_sha": git_sha, "dirty": False, "configuration": build_config, "modules": []},
        "workload": {"case_id": case_id, "case_version": "2", "scene_fingerprint": f"project://Scenes/{case_id}.almap"},
        "host": {"os": "Windows-10", "arch": "AMD64", "driver": "560.94"},
        "configuration": config_toggles if config_toggles is not None else {"tracy_on_demand": True, "debug_layer": True, "pix": False},
        "tools": {},
        "evidence": evidence,
        "process": {
            "pid": pid,
            "creation_time_utc": creation_time,
            "exe_path": r"F:\app\Editor.exe",
            "exe_sha256": "a" * 64,
        },
    }
    snapshot = {
        "schema_version": 1,
        "run_id": run_id,
        "snapshot_id": snapshot_id,
        "process": manifest["process"],
        "collection": {
            "mode": mode,
            "level": level,
            "start_utc": creation_time,
            "end_utc": end_utc,
            "frame_id": "100",
            "consistency": consistency,
            "instrumentation": ["VMMap"] if level == 1 else (["UMDH", "CDB_FrozenWalk"] if level == 2 else ["GetProcessMemoryInfo"]),
        },
        "metrics": metrics or [
            _MakeMetric("os_process", "process", "commit", 100 * kMiB),
            _MakeMetric("os_process", "process", "private_commit", 80 * kMiB),
            _MakeMetric("os_process", "process", "working_set", 60 * kMiB),
        ],
        "tables": {},
    }
    ValidateSnapshot(snapshot)
    _WriteJson(run_dir / "manifest.json", manifest)
    _WriteJson(run_dir / "memory.json", snapshot)
    return run_dir


class M5ReconcileAndNegativeGuardsTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_exact_same_sample_reconcile_and_subset_exclusion(self):
        metrics = [
            _MakeMetric("os_process", "process", "commit", 1000 * 1024),
            _MakeMetric("os_process", "process", "private_commit", 800 * 1024),
            _MakeMetric("os_process", "process", "working_set", 500 * 1024),
            _MakeMetric("os_region", "heap", "commit", 400 * 1024),
            _MakeMetric("os_region", "heap", "working_set", 350 * 1024),
            _MakeMetric("os_region", "private_data", "commit", 600 * 1024),
            _MakeMetric("os_region", "private_data", "working_set", 150 * 1024),
            _MakeMetric("os_region", "write_combine", "commit", 500 * 1024, parent_scope="private_data"),
            _MakeMetric("os_region", "write_combine", "working_set", 100 * 1024, parent_scope="private_data"),
            _MakeMetric("os_region", "private_data_other", "commit", 100 * 1024, parent_scope="private_data"),
            _MakeMetric("os_region", "private_data_other", "working_set", 50 * 1024, parent_scope="private_data"),
            _MakeMetric("os_process", "counter_sample", "private_commit", 805 * 1024, evidence_id="ev1", source="GetProcessMemoryInfo"),
        ]
        rdir = _CreateSyntheticRun(
            self.root / "r1",
            metrics=metrics,
            engine_stats={
                "frame": 10,
                "build_config": "Debug",
                "dxgi": {"available": True, "adapter_name": "GTX 1050", "local_budget_bytes": 1000, "local_current_usage_bytes": 400, "non_local_current_usage_bytes": 100},
                "pools": [
                    {"name": "Upload.PagePool", "domain": "gpu_upload", "slot_index": 0, "used_bytes": 1024, "capacity_bytes": 4096, "retired_bytes": 0, "shares_backing": False},
                    {"name": "Upload.AvailableSubView", "domain": "gpu_upload", "slot_index": 0, "used_bytes": 0, "capacity_bytes": 4096, "retired_bytes": 0, "shares_backing": True},
                ],
            },
            engine_inventory={
                "frame": 10,
                "build_config": "Debug",
                "summary": {"available": True, "alive_count": 2, "retiring_count": 0, "total_logical_bytes": 2000, "unique_native_backing_bytes": 65536, "truncated": False},
                "gpu_resources": [
                    {"handle_index": 1, "handle_generation": 1, "name": "BufA", "owner_tag": "Render", "kind": "buffer", "state": "alive", "shared_backing_id": "0xAAA", "native_resource_id": "0x1", "logical_bytes": 1000, "native_allocation_bytes": 65536},
                    {"handle_index": 2, "handle_generation": 1, "name": "BufB", "owner_tag": "Render", "kind": "buffer", "state": "alive", "shared_backing_id": "0xAAA", "native_resource_id": "0x2", "logical_bytes": 1000, "native_allocation_bytes": 65536},
                ],
            },
        )
        rec = ReconcileRun(LoadRunBundle(rdir), domain="all")
        proc = rec["domains"]["process"]
        self.assertEqual(proc["status"], "reconciled")
        commit_ldg = next(l for l in proc["ledgers"] if l["ledger"] == "vmmap_commit")
        self.assertEqual(commit_ldg["residual_bytes"], "0")
        pd_ldg = next(l for l in proc["ledgers"] if l["ledger"] == "vmmap_private_data_subset_commit")
        self.assertEqual(pd_ldg["residual_bytes"], "0")

        eng = rec["domains"]["engine"]
        pool_ldg = eng["ledgers"][0]
        # Shared sub-view capacity MUST NOT be double counted!
        self.assertEqual(pool_ldg["denominator"]["value"], "4096")
        inv_obs = next(o for o in eng["non_additive_observations"] if o["label"] == "engine_gpu_inventory_deduplicated_backing")
        self.assertEqual(inv_obs["recomputed_dedup_native_bytes"], "65536")

    def test_negative_guards_cross_pid_frozen_vs_vmmap_metrics_and_units(self):
        r1 = _CreateSyntheticRun(self.root / "p1", run_id="r1", pid=1001, consistency="frozen", level=2)
        r2 = _CreateSyntheticRun(self.root / "p2", run_id="r2", pid=1002, consistency="non_atomic", level=1)
        r3 = _CreateSyntheticRun(self.root / "p3", run_id="r1", pid=1001, consistency="non_atomic", level=1)
        b1, b2, b3 = LoadRunBundle(r1), LoadRunBundle(r2), LoadRunBundle(r3)

        self.assertEqual(ReconcileExactAcrossBundles([b1, b2])["status"], "rejected")
        self.assertEqual(ReconcileExactAcrossBundles([b1, b3])["status"], "rejected")

        # Incompatible units, metrics, and overlapping parent/child scopes must be rejected.
        m_bytes = _MakeMetric("os_region", "private_data", "commit", 1000)
        m_child = _MakeMetric("os_region", "write_combine", "commit", 500, parent_scope="private_data")
        m_ws = _MakeMetric("os_region", "heap", "working_set", 400)
        m_cnt = _MakeMetric("heap", "primary_heap", "live_blocks", 10, unit="count")
        self.assertEqual(SumMetricsStrict([m_bytes, m_cnt])["status"], "rejected")
        self.assertEqual(SumMetricsStrict([m_bytes, m_ws])["status"], "rejected")
        self.assertEqual(SumMetricsStrict([m_bytes, m_child])["status"], "rejected")

        # Negative residual in heap accounting triggers anomaly rather than clamping to zero.
        r_neg = _CreateSyntheticRun(
            self.root / "neg_heap",
            level=2,
            consistency="frozen",
            heap_accounting={
                "consistency": "frozen",
                "ust_stacks_present": True,
                "heaps": {
                    "0x100": {
                        "accounting_scope": "frozen_heap",
                        "heap_backing_commit_bytes": "1000",
                        "live_block_bytes": "800",
                        "free_committed_bytes": "300",
                        "accounting_overhead_bytes": "50",
                        "residual_bytes": "-150",
                    }
                },
                "anomalies": ["Negative residual"],
            },
        )
        rec = ReconcileRun(LoadRunBundle(r_neg), domain="heap")
        self.assertEqual(rec["domains"]["heap"]["status"], "anomaly")
        self.assertEqual(rec["domains"]["heap"]["ledgers"][0]["residual_bytes"], "-150")


class M5DiffAndComparabilityTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_windows_drive_ref_parsing(self):
        rdir = _CreateSyntheticRun(self.root / "winref", snapshot_id="s001")
        parsed_dir, snap = ParseRunRef(f"{rdir}:s001")
        self.assertEqual(parsed_dir, rdir.resolve())
        self.assertEqual(snap, "s001")

    def test_resource_diff_and_shared_backing_dedup(self):
        inv_before = {
            "frame": 10,
            "build_config": "Debug",
            "summary": {"available": True, "alive_count": 3, "retiring_count": 0, "total_logical_bytes": 3072, "unique_native_backing_bytes": 131072, "truncated": False},
            "gpu_resources": [
                {"handle_index": 1, "handle_generation": 1, "name": "ShadowAtlas", "owner_tag": "ShadowSystem", "kind": "texture", "state": "alive", "shared_backing_id": "0xS1", "logical_bytes": 1024, "native_allocation_bytes": 65536, "dimension": "tex2d", "format": "R32", "width": 512, "height": 512, "depth": 1, "mip_levels": 1, "array_size": 1},
                {"handle_index": 2, "handle_generation": 1, "name": "AliasTexA", "owner_tag": "RenderGraph", "kind": "texture", "state": "alive", "shared_backing_id": "0xS2", "logical_bytes": 1024, "native_allocation_bytes": 65536, "dimension": "tex2d", "format": "RGBA8", "width": 256, "height": 256, "depth": 1, "mip_levels": 1, "array_size": 1},
                {"handle_index": 3, "handle_generation": 1, "name": "OldTemp", "owner_tag": "Debug", "kind": "buffer", "state": "alive", "shared_backing_id": "0xS3", "logical_bytes": 1024, "native_allocation_bytes": 65536, "buffer_size": 1024},
            ],
        }
        inv_after = {
            "frame": 50,
            "build_config": "Debug",
            "summary": {"available": True, "alive_count": 4, "retiring_count": 0, "total_logical_bytes": 5120, "unique_native_backing_bytes": 262144, "truncated": False},
            "gpu_resources": [
                {"handle_index": 10, "handle_generation": 1, "name": "ShadowAtlas", "owner_tag": "ShadowSystem", "kind": "texture", "state": "alive", "shared_backing_id": "0xB1", "logical_bytes": 2048, "native_allocation_bytes": 131072, "dimension": "tex2d", "format": "R32", "width": 512, "height": 512, "depth": 1, "mip_levels": 1, "array_size": 1},
                {"handle_index": 11, "handle_generation": 1, "name": "AliasTexA", "owner_tag": "RenderGraph", "kind": "texture", "state": "alive", "shared_backing_id": "0xB2", "logical_bytes": 1024, "native_allocation_bytes": 65536, "dimension": "tex2d", "format": "RGBA8", "width": 256, "height": 256, "depth": 1, "mip_levels": 1, "array_size": 1},
                {"handle_index": 12, "handle_generation": 1, "name": "AliasTexA", "owner_tag": "RenderGraph", "kind": "texture", "state": "alive", "shared_backing_id": "0xB2", "logical_bytes": 1024, "native_allocation_bytes": 65536, "dimension": "tex2d", "format": "RGBA8", "width": 256, "height": 256, "depth": 1, "mip_levels": 1, "array_size": 1},
                {"handle_index": 13, "handle_generation": 1, "name": "NewSurfelBuf", "owner_tag": "SurfelGI", "kind": "buffer", "state": "alive", "shared_backing_id": "0xB3", "logical_bytes": 1024, "native_allocation_bytes": 65536, "buffer_size": 1024},
            ],
        }
        rb = _CreateSyntheticRun(self.root / "b", run_id="rb", pid=2001, engine_inventory=inv_before)
        ra = _CreateSyntheticRun(self.root / "a", run_id="ra", pid=2002, engine_inventory=inv_after)
        diff = DiffRuns(rb, ra, group="resource", top=20)
        self.assertEqual(diff["comparability"]["status"], "comparable")
        gd = diff["group_diff"]
        self.assertEqual(gd["added_objects"], 1)
        self.assertEqual(gd["removed_objects"], 1)
        by_key = {r["key"]: r for r in gd["rows"]}
        self.assertEqual(by_key["ShadowSystem:ShadowAtlas"]["status"], "changed")
        self.assertEqual(by_key["ShadowSystem:ShadowAtlas"]["unique_native_delta"], "65536")
        # AliasTexA grew in count/logical bytes, while unique native backing stayed 65536 (delta 0)!
        self.assertEqual(by_key["RenderGraph:AliasTexA"]["logical_delta"], "1024")
        self.assertEqual(by_key["RenderGraph:AliasTexA"]["unique_native_delta"], "0")
        self.assertEqual(by_key["SurfelGI:NewSurfelBuf"]["status"], "added")
        self.assertEqual(by_key["Debug:OldTemp"]["status"], "removed")

    def test_build_regression_callsite_normalization_and_coverage_drift_guard(self):
        self.assertEqual(
            NormalizeCallsiteIdentity("Engine_d.dll!Foo::Alloc+0x120 [Foo.cpp:42]"),
            "Engine_d.dll!Foo::Alloc [foo.cpp]",
        )
        hb = {
            "denominator_live_bytes": "10000",
            "denominator_live_blocks": "10",
            "exclusive": {
                "module": [{"module": "Engine_d.dll", "requested_bytes": "4000", "live_blocks": "4"}],
                "callsite": [{"callsite_key": "k1", "callsite": "Engine_d.dll!Foo::Alloc+0x10 [Foo.cpp:10]", "module": "Engine_d.dll", "subsystem": "Render", "requested_bytes": "4000", "live_blocks": "4"}],
                "subsystem": [{"subsystem": "Render", "requested_bytes": "4000", "live_blocks": "4"}],
            },
        }
        ha = {
            "denominator_live_bytes": "10000",
            "denominator_live_blocks": "10",
            "exclusive": {
                "module": [{"module": "Engine_d.dll", "requested_bytes": "8000", "live_blocks": "8"}],
                "callsite": [{"callsite_key": "k2", "callsite": "Engine_d.dll!Foo::Alloc+0x88 [Foo.cpp:25]", "module": "Engine_d.dll", "subsystem": "Render", "requested_bytes": "8000", "live_blocks": "8"}],
                "subsystem": [{"subsystem": "Render", "requested_bytes": "8000", "live_blocks": "8"}],
            },
        }
        cb = {"stack_coverage_pct": 50.0, "symbol_coverage_pct": 50.0, "exact_pdb_coverage_pct": 50.0, "bytes": {"missing_stack": "5000"}}
        ca = {"stack_coverage_pct": 95.0, "symbol_coverage_pct": 95.0, "exact_pdb_coverage_pct": 95.0, "bytes": {"missing_stack": "500"}}
        rb = _CreateSyntheticRun(self.root / "reg_b", run_id="rb", pid=10, level=2, consistency="frozen", git_sha="1111111", heap_top=hb, heap_coverage=cb)
        ra = _CreateSyntheticRun(self.root / "reg_a", run_id="ra", pid=11, level=2, consistency="frozen", git_sha="2222222", heap_top=ha, heap_coverage=ca)

        diff = DiffRuns(rb, ra, group="callsite", mode="build_regression")
        self.assertTrue(diff["coverage_drift_warnings"])
        self.assertEqual(diff["group_diff"]["rows"][0]["match_quality"], "symbol_normalized")
        self.assertEqual(diff["group_diff"]["rows"][0]["delta_bytes"], "4000")

    def test_config_ab_and_incomparable_degradation(self):
        rb = _CreateSyntheticRun(self.root / "ab_b", run_id="ab_b", pid=10, config_toggles={"debug_layer": False, "pix": False}, metrics=[_MakeMetric("os_process", "process", "private_commit", 500 * kMiB)])
        ra = _CreateSyntheticRun(self.root / "ab_a", run_id="ab_a", pid=11, config_toggles={"debug_layer": True, "pix": False}, metrics=[_MakeMetric("os_process", "process", "private_commit", 650 * kMiB)])
        diff_ab = DiffRuns(rb, ra, mode="config_ab", allow_change=["debug_layer"])
        self.assertEqual(diff_ab["comparability"]["status"], "comparable")
        rules = EvaluateDiffRules(diff_ab, LoadRunBundle(rb), LoadRunBundle(ra))
        self.assertTrue(any(r["rule_id"] == "CONFIG_OVERHEAD" and r["status"] == "triggered" for r in rules))

        # Different collection level + workload -> strictly incomparable, side_by_side_only.
        rc = _CreateSyntheticRun(self.root / "incomp", run_id="incomp", pid=12, level=2, consistency="frozen", case_id="OtherScene")
        diff_bad = DiffRuns(rb, rc)
        self.assertEqual(diff_bad["comparability"]["status"], "incomparable")
        self.assertTrue(diff_bad["comparability"]["side_by_side_only"])
        self.assertFalse(diff_bad["comparability"]["can_claim_regression_pass"])


class M5GrowthAndRulesTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def _MakeCycleSeries(self, folder, values, phase="cycle_end", retiring_counts=None, pool_series=None):
        runs = []
        for idx, val in enumerate(values):
            retiring = retiring_counts[idx] if retiring_counts else 0
            pools = pool_series[idx] if pool_series else []
            stats = {
                "frame": 100 + idx * 10,
                "build_config": "Debug",
                "gpu_summary": {"available": True, "alive_count": 10, "retiring_count": retiring, "pending_add_count": 0, "total_count": 10 + retiring},
                "pools": pools,
            }
            r = _CreateSyntheticRun(
                self.root / folder / f"c{idx:02d}",
                run_id=f"{folder}_{idx}",
                pid=500 + idx,
                label=phase,
                end_utc=f"2026-11-25T10:0{idx}:00Z",
                metrics=[_MakeMetric("os_process", "process", "private_commit", val)],
                engine_stats=stats,
            )
            runs.append(r)
        return runs

    def test_growth_classifications_and_outlier_retention(self):
        # 1. Linear growth + scene reload retained
        lin_runs = self._MakeCycleSeries("lin", [100 * kMiB, 110 * kMiB, 120 * kMiB, 130 * kMiB, 140 * kMiB, 150 * kMiB], phase="unloaded")
        g_lin = AnalyzeGrowth(lin_runs, metric="os_process.process.private_commit", phase="unloaded")
        self.assertEqual(g_lin["classification"], "linear_growth")
        rules_lin = EvaluateGrowthRules(g_lin)
        self.assertEqual(rules_lin[0]["rule_id"], "SCENE_RELOAD_RETAINED")

        # 2. Normal warmup plateau (rises early, flat tail)
        warm_runs = self._MakeCycleSeries("warm", [100 * kMiB, 140 * kMiB, 160 * kMiB, 161 * kMiB, 160 * kMiB, 161 * kMiB, 160 * kMiB])
        g_warm = AnalyzeGrowth(warm_runs, metric="os_process.process.private_commit", phase="cycle_end")
        self.assertEqual(g_warm["classification"], "warmup_plateau")

        # 3. Release lag (spike with retiring_count > 0 then recedes)
        lag_runs = self._MakeCycleSeries("lag", [100 * kMiB, 102 * kMiB, 180 * kMiB, 140 * kMiB, 103 * kMiB], retiring_counts=[0, 0, 5, 2, 0])
        g_lag = AnalyzeGrowth(lag_runs, metric="os_process.process.private_commit", phase="cycle_end")
        self.assertEqual(g_lag["classification"], "release_lag")

        # 4. Sampling noise + single outlier spike retained (not dropped!)
        noise_runs = self._MakeCycleSeries("noise", [100 * kMiB, 102 * kMiB, 99 * kMiB, 101 * kMiB, 130 * kMiB, 100 * kMiB, 101 * kMiB])
        g_noise = AnalyzeGrowth(noise_runs, metric="os_process.process.private_commit", phase="cycle_end")
        self.assertEqual(g_noise["classification"], "noise_oscillation")
        self.assertTrue(g_noise["outliers_retained_in_regression"])
        self.assertGreaterEqual(len(g_noise["outliers"]), 1)

        # 5. Insufficient data (< 3 points)
        short_runs = self._MakeCycleSeries("short", [100 * kMiB, 120 * kMiB])
        g_short = AnalyzeGrowth(short_runs, metric="os_process.process.private_commit", phase="cycle_end")
        self.assertEqual(g_short["classification"], "insufficient_evidence")

    def test_high_water_pool_rule_and_report_consistency_cli(self):
        rb = _CreateSyntheticRun(
            self.root / "hw_b", run_id="hw_b", pid=600,
            engine_stats={"frame": 10, "build_config": "Debug", "pools": [{"name": "FrameUpload", "domain": "gpu_upload", "slot_index": 0, "used_bytes": 4 * kMiB, "capacity_bytes": 8 * kMiB, "retired_bytes": 0, "shares_backing": False}]},
        )
        ra = _CreateSyntheticRun(
            self.root / "hw_a", run_id="hw_a", pid=600,
            engine_stats={"frame": 20, "build_config": "Debug", "pools": [{"name": "FrameUpload", "domain": "gpu_upload", "slot_index": 0, "used_bytes": 1 * kMiB, "capacity_bytes": 32 * kMiB, "retired_bytes": 0, "shares_backing": False}]},
        )
        diff = DiffRuns(rb, ra, group="pool")
        rules = EvaluateDiffRules(diff, LoadRunBundle(rb), LoadRunBundle(ra))
        self.assertTrue(any(r["rule_id"] == "POOL_HIGH_WATER" and r["status"] == "triggered" for r in rules))

        # Verify offline CLI report/reconcile/diff/growth repeatability and JSON vs Markdown numeric consistency.
        rep_json = json.loads(subprocess.check_output([sys.executable, "-B", str(kCli), "report", "--run", str(ra), "--json"], text=True, encoding="utf-8"))
        rep_md = subprocess.check_output([sys.executable, "-B", str(kCli), "report", "--run", str(ra)], text=True, encoding="utf-8")
        priv_val = rep_json["primary_process_metrics"]["private_commit"]["value"]
        self.assertIn(priv_val, rep_md)
        self.assertIn("1. Run identity & collection conditions", rep_md)
        self.assertIn("6. Raw evidence index", rep_md)

        rec_json = json.loads(subprocess.check_output([sys.executable, "-B", str(kCli), "reconcile", "--run", str(ra), "--domain", "engine", "--json"], text=True, encoding="utf-8"))
        self.assertEqual(rec_json["domains"]["engine"]["ledgers"][0]["denominator"]["value"], str(32 * kMiB))


class M5HistoricalReplayIntegrationTests(unittest.TestCase):
    def test_historical_m1_m2_m3_non_additive_report_when_available(self):
        m1 = Path(r"F:\AiluEngine\TestArtifacts\MemoryDiagnostics\M1_20261125\final historic import")
        m2 = Path(r"F:\AiluEngine\TestArtifacts\MemoryDiagnostics\M2_20261125\frozen_replay")
        m3 = Path(r"F:\AiluEngine\TestArtifacts\MemoryDiagnostics\M3_20261125\replay_wddm")
        m3_rw = Path(r"F:\AiluEngine\TestArtifacts\MemoryDiagnostics\M3_20261125\replay_private_rw")
        if not all(p.is_dir() for p in (m1, m2, m3, m3_rw)):
            self.skipTest("Local M1-M3 historical replay artifacts absent")

        doc = BuildMultiRunReportData([m1, m2, m3, m3_rw], top=10)
        md = BuildMultiRunReportMarkdown([m1, m2, m3, m3_rw], top=10)
        self.assertFalse(doc["additive_across_runs"])
        self.assertEqual(doc["sample_count"], 4)
        self.assertIn("MUST NOT be summed", md)
        self.assertIn("Dominant VMMap Working Set class: `heap`", md)
        self.assertIn("WriteCombine subset:", md)

        # Cross-sample diff between M1 baseline (PID 24120, L1) and M2 frozen heap (PID 30640, L2) must mark incomparable.
        diff = DiffRuns(m1, m2)
        self.assertEqual(diff["comparability"]["status"], "incomparable")
        self.assertTrue(diff["comparability"]["side_by_side_only"])
        self.assertFalse(diff["group_diff"]["available"])


if __name__ == "__main__":
    unittest.main()
