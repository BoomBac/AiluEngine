"""Small correctness oracles for CPU Renderer report grouping and provenance."""
import argparse
import json
import statistics
import tempfile
import unittest
from pathlib import Path

from RenderCpuBenchmarkReport import BuildRenderCpuReport, ResolveHardware, WriteMarkdown


kArtifactRoot = None


class RenderCpuBenchmarkReportTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="render-cpu-report-", dir=kArtifactRoot)
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.report_path = self.root / "suite" / "report.json"
        self.report_path.parent.mkdir(parents=True)
        self.cases_path = self.root / "BenchmarkCases.json"
        self.e2e_cases_path = self.root / "E2eBenchmarkCases.json"
        self.report = None

    @staticmethod
    def WriteJson(path, value):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(json.dumps(value, indent=2), encoding="utf-8")

    def AddCase(self, case_id, *, configuration="Release", primitive_count=1000, material_count=1,
                geometry_class_count=1, visible_percent=0, dirty_percent=0, view_count=1,
                kind="prepare", submission_mode=None, run_count=3, status="PASS", visible_count=None,
                window_mode="foreground_window"):
        visible_count = primitive_count * visible_percent // 100 if visible_count is None else visible_count
        fixture_hash = (case_id.encode().hex() + "0" * 64)[:64].upper()
        scene_hash = (case_id[::-1].encode().hex() + "0" * 64)[:64].upper()
        debug_case = case_id.replace("render.cpu.", "render.cpu.debug.", 1) if configuration == "Release" else None
        fixture_case = case_id.removeprefix("render.cpu.debug.") if case_id.startswith("render.cpu.debug.") else case_id
        case_entry = dict(version=1, adapter="e2e", configuration=configuration, fixture_case=fixture_case)
        if debug_case:
            case_entry["debug_reference_case"] = debug_case
        cases = json.loads(self.cases_path.read_text(encoding="utf-8")) if self.cases_path.exists() else {"schema_version": 1, "cases": {}}
        cases["cases"][case_id] = case_entry
        if debug_case:
            cases["cases"][debug_case] = dict(version=1, adapter="e2e", configuration="Debug", fixture_case=case_id)
        self.WriteJson(self.cases_path, cases)

        render_cpu = dict(case_id=fixture_case, kind=kind, primitive_count=primitive_count, material_count=material_count,
                          geometry_class_count=geometry_class_count, visible_percent=visible_percent,
                          expected_visible_primitive_count=visible_count, dirty_percent=dirty_percent, view_count=view_count,
                          expected_visible_primitive_count_total=visible_count * view_count,
                          expected_visible_primitive_counts=[visible_count] * view_count,
                          camera_pose=dict(x=0, y=3, z=-10), render_width=704, render_height=384, scene_name=case_id)
        if submission_mode:
            render_cpu["submission_mode"] = submission_mode
        e2e_cases = json.loads(self.e2e_cases_path.read_text(encoding="utf-8")) if self.e2e_cases_path.exists() else {"schema_version": 1, "cases": {}}
        e2e_cases["cases"][fixture_case] = dict(scene=fixture_case, render_cpu=render_cpu)
        self.WriteJson(self.e2e_cases_path, e2e_cases)

        if configuration != "Release":
            return
        for repeat in range(run_count):
            repeat_dir = self.root / "runs" / case_id / window_mode / ("%02d" % (repeat + 1))
            cpu_wall_p50 = 2.0 + primitive_count / 1000.0 + repeat * 0.1
            metric_values = {
                "cpu_frame_wall_ms": ("ms", cpu_wall_p50, "main frame interval", "native.csv/cpu_frame_wall_ms"),
                "cpu_main_work_ms": ("ms", cpu_wall_p50 * .4, "main work", "native.csv/cpu_main_work_ms"),
                "cpu_render_work_ms": ("ms", cpu_wall_p50 * .2, "recorder sum", "native.csv/cpu_render_work_ms"),
                "cpu_render_frontend_ms": ("ms", cpu_wall_p50 * .5, "frontend wall", "native.csv/cpu_render_frontend_ms"),
                "cpu_wait_ms": ("ms", .1, "single-window wait", "native.csv/cpu_wait_ms"),
                "cpu_render_recording_ms": ("ms", cpu_wall_p50 * .1, "RenderGraph recording", "native.csv/cpu_render_recording_ms"),
                "ui_prepare_record_ms": ("ms", .02, "UI CPU work", "native.csv/ui_prepare_record_ms"),
                "driver_transform_ms": ("ms", .001, "driver only", "native.csv/driver_transform_ms"),
                "visible_primitive_count": ("count", visible_count, "CullResult sum across views", "native.csv/visible_primitive_count"),
                "draw_sort_item_count": ("count", visible_count, "DrawSubmission items", "native.csv/draw_sort_item_count"),
                "draw_state_bucket_count": ("count", 1 if visible_count else 0, "GBuffer state buckets", "native.csv/draw_state_bucket_count"),
                "draw_batch_count": ("count", 1 if visible_count else 0, "GBuffer batches", "native.csv/draw_batch_count"),
                "draw_instanced_batch_count": ("count", 1 if visible_count > 1 else 0, "GBuffer instanced batches",
                    "native.csv/draw_instanced_batch_count"),
                "draw_instanced_primitive_count": ("count", visible_count if visible_count > 1 else 0,
                    "GBuffer instanced primitives", "native.csv/draw_instanced_primitive_count"),
                "scene_primitive_count": ("count", primitive_count, "prepared primitives", "native.csv/scene_primitive_count"),
                "scene_prepare_count": ("count", 1, "preparation executions", "native.csv/scene_prepare_count"),
                "view_count": ("count", view_count, "executed views", "native.csv/view_count"),
                "render_graph_execution_count": ("count", view_count, "successful graph executions", "native.csv/render_graph_execution_count"),
                "render_graph_pass_count": ("count", 19, "compiled graph passes", "native.csv/render_graph_pass_count"),
                "render_graph_resource_count": ("count", 34, "compiled graph resources", "native.csv/render_graph_resource_count"),
                "render_graph_resource_version_count": ("count", 62, "compiled graph resource versions",
                    "native.csv/render_graph_resource_version_count"),
                "render_graph_dependency_edge_count": ("count", 25, "compiled graph dependency edges",
                    "native.csv/render_graph_dependency_edge_count"),
                "render_graph_usage_count": ("count", 83, "compiled graph usages", "native.csv/render_graph_usage_count"),
                "material_submission_cache_hit_count": ("count", visible_count, "material cache hits",
                    "native.csv/material_submission_cache_hit_count"),
                "material_submission_cache_miss_count": ("count", 0, "material cache misses",
                    "native.csv/material_submission_cache_miss_count"),
                "pipeline_intern_count": ("count", 0, "pipeline interns", "native.csv/pipeline_intern_count"),
                "material_intern_count": ("count", 0, "material interns", "native.csv/material_intern_count"),
                "working_set_bytes": ("bytes", 1024 * 1024, "process working set", "native.csv/working_set_bytes"),
                "private_commit_bytes": ("bytes", 2 * 1024 * 1024, "private commit", "native.csv/private_commit_bytes"),
                "render_texture_bytes": ("bytes", 3 * 1024 * 1024, "render texture allocation",
                    "native.csv/render_texture_bytes"),
            }
            metrics = {name: dict(unit=unit, scope=scope, source=source, availability="available", count=300,
                                  p50=value, p95=value * 1.2, p99=value * 1.4, unavailable_reason=None)
                       for name, (unit, value, scope, source) in metric_values.items()}
            metrics["draw_sort_compare_count"] = dict(unit="count", scope="Draw Submission sort comparisons",
                source="unavailable_in_e2e", availability="unavailable", unavailable_reason=
                "Comparison counters are compiled out when Engine profiler and Tracy are disabled", count=0,
                p50=None, p95=None, p99=None)
            derived = {
                "primitive_per_second_p50": dict(value=primitive_count * 1000 / cpu_wall_p50, unit="primitive/s",
                    scope="Fixture primitives / P50 cpu_frame_wall_ms", source="run.json primitive_count; native.csv cpu_frame_wall_ms",
                    availability="available", reason=None),
                "cpu_frame_wall_ms_per_primitive_p50": dict(value=cpu_wall_p50 / primitive_count, unit="ms/primitive",
                    scope="P50 cpu_frame_wall_ms / primitive_count", source="native.csv cpu_frame_wall_ms; run.json primitive_count",
                    availability="available", reason=None),
                "cpu_frame_wall_ms_per_visible_primitive_p50": dict(
                    value=cpu_wall_p50 / visible_count if visible_count else None, unit="ms/visible_primitive",
                    scope="P50 cpu_frame_wall_ms / visible primitive count", source="native.csv cpu_frame_wall_ms; run.json visibility",
                    availability="available" if visible_count else "unavailable", reason=None if visible_count else "Visible count is zero"),
            }
            summary = dict(case_id=case_id, status=status, measurement_tier="optimized_end_to_end", sample_count=300,
                           metrics=metrics, golden=dict(width=704, height=384, format=26, payload_sha256="a" * 64,
                               distinct_pixels=3904),
                           golden_comparison=dict(mode="render_cpu_workload", exact=False, payload_match=False,
                               changed_pixels=14572, max_channel_ulp=[1, 2, 2], passed=True,
                               pixel_acceptance="diagnostic_only",
                               diagnostic_reason="Payload mismatch is diagnostic; workload oracles are enforced"),
                           render_cpu_workload=dict(fixture_sha256=fixture_hash, scene_sha256=scene_hash,
                               primitive_count=primitive_count, expected_visible_primitive_count=visible_count * view_count,
                               view_count=view_count, material_count=material_count, geometry_class_count=geometry_class_count,
                               dirty_percent=dirty_percent, visible_percent=visible_percent, derived_metrics=derived))
            run = dict(case_id=case_id, configuration="Release", case=case_entry, window_mode=window_mode,
                       measurement_tier="optimized_end_to_end_background" if window_mode == "background_hidden_window"
                           else "optimized_end_to_end", git_sha="sha-test", dirty=False,
                       hardware=dict(gpu_luid="0x0011223344556677", gpu_name="Test GPU", driver_version="1.2.3"),
                       build=dict(executable_sha256="e" * 64, engine_sha256="d" * 64),
                       source_sha256={"Test/E2eFrameCapture.h": "c" * 64}, warnings=["Synthetic report input"],
                       workload=dict(seed=17, fingerprint="f" * 64),
                       collection=dict(worker_mode="serialized_main", render_cpu_runtime={"job_system_worker_count": 4}))
            validation = dict(status=status, failures=[] if status == "PASS" else ["synthetic failure"], samples=300, invalid_count=0)
            self.WriteJson(repeat_dir / "run.json", run)
            self.WriteJson(repeat_dir / "summary.json", summary)
            self.WriteJson(repeat_dir / "validation.json", validation)
            repeat_entry = dict(directory=str(repeat_dir), summary=summary, validation=validation,
                                workload_fingerprint="f" * 64, git_sha="sha-test")
            outer = json.loads(self.report_path.read_text(encoding="utf-8")) if self.report_path.exists() else {"schema_version": 1, "runs": []}
            outer["runs"].append(repeat_entry)
            self.WriteJson(self.report_path, outer)

    def Build(self):
        return BuildRenderCpuReport([self.report_path], self.cases_path, self.e2e_cases_path)

    def test_scale_curves_group_only_matching_controls(self):
        self.AddCase("render.cpu.prepare.1k", primitive_count=1000)
        self.AddCase("render.cpu.prepare.4k", primitive_count=4000)
        self.AddCase("render.cpu.prepare.4k.material16", configuration="Debug", primitive_count=4000, material_count=16)
        self.AddCase("render.cpu.culling.4k.50", primitive_count=4000, visible_percent=50, kind="culling")
        self.AddCase("render.cpu.culling.16k.50", primitive_count=16000, visible_percent=50, kind="culling")
        for mode in ("same", "material16", "geometry4", "mixed"):
            material_count = 16 if mode in ("material16", "mixed") else 1
            geometry_class_count = 4 if mode in ("geometry4", "mixed") else 1
            self.AddCase("render.cpu.submission.4k." + mode, primitive_count=4000, material_count=material_count,
                         geometry_class_count=geometry_class_count, visible_percent=100, kind="submission", submission_mode=mode)
        report = self.Build()
        self.assertTrue(report["curves"])
        prepare = next(curve for curve in report["curves"] if curve["family"] == "prepare" and curve["x_axis"] == "primitive_count"
                       and all(point["workload"]["material_count"] == 1 for point in curve["points"]))
        self.assertEqual([1000, 4000], [point["x_value"] for point in prepare["points"]])
        self.assertEqual(1, len(prepare["adjacent_costs"]))
        self.assertEqual(3000, prepare["adjacent_costs"][0]["delta_x"])
        self.assertTrue(all(point["case_id"] != "render.cpu.prepare.4k.material16"
                            for curve in report["curves"] for point in curve["points"]))
        self.assertIn("render.cpu.debug.prepare.4k.material16",
                      {item["case_id"] for item in report["debug_smoke_cases"]})
        culling = next(curve for curve in report["curves"] if curve["family"] == "culling" and curve["x_axis"] == "primitive_count")
        self.assertTrue(all(point["workload"]["visible_percent"] == 50 for point in culling["points"]))
        self.assertTrue(all("visible_percent" in point["workload"] for curve in report["curves"] if curve["family"] == "culling"
                            for point in curve["points"]))
        state_curve = next(curve for curve in report["curves"] if curve["curve_id"] == "submission.state_distribution.4000")
        self.assertEqual({"same", "material16", "geometry4", "mixed"},
                         {point["workload"]["submission_mode"] for point in state_curve["points"]})
        self.assertTrue(all(point["workload"]["primitive_count"] == 4000 and point["workload"]["visible_percent"] == 100
                            for point in state_curve["points"]))

    def test_metric_provenance_repeat_percentiles_zero_denominator_and_markdown(self):
        self.AddCase("render.cpu.culling.4k.0", primitive_count=4000, visible_percent=0, kind="culling", visible_count=0)
        report = self.Build()
        point = next(case for case in report["cases"] if case["case_id"] == "render.cpu.culling.4k.0")
        metric = point["metrics"]["cpu_frame_wall_ms"]
        self.assertEqual("ms", metric["unit"])
        self.assertTrue(metric["scope"] and metric["source"] and metric["availability"] == "available")
        self.assertEqual(3, len(metric["repeat_values"]))
        self.assertEqual(metric["repeat_values"][0]["p50"] * 1.2, metric["repeat_values"][0]["p95"])
        self.assertEqual("Test GPU", point["repeats"][0]["hardware"]["gpu_name"])
        self.assertEqual("e" * 64, point["repeats"][0]["build"]["executable_sha256"])
        golden_comparison = point["repeats"][0]["golden_comparison"]
        self.assertEqual("diagnostic_only", golden_comparison["pixel_acceptance"])
        self.assertEqual(14572, golden_comparison["changed_pixels"])
        self.assertEqual([1, 2, 2], golden_comparison["max_channel_ulp"])
        self.assertEqual("a" * 64, point["repeats"][0]["golden"]["payload_sha256"])
        self.assertIsNone(point["derived_metrics"]["cpu_frame_wall_ms_per_visible_primitive_p50"]["value"])
        expected_unit_cost = statistics.median(value["p50"] / 4000 for value in metric["repeat_values"])
        self.assertAlmostEqual(expected_unit_cost, point["derived_metrics"]["cpu_frame_wall_ms_per_primitive_p50"]["value"])
        markdown = self.root / "report.md"
        WriteMarkdown(markdown, report)
        content = markdown.read_text(encoding="utf-8")
        self.assertIn("render.cpu.culling.4k.0", content)
        self.assertIn("P95", content)
        self.assertIn("ms/primitive", content)
        self.assertIn("diagnostic_only", content)
        self.assertIn("changed pixels=14572", content)
        self.assertIn("max channel ULP=[1, 2, 2]", content)
        self.assertIn("Benchmark — foreground_window", content)
        self.assertIn("CPU timing detail", content)
        self.assertIn("Renderer workload and memory", content)

    def test_submission_average_batch_size_and_full_metric_availability(self):
        case_id = "render.cpu.submission.4k.same"
        self.AddCase(case_id, primitive_count=4000, visible_percent=100, visible_count=4000, kind="submission",
                     submission_mode="same")
        report = self.Build()
        item = next(case for case in report["cases"] if case["case_id"] == case_id)
        average = item["derived_metrics"]["average_batch_size"]
        self.assertEqual(4000, average["value"])
        self.assertEqual("items/batch", average["unit"])
        self.assertIn("GBuffer queued", average["scope"])
        self.assertTrue(average["source"])
        self.assertEqual(3, len(average["repeat_values"]))
        for metric_name in ("draw_state_bucket_count", "draw_batch_count", "draw_instanced_batch_count",
                            "draw_instanced_primitive_count", "render_graph_resource_count", "material_submission_cache_hit_count",
                            "pipeline_intern_count", "working_set_bytes", "private_commit_bytes", "cpu_render_recording_ms"):
            metric = item["metrics"][metric_name]
            self.assertEqual("available", metric["availability"], metric_name)
            self.assertTrue(metric["unit"] and metric["scope"] and metric["source"], metric_name)
            self.assertEqual(3, metric["valid_repeat_count"], metric_name)
        compare_metric = item["metrics"]["draw_sort_compare_count"]
        self.assertEqual("unavailable", compare_metric["availability"])
        self.assertIn("compiled out", compare_metric["reason"])
        self.assertIn("compiled out", compare_metric["repeat_values"][0]["reason"])
        markdown = self.root / "report.md"
        WriteMarkdown(markdown, report)
        content = markdown.read_text(encoding="utf-8")
        self.assertIn("## Draw Submission", content)
        self.assertIn("Average batch size (items/batch)", content)
        self.assertIn("4000", content)

    def test_release_markdown_rows_are_contiguous_and_numbers_are_compact(self):
        self.AddCase("render.cpu.prepare.1k", primitive_count=1000)
        self.AddCase("render.cpu.prepare.4k", primitive_count=4000)
        report = self.Build()
        markdown = self.root / "report.md"
        WriteMarkdown(markdown, report)
        lines = markdown.read_text(encoding="utf-8").splitlines()
        table_index = lines.index("## Release cases")
        first_row = table_index + 4
        self.assertTrue(lines[first_row].startswith("| render.cpu.prepare.1k |"))
        self.assertTrue(lines[first_row + 1].startswith("| render.cpu.prepare.4k |"))
        self.assertEqual("", lines[first_row + 2])
        self.assertEqual("## Case and repeat provenance", lines[first_row + 3])
        self.assertIn("| 3.1 | 3.72 | 4.34 | 0.0031 |", lines[first_row])

    def test_active_adapter_luid_resolves_gpu_driver_and_unknown_is_explicit(self):
        run = dict(hardware=dict(gpu_luid="0x000000000000D487", environment=dict(
            Adapters=[dict(AdapterLuid=90878, Description="Other adapter"),
                      dict(AdapterLuid=54407, Description="NVIDIA GeForce GTX 1050")],
            GPU=[dict(Name="Other adapter", DriverVersion="0.0"),
                 dict(Name="NVIDIA GeForce GTX 1050", DriverVersion="31.0.15.5161")],
            CPU=dict(Name="Intel(R) Core(TM) i7-8700 CPU @ 3.20GHz"))))
        hardware = ResolveHardware(run)
        self.assertEqual("NVIDIA GeForce GTX 1050", hardware["gpu_name"])
        self.assertEqual("31.0.15.5161", hardware["driver_version"])
        self.assertEqual("Intel(R) Core(TM) i7-8700 CPU @ 3.20GHz", hardware["cpu_name"])
        self.assertEqual("available", hardware["adapter_match"])
        unknown = ResolveHardware(dict(hardware=dict(environment=dict(Adapters=[], GPU=[], CPU={}))))
        self.assertEqual("Unknown GPU", unknown["gpu_name"])
        self.assertEqual("Unknown driver", unknown["driver_version"])
        self.assertEqual("Unknown CPU", unknown["cpu_name"])
        self.assertEqual("unavailable", unknown["adapter_match"])

    def test_zero_batch_denominator_and_failed_repeat_reasons_are_preserved(self):
        case_id = "render.cpu.culling.4k.0"
        self.AddCase(case_id, primitive_count=4000, visible_percent=0, visible_count=0, kind="culling",
                     run_count=1, status="INVALID")
        report = self.Build()
        item = next(case for case in report["cases"] if case["case_id"] == case_id)
        average = item["derived_metrics"]["average_batch_size"]
        self.assertIsNone(average["value"])
        self.assertEqual("unavailable", average["availability"])
        self.assertIn("zero", average["reason"])
        metric = item["metrics"]["cpu_frame_wall_ms"]
        self.assertEqual("unavailable", metric["availability"])
        self.assertEqual(1, len(metric["repeat_values"]))
        self.assertEqual("INVALID", metric["repeat_values"][0]["run_status"])
        self.assertFalse(metric["repeat_values"][0]["included_in_aggregate"])
        self.assertIn("did not PASS", metric["repeat_values"][0]["exclusion_reason"])

    def test_legacy_summary_without_golden_comparison_keeps_status(self):
        case_id = "render.cpu.prepare.1k"
        self.AddCase(case_id)
        for repeat in range(3):
            path = self.root / "runs" / case_id / "foreground_window" / ("%02d" % (repeat + 1)) / "summary.json"
            summary = json.loads(path.read_text(encoding="utf-8"))
            summary.pop("golden", None)
            summary.pop("golden_comparison", None)
            self.WriteJson(path, summary)
        report = self.Build()
        item = next(case for case in report["cases"] if case["case_id"] == case_id)
        self.assertEqual("PASS", item["status"])
        self.assertEqual("unavailable", item["repeats"][0]["golden_comparison"]["availability"])
        self.assertTrue(item["repeats"][0]["golden_comparison"]["reason"])

    def test_unrun_formal_and_debug_smoke_remain_separate(self):
        self.AddCase("render.cpu.prepare.1k", primitive_count=1000)
        self.AddCase("render.cpu.debug.culling.4k.10", configuration="Debug", primitive_count=4000,
                     visible_percent=10, kind="culling", run_count=0)
        self.AddCase("render.cpu.culling.16k.10", primitive_count=16000, visible_percent=10,
                     kind="culling", run_count=1, status="INVALID")
        cases = json.loads(self.cases_path.read_text(encoding="utf-8"))
        cases["cases"]["render.cpu.submission.8k.same"] = dict(
            version=1, adapter="e2e", configuration="Release", fixture_case="render.cpu.submission.8k.same")
        self.WriteJson(self.cases_path, cases)
        report = self.Build()
        formal = {case["case_id"]: case for case in report["cases"]}
        self.assertEqual("NOT_RUN", formal["render.cpu.submission.8k.same"]["status"])
        self.assertTrue(all(metric["availability"] == "unavailable" and metric["reason"]
                            for metric in formal["render.cpu.submission.8k.same"]["metrics"].values()))
        self.assertEqual("INCOMPLETE", formal["render.cpu.culling.16k.10"]["status"])
        self.assertEqual(["synthetic failure"], formal["render.cpu.culling.16k.10"]["repeats"][0]["validation"]["failures"])
        self.assertEqual("unavailable", formal["render.cpu.culling.16k.10"]["metrics"]["cpu_frame_wall_ms"]["availability"])
        invalid_metric = formal["render.cpu.culling.16k.10"]["metrics"]["cpu_frame_wall_ms"]
        self.assertEqual(1, len(invalid_metric["repeat_values"]))
        self.assertFalse(invalid_metric["repeat_values"][0]["included_in_aggregate"])
        self.assertEqual(18, invalid_metric["repeat_values"][0]["p50"])
        self.assertIn("render.cpu.debug.culling.4k.10", {case["case_id"] for case in report["debug_smoke_cases"]})
        self.assertNotIn("render.cpu.debug.culling.4k.10", {point["case_id"] for curve in report["curves"] for point in curve["points"]})

    def test_16k_culling_visibility_release_curve(self):
        for percentage in (10, 50, 100):
            self.AddCase(f"render.cpu.culling.16k.{percentage}", primitive_count=16000,
                         visible_percent=percentage, kind="culling")
        report = self.Build()
        curve = next(curve for curve in report["curves"] if curve["family"] == "culling" and
                     curve["curve_id"].endswith("culling.visibility.16000"))
        self.assertEqual([10, 50, 100], [point["x_value"] for point in curve["points"]])
        self.assertTrue(all(point["status"] == "PASS" for point in curve["points"]))
        self.assertEqual([40, 50], [cost["delta_x"] for cost in curve["adjacent_costs"]])

    def test_foreground_and_background_repeats_never_share_a_curve(self):
        case_id = "render.cpu.prepare.1k"
        self.AddCase(case_id, primitive_count=1000, window_mode="foreground_window")
        self.AddCase(case_id, primitive_count=1000, window_mode="background_hidden_window")
        report = self.Build()
        cases = [case for case in report["cases"] if case["case_id"] == case_id]
        self.assertEqual({"foreground_window", "background_hidden_window"}, {case["window_mode"] for case in cases})
        curves = [curve for curve in report["curves"] if any(point["case_id"] == case_id for point in curve["points"])]
        self.assertEqual({"foreground_window", "background_hidden_window"}, {curve["window_mode"] for curve in curves})
        for curve in curves:
            point = next(point for point in curve["points"] if point["case_id"] == case_id)
            self.assertEqual(curve["window_mode"], point["window_mode"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--artifact-root", required=True)
    options, remaining = parser.parse_known_args()
    kArtifactRoot = Path(options.artifact_root).resolve()
    artifact_base = Path("F:/AiluEngine/TestArtifacts").resolve()
    if not kArtifactRoot.is_relative_to(artifact_base) or kArtifactRoot == artifact_base:
        raise ValueError("Use a fresh F-drive task artifact directory")
    kArtifactRoot.mkdir(parents=True, exist_ok=False)
    unittest.main(argv=[__file__] + remaining)
