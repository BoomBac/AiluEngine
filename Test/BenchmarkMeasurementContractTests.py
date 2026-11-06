"""M0 contract checks; synthetic legacy fixtures are parser evidence, never benchmark samples."""
import contextlib
import csv
import io
import json
import struct
import sys
import tempfile
import unittest
from pathlib import Path

from AnalyzeRhiPerformance import Analyze, Percentile
from BenchmarkMeasurementContract import CompareIdentity, RecordingTimeMs


class BenchmarkMeasurementContractTests(unittest.TestCase):
    def MakeFixture(self):
        directory = Path(tempfile.mkdtemp(prefix="parser-fixture-", dir=s_artifact_root))
        settings = dict(warmup=1, samples=2, statistics_enabled=True, passes=65, seed=17, resize=False)
        (directory / "performance-settings.json").write_text(json.dumps(settings), encoding="utf-8")
        (directory / "result.json").write_text(json.dumps(dict(status="PASS", validation=dict(errors=0))), encoding="utf-8")
        rows = [dict(frame=index, warmup=int(index == 0), statistics_enabled=1, completed=index + 1, submitted=index + 1,
                     cpu_frame_ms=1.25, gpu_queue_frame_ms=2.5, working_set_bytes=4096, gpu_budget_bytes=8192, dispatches=65)
                for index in range(3)]
        golden = directory / "golden/session_synthetic"
        golden.mkdir(parents=True)
        width, height = 320, 180
        payload = b"".join(struct.pack("<4f", (x + 1) / 128, (y + 1) * 3 / 256, 19 / 64, 1.0)
                           for y in range(height) for x in range(width))
        (golden / "synthetic.dds").write_bytes(bytes(128) + payload)
        (golden / "capture.json").write_text(json.dumps(dict(state="completed", width=width, height=height, format=2,
                                                            frames=[dict(file="synthetic.dds")])), encoding="utf-8")
        return directory, rows

    def AnalyzeRows(self, directory, rows):
        with (directory / "frame-metrics.csv").open("w", newline="", encoding="utf-8") as output:
            writer = csv.DictWriter(output, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)
        with contextlib.redirect_stdout(io.StringIO()):
            result = Analyze(directory)
        return result, json.loads((directory / "performance-analysis.json").read_text())

    def TestRecordingUnitsAndAliasConflict(self):
        self.assertEqual(RecordingTimeMs(dict(cpu_render_recording_us=1250)), 1.25)
        self.assertEqual(RecordingTimeMs(dict(cpu_render_recording_ms=1250)), 1.25)
        self.assertEqual(RecordingTimeMs(dict(cpu_render_recording_us=1250, cpu_render_recording_ms=1250)), 1.25)
        for sample in (dict(cpu_render_recording_us=-1), dict(cpu_render_recording_us=float("nan")),
                       dict(cpu_render_recording_us=1250, cpu_render_recording_ms=1.25), {}):
            with self.assertRaises(ValueError):
                RecordingTimeMs(sample)

    def TestLegacyPositiveFixtureAndPercentile(self):
        directory, rows = self.MakeFixture()
        result, report = self.AnalyzeRows(directory, rows)
        self.assertEqual(result, 0)
        self.assertEqual(report["samples"], 2)
        self.assertEqual(report["metrics"]["cpu_frame_ms"]["p50"], 1.25)
        self.assertAlmostEqual(Percentile([0, 10, 20, 30], .95), 28.5)
        self.assertEqual(Percentile([7], .99), 7)

    def TestLegacyRejectsNonfiniteAndNegativeTime(self):
        for metric in ("cpu_frame_ms", "gpu_queue_frame_ms"):
            for invalid in (float("nan"), float("inf"), -1.0, 0.0):
                with self.subTest(metric=metric, invalid=invalid):
                    directory, rows = self.MakeFixture()
                    rows[1][metric] = invalid
                    result, report = self.AnalyzeRows(directory, rows)
                    self.assertEqual(result, 1)
                    self.assertIn("Invalid time/memory sample: " + metric, report["failures"])

    def TestLegacyRejectsFrameWarmupAndFenceErrors(self):
        for field, invalid, reason in (("frame", 0, "Frame/warmup sequence mismatch"),
                                       ("warmup", 1, "Frame/warmup sequence mismatch"),
                                       ("completed", 0, "Statistics mode/Fence mismatch")):
            with self.subTest(field=field):
                directory, rows = self.MakeFixture()
                rows[1][field] = invalid
                result, report = self.AnalyzeRows(directory, rows)
                self.assertEqual(result, 1)
                self.assertIn(reason, report["failures"])

    def TestIdentityRejectsDifferentBuildDriverAndMissingMetadata(self):
        from BenchmarkMeasurementContract import kIdentityFields
        identity = dict.fromkeys(kIdentityFields, "fixed-synthetic-value")
        self.assertEqual(CompareIdentity(identity, identity), ("COMPARABLE", []))
        for field in kIdentityFields:
            with self.subTest(field=field):
                changed = dict(identity, **{field: "different"})
                status, reasons = CompareIdentity(identity, changed)
                self.assertEqual(status, "INCOMPARABLE")
                self.assertIn(field, reasons)
        self.assertEqual(CompareIdentity({}, {})[0], "INCOMPARABLE")


if __name__ == "__main__":
    if len(sys.argv) < 3 or sys.argv[1] != "--artifact-root":
        raise SystemExit("Usage: python -B Test/BenchmarkMeasurementContractTests.py --artifact-root <fresh F: directory>")
    s_artifact_root = Path(sys.argv[2]).resolve()
    if not s_artifact_root.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise SystemExit("Parser fixtures must remain under F:/AiluEngine/TestArtifacts")
    s_artifact_root.mkdir(parents=True, exist_ok=False)
    loader = unittest.TestLoader()
    loader.testMethodPrefix = "Test"
    unittest.main(argv=[sys.argv[0], *sys.argv[3:]], testLoader=loader)
