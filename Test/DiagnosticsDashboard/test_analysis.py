"""S7 M1 tests：人工 negative controls 与真实 producer 结果分列。"""
import argparse
import json
import sys
import subprocess
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
kRoot = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(kRoot / "Tools/DiagnosticsDashboard"))
sys.path.insert(0, str(kRoot / "Test"))
from adapters import Load, ConvertUnit
from analysis import ProfileAnalysis, CompareBenchmark, FreezeBenchmark, BenchmarkOracle
from report import RenderReport, WriteReports
from CollectRhiBenchmark import BuildIndex
import CompareBenchmarkTests

s_arguments = None


class AnalysisTests(unittest.TestCase):
    def test_known_percentiles_and_units(self):
        self.assertEqual(BenchmarkOracle().Quantile([1, 2, 3, 4], .5), 2.5)
        self.assertAlmostEqual(BenchmarkOracle().Quantile([1, 2, 3, 4], .95), 3.85)
        self.assertEqual(ConvertUnit(2500, "us", "ms")["value"], 2.5)

    def test_cpu_self_inclusive_and_filters(self):
        self_view = ProfileAnalysis(s_arguments.profile, "self", minimum_samples=10)
        inclusive = ProfileAnalysis(s_arguments.profile, "inclusive")
        self.assertNotEqual(self_view["analysis"]["semantics"], inclusive["analysis"]["semantics"])
        self.assertEqual(inclusive["analysis"]["call_tree_availability"], "unavailable")
        self.assertEqual(self_view["analysis"]["unresolved_samples"], 4573)
        rows = self_view["analysis"]["rows"]
        self.assertTrue(rows)
        chosen = rows[0]
        filtered = ProfileAnalysis(s_arguments.profile, "self", query=chosen["name"], module=chosen.get("module"))
        self.assertTrue(any(row["name"] == chosen["name"] for row in filtered["analysis"]["rows"]))
        self.assertEqual(chosen["sampled_cpu_estimate_ms"], chosen["samples"])
        WriteReports(inclusive, Path(s_arguments.output) / "real-profile-report")

    def test_empty_filter_and_invalid_threshold(self):
        self.assertEqual(ProfileAnalysis(s_arguments.profile, query="__no_matching_symbol__")["analysis"]["rows"], [])
        with self.assertRaises(ValueError):
            ProfileAnalysis(s_arguments.profile, minimum_share=2)

    def test_existing_oracle_agreement_and_negative_controls(self):
        # 复用原测试的人工 cohort 只测试 adapter/oracle 对齐，绝不声称这是实测性能。
        fixture = CompareBenchmarkTests.CompareTests(methodName="test_identical_is_no_clear_change")
        CompareBenchmarkTests.kArtifactRoot = s_arguments.output
        fixture.setUp()
        try:
            paths = fixture.Cohort("slower", [12, 12.01, 12.02])
            original = BenchmarkOracle().Compare(fixture.baseline, paths)
            self.assertEqual(CompareBenchmark(fixture.baseline, paths)["result"], original)
            self.assertEqual(original["status"], "REGRESSION")
            fixture.Mutate(paths, "run.json", lambda value: value["build"].update(configuration="Debug"))
            self.assertEqual(CompareBenchmark(fixture.baseline, paths)["result"]["status"], "INCOMPARABLE")
            fixture.Mutate(paths, "validation.json", lambda value: value.update(status="FAIL"))
            self.assertEqual(CompareBenchmark(fixture.baseline, paths)["result"]["status"], "INVALID")
        finally:
            fixture.doCleanups()

    def test_rhi_index_layout_and_ambiguity(self):
        root = Path(s_arguments.output) / "index-control"
        root.mkdir()
        with self.assertRaises(ValueError):
            BuildIndex(root)
        suite = root / "recorded-run/rhi.compute65"
        suite.mkdir(parents=True)
        fixture = CompareBenchmarkTests.CompareTests(methodName="test_identical_is_no_clear_change")
        fixture.root = suite
        directories = [str(path) for path in fixture.Cohort("repeats", [10, 10.01, 10.02])]
        (suite / "repeats.json").write_text(json.dumps(dict(runs=[dict(directory=path) for path in directories])), encoding="utf-8")
        self.assertEqual(BuildIndex(root)["directories"], directories)
        with self.assertRaises(FileExistsError):
            BuildIndex(root)
        (Path(directories[0]) / "frames.csv").unlink()
        with self.assertRaises(ValueError):
            BuildIndex(root)
        second = root / "another-run/rhi.compute65"
        second.mkdir(parents=True)
        (second / "repeats.json").write_text("{}", encoding="utf-8")
        with self.assertRaises(ValueError):
            BuildIndex(root)

    def test_cli_real_profile_and_exclusive_output(self):
        destination = Path(s_arguments.output) / "cli-profile"
        command = [sys.executable, "-B", str(kRoot / "Tools/DiagnosticsDashboard/dashboard.py"), "profile", s_arguments.profile,
                   "--view", "self", "--query", "Engine", "--output", str(destination)]
        first = subprocess.run(command, capture_output=True, timeout=20)
        self.assertEqual(first.returncode, 0, first.stderr.decode("utf-8", "replace"))
        self.assertTrue((destination / "report.html").is_file())
        previous = (destination / "report.json").read_bytes()
        second = subprocess.run(command, capture_output=True, timeout=20)
        self.assertEqual(second.returncode, 2)
        self.assertEqual((destination / "report.json").read_bytes(), previous)

    def test_html_escapes_source_and_missing_values(self):
        report = RenderReport(dict(analysis=dict(semantics="<script>alert(1)</script>", rows=[dict(name='<img onerror="bad">', value=None)])))
        self.assertNotIn('<script>', report)
        self.assertIn('&lt;script&gt;', report)
        self.assertIn('unavailable', report)

    def test_real_benchmark_raw_percentiles_and_comparison(self):
        if not s_arguments.benchmark:
            self.skipTest("真实 Benchmark producer 被 idle Gate 阻止；必需检查 BLOCKED")
        manifest = json.loads(Path(s_arguments.benchmark).read_text(encoding="utf-8"))
        paths = manifest["directories"]
        self.assertEqual(len(paths), 3)
        oracle = BenchmarkOracle()
        cohort = oracle.LoadCohort(paths)
        self.assertEqual(len(cohort["repeats"]), 3)
        first = Load(paths[0])
        self.assertTrue(first["metadata"]["measured_git_sha"])
        self.assertEqual(first["metadata"]["build"]["configuration"], "Debug")
        baseline = Path(s_arguments.output) / "real-baseline.json"
        FreezeBenchmark(paths, baseline)
        name = "cpu_work_wall_ms" if "cpu_work_wall_ms" in cohort["metric_definitions"] else "cpu_probe_frame_ms"
        expected = oracle.Compare(baseline, paths, budgets={name: 16.67})
        result = CompareBenchmark(baseline, paths, budgets={name: 16.67})
        self.assertEqual(result["result"], expected)
        self.assertEqual(expected["status"], "NO_CLEAR_CHANGE")
        WriteReports(first, Path(s_arguments.output) / "real-benchmark-report")
        WriteReports(result, Path(s_arguments.output) / "real-benchmark-comparison")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", required=True)
    parser.add_argument("--profile", required=True)
    parser.add_argument("--capture", required=True)
    parser.add_argument("--benchmark")
    s_arguments = parser.parse_args()
    Path(s_arguments.output).mkdir(parents=True, exist_ok=False)
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(AnalysisTests)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    status = "FAIL" if not result.wasSuccessful() else "BLOCKED" if result.skipped else "PASS"
    (Path(s_arguments.output) / "validation.json").write_text(json.dumps(dict(status=status,
        tests=result.testsRun, skipped=len(result.skipped), failures=len(result.failures), errors=len(result.errors), benchmark=s_arguments.benchmark,
        limitations="Debug correctness observations; no Release performance claim; negative fixtures are artificial"), indent=2), encoding="utf-8")
    sys.exit(1 if not result.wasSuccessful() else 3 if result.skipped else 0)
