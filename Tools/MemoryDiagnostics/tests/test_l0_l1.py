import csv
import io
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from memory_diag import LocateVmmap, Measure, RunTool, SameSample, Snapshot, Unknown, ValidateSnapshot, VmmapMetrics
from process_info import ReadProcess, VerifyProcess
from vmmap import DecodeVmmap, DetailCoverage, ReadText, WriteCombine

kFixtures = Path(__file__).parent / "fixtures" / "m0"


class VmmapTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name) / "region with spaces.csv"

    def test_utf16_matches_exact_historical_fixture(self):
        self.path.write_text(ReadText(kFixtures / "vmmap.csv"), encoding="utf-16")
        vmmap = DecodeVmmap(self.path)
        self.assertEqual(vmmap["categories"]["Total"]["bytes"]["working_set"], "1424084992")
        self.assertEqual(WriteCombine(vmmap)[0]["commit"], 902811648)
        self.assertEqual(len(WriteCombine(vmmap)[2]), 35)
        self.assertTrue(all(m["evidence_id"] == "vmmap_csv" for m in VmmapMetrics(vmmap)))
        self.assertEqual(DetailCoverage(vmmap)["availability"], "partial")  # Fixture intentionally omits the other region rows.

    def test_unsupported_missing_column_and_truncation(self):
        for text, reason in (("some other format", "Incomplete VMMap"),
                             ("PID:,42\nType,Size,Committed,Private\n", "missing columns"),
                             (ReadText(kFixtures / "vmmap.csv").split("Address,")[0], "Incomplete VMMap")):
            with self.subTest(reason=reason):
                self.path.write_text(text, encoding="utf-8")
                with self.assertRaisesRegex(ValueError, reason):
                    DecodeVmmap(self.path)

    def test_duplicate_and_inexact_number_rejected(self):
        original = ReadText(kFixtures / "vmmap.csv")
        first_parent = next(line for line in original.splitlines() if line.startswith("0000000010000000"))
        self.path.write_text(original + first_parent + "\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "Duplicate VMMap allocation base"):
            DecodeVmmap(self.path)
        self.path.write_text(original.replace('"2,548,200"', '"2,548.200"'), encoding="utf-8-sig")
        with self.assertRaisesRegex(ValueError, "invalid KiB value"):
            DecodeVmmap(self.path)

    def test_mixed_parent_uses_protection_of_committed_children(self):
        text = ReadText(kFixtures / "vmmap.csv")
        rows = list(csv.reader(io.StringIO(text)))
        detail = next(i for i, row in enumerate(rows) if row and row[0] == "Address")
        parent = rows[detail + 1]
        children = [["  0000000010000000", "Private Data", "4", "4", "4", "4", "4", "", "", "", "", "Read/Write", ""],
                    ["  0000000010001000", "Private Data", "4", "4", "4", "", "", "", "", "", "", "Read/Write/WriteCombine", ""]]
        with self.path.open("w", encoding="utf-8", newline="") as file:
            csv.writer(file).writerows(rows[:detail + 1] + [parent, *children])
        write_combine, _, lines = WriteCombine(DecodeVmmap(self.path))
        self.assertEqual(write_combine, {"commit": 4096, "private_commit": 4096, "working_set": 0})
        self.assertEqual(len(lines), 1)


class ContractTests(unittest.TestCase):
    def test_precision_missing_value_and_distinct_samples(self):
        identity = {"pid": 42, "creation_time_utc": "2026-11-25T00:00:00Z", "exe_path": "example.exe", "exe_sha256": Unknown("not accessible")}
        collection = {"mode": "live", "level": 0, "start_utc": identity["creation_time_utc"], "end_utc": identity["creation_time_utc"]}
        exact = Measure("private_commit", 2 ** 64 - 1, "counter", "e1")
        unknown = Measure("working_set", None, "counter", "e1")
        a = Snapshot("run-a", identity, collection, [exact, unknown], {})
        b = Snapshot("run-b", identity, collection, [exact, unknown], {})
        self.assertEqual(exact["value"], "18446744073709551615")
        self.assertIsNone(unknown["value"])
        self.assertTrue(SameSample(a, a))
        self.assertFalse(SameSample(a, b))
        legacy = Snapshot("run-c", {**identity, "creation_time_utc": Unknown("not archived")}, {**collection, "mode": "imported"}, [exact], {})
        self.assertFalse(SameSample(legacy, legacy))
        with self.assertRaisesRegex(ValueError, "decimal strings"):
            ValidateSnapshot({**a, "metrics": [{**exact, "value": float(2 ** 64 - 1)}]})
        with self.assertRaisesRegex(ValueError, "requires a reason"):
            ValidateSnapshot({**a, "metrics": [{**unknown, "reason": None}]})
        with self.assertRaisesRegex(ValueError, "Invalid unsigned"):
            Measure("private_commit", 2 ** 64, "counter", "e1")

    def test_pid_reuse_rejected(self):
        identity = {"pid": 42, "creation_time_utc": "original", "exe_path": "example.exe"}
        with self.assertRaisesRegex(OSError, "identity changed"):
            VerifyProcess(identity, {**identity, "creation_time_utc": "replacement"})

    def test_missing_tool_override_has_no_implicit_fallback(self):
        with mock.patch("memory_diag.shutil.which", return_value=__file__):
            self.assertIsNone(LocateVmmap(Path(__file__).parent / "missing-vmmap-for-test.exe"))


class CaptureTransportTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir=os.environ.get("MEMORYDIAG_TEST_TMP"))
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name) / "raw result.csv"
        self.log = Path(self.temp.name) / "tool log.txt"

    def test_success_with_spaces_and_tool_failure(self):
        command = [sys.executable, "-c", "import pathlib,sys; pathlib.Path(sys.argv[1]).write_text('result')", str(self.path)]
        RunTool(command, self.path, self.log, 2)
        self.assertEqual(self.path.read_text(), "result")
        with self.assertRaisesRegex(OSError, "exited with code 7"):
            RunTool([sys.executable, "-c", "raise SystemExit(7)"], self.path, self.log, 2)

    def test_empty_output_times_out(self):
        with self.assertRaisesRegex(TimeoutError, "missing, empty or incomplete"):
            RunTool([sys.executable, "-c", "pass"], self.path, self.log, 0.35)

    def test_timeout_stops_owned_child(self):
        process = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(30)"])
        self.addCleanup(lambda: (process.kill(), process.wait()) if process.poll() is None else None)
        child = mock.Mock(wraps=process)
        with mock.patch("memory_diag.subprocess.Popen", return_value=child):
            with self.assertRaises(TimeoutError):
                RunTool([sys.executable], self.path, self.log, 0.25)
            child.kill.assert_called_once()
            child.wait.assert_called_once()
            self.assertIsNotNone(child.poll())
            if os.name == "nt":
                with self.assertRaises(OSError):
                    ReadProcess(process.pid)
