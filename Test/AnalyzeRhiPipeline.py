"""Independent native pipeline state and GPU readback oracle for M11; no performance or visual acceptance claim."""
import argparse
import csv
import json
import math
import re
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def ReadCsv(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


# Derived from the fixture's draw/clear equations, not from its reported PASS or expected-value columns.
# Reverse-Z keeps the near red surface; stencil selects the green draw; MRT0 uses source-alpha blending;
# MRT1 adds RG while preserving its cleared blue/alpha channels through the independent write mask.
kGpuExpected = {
    0: (1.0, 0.0, 0.0, 1.0),
    1: (0.0, 1.0, 0.0, 1.0),
    2: (0.5, 0.0, 0.5, 0.5),
    3: (0.25, 0.5, 1.0, 1.0),
    4: (0.75, 0.5, 0.5, 0.75),
    5: (0.25, 0.5, 0.75, 1.0),
    # Independent compatibility control for the old default GreaterEqual/no-DSV request on this device.
    # Other comparisons without an attachment are outside the public descriptor contract.
    6: (1.0, 0.0, 0.0, 1.0),
}


def ExpectedNativeState():
    expected = {}
    for cull in range(3):
        for fill in range(2):
            for front in range(2):
                case = f"raster-{cull * 4 + fill * 2 + front}"
                for field, value in {"cull": cull + 1, "fill": fill + 2, "front_ccw": front}.items():
                    expected[case, field] = value
    # Published native enum ordinals, independently selected from the fixture's portable requests.
    groups = {
        "stencil": {"depth_compare": 7, "front_compare": 2, "front_fail": 3, "front_depth_fail": 4, "front_pass": 6,
                    "back_compare": 6, "back_fail": 2, "back_depth_fail": 5, "back_pass": 7, "read_mask": 63, "write_mask": 127},
        "mrt": {"independent": 1, "rt0_src": 5, "rt0_dst": 6, "rt0_alpha_op": 5,
                "rt1_color_op": 3, "rt1_alpha_op": 4, "rt1_write_mask": 5},
        "vertex": {"slot0": 5, "offset0": 8, "slot1": 9, "offset1": 4, "instance_class": 1, "instance_step": 2},
        "msaa": {"count": 4, "quality": 0, "mask": 0x55AA55AA, "a2c": 1, "rtv": 2},
    }
    for case, fields in groups.items():
        for field, value in fields.items():
            expected[case, field] = value
    return expected


def Analyze(directory, expected_engine_sha256=None):
    failures, gpu_results = [], []

    def Check(condition, description):
        if not condition:
            failures.append(description)

    try:
        run = ReadJson(directory / "run-summary.json")
        result = ReadJson(directory / "result.json")
        Check(run.get("ExitCode") == 0 and run.get("TimedOut") is False, "native process completed without timeout")
        engine_sha256 = run.get("EngineSHA256", "")
        Check(isinstance(engine_sha256, str) and re.fullmatch(r"[0-9a-fA-F]{64}", engine_sha256), "run has a complete Engine SHA256")
        if expected_engine_sha256:
            Check(engine_sha256.lower() == expected_engine_sha256.lower(), "run Engine SHA256 matches frozen acceptance version")
        Check(result.get("status") == "PASS" and result.get("failures") == 0 and result.get("runtime_failed") is False,
              "native fixture assertions and runtime completed")
        Check(result.get("debug_errors") == 0, "native Debug layer has no errors")
        messages = (directory / "debug-messages.log").read_text(encoding="utf-8-sig").splitlines()
        Check(all(line and line.split()[0].isdigit() and int(line.split()[0]) > 1 for line in messages),
              "raw native Debug log has no corruption/error severity")
        Check(type(result.get("gbv")) is bool, "GPU validation mode is recorded")
        assertions = (directory / "tests.log").read_text(encoding="utf-8-sig").splitlines()
        Check(bool(assertions) and all(line.startswith("PASS ") for line in assertions), "every native assertion is present and passed")
        Check(result.get("checks") == len(assertions), "native assertion count matches the complete log")
        states, expected_states = ReadCsv(directory / "native-state.csv"), ExpectedNativeState()
        observed_states = {}
        for row in states:
            key = row["case"], row["field"]
            Check(key not in observed_states, f"native snapshot has no duplicate field: {key}")
            observed_states[key] = int(row["actual"])
        Check(observed_states.keys() == expected_states.keys(), "complete native raster/stencil/MRT/vertex/MSAA snapshot inventory")
        for key, value in expected_states.items():
            Check(observed_states.get(key) == value, f"independent native state oracle {key}: expected {value}, actual {observed_states.get(key)}")
        actual_gpu_ids = {int(path.stem.rsplit("-", 1)[1]) for path in directory.glob("gpu-case-*.csv")}
        Check(actual_gpu_ids == set(kGpuExpected), "GPU readback cases exactly match the independent oracle inventory")
        Check(result.get("gpu_cases") == len(kGpuExpected), "native GPU case count matches raw readback files")
        for case_id, expected in kGpuExpected.items():
            rows = ReadCsv(directory / f"gpu-case-{case_id}.csv")
            observed, max_error = set(), 0.0
            for row in rows:
                coordinate = int(row["x"]), int(row["y"]), int(row["channel"])
                Check(coordinate not in observed, f"GPU case {case_id} has no duplicate coordinates: {coordinate}")
                observed.add(coordinate)
                x, y, channel = coordinate
                if not (0 <= x < 4 and 0 <= y < 4 and 0 <= channel < 4):
                    failures.append(f"GPU case {case_id} invalid coordinate {coordinate}")
                    continue
                actual = float(row["actual"])
                if not math.isfinite(actual):
                    failures.append(f"GPU case {case_id} nonfinite readback at {coordinate}")
                    continue
                max_error = max(max_error, abs(actual - expected[channel]))
            required = {(x, y, channel) for x in range(4) for y in range(4) for channel in range(4)}
            Check(observed == required and len(rows) == 64, f"GPU case {case_id} covers every channel of all 16 pixels")
            Check(max_error <= 1e-5, f"GPU case {case_id} independent numeric oracle error {max_error:g}")
            gpu_results.append({"case_id": case_id, "pixels": len(observed) // 4, "max_absolute_error": max_error, "expected": expected})
        report = {"status": "FAIL" if failures else "PASS", "failures": failures, "engine_sha256": engine_sha256,
                  "gpu_based_validation": result.get("gbv"), "native_checks": len(assertions),
                  "native_state_oracles": len(expected_states), "gpu_oracles": gpu_results,
                  "scope": "native pipeline mappings and raw GPU numeric readback; performance and Editor visual acceptance remain separate"}
    except (OSError, ValueError, KeyError, TypeError) as error:
        failures.append(f"Incomplete or invalid evidence: {error}")
        report = {"status": "FAIL", "failures": failures, "gpu_oracles": gpu_results}
    (directory / "pipeline-analysis.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report, indent=2))
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--engine-sha256")
    args = parser.parse_args()
    raise SystemExit(Analyze(args.directory, args.engine_sha256)["status"] != "PASS")
