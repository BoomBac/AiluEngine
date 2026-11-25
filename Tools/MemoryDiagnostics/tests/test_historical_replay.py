import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bootstrap"))
from historical_replay import ReadJson, ReadRows, ReconcileRw, ReplayVmmap

kFixtures = Path(__file__).parent / "fixtures/m0"
kOracle = ReadJson(kFixtures / "oracle.json")


class HistoricalReplayTests(unittest.TestCase):
    def test_baseline_vmmap_preserves_bytes_and_skips_child_rows(self):
        replay = ReplayVmmap(kFixtures / "vmmap.csv")
        self.assertEqual(replay["pid"], 42)
        self.assertEqual(replay["total_bytes"], kOracle["baseline_total_bytes"])
        self.assertEqual(replay["classes_bytes"]["WriteCombine"]["commit"], kOracle["write_combine_bytes"])

    def test_private_read_write_deltas(self):
        rows = list(ReadRows(kFixtures / "private-rw-deltas.csv"))
        total = kOracle["private_rw_bytes"]
        result = ReconcileRw(rows, "0000000060000000", {"commit": total, "working_set": total})
        self.assertEqual(result["events"], 23)
        self.assertEqual(result["queue_bytes"], kOracle["private_rw_queue_bytes"])
        rows[1]["committed_before"] = "0"
        with self.assertRaisesRegex(ValueError, "chronology"):
            ReconcileRw(rows, "0000000060000000", {"commit": total, "working_set": total})

    def test_wddm_fixture_keeps_residency_separate(self):
        event = ReadJson(kFixtures / "wddm-range.json")
        self.assertEqual(event["api"], "CreateAllocation.return")
        self.assertTrue(event["paired"])
        self.assertEqual(event["byte_length"], kOracle["shadow_write_combine_bytes"])
        self.assertEqual(event["working_set_bytes"], 0)
