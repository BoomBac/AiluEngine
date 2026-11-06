"""GPU-free rejection/oracle tests for the M4 raw frame adapter."""
import argparse
import csv
import math
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from BenchmarkData import ReadJson, WriteJson
from E2eBenchmark import AnalyzeE2e, CompareGolden


kArtifactRoot = None


class E2eTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="e2e-unit-", dir=kArtifactRoot)
        self.addCleanup(self.temporary.cleanup)
        self.directory = Path(self.temporary.name)
        self.run = dict(case_id="editor.debug.scene_dynamic", configuration="Debug", warmup=1, samples=2, scene="Baseline3D",
                        dynamic=False, expected_render_size=[704, 384], expected_entities=12, measurement_tier="Debug_correctness_only",
                        launch=dict(exit_code=0, timed_out=False, workspace_integrity={"config": True}), golden_reference=None,
                        cpu_idle_preflight=dict(status="NOT_REQUIRED"))
        self.rows = []
        for index in range(3):
            self.rows.append(dict(frame_id=(1 << 60) + index, gpu_frame_id=(1 << 60) + index, warmup=int(index == 0),
                cpu_frame_wall_ms=3, frame_interval_ms=3.5, cpu_main_work_ms=1, cpu_render_work_ms=.5,
                cpu_wait_ms=.25, cpu_render_frontend_ms=2, ui_prepare_record_ms=.2, draw_count=40, scene_draw_count=10,
                dispatch_count=4, pso_misses=0, pso_skips=0, entity_count=12, pass_count=16, render_width=704, render_height=384,
                camera_x=0, camera_y=3, camera_z=-10, foreground=1, working_set_bytes=100, private_commit_bytes=200,
                render_texture_bytes=300, marker_submit_id=(1 << 60) + index, marker_fence=(1 << 60) + index,
                completed_fence=(1 << 60) + index, timestamp_frequency=1000, tick0=100 + index * 10,
                tick1=101 + index * 10, tick2=107 + index * 10, tick3=108 + index * 10,
                production_fence=1000 + index, query_slot=index, adapter_luid=52226))
        self.golden = dict(width=704, height=384, format=26, payload_sha256="fixed", distinct_pixels=64, png="test.png", png_sha256="fixed",
                           capture_frame_id=(1 << 60) + 3, window_capture_frame_id=(1 << 60) + 3)

    def Analyze(self):
        WriteJson(self.directory / "run.json", self.run)
        with (self.directory / "native.csv").open("w", encoding="utf-8", newline="") as target:
            writer = csv.DictWriter(target, fieldnames=list(self.rows[0]))
            writer.writeheader()
            writer.writerows(self.rows)
        raw = (self.directory / "native.csv").read_bytes()
        with patch("E2eBenchmark.Golden", return_value=self.golden):
            result = AnalyzeE2e(self.directory)
        self.assertEqual(raw, (self.directory / "native.csv").read_bytes())
        return result

    def Reject(self, message):
        validation, _ = self.Analyze()
        self.assertEqual("INVALID", validation["status"])
        self.assertIn(message, str(validation["failures"]))

    def test_exact_identity_percentiles_and_recompute(self):
        self.rows[2]["cpu_frame_wall_ms"] = 5
        validation, summary = self.Analyze()
        self.assertEqual("PASS", validation["status"])
        self.assertEqual(4, summary["metrics"]["cpu_frame_wall_ms"]["p50"])
        self.assertAlmostEqual(4.9, summary["metrics"]["cpu_frame_wall_ms"]["p95"])
        self.assertAlmostEqual(4.98, summary["metrics"]["cpu_frame_wall_ms"]["p99"])
        normalized = (self.directory / "frames.csv").read_text(encoding="utf-8")
        self.assertIn(str((1 << 60) + 1), normalized)
        before = [(self.directory / name).read_bytes() for name in ("frames.csv", "summary.json", "validation.json")]
        self.Analyze()
        self.assertEqual(before, [(self.directory / name).read_bytes() for name in ("frames.csv", "summary.json", "validation.json")])

    def test_missing_sample(self):
        self.rows.pop()
        self.Reject("Incomplete raw frame count")

    def test_duplicate_gpu_frame(self):
        self.rows[2]["gpu_frame_id"] -= 1
        self.Reject("Nonconsecutive")

    def test_unfinished_fence(self):
        self.rows[1]["completed_fence"] -= 1
        self.Reject("unfinished")

    def test_reversed_ticks(self):
        self.rows[1]["tick2"] = 1
        self.Reject("reversed")

    def test_nan_timing(self):
        self.rows[1]["cpu_frame_wall_ms"] = "nan"
        self.Reject("Nonfinite")

    def test_fractional_integer(self):
        self.rows[1]["frame_id"] = "1.0"
        self.Reject("Invalid integer")

    def test_background_sample(self):
        self.rows[1]["foreground"] = 0
        self.Reject("foreground")

    def test_false_render_size(self):
        self.rows[1]["render_width"] = 1
        self.Reject("dimensions")

    def test_wrong_scene_count(self):
        self.rows[1]["entity_count"] = 0
        self.Reject("entity count")

    def test_empty_raster(self):
        self.rows[1]["scene_draw_count"] = 0
        self.Reject("no scene geometry")

    def test_pso_not_ready(self):
        self.rows[1]["pso_skips"] = 1
        self.Reject("not warmed up")

    def test_actual_dynamic_path(self):
        self.run["dynamic"] = True
        for index, row in enumerate(self.rows): row["camera_x"] = math.sin(index * math.tau / 120)
        self.assertEqual("PASS", self.Analyze()[0]["status"])
        self.rows[2]["camera_x"] = 0
        self.Reject("trajectory")

    def test_blank_golden(self):
        self.golden["distinct_pixels"] = 1
        self.Reject("Blank raster")

    def test_reference_golden_mismatch(self):
        self.run["golden_reference"] = dict(self.golden, payload_sha256="other")
        self.Reject("Debug scene golden differs")

    def test_release_missing_idle_gate(self):
        self.run["configuration"] = "Release"
        self.Reject("CPU-idle")

    def test_exception_and_restore_rejected(self):
        self.run["launch"]["exit_code"] = 1
        self.Reject("nonzero")
        self.run["launch"]["exit_code"] = 0
        self.run["launch"]["workspace_integrity"]["config"] = False
        self.Reject("Protected workspace")

    def test_source_changed(self):
        self.run["source_unchanged"] = False
        self.Reject("Source changed")

    def test_device_removed_fence_sentinel(self):
        self.rows[1]["completed_fence"] = (1 << 64) - 1
        self.Reject("unfinished")

    def test_incomplete_d3d_report(self):
        self.run["debug_report_required"] = True
        WriteJson(self.directory / "d3d-validation.json", dict(completed=False, errors=0))
        self.Reject("D3D correctness report")

    def test_native_error_diagnostics(self):
        (self.directory / "FileAppender_log.txt").write_text("[ERROR] Shader compile failed", encoding="utf-8")
        self.Reject("Native error diagnostics")

    def test_capture_during_sample_rejected(self):
        self.golden["capture_frame_id"] = (1 << 60) + 2
        self.Reject("capture overlaps")

    def ComparePixels(self, delta, policy):
        import hashlib
        import struct
        base = 960 | (960 << 11) | (480 << 22)
        items = []
        for index, word in enumerate([base, base + delta]):
            payload = struct.pack("<I", word)
            path = self.directory / (str(index) + ".dds")
            path.write_bytes(b"DDS " + bytes(80) + b"DX10" + bytes(60) + payload)
            items.append(dict(width=1, height=1, format=26, native_dds=str(path), payload_sha256=hashlib.sha256(payload).hexdigest()))
        return CompareGolden(items[1], items[0], policy)

    def test_one_ulp_authorized(self):
        result = self.ComparePixels(1, dict(mode="r11g11b10_ulp", max_channel_ulp=1))
        self.assertTrue(result["passed"])
        self.assertEqual([1, 0, 0], result["max_channel_ulp"])

    def test_two_ulp_rejected(self):
        with self.assertRaisesRegex(ValueError, "exceeds one"):
            self.ComparePixels(2, dict(mode="r11g11b10_ulp", max_channel_ulp=1))

    def test_legacy_exact_unchanged(self):
        with self.assertRaisesRegex(ValueError, "golden differs"):
            self.ComparePixels(1, None)

    def test_unknown_golden_policy(self):
        with self.assertRaisesRegex(ValueError, "Unknown"):
            self.ComparePixels(1, dict(mode="anything"))

    def test_reference_workload_counts(self):
        self.run["reference_workload_counts"] = {"scene_draw_count": [10, 10], "pass_count": [16, 16], "dispatch_count": [4, 4]}
        validation, _ = self.Analyze()
        self.assertEqual("PASS", validation["status"])
        self.rows[2]["scene_draw_count"] = 9
        self.Reject("Debug reference workload count differs")

    def test_shared_schema_outputs(self):
        validation, summary = self.Analyze()
        definitions = ReadJson(Path(__file__).with_name("BenchmarkSchema.json"))["$defs"]
        for name, value in (("summary", summary), ("validation", validation)):
            self.assertFalse(set(definitions[name]["required"]) - value.keys())
        for metric in summary["metrics"].values():
            self.assertFalse(set(definitions["metric"]["required"]) - metric.keys())
            self.assertIsInstance(metric["source"], str)
        with (self.directory / "frames.csv").open(encoding="utf-8", newline="") as source:
            rows = list(csv.DictReader(source))
        self.assertFalse(set(definitions["frame"]["required"]) - rows[0].keys())
        self.assertEqual("engine", rows[0]["source_frame_kind"])
        self.assertIn("cpu_probe_frame_ms", summary["metrics"])
        self.assertEqual("unavailable", summary["metrics"]["cpu_probe_frame_ms"]["availability"])

    def test_invalid_rows_retained_in_normalized_output(self):
        self.rows[1]["foreground"] = 0
        validation, _ = self.Analyze()
        with (self.directory / "frames.csv").open(encoding="utf-8", newline="") as source:
            rows = list(csv.DictReader(source))
        self.assertEqual(3, len(rows))
        self.assertEqual(2, validation["invalid_count"])
        self.assertEqual("False", rows[1]["valid"])
        self.assertEqual(str((1 << 60) + 1), rows[1]["source_frame_id"])
        self.assertEqual("", rows[1]["cpu_frame_wall_ms"])
        self.assertIn("foreground", rows[1]["invalid_reason"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--artifact-root", required=True)
    options, remaining = parser.parse_known_args()
    kArtifactRoot = Path(options.artifact_root).resolve()
    root = Path("F:/AiluEngine/TestArtifacts").resolve()
    if not kArtifactRoot.is_relative_to(root) or kArtifactRoot == root: raise ValueError("Use a fresh F-drive task artifact directory")
    kArtifactRoot.mkdir(parents=True, exist_ok=False)
    unittest.main(argv=[__file__] + remaining)
