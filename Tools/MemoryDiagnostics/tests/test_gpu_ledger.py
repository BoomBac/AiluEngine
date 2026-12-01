import unittest
import json
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch
from analysis.gpu_ledger import InventoryNativeIdentity, ManagedPhysicalBytes


class GpuLedgerTests(unittest.TestCase):
    def test_shared_heap_and_missing_wrappers(self):
        ledger = {"available": True, "classes": [{"reserved_bytes": 4 * 1024 * 1024, "live_bytes": 20 * 65536,
                  "retiring_bytes": 65536, "free_bytes": 4 * 1024 * 1024 - 21 * 65536, "committed_bytes": 131072}]}
        self.assertEqual(ManagedPhysicalBytes(ledger), 4325376)
        first = {"allocation": {"managed": True, "allocation_id": 1}, "shared_backing_id": "shared"}
        second = {"allocation": {"managed": True, "allocation_id": 2}, "shared_backing_id": "shared"}
        self.assertNotEqual(InventoryNativeIdentity(first), InventoryNativeIdentity(second))
        self.assertEqual(InventoryNativeIdentity(first), InventoryNativeIdentity(dict(first)))

    def test_legacy_upload_parent_and_unavailable(self):
        self.assertEqual(InventoryNativeIdentity({"shared_backing_id": "upload-parent"}), "upload-parent")
        self.assertIsNone(ManagedPhysicalBytes({"available": False}))

    def test_paged_inventory_preserves_authoritative_ledger(self):
        from memory_diag import _AttachEngineTelemetry
        ledger = {"available": True, "classes": [{"reserved_bytes": 4194304}], "allocations": [{"allocation_id": 7}]}
        requests = []
        def invoke(pipe, method, arguments=None, **options):
            requests.append((method, arguments))
            if method == "memory.stats": data = {"frame": 42}
            elif method == "memory.snapshot": data = {"snapshot_id": "frozen"}
            else:
                offset = arguments["offset"]
                self.assertEqual(arguments["snapshot_id"], "frozen")
                data = {"snapshot_id": "frozen", "frame": 42, "gpu_memory": ledger,
                        "summary": {"total_count": 2}, "gpu_resources": [{"handle_index": offset}],
                        "pagination": {"has_more": offset == 0, "next_offset": 1 if offset == 0 else None}}
            return {"connected": True, "reason": None, "result": data}
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp); (root / "raw").mkdir()
            with patch("memory_diag._ResolveEnginePipe", return_value="fixture"), patch("memory_diag.InvokeAutomationPipe", side_effect=invoke):
                _AttachEngineTelemetry(SimpleNamespace(), root, {"evidence": []}, export_inventory=True)
            result = json.loads((root / "raw/engine_inventory.json").read_text())
            self.assertEqual(result["gpu_memory"], ledger)
            self.assertEqual(len(result["gpu_resources"]), 2)
            self.assertFalse(result["summary"]["truncated"])

    def test_bad_capacity_is_rejected(self):
        with self.assertRaises(ValueError):
            ManagedPhysicalBytes({"available": True, "classes": [{"reserved_bytes": 1024, "live_bytes": 800,
                                 "retiring_bytes": 400, "free_bytes": 0, "committed_bytes": 0}]})


if __name__ == "__main__":
    unittest.main()
