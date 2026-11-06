"""CORE-01..06 offline tests. Every sample/golden here is synthetic parser evidence."""
import contextlib
import csv
import hashlib
import io
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
import BenchmarkMeasurementContractTests as m0_tests
from AnalyzeRhiPerformance import Analyze as AnalyzeLegacy, Percentile as LegacyPercentile
from BenchmarkData import Analyze, Percentile, ReadJson, WriteJson
from CompareRhiPerformance import Compare as CompareLegacy
from RunBenchmark import BuildInfo, RunProcess, GpuLock, kRepo


class BenchmarkCoreTests(unittest.TestCase):
    def MakeLegacyRun(self):
        m0_tests.s_artifact_root = s_artifact_root
        original, rows = m0_tests.BenchmarkMeasurementContractTests().MakeFixture()
        directory = Path(tempfile.mkdtemp(prefix="legacy-run-", dir=s_artifact_root))
        shutil.copytree(original, directory / "native")
        image = directory / "native/golden/session_synthetic/synthetic.dds"
        image.write_bytes(b"DDS " + image.read_bytes()[4:])
        for row in rows: row.update(validation_errors=0, pso_compile_failures_total=0)
        self.WriteRows(directory, rows)
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(AnalyzeLegacy(directory / "native"), 0)
        WriteJson(directory / "native/run-summary.json", dict(ExitCode=0, TimedOut=False, EngineSHA256="SYNTHETIC"))
        WriteJson(directory / "native/workspace-integrity.json", [dict(Unchanged=True)])
        run = dict(schema_version=1, case=dict(adapter="rhi", id="synthetic.compute"), build=dict(engine_sha256="SYNTHETIC"),
                   launch=dict(status="PASS", legacy_analysis_exit=0), hardware=dict(gpu_luid="synthetic-probe-queue"),
                   warmup_frames=1, sample_frames=2, statistics_enabled=True)
        WriteJson(directory / "run.json", run)
        return directory, rows

    def WriteRows(self, directory, rows):
        with (directory / "native/frame-metrics.csv").open("w", encoding="utf-8", newline="") as output:
            writer = csv.DictWriter(output, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)

    def TestCore01StatisticsAndUnavailable(self):
        self.assertEqual(Percentile([1, 2, 3, 4], .5), 2.5)
        self.assertAlmostEqual(Percentile([1, 2, 3, 4], .95), 3.85)
        self.assertAlmostEqual(Percentile([1, 2, 3, 4], .99), 3.97)
        for values in ([7], [2, 9], [0, 3, 20, 99]):
            for fraction in (.5, .95, .99): self.assertEqual(Percentile(values, fraction), LegacyPercentile(values, fraction))
        directory, rows = self.MakeLegacyRun()
        rows[1]["cpu_frame_ms"], rows[2]["cpu_frame_ms"] = 1, 3
        self.WriteRows(directory, rows)
        self.assertEqual(Analyze(directory)["status"], "PASS")
        metrics = ReadJson(directory / "summary.json")["metrics"]
        result = metrics["cpu_probe_frame_ms"]
        for key, expected in dict(count=2, mean=2, min=1, max=3, p50=2, p95=2.9, p99=2.98).items():
            self.assertAlmostEqual(result[key], expected)
        self.assertIsNone(metrics["cpu_frame_wall_ms"]["mean"])
        self.assertEqual(metrics["cpu_frame_wall_ms"]["unavailable_count"], 2)

    def TestCore02CorruptFrames(self):
        for mutation in ("nan", "inf", "negative", "missing_column", "missing_frame", "duplicate", "warmup", "secondary_time"):
            with self.subTest(mutation=mutation):
                directory, rows = self.MakeLegacyRun()
                if mutation in ("nan", "inf", "negative"): rows[1]["cpu_frame_ms"] = {"nan": "nan", "inf": "inf", "negative": -1}[mutation]
                if mutation == "missing_column":
                    for row in rows: del row["cpu_frame_ms"]
                if mutation == "missing_frame": rows.pop()
                if mutation == "duplicate": rows[1]["frame"] = 0
                if mutation == "warmup": rows[1]["warmup"] = 1
                if mutation == "secondary_time":
                    for row in rows: row["cpu_rg_record_ms"] = -1
                self.WriteRows(directory, rows)
                self.assertEqual(Analyze(directory)["status"], "INVALID")
                self.assertNotEqual(ReadJson(directory / "summary.json")["status"], "PASS")

    def TestCore03IncompleteGpuFence(self):
        directory, rows = self.MakeLegacyRun()
        rows[1]["completed"] = 0
        self.WriteRows(directory, rows)
        result = Analyze(directory)
        self.assertEqual(result["status"], "INVALID")
        self.assertEqual(result["invalid_count"], 1)
        with (directory / "frames.csv").open() as source: frames = list(csv.DictReader(source))
        self.assertEqual(frames[1]["gpu_queue_elapsed_ms"], "2.5")
        self.assertIn("gpu_fence_incomplete", frames[1]["invalid_reason"])

    def TestLargeFenceIdentityIsExact(self):
        directory, rows = self.MakeLegacyRun()
        for index, row in enumerate(rows): row.update(submitted=2**63 + index, completed=2**63 + index)
        self.WriteRows(directory, rows)
        self.assertEqual(Analyze(directory)["status"], "PASS")
        with (directory / "frames.csv").open() as source: frames = list(csv.DictReader(source))
        self.assertEqual(frames[1]["submit_id"], str(2**63 + 1))

    def TestWallSourceFrameAndWarmupAvailability(self):
        directory, rows = self.MakeLegacyRun()
        run = ReadJson(directory / "run.json")
        payload = bytes(16)
        run.update(case=dict(adapter="wall", id="synthetic.wall"), statistics_enabled=False,
                   golden_reference=dict(width=2, height=2, format=26, payload_sha256=hashlib.sha256(payload).hexdigest()))
        WriteJson(directory / "run.json", run)
        runtime = ReadJson(directory / "native/run-summary.json")
        runtime["ForegroundVerified"] = True
        WriteJson(directory / "native/run-summary.json", runtime)
        golden = directory / "native/frame-wall.rhi-golden/native/session_synthetic"
        golden.mkdir(parents=True)
        (golden / "synthetic.dds").write_bytes(b"DDS " + bytes(124) + payload)
        WriteJson(golden / "capture.json", dict(state="completed", width=2, height=2, format=26, frames=[dict(file="synthetic.dds")]))
        with (directory / "native/frame-wall.csv").open("w", newline="") as output:
            writer = csv.writer(output)
            writer.writerow(("frame_id", "warmup", "cpu_frame_wall_ms", "draws", "scene_draws", "render_width", "render_height"))
            writer.writerows(((100, 1, 9, 0, 0, 0, 0), (101, 0, 1, 5, 0, 2, 2), (102, 0, 3, 5, 0, 2, 2)))
        self.assertEqual(Analyze(directory)["status"], "PASS")
        with (directory / "frames.csv").open() as source: frames = list(csv.DictReader(source))
        self.assertEqual(frames[1]["engine_frame_id"], "101")
        self.assertEqual(frames[1]["gpu_frame_id"], "")
        metrics = ReadJson(directory / "summary.json")["metrics"]
        self.assertEqual(metrics["cpu_frame_wall_ms"]["mean"], 2)
        self.assertIsNone(metrics["gpu_queue_elapsed_ms"]["mean"])

    def TestCore04MissingGoldenAndLaunchStates(self):
        directory, rows = self.MakeLegacyRun()
        (directory / "native/golden/session_synthetic/capture.json").unlink()
        self.assertEqual(Analyze(directory)["status"], "INVALID")
        for status in ("FAIL", "BLOCKED", "SKIPPED"):
            directory, rows = self.MakeLegacyRun()
            run = ReadJson(directory / "run.json")
            run["launch"].update(status=status, reason="intentional test")
            WriteJson(directory / "run.json", run)
            (directory / "native/run-summary.json").unlink()
            self.assertEqual(Analyze(directory)["status"], status)
            with (directory / "frames.csv").open() as source: fields = csv.DictReader(source).fieldnames
            self.assertIn("gpu_queue_elapsed_ms_reason", fields)

    def TestDisabledCountersAndSchema(self):
        directory, rows = self.MakeLegacyRun()
        run = ReadJson(directory / "run.json")
        run["statistics_enabled"] = False
        WriteJson(directory / "run.json", run)
        for row in rows: row.update(statistics_enabled=0, descriptor_cpu_ms="")
        self.WriteRows(directory, rows)
        self.assertEqual(Analyze(directory)["status"], "PASS")
        for row in rows: row["descriptor_cpu_ms"] = 0
        self.WriteRows(directory, rows)
        self.assertEqual(Analyze(directory)["status"], "INVALID")

    def TestFreshDatabaseDiagnosticIsNarrow(self):
        directory, rows = self.MakeLegacyRun()
        run = ReadJson(directory / "run.json")
        run["case"]["initial_project_database"] = "native_fixture_creates_empty"
        WriteJson(directory / "run.json", run)
        database = directory / "native/Library/AssetDatabase.json"
        database.parent.mkdir()
        WriteJson(database, dict(assets=[]))
        log = directory / "native/FileAppender_log.txt"
        log.write_text(f"[ERROR] JsonArchive::Impl::Load open file({database}) failed\n")
        self.assertEqual(Analyze(directory)["status"], "PASS")
        self.assertEqual(len(ReadJson(directory / "validation.json")["diagnostics"]), 1)
        log.write_text(log.read_text() + "[ERROR] Shader compile failed\n")
        self.assertEqual(Analyze(directory)["status"], "INVALID")

    def TestBuildCompilerMetadataUsesActiveCacheVersion(self):
        directory = Path(tempfile.mkdtemp(prefix="build-metadata-", dir=s_artifact_root))
        artifacts = directory / "artifacts"
        executable = artifacts / "test/RhiValidation.exe"
        executable.parent.mkdir(parents=True)
        executable.write_bytes(b"synthetic executable")
        (executable.parent / "Engine_d.dll").write_bytes(b"synthetic DLL")
        canonical = artifacts / "out/engine/lib/x64/Debug/Engine_d.dll"
        canonical.parent.mkdir(parents=True)
        canonical.write_bytes(b"synthetic DLL")
        for version, compiler in (("3.20.0", "old"), ("4.2.0", "current")):
            path = directory / "CMakeFiles" / version / "CMakeCXXCompiler.cmake"
            path.parent.mkdir(parents=True)
            path.write_text(f'set(CMAKE_CXX_COMPILER_VERSION "{compiler}")')
        (directory / "Engine").mkdir()
        (directory / "Engine/Engine.vcxproj").write_text('<WindowsTargetPlatformVersion>10.0.26100.0</WindowsTargetPlatformVersion>')
        (directory / "CMakeCache.txt").write_text(f'CMAKE_HOME_DIRECTORY:INTERNAL={kRepo}\nAiluBuildPath:PATH={artifacts}\n'
            'CMAKE_CACHE_MAJOR_VERSION:INTERNAL=4\nCMAKE_CACHE_MINOR_VERSION:INTERNAL=2\nCMAKE_CACHE_PATCH_VERSION:INTERNAL=0\n')
        self.assertEqual(BuildInfo(directory, executable, dict(configuration="Debug"))["compiler"], "current")

    def TestCore05FrozenLegacyComparator(self):
        directory = Path(tempfile.mkdtemp(prefix="frozen-comparator-", dir=s_artifact_root))
        prefixes = dict(empty_editor="perf-empty", raster_3d="perf-3d", compute_65_pass="perf-compute", resize_churn_65_pass="perf-resize")
        baseline = dict(status="PASS", freeze_rule="synthetic max+range", limitations="synthetic contract test", groups={})
        for group in prefixes:
            baseline["groups"][group] = dict(warmup=1, golden_sha256="synthetic", cpu_profiler=[None],
                metrics=dict(cpu_frame_ms=dict(scope="p50", median=1, upper_limit=2)))
        WriteJson(directory / "baseline.json", baseline)
        original = (directory / "baseline.json").read_bytes()
        for mode in ("pass", "regression"):
            candidate = directory / mode
            for group, prefix in prefixes.items():
                for repeat in ("01", "02", "03", "off"):
                    run = candidate / (prefix + "-" + repeat)
                    run.mkdir(parents=True)
                    WriteJson(run / "performance-analysis.json", dict(status="PASS", samples=120, warmup=1, statistics_enabled=repeat != "off",
                        golden=dict(payload_sha256="synthetic"), cpu_profiler=None,
                        metrics=dict(pso_compiles_total=dict(minimum=0, maximum=0), cpu_frame_ms=dict(p50=3 if mode == "regression" else 1))))
                    WriteJson(run / "workspace-integrity.json", [dict(Unchanged=True)])
                    (run / "FileAppender_log.txt").write_text("")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(CompareLegacy(directory / "baseline.json", candidate), 0 if mode == "pass" else 1)
        self.assertEqual((directory / "baseline.json").read_bytes(), original)

    def TestCore06ProcessOwnershipAndRestoration(self):
        directory = Path(tempfile.mkdtemp(prefix="process-", dir=s_artifact_root))
        protected = directory / "protected.txt"
        protected.write_bytes(b"preexisting dirty bytes")
        sentinel = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        try:
            for mode in ("success", "nonzero", "timeout", "missing_exe"):
                ending = {"success": "sys.exit(0)", "nonzero": "sys.exit(7)", "timeout": "time.sleep(30)", "missing_exe": "sys.exit(0)"}[mode]
                command = [sys.executable, "-c", "from pathlib import Path; import sys,time; Path(sys.argv[1]).write_bytes(b'changed'); " +
                           ending, str(protected)]
                if mode == "missing_exe": command[0] = str(directory / "missing-executable.exe")
                result = RunProcess(command, directory / mode, .8 if mode == "timeout" else 10, [protected])
                expected = {"success": "PASS", "nonzero": "FAIL", "timeout": "FAIL", "missing_exe": "BLOCKED"}[mode]
                self.assertEqual(result["status"], expected)
                self.assertEqual(protected.read_bytes(), b"preexisting dirty bytes")
                self.assertTrue(all(item["restored"] for item in result["restored"]))
                self.assertIsNone(sentinel.poll())
            with GpuLock():
                with self.assertRaises(ValueError):
                    with GpuLock(): pass
        finally:
            sentinel.terminate()
            sentinel.wait(timeout=10)


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] != "--artifact-root": raise SystemExit("Pass --artifact-root <fresh artifact directory>")
    s_artifact_root = Path(sys.argv[2]).resolve()
    s_artifact_root.mkdir(parents=True, exist_ok=False)
    loader = unittest.TestLoader()
    loader.testMethodPrefix = "Test"
    unittest.main(argv=[sys.argv[0], *sys.argv[3:]], testLoader=loader)
