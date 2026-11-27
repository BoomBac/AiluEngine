"""GPU-free rejection/oracle tests for the M4 raw frame adapter."""
import argparse
import csv
import math
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from BenchmarkData import ReadJson, WriteJson
from E2eBenchmark import AnalyzeE2e, CompareGolden, LoadRenderCpuFixture, RequireMatchingRenderCpuAssets
from RenderCpuBenchmarkReport import BuildRenderCpuReport
from RunBenchmark import Main as RunBenchmarkMain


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
        self.assertEqual("PASS", validation["status"], validation["failures"])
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

    def test_hidden_background_sample_keeps_raw_foreground_without_gate(self):
        self.run["window_mode"] = "background_hidden_window"
        self.run["collection"] = {"render_cpu_runtime": dict(availability="available", job_system_worker_count=4,
            serialized_render=True, graphics_job=False, background=True, window_mode="hidden_compat", window_hidden=True)}
        for row in self.rows:
            row["foreground"] = 0
        validation, summary = self.Analyze()
        self.assertEqual("PASS", validation["status"], validation["failures"])
        self.assertEqual("background_hidden_window", summary["window_mode"])
        with (self.directory / "frames.csv").open(encoding="utf-8", newline="") as source:
            rows = list(csv.DictReader(source))
        self.assertEqual("0", rows[1]["foreground"])

    def test_background_flag_restricted_to_renderer_cpu_cases(self):
        with self.assertRaisesRegex(ValueError, "only by render.cpu"):
            RunBenchmarkMain(["--case", "editor.idle", "--executable", "unused.exe", "--build-directory", "unused",
                              "--fixture-root", "unused", "--output-root", "F:/AiluEngine/TestArtifacts/unused", "--background"])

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

    def test_render_cpu_pixel_difference_is_diagnostic_only(self):
        comparison = self.ComparePixels(2, dict(mode="render_cpu_workload"))
        self.assertTrue(comparison["passed"])
        self.assertFalse(comparison["exact"])
        self.assertEqual("diagnostic_only", comparison["pixel_acceptance"])
        self.assertEqual(1, comparison["changed_pixels"])

    def test_render_cpu_policy_requires_dimensions_and_format(self):
        image = dict(self.golden, width=705)
        with self.assertRaisesRegex(ValueError, "dimensions/format"):
            CompareGolden(image, self.golden, dict(mode="render_cpu_workload"))

    def test_render_cpu_hash_mismatch_is_diagnostic_but_legacy_exact_stays_enforced(self):
        result = self.ComparePixels(2, dict(mode="render_cpu_workload"))
        self.assertTrue(result["passed"])
        self.assertFalse(result["payload_match"])
        self.assertEqual(1, result["changed_pixels"])
        self.assertEqual("diagnostic_only", result["pixel_acceptance"])
        with self.assertRaisesRegex(ValueError, "golden differs"):
            self.ComparePixels(2, dict(mode="exact"))

    def test_legacy_exact_unchanged(self):
        with self.assertRaisesRegex(ValueError, "golden differs"):
            self.ComparePixels(1, None)

    def test_unknown_golden_policy(self):
        with self.assertRaisesRegex(ValueError, "Unknown"):
            self.ComparePixels(1, dict(mode="anything"))

    def test_reference_workload_counts(self):
        self.run["reference_workload_counts"] = {"scene_draw_count": [10, 10], "pass_count": [16, 16], "dispatch_count": [4, 4]}
        validation, _ = self.Analyze()
        self.assertEqual("PASS", validation["status"], validation["failures"])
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

    def test_render_cpu_fixture_and_per_frame_oracle(self):
        scene = "CpuRender_prepare_1k"
        manifest = dict(case_id="render.cpu.prepare.1k", version=1, seed=17, entity_count=12, primitive_count=100,
                        material_count=1, geometry_class_count=1, visible_percent=60, expected_visible_primitive_count=60,
                        dirty_percent=0, view_count=1, camera_pose=dict(position=[0, 3, -10], forward=[0, 0, 1],
                        fov_y=60, near=.1, far=100), view_camera_poses=[dict(position=[0, 3, -10], forward=[0, 0, 1],
                        fov_y=60, near=.1, far=100)], render_width=704, render_height=384, scene_name=scene)
        scene_dir = self.directory / "Assets/Scenes"
        scene_dir.mkdir(parents=True)
        WriteJson(scene_dir / (scene + ".almap"), {"_entities": [None] * 12})
        WriteJson(scene_dir / (scene + ".scene-fixture.json"), manifest)
        case = dict(scene=scene, fixture_case=manifest["case_id"], render_cpu=dict(manifest))
        loaded = LoadRenderCpuFixture(self.directory, case)
        self.assertEqual(64, len(loaded["manifest_sha256"]))
        self.run.update(case_id=manifest["case_id"], scene=scene,
                        render_cpu=dict(loaded, graph_stats_available=True, visible_queue_count_available=True))
        self.run["golden_comparison_policy"] = {"mode": "render_cpu_workload"}
        self.run["collection"] = {"render_cpu_runtime": dict(availability="available", job_system_worker_count=4,
            serialized_render=True, graphics_job=False, background=False, window_mode="foreground_window", window_hidden=False)}
        self.run["render_cpu"]["camera_pose"].update(x=0, y=3, z=-10)
        count_values = dict(view_count=1, scene_primitive_count=100, scene_prepare_count=1, visible_primitive_count=60,
                            visible_queue_count=1, render_graph_execution_count=1, render_graph_pass_count=16,
                            render_graph_resource_count=12, render_graph_resource_version_count=10,
                            render_graph_dependency_edge_count=20, render_graph_usage_count=30, draw_sort_item_count=60,
                            draw_sort_compare_count=0, draw_batch_compare_count=0, draw_state_bucket_count=4, draw_batch_count=5,
                            draw_instanced_batch_count=1, draw_instanced_primitive_count=2, draw_non_contiguous_batch_count=0,
                            material_submission_cache_hit_count=4, material_submission_cache_miss_count=1, pipeline_intern_count=1,
                            material_intern_count=1, cpu_render_recording_ms=.1, driver_transform_ms=0)
        for row in self.rows:
            row.update(count_values)
        validation, summary = self.Analyze()
        self.assertEqual("PASS", validation["status"], validation["failures"])
        self.assertEqual(100 * 1000 / 3, summary["render_cpu_workload"]["primitive_per_second_p50"])
        self.assertEqual(60, summary["render_cpu_workload"]["expected_visible_primitive_count"])
        self.assertEqual(1, summary["metrics"]["scene_prepare_count"]["p50"])
        self.assertIn("after per-frame driver work", summary["metrics"]["cpu_frame_wall_ms"]["scope"])

    def test_render_cpu_missing_visibility_field_is_invalid(self):
        self.test_render_cpu_fixture_and_per_frame_oracle()
        self.rows[1].pop("visible_primitive_count")
        validation, _ = self.Analyze()
        self.assertEqual("INVALID", validation["status"])
        self.assertIn("visible_primitive_count", str(validation["failures"]))

    def test_render_cpu_requires_draw_and_nonblank_image_when_visible(self):
        self.test_render_cpu_fixture_and_per_frame_oracle()
        self.rows[1]["scene_draw_count"] = 0
        validation, _ = self.Analyze()
        self.assertEqual("INVALID", validation["status"])
        self.assertIn("no SceneDraw", str(validation["failures"]))
        self.rows[1]["scene_draw_count"] = 10
        self.golden["distinct_pixels"] = 1
        validation, _ = self.Analyze()
        self.assertEqual("INVALID", validation["status"])
        self.assertIn("blank scene image", str(validation["failures"]))

    def test_render_cpu_policy_cannot_disable_legacy_golden_gate(self):
        self.run["golden_comparison_policy"] = dict(mode="render_cpu_workload")
        self.Reject("restricted to render.cpu")

    def test_historical_render_cpu_exact_policy_keeps_original_acceptance(self):
        self.test_render_cpu_fixture_and_per_frame_oracle()
        self.run["golden_comparison_policy"] = dict(mode="exact")
        self.rows[1]["scene_draw_count"] = 0
        self.golden["distinct_pixels"] = 1
        validation, _ = self.Analyze()
        self.assertEqual("PASS", validation["status"], validation["failures"])

    def test_render_cpu_debug_workload_bounds_apply_to_release_samples(self):
        self.test_render_cpu_fixture_and_per_frame_oracle()
        self.run["reference_workload_counts"] = {"draw_sort_item_count": [60, 60], "scene_draw_count": [10, 10]}
        self.assertEqual("PASS", self.Analyze()[0]["status"])
        self.rows[2]["draw_sort_item_count"] = 61
        validation, _ = self.Analyze()
        self.assertEqual("INVALID", validation["status"])
        self.assertIn("Debug reference workload count differs: draw_sort_item_count", str(validation["failures"]))

    def test_debug_reference_requires_identical_staged_renderer_assets(self):
        staged = dict(files={"project/Assets/Scenes/Cpu.almap": "a" * 64,
                             "project/Assets/Materials/Shared.alasset": "b" * 64,
                             "project/Engine/Res/Shaders/hlsl/test.hlsl": "c" * 64,
                             "project/Library/AssetDatabase.json": "d" * 64,
                             "project/Library/ShaderCache.bin": "debug-cache-a"})
        reference_files = dict(staged["files"])
        reference_files["project/Library/ShaderCache.bin"] = "release-cache-b"
        reference = dict(files=reference_files)
        match = RequireMatchingRenderCpuAssets(staged, reference)
        self.assertEqual(64, len(match["sha256"]))
        reference["files"]["project/Assets/Materials/Shared.alasset"] = "d" * 64
        with self.assertRaisesRegex(ValueError, "different staged Scene/Material/Mesh/Engine assets"):
            RequireMatchingRenderCpuAssets(staged, reference)
        reference["files"]["project/Assets/Materials/Shared.alasset"] = staged["files"]["project/Assets/Materials/Shared.alasset"]
        reference["files"]["project/Library/AssetDatabase.json"] = "e" * 64
        with self.assertRaisesRegex(ValueError, "different staged Scene/Material/Mesh/Engine assets"):
            RequireMatchingRenderCpuAssets(staged, reference)

    def test_multiview_per_view_visibility_oracle(self):
        self.run["scene"] = "CpuRender_multiview_2"
        self.run["case_id"] = "render.cpu.multiview.2"
        self.run["render_cpu"] = dict(case_id="render.cpu.multiview.2", kind="multiview", view_count=2, primitive_count=100,
            expected_visible_primitive_count=60, expected_visible_primitive_count_total=90,
            expected_visible_primitive_counts=[60, 30], material_count=1, geometry_class_count=1, dirty_percent=0,
            visible_percent=100, camera_pose=dict(x=0, y=3, z=-10), manifest_sha256="a" * 64, scene_sha256="b" * 64,
            graph_stats_available=False, visible_queue_count_available=True)
        self.run["golden_comparison_policy"] = {"mode": "render_cpu_workload"}
        self.run["collection"] = {"render_cpu_runtime": dict(availability="available", job_system_worker_count=4,
            serialized_render=True, graphics_job=False, background=False, window_mode="foreground_window", window_hidden=False)}
        self.run["expected_entities"] = 12
        for row in self.rows:
            row.update(view_count=2, scene_primitive_count=100, scene_prepare_count=1, visible_primitive_count=90,
                       visible_queue_count=1, render_graph_execution_count=2, render_graph_pass_count="",
                       render_graph_resource_count="", render_graph_resource_version_count="", render_graph_dependency_edge_count="",
                       render_graph_usage_count="", pass_count="", view_visible_primitive_counts="[60,30]",
                       draw_sort_item_count=90, draw_sort_compare_count=0, draw_batch_compare_count=0, draw_state_bucket_count=4,
                       draw_batch_count=5, draw_instanced_batch_count=1, draw_instanced_primitive_count=2,
                       draw_non_contiguous_batch_count=0, material_submission_cache_hit_count=4,
                       material_submission_cache_miss_count=1, pipeline_intern_count=1, material_intern_count=1,
                       cpu_render_recording_ms=.1, driver_transform_ms=0)
        validation, summary = self.Analyze()
        self.assertEqual("PASS", validation["status"], validation["failures"])
        self.assertEqual("unavailable", summary["metrics"]["pass_count"]["availability"])
        self.rows[2]["view_visible_primitive_counts"] = "[59,31]"
        validation, _ = self.Analyze()
        self.assertEqual("INVALID", validation["status"])
        self.assertIn("Per-view CullResult", str(validation["failures"]))

    def test_submission_counts_gbuffer_items_and_state_buckets(self):
        self.run["scene"] = "CpuRender_submission_1k_same"
        self.run["case_id"] = "render.cpu.submission.1k.same"
        self.run["render_cpu"] = dict(case_id="render.cpu.submission.1k.same", kind="submission", submission_mode="same",
            view_count=1, primitive_count=100, expected_visible_primitive_count=100, expected_visible_primitive_count_total=100,
            expected_visible_primitive_counts=[100], expected_draw_sort_item_count=100,
            minimum_draw_state_bucket_count=1, minimum_draw_batch_count=1, material_count=1, geometry_class_count=1,
            dirty_percent=0, visible_percent=100, camera_pose=dict(x=0, y=3, z=-10), manifest_sha256="a" * 64,
            scene_sha256="b" * 64, graph_stats_available=True, visible_queue_count_available=True)
        self.run["golden_comparison_policy"] = {"mode": "render_cpu_workload"}
        self.run["collection"] = {"render_cpu_runtime": dict(availability="available", job_system_worker_count=4,
            serialized_render=True, graphics_job=False, background=False, window_mode="foreground_window", window_hidden=False)}
        fields = dict(view_count=1, scene_primitive_count=100, scene_prepare_count=1, visible_primitive_count=100,
                      visible_queue_count=1, render_graph_execution_count=1, render_graph_pass_count=16,
                      render_graph_resource_count=12, render_graph_resource_version_count=10,
                      render_graph_dependency_edge_count=20, render_graph_usage_count=30, draw_sort_item_count=100,
                      draw_sort_compare_count=0, draw_batch_compare_count=0, draw_state_bucket_count=1, draw_batch_count=1,
                      draw_instanced_batch_count=1, draw_instanced_primitive_count=100, draw_non_contiguous_batch_count=0,
                      material_submission_cache_hit_count=4, material_submission_cache_miss_count=1, pipeline_intern_count=1,
                      material_intern_count=1, cpu_render_recording_ms=.1, driver_transform_ms=0)
        for row in self.rows: row.update(fields)
        validation, _ = self.Analyze()
        self.assertEqual("PASS", validation["status"], validation["failures"])
        self.rows[1]["draw_sort_item_count"] = 200
        validation, _ = self.Analyze()
        self.assertEqual("INVALID", validation["status"])
        self.assertIn("visible Primitive oracle", str(validation["failures"]))

    def test_render_cpu_report_marks_unmeasured_formal_cases(self):
        report = BuildRenderCpuReport([], cases_path=Path(__file__).with_name("BenchmarkCases.json"))
        self.assertGreater(report["formal_case_count"], 0)
        self.assertTrue(all(item["status"] == "NOT_RUN" for item in report["cases"]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--artifact-root", required=True)
    options, remaining = parser.parse_known_args()
    kArtifactRoot = Path(options.artifact_root).resolve()
    root = Path("F:/AiluEngine/TestArtifacts").resolve()
    if not kArtifactRoot.is_relative_to(root) or kArtifactRoot == root: raise ValueError("Use a fresh F-drive task artifact directory")
    kArtifactRoot.mkdir(parents=True, exist_ok=False)
    unittest.main(argv=[__file__] + remaining)
