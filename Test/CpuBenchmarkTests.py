"""GPU-free CPU adapter rejection/oracle tests. All fixtures remain under the explicitly selected artifact directory."""
import argparse
import csv
import tempfile
import unittest
from pathlib import Path
from BenchmarkData import Analyze, ReadJson, WriteJson
from CpuBenchmark import CheckCpuIdle, CpuIdleAccepted, ExpectedChecksum


class CpuBenchmarkTests(unittest.TestCase):
    def IdleFixture(self, busy_values):
        values = [(0, 0, 0)]
        idle_total = 0
        for index, busy in enumerate(busy_values, 1):
            idle_total += 100 - busy
            values.append((idle_total, index * 100, 0))
        sequence = iter(values)
        return CheckCpuIdle(lambda: next(sequence), lambda _: None)

    def test_cpu_idle_requires_three_consecutive_intervals(self):
        result = self.IdleFixture([5, 5, 50, 10, 0, 5])
        self.assertEqual(result["status"], "PASS")
        self.assertEqual(len(result["observations"]), 6)
        self.assertTrue(CpuIdleAccepted(result))
        result["observations"][-1]["busy_percent"] = 0
        self.assertFalse(CpuIdleAccepted(result))

    def test_cpu_busy_blocks_and_invalid_counters_reject(self):
        self.assertEqual(self.IdleFixture([50] * 40)["status"], "BLOCKED")
        sequence = iter([(1, 1, 1), (0, 0, 0)])
        with self.assertRaises(ValueError): CheckCpuIdle(lambda: next(sequence), lambda _: None)

    def Fixture(self, name="graph.chain", enabled=True):
        directory = Path(tempfile.mkdtemp(dir=kRoot))
        (directory / "native").mkdir()
        size, warmup, samples = 10, 2, 3
        run = dict(case=dict(adapter="cpu", native_case=name), workload=dict(size=size, seed=17, workers=4),
                   launch=dict(status="PASS"), warmup_frames=warmup, sample_frames=samples, statistics_enabled=enabled, warnings=[])
        WriteJson(directory / "run.json", run)
        native = dict(status="PASS", gpu_initialized=False, case=name, size=size, seed=17, workers=4 if "parallel" in name else 0,
                      warmup=warmup, samples=samples, statistics_enabled=enabled, batch_size=256, process_affinity_mask=4095,
                      warmup_loop_wall_ms=1, sample_loop_wall_ms=2, setup_ms=3)
        WriteJson(directory / "native/cpu-native.json", native)
        rows = []
        for index in range(warmup + samples):
            graph = name.startswith("graph.")
            edges = 9 if name == "graph.chain" else 44
            row = dict(iteration_id=index, stage="warmup" if index < warmup else "sample", work_ms=index + .1 if enabled else "",
                       construct_ms=.01 if graph and enabled else "", build_ms=.02 if graph and enabled else "",
                       compile_ms=.03 if graph and enabled else "", schedule_ms="", wait_ms="", completed=size,
                       checksum=ExpectedChecksum(name, size, 17, index), dirty=0, passes=size if graph else 0,
                       edges=edges if graph else 0, resources=size if graph else 0, versions=20 if graph else 0, usages=size + edges if graph else 0)
            rows.append(row)
        self.WriteRows(directory, rows)
        return directory, rows

    def WriteRows(self, directory, rows):
        with (directory / "native/cpu-raw.csv").open("w", newline="") as output:
            writer = csv.DictWriter(output, list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)

    def test_valid_quantile_and_unavailable_gpu(self):
        directory, _ = self.Fixture()
        self.assertEqual(Analyze(directory)["status"], "PASS")
        summary = ReadJson(directory / "summary.json")
        self.assertEqual(summary["sample_count"], 3)
        self.assertAlmostEqual(summary["metrics"]["cpu_work_wall_ms"]["p95"], 4.0)
        self.assertIsNone(summary["metrics"]["gpu_queue_elapsed_ms"]["p50"])
        self.assertEqual(summary["metrics"]["gpu_queue_elapsed_ms"]["unavailable_count"], 3)

    def test_statistics_off_keeps_work_and_outputs(self):
        directory, _ = self.Fixture(enabled=False)
        self.assertEqual(Analyze(directory)["status"], "PASS")
        self.assertIsNone(ReadJson(directory / "summary.json")["metrics"]["compile_ms"]["p50"])

    def test_counts_and_checksum_reject(self):
        for column in ("completed", "edges", "versions", "checksum"):
            directory, rows = self.Fixture()
            rows[-1][column] += 1
            self.WriteRows(directory, rows)
            self.assertEqual(Analyze(directory)["status"], "INVALID", column)

    def test_nonfinite_negative_missing_and_duplicate_reject(self):
        for bad in ("nan", "inf", -1, ""):
            directory, rows = self.Fixture()
            rows[-1]["work_ms"] = bad
            self.WriteRows(directory, rows)
            self.assertEqual(Analyze(directory)["status"], "INVALID")
        directory, rows = self.Fixture()
        rows[-1]["iteration_id"] = rows[0]["iteration_id"]
        self.WriteRows(directory, rows)
        self.assertEqual(Analyze(directory)["status"], "INVALID")
        self.WriteRows(directory, rows[:-1])
        self.assertEqual(Analyze(directory)["status"], "INVALID")

    def test_metadata_and_stage_reject(self):
        directory, _ = self.Fixture()
        run = ReadJson(directory / "run.json")
        run["cpu_idle_required"] = True
        WriteJson(directory / "run.json", run)
        self.assertEqual(Analyze(directory)["status"], "INVALID")
        directory, rows = self.Fixture()
        rows[0]["stage"] = "sample"
        self.WriteRows(directory, rows)
        self.assertEqual(Analyze(directory)["status"], "INVALID")
        directory, _ = self.Fixture()
        native = ReadJson(directory / "native/cpu-native.json")
        native["size"] = 9
        WriteJson(directory / "native/cpu-native.json", native)
        self.assertEqual(Analyze(directory)["status"], "INVALID")
        directory, _ = self.Fixture()
        path = directory / "native/cpu-native.json"
        path.write_text(path.read_text().replace('"setup_ms": 3', '"setup_ms": NaN'))
        self.assertEqual(Analyze(directory)["status"], "INVALID")

    def test_failure_missing_and_recompute(self):
        directory, _ = self.Fixture()
        Analyze(directory)
        before = [(directory / name).read_bytes() for name in ("frames.csv", "summary.json", "validation.json")]
        Analyze(directory)
        self.assertEqual(before, [(directory / name).read_bytes() for name in ("frames.csv", "summary.json", "validation.json")])
        run = ReadJson(directory / "run.json")
        run["launch"]["status"] = "FAIL"
        WriteJson(directory / "run.json", run)
        (directory / "native/cpu-raw.csv").unlink()
        self.assertEqual(Analyze(directory)["status"], "FAIL")

    def test_oracle_endpoints_and_uint64(self):
        self.assertEqual(ExpectedChecksum("graph.chain", 10, 17, 0), 566)
        self.assertEqual(ExpectedChecksum("jobs.serial.short", 10, 17, 4), ExpectedChecksum("jobs.parallel.short", 10, 17, 4))
        self.assertNotEqual(ExpectedChecksum("transform.flat", 10, 17, 0), ExpectedChecksum("transform.flat", 10, 17, 1))

    def test_suite_requires_complete_acceptance_counts(self):
        from types import SimpleNamespace
        from CpuBenchmark import RunSuite
        for options in (dict(repeats=1, warmup_frames=120, sample_frames=120), dict(repeats=3, warmup_frames=2, sample_frames=120),
                        dict(repeats=3, warmup_frames=120, sample_frames=3)):
            with self.assertRaises(ValueError): RunSuite(SimpleNamespace(**options), {})


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--artifact-root", required=True)
    options, remainder = parser.parse_known_args()
    kRoot = Path(options.artifact_root).resolve()
    kRoot.mkdir(parents=True, exist_ok=False)
    unittest.main(argv=[__file__, *remainder])
