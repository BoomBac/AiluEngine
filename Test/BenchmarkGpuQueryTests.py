"""Independent timestamp identity/fence oracle and deliberately corrupt evidence tests (no GPU required for tests)."""
import argparse
import copy
import csv
import math
import unittest
from pathlib import Path
from BenchmarkData import ReadJson, WriteJson


kMarkerSalt = 0x853A61D2947BC0EF


def ValidateRows(rows, result):
    errors = []
    if result["status"] != "PASS" or result["errors"] != 0 or result["device_removed_hr"] != 0:
        errors.append("Native failure/debug error/device removed")
    expected = result["warmup"] + result["samples"]
    if len(rows) != expected: errors.append("Missing/extra Query rows")
    seen_frames, seen_submits, seen_fences, frequencies = set(), set(), set(), set()
    previous_end, previous_fence = 0, 0
    depths, delays = set(), set()
    for index, row in enumerate(rows):
        try:
            def Integer(name):
                value = str(row[name])
                if not value.isdecimal(): raise ValueError("Invalid uint64 " + name)
                integer = int(value)
                if integer > 2**64 - 1: raise ValueError("Overflow " + name)
                return integer
            frame, gpu_frame, submit, fence, completed = (Integer(name) for name in
                                                       ("frame_id", "gpu_frame_id", "submit_id", "fence_value", "completed_value"))
            if frame != index or frame != gpu_frame or frame in seen_frames: errors.append("Missing/duplicate/mismatched frame identity")
            if submit in seen_submits or submit == 0 or fence in seen_fences or fence <= previous_fence:
                errors.append("Duplicate/nonmonotonic submit/Fence")
            if Integer("readback_ready") != 1 or completed == 2**64 - 1 or completed < fence:
                errors.append("Fence not ready/device removed sentinel")
            ticks = [Integer(name) for name in ("start_tick", "pass_start_tick", "pass_end_tick", "end_tick")]
            frequency = Integer("frequency")
            if not frequency or not ticks[0] or ticks != sorted(ticks) or ticks[0] < previous_end:
                errors.append("Missing/reversed/cross-frame Query")
            if row["queue_type"] != "direct" or row["pass_id"] != "copy_marker": errors.append("Unexpected queue/pass identity")
            slot = Integer("slot")
            if slot != frame % 8 or Integer("query_pair") != slot * 4: errors.append("Query slot/pair mismatch")
            if row["stage"] != ("warmup" if frame < result["warmup"] else "sample"): errors.append("Warmup mismatch")
            if Integer("marker") != (kMarkerSalt ^ (result["seed"] << 32) ^ frame): errors.append("GPU copy-marker wrong frame")
            if not 1 <= Integer("queue_depth_limit") <= 8: errors.append("Invalid queue depth")
            if Integer("cpu_delay_us") > 2000: errors.append("Invalid CPU delay")
            for name, begin, end in (("gpu_queue_elapsed_ms", ticks[0], ticks[3]), ("gpu_pass_elapsed_ms", ticks[1], ticks[2])):
                value = float(row[name])
                expected_ms = (end - begin) * 1000 / frequency if frequency else -1
                if not math.isfinite(value) or value < 0 or not math.isclose(value, expected_ms, rel_tol=1e-12, abs_tol=1e-12):
                    errors.append("Invalid timestamp duration " + name)
            seen_frames.add(frame)
            seen_submits.add(submit)
            seen_fences.add(fence)
            frequencies.add(frequency)
            depths.add(Integer("queue_depth_limit"))
            delays.add(Integer("cpu_delay_us"))
            previous_end, previous_fence = ticks[3], fence
        except (KeyError, TypeError, ValueError, OverflowError) as error:
            errors.append(str(error))
    if len(frequencies) != 1: errors.append("Timestamp frequency changed/missing")
    if expected >= 120 and (len(depths) < 3 or len(delays) < 3): errors.append("No depth/delay perturbation evidence")
    return dict(schema_version=1, status="INVALID" if errors else "PASS", errors=sorted(set(errors)), raw_rows=len(rows),
                sample_rows=sum(row.get("stage") == "sample" for row in rows), queue_depth_limits=sorted(depths),
                scope="Independent native copy-marker timing identity; no Engine Draw/RG performance acceptance")


class QueryTests(unittest.TestCase):
    def setUp(self):
        self.result = dict(status="PASS", errors=0, device_removed_hr=0, seed=17, warmup=0, samples=1)
        self.rows = [dict(frame_id="0", gpu_frame_id="0", submit_id=str(2**63 + 1), fence_value=str(2**63 + 1),
                          completed_value=str(2**63 + 1), readback_ready="1", start_tick="1000", pass_start_tick="1001",
                          pass_end_tick="1101", end_tick="1102", frequency="1000000", queue_type="direct", pass_id="copy_marker",
                          slot="0", query_pair="0", stage="sample", marker=str(kMarkerSalt ^ (17 << 32)), queue_depth_limit="3",
                          cpu_delay_us="500", gpu_queue_elapsed_ms="0.102", gpu_pass_elapsed_ms="0.1")]

    def Invalid(self, rows=None, result=None):
        self.assertEqual(ValidateRows(self.rows if rows is None else rows, self.result if result is None else result)["status"], "INVALID")

    def test_valid_exact_uint64(self):
        self.assertEqual(ValidateRows(self.rows, self.result)["status"], "PASS")

    def test_missing_query(self):
        del self.rows[0]["pass_end_tick"]
        self.Invalid()

    def test_reverse_query(self):
        self.rows[0]["pass_end_tick"] = "999"
        self.Invalid()

    def test_fence_not_ready(self):
        self.rows[0]["completed_value"] = str(2**63)
        self.Invalid()

    def test_duplicate_identity(self):
        self.result["samples"] = 2
        self.rows.append(copy.deepcopy(self.rows[0]))
        self.Invalid()

    def test_device_removed(self):
        self.result["device_removed_hr"] = 0x887A0005
        self.Invalid()

    def test_device_removed_sentinel(self):
        self.rows[0]["completed_value"] = str(2**64 - 1)
        self.Invalid()

    def test_wrong_frame_marker(self):
        self.rows[0]["marker"] = str(int(self.rows[0]["marker"]) ^ 1)
        self.Invalid()

    def test_wrong_slot(self):
        self.rows[0]["query_pair"] = "4"
        self.Invalid()

    def test_nan_duration(self):
        self.rows[0]["gpu_pass_elapsed_ms"] = "nan"
        self.Invalid()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--validate", type=Path)
    options, remaining = parser.parse_known_args()
    if options.validate:
        with (options.validate / "gpu-queries.csv").open(newline="") as stream: rows = list(csv.DictReader(stream))
        validation = ValidateRows(rows, ReadJson(options.validate / "result.json"))
        WriteJson(options.validate / "query-validation.json", validation)
        print(validation)
        raise SystemExit(0 if validation["status"] == "PASS" else 2)
    unittest.main(argv=[__file__, *remaining])
