"""M3：真实 PSO/内存来源与人工 alias negative controls 分列。"""
import argparse
import json
import subprocess
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
kRoot = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(kRoot / "Tools/DiagnosticsDashboard"))
from diagnostics import BenchmarkDiagnostics, LoadMemory, History, PsoCapture
from report import WriteReports

s_arguments = None
kMemoryRun = 'F:/AiluEngine/TestArtifacts/MemoryDiagnostics/M7_20261125/cold_agent_e2e/live_l3_self'


class HistoryTests(unittest.TestCase):
    def Benchmark(self):
        return json.loads(Path(s_arguments.benchmark).read_text(encoding="utf-8"))["directories"][0]

    def test_real_pso_cumulative_and_original_tool(self):
        directory = Path(self.Benchmark())
        value = BenchmarkDiagnostics(directory)
        legacy = json.loads((directory / "native/performance-analysis.json").read_text(encoding="utf-8-sig"))
        self.assertEqual(len(value["pso_frames"]), 60)
        self.assertEqual(len({frame["source_frame_id"] for frame in value["pso_frames"]}), 60)
        self.assertEqual(value["pso_cumulative"]["pso_compiles_total"]["last"], legacy["metrics"]["pso_compiles_total"]["maximum"])
        self.assertEqual(value["pso_cumulative"]["pso_compile_failures_total"]["last"], 0)
        gpu = next(metric for metric in value["memory_observations"] if metric["name"] == "gpu_usage_bytes")
        self.assertEqual(gpu["unit"], "bytes")
        self.assertEqual(gpu["availability"], "available")
        self.assertIsNone(value["resident_bytes"])
        self.assertIsNone(value["physical_allocated_bytes"])
        WriteReports(value, Path(s_arguments.output) / "real-rhi-diagnostics")

    def test_real_external_memory_keeps_unknown_build(self):
        value = LoadMemory(kMemoryRun)
        row = next(metric for metric in value["observations"] if metric["id"] == "os_process.counter_sample.private_commit")
        self.assertEqual(row["numeric_value"], 71983104)
        self.assertEqual(row["source"], "GetProcessMemoryInfo")
        self.assertIsNone(value["metadata"]["measured_git_sha"])
        self.assertEqual(value["engine_reconciliation"]["domains"]["engine"]["status"], "unavailable")
        self.assertIsNone(value["resident_bytes"])
        WriteReports(value, Path(s_arguments.output) / "real-memory-report")

    def test_alias_duplicate_pool_and_missing_resident(self):
        root = Path(s_arguments.output) / "manual-alias-fixture"
        (root / "raw").mkdir(parents=True)
        snapshot = dict(schema_version=1, run_id="manual-fixture", snapshot_id="s001", process=dict(pid=1),
                        collection=dict(frame_id="10", consistency="non_atomic"), metrics=[], tables={})
        (root / "memory.json").write_text(json.dumps(snapshot), encoding="utf-8")
        (root / "manifest.json").write_text(json.dumps(dict(schema_version=1, run_id="manual-fixture", build={}, evidence=[])), encoding="utf-8")
        stats = dict(pools=[dict(capacity_bytes=4096, used_bytes=1024, shares_backing=False),
                           dict(capacity_bytes=4096, used_bytes=0, shares_backing=True)])
        inventory = dict(summary=dict(unique_native_backing_bytes=65536), gpu_resources=[
            dict(handle_index=1, native_resource_id="0x1", shared_backing_id="0xAAA", logical_bytes=1000, native_allocation_bytes=65536),
            dict(handle_index=2, native_resource_id="0x2", shared_backing_id="0xAAA", logical_bytes=1000, native_allocation_bytes=65536)])
        (root / "raw/engine_stats.json").write_text(json.dumps(stats), encoding="utf-8")
        (root / "raw/engine_inventory.json").write_text(json.dumps(inventory), encoding="utf-8")
        value = LoadMemory(root)
        engine = value["engine_reconciliation"]["domains"]["engine"]
        self.assertEqual(engine["ledgers"][0]["denominator"]["value"], "4096")
        observed = next(row for row in engine["non_additive_observations"] if row["label"] == "engine_gpu_inventory_deduplicated_backing")
        self.assertEqual(observed["recomputed_dedup_native_bytes"], "65536")
        self.assertEqual(observed["raw_non_dedup_native_sum_bytes"], "131072")
        self.assertIsNone(value["resident_bytes"])
        bridge = subprocess.run([sys.executable, "-B", str(kRoot / "Tools/DiagnosticsDashboard/MemoryOracleBridge.py"), str(root)],
                                capture_output=True, timeout=20)
        self.assertEqual(value["engine_reconciliation"], json.loads(bridge.stdout.decode("utf-8")))

    def test_different_pso_keys_and_skipped_preserved(self):
        path = Path(s_arguments.output) / "manual-pso-capture.json"
        source = dict(capture_schema_version=1, producer="S7 immutable FrameCapture consumer", passes=[], events=[
            dict(id=0, parent=None, type=6, execution_result=3)], pso_lookups=[
            dict(current_hash_high=0, current_hash_low=1, lookup_result=1),
            dict(current_hash_high=0, current_hash_low=2, lookup_result=4),
            dict(current_hash_high=0, current_hash_low=1, lookup_result=2)])
        path.write_text(json.dumps(source), encoding="utf-8")
        value = PsoCapture(path)
        self.assertEqual(value["distinct_observed_keys"], 2)
        self.assertEqual(value["skipped_pso_events"], 1)
        self.assertEqual(value["observations"][1]["result"], "creation_requested")
        self.assertIsNone(value["compiled_pso_count"])

    def test_cli_history_filters_and_memory_report(self):
        root = Path(s_arguments.output)
        first = root / "cli-history"
        base = [sys.executable, "-B", str(kRoot / "Tools/DiagnosticsDashboard/dashboard.py")]
        result = subprocess.run(base + ["history", "--inputs", self.Benchmark(), s_arguments.capture, "--output", str(first)],
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        history = json.loads((first / "report.json").read_text(encoding="utf-8"))
        identity = next(row["build_id"] for row in history["artifacts"] if row["build_id"])
        second = root / "cli-filtered-history"
        result = subprocess.run(base + ["history", "--inputs", self.Benchmark(), s_arguments.capture, "--build-id", identity,
                                "--output", str(second)], capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0)
        self.assertEqual(len(json.loads((second / "report.json").read_text(encoding="utf-8"))["artifacts"]), 1)
        third = root / "cli-memory"
        result = subprocess.run(base + ["memory", kMemoryRun, "--output", str(third)], capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr.decode("utf-8", "replace"))
        self.assertTrue((third / "report.html").is_file())

    def test_history_has_actual_build_and_capture_frame_ids(self):
        inputs = [self.Benchmark(), s_arguments.capture, s_arguments.profile, kMemoryRun, self.Benchmark()]
        value = History(inputs)
        self.assertEqual(len(value["artifacts"]), 4)
        benchmark = next(row for row in value["artifacts"] if row["kind"] == "benchmark-v1")
        self.assertTrue(benchmark["build_id"])
        self.assertTrue(benchmark["run_id"])
        image = next(row for row in value["artifacts"] if row["kind"] == "image-capture-legacy-v1")
        self.assertEqual(image["frame_ids"], [5273, 5274, 5275])
        self.assertIsNone(image["build_id"])
        self.assertEqual(len({row["capture_id"] for row in value["artifacts"]}), 4)
        WriteReports(value, Path(s_arguments.output) / "real-history-report")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    for field in ("output", "profile", "capture", "benchmark"):
        parser.add_argument("--" + field, required=True)
    s_arguments = parser.parse_args()
    Path(s_arguments.output).mkdir(parents=True, exist_ok=False)
    result = unittest.TextTestRunner(verbosity=2).run(unittest.defaultTestLoader.loadTestsFromTestCase(HistoryTests))
    (Path(s_arguments.output) / "validation.json").write_text(json.dumps(dict(status="PASS" if result.wasSuccessful() else "FAIL",
        tests=result.testsRun, failures=len(result.failures), errors=len(result.errors), real_memory=kMemoryRun,
        real_benchmark=s_arguments.benchmark,
        limitations="alias/PSO controls are artificial; external memory process is PowerShell, not Engine"), indent=2), encoding="utf-8")
    sys.exit(0 if result.wasSuccessful() else 1)
