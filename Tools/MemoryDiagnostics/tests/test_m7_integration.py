import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

kToolRoot = Path(__file__).resolve().parents[1]
if str(kToolRoot) not in sys.path:
    sys.path.insert(0, str(kToolRoot))

from tests.test_m2_heap import _WriteSyntheticUmdh
from tests.test_m4_telemetry import MockAutomationPipeServer

kRepoRoot = kToolRoot.parents[1]
kCli = kToolRoot / "memory_diag.py"
kM0Fixtures = kToolRoot / "tests/fixtures/m0"


class M7AgentIntegrationTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)

    def test_snapshot_and_paged_inventory_assembly_over_pipe(self):
        pages_requested = []

        def handle_snapshot(args):
            return {
                "snapshot_id": "mem_snap_7",
                "frame": 108,
                "time_sec": 3.5,
                "sampling_interval": {"start_frame": 108, "end_frame": 108, "start_time_sec": 3.5, "end_time_sec": 3.5},
                "ttl_sec": 120.0,
                "expires_in_sec": 120.0,
                "freshness": {"mode": "on_demand_read_only", "live_on_call": True},
                "scope": "process_allocator_dxgi_pools_cpu_assets_gpu_summary",
                "availability": {"process": {"available": True}, "gpu_summary": {"available": True}},
            }

        def handle_inventory(args):
            pages_requested.append(dict(args))
            self.assertEqual(args.get("snapshot_id"), "mem_snap_7")
            offset = int(args.get("offset", 0))
            if offset == 0:
                return {
                    "snapshot_id": "mem_snap_7",
                    "frame": 108,
                    "time_sec": 3.5,
                    "build_config": "Debug",
                    "summary": {
                        "available": True,
                        "alive_count": 2,
                        "retiring_count": 0,
                        "pending_add_count": 0,
                        "total_count": 2,
                        "returned_count": 1,
                        "total_logical_bytes": 6144,
                        "unique_native_backing_bytes": 6144,
                        "truncated": True,
                    },
                    "pagination": {
                        "snapshot_id": "mem_snap_7",
                        "offset": 0,
                        "max_entries": 512,
                        "total_matching_count": 2,
                        "returned_count": 1,
                        "has_more": True,
                        "next_offset": 1,
                    },
                    "gpu_resources": [{"name": "ResA", "kind": "buffer", "logical_bytes": 2048}],
                }
            return {
                "snapshot_id": "mem_snap_7",
                "frame": 108,
                "time_sec": 3.5,
                "build_config": "Debug",
                "summary": {
                    "available": True,
                    "alive_count": 2,
                    "retiring_count": 0,
                    "pending_add_count": 0,
                    "total_count": 2,
                    "returned_count": 1,
                    "total_logical_bytes": 6144,
                    "unique_native_backing_bytes": 6144,
                    "truncated": False,
                },
                "pagination": {
                    "snapshot_id": "mem_snap_7",
                    "offset": 1,
                    "max_entries": 512,
                    "total_matching_count": 2,
                    "returned_count": 1,
                    "has_more": False,
                    "next_offset": None,
                },
                "gpu_resources": [{"name": "ResB", "kind": "texture", "logical_bytes": 4096}],
            }

        stats_payload = {
            "frame": 108,
            "time_sec": 3.5,
            "build_config": "Debug",
            "freshness": {"mode": "on_demand_read_only", "live_on_call": True},
            "scope": "process_allocator_dxgi_pools_cpu_assets_gpu_summary",
            "availability": {"process": {"available": True}},
            "process": {"working_set_bytes": {"available": True, "value": 104857600, "reason": None}},
            "allocator": {"available": True, "detailed_tracking_available": True},
            "dxgi": {"available": True, "local_budget_bytes": 4294967296, "local_current_usage_bytes": 67108864},
            "pools": [],
            "cpu_assets": {"available": True, "asset_count": 1},
            "gpu_summary": {"available": True, "alive_count": 2, "retiring_count": 0, "pending_add_count": 0, "total_count": 2},
            "recent_markers": [],
        }

        # MockAutomationPipeServer accepts one connection per thread instance; test memory_diag _AttachEngineTelemetry directly
        import memory_diag as md
        from unittest import mock

        responses = [
            {"connected": True, "reason": None, "result": stats_payload},
            {"connected": True, "reason": None, "result": handle_snapshot({})},
            {"connected": True, "reason": None, "result": handle_inventory({"snapshot_id": "mem_snap_7", "offset": 0})},
            {"connected": True, "reason": None, "result": handle_inventory({"snapshot_id": "mem_snap_7", "offset": 1})},
        ]
        run_dir = self.root / "paged_run"
        (run_dir / "raw").mkdir(parents=True)
        manifest = {"run_id": "paged", "evidence": []}

        class _Args:
            pipe_name = r"\\.\pipe\ailu_mock_paged"
            session_file = None

        with mock.patch.object(md, "InvokeAutomationPipe", side_effect=responses):
            telemetry = md._AttachEngineTelemetry(_Args(), run_dir, manifest, export_inventory=True)

        self.assertTrue(telemetry["connected"])
        self.assertEqual(len(pages_requested), 2)
        assembled = json.loads((run_dir / "raw/engine_inventory.json").read_text(encoding="utf-8"))
        self.assertEqual(assembled["snapshot_id"], "mem_snap_7")
        self.assertEqual(len(assembled["gpu_resources"]), 2)
        self.assertFalse(assembled["summary"]["truncated"])
        self.assertEqual(assembled["summary"]["returned_count"], 2)

    def test_cold_agent_clean_cwd_workflow_doctor_l0_import_reconcile_report_diff_top(self):
        # Simulate a cold agent executing documented README commands from an unrelated temp CWD.
        clean_cwd = self.root / "clean_agent_cwd"
        clean_cwd.mkdir()

        def run_cli(argv):
            return subprocess.run(
                [sys.executable, "-B", str(kCli), *argv],
                cwd=str(clean_cwd),
                capture_output=True,
                text=True,
                encoding="utf-8",
                check=False,
            )

        # 1. doctor --json
        doc = run_cli(["doctor", "--json"])
        self.assertEqual(doc.returncode, 0, doc.stderr)
        doc_json = json.loads(doc.stdout)
        self.assertIn("l0", doc_json)
        self.assertIn("l1", doc_json)
        self.assertIn("l2_umdh", doc_json)
        self.assertIn("l3_vad_snapshot", doc_json)

        # 2. L0 capture on current verified PID
        l0_dir = self.root / "l0_self"
        l0 = run_cli([
            "capture", "--pid", str(os.getpid()), "--level", "0",
            "--interval-ms", "100", "--duration-sec", "0.3", "--out", str(l0_dir),
        ])
        self.assertEqual(l0.returncode, 0, l0.stderr)
        self.assertTrue((l0_dir / "memory.json").is_file())
        self.assertTrue((l0_dir / "summary.md").is_file())

        # 3. Offline import of desensitized VMMap & UMDH fixtures from README path
        vmmap_run = self.root / "imported_vmmap"
        imp_vm = run_cli(["import", "--input", str(kM0Fixtures / "vmmap.csv"), "--out", str(vmmap_run)])
        self.assertEqual(imp_vm.returncode, 0, imp_vm.stderr)

        umdh_input = self.root / "sample.umdh.txt"
        _WriteSyntheticUmdh(umdh_input, pid=4242, include_stacks=True)
        heap_run = self.root / "imported_heap"
        imp_heap = run_cli(["import", "--input", str(umdh_input), "--out", str(heap_run)])
        self.assertEqual(imp_heap.returncode, 0, imp_heap.stderr)

        # 4. reconcile, report, top, and cross-level comparability check (diff)
        rec = run_cli(["reconcile", "--run", str(vmmap_run), "--domain", "process", "--json"])
        self.assertEqual(rec.returncode, 0, rec.stderr)
        rec_json = json.loads(rec.stdout)
        proc_rec = rec_json["domains"]["process"]
        self.assertIn(proc_rec["status"], ("reconciled", "partial"))
        self.assertGreater(len(proc_rec["ledgers"]), 0)

        rep = run_cli(["report", "--run", str(vmmap_run), "--top", "10", "--json"])
        self.assertEqual(rep.returncode, 0, rep.stderr)
        rep_json = json.loads(rep.stdout)
        self.assertIn("primary_process_metrics", rep_json)
        self.assertIn("findings", rep_json)

        top = run_cli(["top", "--run", str(heap_run), "--domain", "heap", "--group", "module", "--limit", "5", "--json"])
        self.assertEqual(top.returncode, 0, top.stderr)
        top_json = json.loads(top.stdout)
        self.assertGreater(len(top_json["rows"]), 0)

        diff = run_cli(["diff", "--before", str(l0_dir), "--after", str(vmmap_run), "--json"])
        self.assertEqual(diff.returncode, 0, diff.stderr)
        diff_json = json.loads(diff.stdout)
        self.assertEqual(diff_json["comparability"]["status"], "incomparable")

        # 5. Blocked/actionable error on missing explicit tool path
        blocked = run_cli([
            "capture", "--pid", str(os.getpid()), "--level", "1",
            "--vmmap", str(self.root / "missing_vmmap.exe"), "--out", str(self.root / "blocked_l1"),
        ])
        self.assertEqual(blocked.returncode, 3)
        self.assertTrue((self.root / "blocked_l1/validation.json").is_file())


if __name__ == "__main__":
    unittest.main()
