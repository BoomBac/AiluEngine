"""M3 synthetic malformed-data/oracle tests. These fixtures are never reported as GPU observations."""
import csv
import tempfile
import unittest
import sys
import struct
from pathlib import Path
from BenchmarkData import ReadJson, WriteJson
from GpuBenchmark import AnalyzeGpu, Token
from CpuBenchmark import CheckCpuIdle


class GpuTests(unittest.TestCase):
    def Fixture(self, case="draw.same", enabled=True):
        root = Path(tempfile.mkdtemp(prefix="gpu-fixture-", dir=s_artifact_root))
        (root / "native").mkdir()
        graph_case = case.startswith("graph.")
        size = 10 if graph_case or case.startswith("draw.") else 64
        width, height = (16, 16) if case.startswith("draw.") else (64, 64) if graph_case else (size, size * 9 // 16)
        times = iter(((0, 0, 0), (95, 100, 0), (190, 200, 0), (285, 300, 0)))
        idle = CheckCpuIdle(read_times=lambda: next(times), sleep=lambda _: None)
        run = dict(case=dict(adapter="gpu", native_case=case, configuration="Release"), workload=dict(size=size, seed=17),
                   launch=dict(status="PASS"), warmup_frames=1, sample_frames=2, statistics_enabled=enabled,
                   hardware=dict(gpu_luid="synthetic"), cpu_idle_preflight=idle, warnings=[])
        native = dict(status="PASS", case=case, size=size, seed=17, warmup=1, samples=2, statistics=enabled, gbv=False,
                      present=False, vsync=False, queue="direct", format=2, sample_count=1, adapter_luid="synthetic", width=width, height=height,
                      parallel_recording=case == "graph.parallel.chain", sample_loop_wall_ms=3)
        rows = []
        for index in range(3):
            pixel = Token(case, size, 17, index)
            row = dict(frame_id=index, gpu_frame_id=index + 100, engine_frame_id=index + 100, stage="warmup" if index == 0 else "sample",
                       submit_id=2**63 + index + 1, fence_value=2**63 + index + 1, completed_value=2**63 + index + 1, readback_ready=1,
                       queue_type="direct", pass_id="raster", slot=index % 3, query_pair=index % 3 * 4, frequency=1000000,
                       start_tick=1000 + index * 1000, pass_start_tick=1001 + index * 1000,
                       pass_end_tick=1101 + index * 1000, end_tick=1102 + index * 1000,
                       draws=10, dispatches=0, pso_skipped=0, build_ms=1, compile_ms=0, recompile_ms=0, execute_cpu_ms=1,
                       native_record_ms=1, submit_cpu_ms=.1, pso_binds=1, pso_lookups=10, pso_hits=10, pso_misses=0,
                       descriptor_copies=0, descriptor_binds=10, token=pixel[0], material_id=pixel[1],
                       base_vertices=30, legacy_triangles=0,
                       pixel_x=pixel[0], pixel_y=pixel[1], pixel_z=pixel[2], pixel_w=pixel[3])
            if graph_case or case.startswith("compute."):
                row.update(draws=0, dispatches=size if graph_case else 1, base_vertices=0, material_id=0,
                           pass_id="graph_queue_interval" if graph_case else "compute_scale")
            if graph_case:
                edges = sum(min(i, 4 if case.endswith("fanin4") else 1) for i in range(size))
                row.update(passes=size, resources=size + 1, versions=2 * size + 1, edges=edges, usages=size + edges,
                           construct_ms=.01, worker_record_sum_ms=1, worker_record_span_ms=1.2, join_submit_wall_ms=1.5)
                if case == "graph.reuse2": row.update(resources=3, versions=size + 3, edges=2 * size - 3)
                if case == "graph.parallel.chain": row.update(record_join_count=1, record_wait_ms=.25, record_wait_help_ms=.1)
            if case in ("draw.instanced", "pixel"): row.update(draws=1, base_vertices=3, pso_lookups=1, pso_hits=1)
            if not enabled:
                for name in ("query_pair", "frequency", "start_tick", "pass_start_tick", "pass_end_tick", "end_tick", "build_ms",
                             "compile_ms", "recompile_ms", "execute_cpu_ms", "native_record_ms", "submit_cpu_ms",
                             "construct_ms", "worker_record_sum_ms", "worker_record_span_ms", "join_submit_wall_ms",
                             "record_wait_ms", "record_wait_help_ms"): row[name] = ""
            rows.append(row)
        WriteJson(root / "run.json", run)
        WriteJson(root / "native/result.json", native)
        geometry = None
        if case.startswith("draw.") or case == "pixel":
            count = size if case.startswith("draw.") else 1
            geometry = dict(scope="after_sampling_same_draw_packet_generator", ia_vertices=count * 3, ia_primitives=count,
                            submitted=2**63 + 4, completed=2**63 + 4)
        WriteJson(root / "native/geometry-oracle.json", geometry)
        (root / "native/output.rgba32f").write_bytes(b"".join(struct.pack("<4f", *Token(case, size, 17, 2, x, y))
                                                              for y in range(height) for x in range(width)))
        self.WriteRows(root, rows)
        return root, rows

    def WriteRows(self, root, rows):
        with (root / "native/gpu-raw.csv").open("w", newline="") as output:
            writer = csv.DictWriter(output, list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)

    def test_valid_exact_uint64_and_recompute(self):
        root, _ = self.Fixture()
        self.assertEqual(AnalyzeGpu(root)["status"], "PASS")
        before = [(root / name).read_bytes() for name in ("frames.csv", "summary.json", "validation.json")]
        AnalyzeGpu(root)
        self.assertEqual(before, [(root / name).read_bytes() for name in ("frames.csv", "summary.json", "validation.json")])
        self.assertEqual(ReadJson(root / "summary.json")["metrics"]["gpu_pass_elapsed_ms"]["p50"], .1)

    def test_off_no_query_no_work_statistics(self):
        root, _ = self.Fixture(enabled=False)
        self.assertEqual(AnalyzeGpu(root)["status"], "PASS")
        self.assertIsNone(ReadJson(root / "summary.json")["metrics"]["gpu_pass_elapsed_ms"]["p50"])

    def test_corruptions(self):
        for field, value in (("gpu_frame_id", 999), ("end_tick", 1), ("frequency", ""), ("completed_value", 1),
                             ("completed_value", 2**64 - 1), ("fence_value", "9.22e18"), ("query_pair", 11), ("submit_id", 1),
                             ("draws", 0), ("pso_skipped", 1), ("pso_misses", 1), ("pixel_x", -1), ("native_record_ms", "nan")):
            with self.subTest(field=field, value=value):
                root, rows = self.Fixture()
                rows[1][field] = value
                self.WriteRows(root, rows)
                self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")

    def test_missing_frame(self):
        root, rows = self.Fixture()
        self.WriteRows(root, rows[:2])
        self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")

    def test_missing_full_readback(self):
        root, _ = self.Fixture()
        (root / "native/output.rgba32f").unlink()
        self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")

    def test_full_output_corruption_away_from_first_pixel(self):
        root, _ = self.Fixture()
        path = root / "native/output.rgba32f"
        path.write_bytes(path.read_bytes()[:-16] + struct.pack("<4f", 0, 0, 0, 0))
        self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")

    def test_native_nonzero_stays_failure(self):
        root, _ = self.Fixture()
        run = ReadJson(root / "run.json")
        run["launch"]["status"] = "FAIL"
        WriteJson(root / "run.json", run)
        self.assertEqual(AnalyzeGpu(root)["status"], "FAIL")

    def test_graph_and_compute_independent_oracles(self):
        self.assertEqual(Token("compute.low", 64, 17, 0), (61, 0, 0, 1))
        self.assertEqual(Token("graph.chain", 10, 17, 0), (170, 0, 0, 1))
        self.assertEqual(Token("draw.material", 1000, 17, 0), (17, 39, .625, 1))
        self.assertEqual(Token("draw.same", 10, 0xFFFFFFFF, 1), (0, 0, .625, 1))

    def test_graph_variants_and_parallel_wait(self):
        for case in ("graph.chain", "graph.fanin4", "graph.reuse2", "graph.imported", "graph.parallel.chain",
                     "compute.low", "compute.high", "draw.instanced", "pixel"):
            with self.subTest(case=case):
                root, _ = self.Fixture(case)
                self.assertEqual(AnalyzeGpu(root)["status"], "PASS")
                summary = ReadJson(root / "summary.json")
                if case.startswith("graph."): self.assertIsNone(summary["metrics"]["gpu_pass_elapsed_ms"]["p50"])
                if case == "graph.parallel.chain": self.assertEqual(summary["metrics"]["cpu_wait_ms"]["p50"], .25)

    def test_wrong_dimensions_or_dag(self):
        root, rows = self.Fixture("graph.reuse2")
        rows[1]["edges"] = 0
        self.WriteRows(root, rows)
        self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")

    def test_instance_count_needs_gpu_oracle(self):
        root, _ = self.Fixture("draw.instanced")
        geometry = ReadJson(root / "native/geometry-oracle.json")
        geometry.update(ia_vertices=3, ia_primitives=1)
        WriteJson(root / "native/geometry-oracle.json", geometry)
        self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")

    def test_invalid_aggregate_duration_and_status(self):
        for duration in (-1, float("nan"), float("inf"), True):
            root, _ = self.Fixture()
            native = ReadJson(root / "native/result.json")
            native["sample_loop_wall_ms"] = duration
            import json
            (root / "native/result.json").write_text(json.dumps(native), encoding="utf-8")
            self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")
        root, _ = self.Fixture()
        run = ReadJson(root / "run.json")
        run["launch"]["status"] = "UNKNOWN"
        WriteJson(root / "run.json", run)
        self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")
        root, _ = self.Fixture()
        native = ReadJson(root / "native/result.json")
        native["width"] = 1
        WriteJson(root / "native/result.json", native)
        self.assertEqual(AnalyzeGpu(root)["status"], "INVALID")


if __name__ == "__main__":
    if "--artifact-root" not in sys.argv: raise SystemExit("--artifact-root F:/AiluEngine/TestArtifacts/<task>/units required")
    index = sys.argv.index("--artifact-root")
    s_artifact_root = Path(sys.argv[index + 1]).resolve()
    s_artifact_root.mkdir(parents=True, exist_ok=True)
    del sys.argv[index:index + 2]
    unittest.main()
