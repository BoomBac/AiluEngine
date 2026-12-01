"""GPU-free M5 freeze, comparability, raw integrity and noise-boundary regression tests."""
import argparse
import csv
import json
import tempfile
import unittest
from pathlib import Path

from CompareBenchmark import Compare, ExclusiveJson, Freeze, LoadBaseline, Quantile, Read


kArtifactRoot = None


class CompareTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(dir=kArtifactRoot)
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.baseline = self.root / "baseline.json"
        self.base = self.Cohort("base", [10, 10.01, 10.02])
        Freeze(self.base, self.baseline)

    def Cohort(self, name, values):
        paths = []
        for repeat, value in enumerate(values):
            directory = self.root / name / str(repeat)
            directory.mkdir(parents=True)
            rows = [dict(source_frame_id=str(i), gpu_frame_id="", stage="warmup" if i == 0 else "sample",
                         valid="True", cpu_work_wall_ms=str(value)) for i in range(4)]
            with (directory / "frames.csv").open("w", newline="", encoding="utf-8") as stream:
                writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
                writer.writeheader()
                writer.writerows(rows)
            run = dict(schema_version=1, case=dict(id="cpu.unit", version=1, adapter="cpu"), workload=dict(seed=17, size=1),
                       build=dict(configuration="Release", compiler="test", sdk="test", flags={}),
                       hardware=dict(environment=dict(CPU=dict(Name="test", NumberOfCores=1), OS=dict(Version="test"),
                                                       PowerPlan="test"), gpu_luid=None), collection=dict(window_mode="none"),
                       statistics_enabled=True, warmup_frames=1, sample_frames=3,
                       launch=dict(status="PASS", exit_code=0, pid=100 + repeat))
            metric = dict(availability="available", count=3, invalid_count=0, missing_count=0, unit="ms", scope="test", source="raw",
                          mean=value, min=value, max=value, p50=value, p95=value, p99=value)
            summary = dict(schema_version=1, status="PASS", invalid_count=0, sample_count=3, golden=None,
                           metrics=dict(cpu_work_wall_ms=metric))
            for filename, data in [("run", run), ("summary", summary), ("validation", dict(status="PASS", invalid_count=0))]:
                ExclusiveJson(directory / (filename + ".json"), data)
            paths.append(directory)
        return paths

    def Mutate(self, paths, filename, transform):
        for path in paths:
            target = path / filename
            data = Read(target)
            transform(data)
            target.write_text(json.dumps(data), encoding="utf-8")

    def test_identical_is_no_clear_change(self):
        self.assertEqual("NO_CLEAR_CHANGE", Compare(self.baseline, self.base)["status"])

    def test_renderer_runtime_evidence_paths_are_not_control_variables(self):
        paths = self.Cohort("renderer", [10, 10.01, 10.02])
        for path in paths:
            self.Mutate([path], "run.json", lambda d: d["collection"].update(render_cpu_runtime=dict(
                source=str(path / "render-cpu-runtime.json"), job_system_worker_count=6, background=True)))
        baseline = self.root / "renderer-baseline.json"
        Freeze(paths, baseline)
        self.assertEqual("NO_CLEAR_CHANGE", Compare(baseline, paths)["status"])
        self.assertEqual(str(paths[0] / "render-cpu-runtime.json"), Read(paths[0] / "run.json")["collection"]["render_cpu_runtime"]["source"])
        self.Mutate(paths, "run.json", lambda d: d["collection"]["render_cpu_runtime"].update(job_system_worker_count=4))
        self.assertEqual("INCOMPARABLE", Compare(baseline, paths)["status"])
        self.Mutate(paths, "run.json", lambda d: d["collection"]["render_cpu_runtime"].update(job_system_worker_count=6, background=False))
        self.assertEqual("INCOMPARABLE", Compare(baseline, paths)["status"])

    def test_stable_regression(self):
        paths = self.Cohort("slow", [12, 12.01, 12.02])
        self.assertEqual("REGRESSION", Compare(self.baseline, paths)["status"])

    def test_stable_improvement(self):
        paths = self.Cohort("fast", [8, 8.01, 8.02])
        self.assertEqual("IMPROVEMENT", Compare(self.baseline, paths)["status"])

    def test_overlapping_noise(self):
        paths = self.Cohort("noise", [9, 11, 10])
        self.assertEqual("NO_CLEAR_CHANGE", Compare(self.baseline, paths)["status"])

    def test_small_change_below_advisory(self):
        paths = self.Cohort("small", [10.3, 10.31, 10.32])
        self.assertEqual("NO_CLEAR_CHANGE", Compare(self.baseline, paths)["status"])

    def test_device_build_scene_mismatch(self):
        for index, transform in enumerate([
            lambda d: d["hardware"]["environment"]["CPU"].update(Name="different"),
            lambda d: d["build"].update(configuration="Debug"),
            lambda d: d["workload"].update(scene_hash="different"),
            lambda d: d["case"].update(version=2),
            lambda d: d["collection"].update(window_mode="foreground"),
        ]):
            paths = self.Cohort("mismatch" + str(index), [8, 8.01, 8.02])
            self.Mutate(paths, "run.json", transform)
            self.assertEqual("INCOMPARABLE", Compare(self.baseline, paths)["status"])

    def test_golden_failure_wins_over_improvement(self):
        paths = self.Cohort("golden", [1, 1, 1])
        self.Mutate(paths, "validation.json", lambda d: d.update(status="INVALID", failures=["golden mismatch"]))
        self.Mutate(paths, "run.json", lambda d: d["build"].update(configuration="Debug"))
        self.assertEqual("INVALID", Compare(self.baseline, paths)["status"])

    def test_nan_and_missing_frame_rejected(self):
        for name, text in [("nan", "nan"), ("missing", None), ("identity", "fractional")]:
            paths = self.Cohort(name, [10, 10, 10])
            path = paths[0] / "frames.csv"
            lines = path.read_text(encoding="utf-8").splitlines()
            if text is None: lines.pop()
            elif text == "fractional": lines[-1] = lines[-1].replace("3,", "3.0,", 1)
            else: lines[-1] = lines[-1].rsplit(",", 1)[0] + ",nan"
            path.write_text("\n".join(lines) + "\n", encoding="utf-8")
            self.assertEqual("INVALID", Compare(self.baseline, paths)["status"])

    def test_summary_tampering(self):
        paths = self.Cohort("summary", [10, 10, 10])
        self.Mutate(paths, "summary.json", lambda d: d["metrics"]["cpu_work_wall_ms"].update(p50=1))
        self.assertEqual("INVALID", Compare(self.baseline, paths)["status"])

    def test_independent_repeats_required(self):
        self.assertEqual("INVALID", Compare(self.baseline, self.base[:2])["status"])
        self.assertEqual("INVALID", Compare(self.baseline, [self.base[0]] * 3)["status"])

    def test_freeze_is_immutable_and_import_validates(self):
        before = self.baseline.read_bytes()
        with self.assertRaises(FileExistsError): Freeze(self.base, self.baseline)
        self.assertEqual(before, self.baseline.read_bytes())
        data = LoadBaseline(self.baseline)
        imported = self.root / "imported.json"
        ExclusiveJson(imported, data)
        self.assertEqual(data["baseline_id"], LoadBaseline(imported)["baseline_id"])
        data["payload"]["identity"]["os"] = "tampered"
        imported.write_text(json.dumps(data), encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "digest"): LoadBaseline(imported)

    def test_unavailable_metric_and_budget(self):
        self.assertEqual("INVALID", Compare(self.baseline, self.base, ["gpu_busy_ms"])["status"])
        result = Compare(self.baseline, self.base, budgets=dict(cpu_work_wall_ms=16.67))
        self.assertAlmostEqual(6.66, result["metrics"]["cpu_work_wall_ms"]["p50"]["budget_gap"])
        self.assertEqual("INVALID", Compare(self.baseline, self.base, budgets=dict(cpu_work_wall_ms=-1))["status"])

    def MakeGpu(self, paths, legacy=False):
        self.Mutate(paths, "run.json", lambda d: d["case"].update(adapter="rhi" if legacy else "gpu"))
        self.Mutate(paths, "run.json", lambda d: d["hardware"].update(gpu_luid="0x1"))
        self.Mutate(paths, "run.json", lambda d: d["hardware"]["environment"].update(
            Adapters=[dict(AdapterLuid=1, Description="gpu")], GPU=[dict(Name="gpu", DriverVersion="1")]))
        for path in paths:
            with (path / "frames.csv").open(newline="", encoding="utf-8") as stream: rows = list(csv.DictReader(stream))
            for index, row in enumerate(rows):
                row.update(gpu_frame_id=str(index), completed_fence=str(index + 10), query_completed="True")
                row["submit_id" if legacy else "submitted_fence"] = str(index + 10)
            with (path / "frames.csv").open("w", newline="", encoding="utf-8") as stream:
                writer = csv.DictWriter(stream, fieldnames=list(rows[0])); writer.writeheader(); writer.writerows(rows)

    def test_gpu_driver_frame_and_fence(self):
        paths = self.Cohort("gpu", [10, 10.01, 10.02])
        self.MakeGpu(paths)
        baseline = self.root / "gpu-baseline.json"
        Freeze(paths, baseline)
        self.Mutate(paths, "run.json", lambda d: d["hardware"]["environment"]["GPU"][0].update(DriverVersion="2"))
        self.assertEqual("INCOMPARABLE", Compare(baseline, paths)["status"])
        target = paths[0] / "frames.csv"
        original = target.read_text(encoding="utf-8")
        for old, new in [("3,3,", "3,2,"), ("3,3,", "3,,"), ("13,True,13", "12,True,13"), ("True,13", "False,13")]:
            changed = original.replace(old, new)
            self.assertNotEqual(original, changed)
            target.write_text(changed, encoding="utf-8")
            self.assertEqual("INVALID", Compare(baseline, paths)["status"])
        target.write_text(original, encoding="utf-8")

    def test_legacy_fence_mapping_only_for_legacy_adapters(self):
        paths = self.Cohort("legacy", [10, 10.01, 10.02])
        self.MakeGpu(paths, legacy=True)
        baseline = self.root / "legacy-baseline.json"
        Freeze(paths, baseline)
        self.assertEqual("NO_CLEAR_CHANGE", Compare(baseline, paths)["status"])
        self.Mutate(paths, "run.json", lambda d: d["case"].update(adapter="e2e"))
        self.assertEqual("INVALID", Compare(baseline, paths)["status"])

    def test_tail_regression_wins_over_median_improvement(self):
        paths = self.Cohort("tail", [8, 8, 8])
        for path in paths:
            target = path / "frames.csv"
            lines = target.read_text(encoding="utf-8").splitlines()
            lines[-1] = lines[-1].rsplit(",", 1)[0] + ",20"
            target.write_text("\n".join(lines) + "\n", encoding="utf-8")
        self.Mutate(paths, "summary.json", lambda d: d["metrics"]["cpu_work_wall_ms"].update(
            mean=12, min=8, max=20, p50=8, p95=Quantile([8, 8, 20], .95), p99=Quantile([8, 8, 20], .99)))
        result = Compare(self.baseline, paths)
        self.assertEqual("IMPROVEMENT", result["metrics"]["cpu_work_wall_ms"]["p50"]["status"])
        self.assertEqual("REGRESSION", result["status"])

    def test_failed_golden_field_cannot_hide_behind_pass(self):
        paths = self.Cohort("bad-golden", [1, 1, 1])
        self.Mutate(paths, "summary.json", lambda d: d.update(golden_comparison=dict(passed=False)))
        self.assertEqual("INVALID", Compare(self.baseline, paths)["status"])
        self.Mutate(paths, "summary.json", lambda d: d.update(golden_comparison=None))
        self.assertEqual("IMPROVEMENT", Compare(self.baseline, paths)["status"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--artifact-root", required=True)
    options, remaining = parser.parse_known_args()
    kArtifactRoot = Path(options.artifact_root).resolve()
    if not kArtifactRoot.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()): raise ValueError("Use F-drive artifacts")
    kArtifactRoot.mkdir(parents=True, exist_ok=False)
    unittest.main(argv=[__file__] + remaining)
