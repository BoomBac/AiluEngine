#!/usr/bin/env python3
"""Offline numeric validation for accepted M4 GPU heap cohorts (LIFE/ACT/PRODUCTION/Shape).

Uses only Python's standard library to regenerate seed-based payload oracles, validate
allocation identity/ranges and activation traces, and reconcile runner hashes and teardown
evidence. Broader regression suites, build validation, and capture gates are tracked separately.
This script does not issue GPU calls or infer residency.
"""

import argparse
import csv
import json
import math
import struct
import sys
from pathlib import Path


kMask32 = (1 << 32) - 1
kGolden32 = 0x9E3779B9
kAllocatorReasons = {
    "none": 0,
    "large": 1,
    "budget": 2,
    "unsupported": 3,
    "disabled": 4,
    "rtds": 5,
    "msaa": 6,
    "acceleration_structure": 7,
    "non_default_heap": 8,
    "upload": 9,
    "readback": 10,
    "external": 11,
}


class AnalysisError(Exception):
    pass


def Require(condition, message):
    if not condition:
        raise AnalysisError(message)


def ReadJson(path):
    Require(path.is_file(), f"missing JSON artifact: {path}")
    return json.loads(path.read_text(encoding="utf-8-sig"))


def ReadRows(path):
    Require(path.is_file(), f"missing CSV artifact: {path}")
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def ReadUnheadedTriplets(path):
    Require(path.is_file(), f"missing CSV artifact: {path}")
    with path.open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.reader(stream))
    Require(rows and all(len(row) == 3 for row in rows), f"{path.name}: expected unheaded case/name/status rows")
    return [{"case": row[0], "name": row[1], "status": row[2]} for row in rows]


def U32(value):
    return int(value) & kMask32


def WordPattern(seed, index):
    return U32(int(seed) ^ U32(index * kGolden32))


def LifetimeWord(seed, salt, index):
    return U32(int(seed) + int(salt) + index * 19)


def MakeRgba(seed, pixel):
    seed = int(seed)
    return (
        (seed + pixel * 7) & 255,
        (seed * 3 + pixel * 11) & 255,
        (seed * 5 + pixel * 13) & 255,
        255,
    )


def ShapeRgba(seed, subresource, pixel):
    key = U32(int(seed) * 13 + int(subresource) * 41 + int(pixel) * 17)
    return ((key + 3) & 255, (key * 3 + 19) & 255, (key * 7 + 37) & 255, 255)


def ParseRgba(value):
    parts = tuple(int(part) for part in value.split(":"))
    Require(len(parts) == 4 and all(0 <= part <= 255 for part in parts),
            f"invalid RGBA CSV value: {value!r}")
    return parts


def VerifyNumericCsv(path, expected_fn, expected_count, *, key_columns=("index",), float_tolerance=None):
    rows = ReadRows(path)
    Require(len(rows) == expected_count, f"{path.name}: row count {len(rows)} != {expected_count}")
    seen = set()
    for row in rows:
        key = tuple(int(row[name]) for name in key_columns)
        Require(key not in seen, f"{path.name}: duplicate key {key}")
        seen.add(key)
        expected = expected_fn(*key)
        exported_expected = row["expected"]
        actual = row["actual"]
        if isinstance(expected, float):
            expected_value = float(exported_expected)
            actual_value = float(actual)
            Require(math.isfinite(expected_value) and math.isfinite(actual_value),
                    f"{path.name}: non-finite numeric sample at {key}")
            Require(abs(expected_value - expected) <= (float_tolerance or 0.0),
                    f"{path.name}: exported expected value differs from independently generated value at {key}")
            Require(abs(actual_value - expected) <= (float_tolerance or 0.0),
                    f"{path.name}: actual GPU value differs from independent oracle at {key}")
        else:
            expected_value = int(exported_expected)
            actual_value = int(actual)
            Require(expected_value == expected, f"{path.name}: exported expected value was altered at {key}")
            Require(actual_value == expected, f"{path.name}: actual GPU value differs from independent oracle at {key}")
    if key_columns == ("index",):
        Require(seen == {(index,) for index in range(expected_count)},
                f"{path.name}: index domain is not the complete [0, {expected_count}) interval")
    return len(rows)


def LoadCase(directory, expected_case):
    result = ReadJson(directory / "result.json")
    run = ReadJson(directory / "run-summary.json")
    integrity = ReadJson(directory / "workspace-integrity.json")
    Require(result.get("case_id") == expected_case,
            f"{directory}: result case_id {result.get('case_id')!r} != {expected_case}")
    Require(result.get("status") == "PASS" and result.get("build_config") == "Debug",
            f"{directory}: expected a passing Debug RhiValidation result")
    Require(run.get("ExitCode") == 0 and run.get("TimedOut") is False,
            f"{directory}: native process failed or timed out")
    validation = result.get("validation", {})
    arguments = run.get("Arguments", [])
    Require(isinstance(arguments, list) and "--case" in arguments and
            arguments[arguments.index("--case") + 1] == expected_case,
            f"{directory}: run-summary Arguments do not match the expected RHI case")
    Require(("--gbv" in arguments) == bool(validation.get("gpu_based_validation")),
            f"{directory}: runner GBV switch differs from result.json")
    Require("--seed" in arguments and int(arguments[arguments.index("--seed") + 1]) == int(result.get("seed", -1)),
            f"{directory}: runner seed differs from result.json")
    Require(validation.get("debug_layer") is True, f"{directory}: D3D12 Debug Layer was not enabled")
    Require(validation.get("complete_message_evidence") is True,
            f"{directory}: validation evidence is incomplete through teardown")
    Require(int(validation.get("errors", -1)) == 0, f"{directory}: native validation reported errors")
    Require(run.get("ExecutableSHA256") and len(run["ExecutableSHA256"]) == 64,
            f"{directory}: RhiValidation executable SHA256 is missing")
    Require(run.get("EngineSHA256") and len(run["EngineSHA256"]) == 64,
            f"{directory}: Engine DLL SHA256 is missing")
    Require(run.get("GitSHA"), f"{directory}: source GitSHA is missing")
    if isinstance(integrity, list):
        unchanged = [item.get("Unchanged") for item in integrity if isinstance(item, dict)]
    elif isinstance(integrity, dict):
        unchanged = integrity.get("Unchanged", [])
    else:
        unchanged = []
    Require(isinstance(unchanged, list) and unchanged and all(unchanged),
            f"{directory}: workspace-integrity.json is missing or reports changed protected files")

    debug_path = directory / "debug_messages.log"
    Require(debug_path.is_file(), f"{directory}: debug_messages.log is missing")
    error_rows = []
    with debug_path.open(encoding="utf-8-sig", errors="replace", newline="") as stream:
        for row in csv.reader(stream):
            if len(row) < 2:
                continue
            try:
                severity = int(row[0])
            except ValueError:
                continue
            # D3D12_MESSAGE_SEVERITY_CORRUPTION is 0 and ERROR is 1.
            if severity <= 1:
                error_rows.append(row)
    Require(not error_rows, f"{directory}: debug_messages.log contains {len(error_rows)} error/corruption messages")

    return {
        "directory": str(directory),
        "case": expected_case,
        "gbv": bool(validation.get("gpu_based_validation")),
        "seed": int(result.get("seed", -1)),
        "executable_sha256": run["ExecutableSHA256"].lower(),
        "engine_sha256": run["EngineSHA256"].lower(),
        "git_sha": str(run["GitSHA"]),
        "debug_errors": len(error_rows),
        "message_transport": validation.get("message_transport"),
        "complete_callback_evidence": bool(validation.get("complete_callback_evidence")),
        "complete_message_evidence": bool(validation.get("complete_message_evidence")),
        "exit_code": int(run["ExitCode"]),
        "gpu_inventory": run.get("GPU"),
        "windows": run.get("Windows"),
    }


def DiscoverRuns(root, marker_name, expected_case):
    # Only first-level directories are runner cohorts. This deliberately ignores
    # copied metadata/mutation fixtures nested under analyzer-rejection-tests.
    markers = list(root.glob(f"*/{marker_name}"))
    runs = []
    for marker in markers:
        directory = marker.parent
        if not (directory / "result.json").is_file():
            continue
        base = LoadCase(directory, expected_case)
        runs.append((directory, base, ReadJson(marker)))
    return runs


def VerifyLifetime(directory, summary, seed):
    Require(summary.get("case_id") == "GPU-HEAP-LIFETIME" and summary.get("status") == "PASS",
            f"{directory}: lifetime fixture result is not PASS")
    checks = ReadUnheadedTriplets(directory / "gpu-heap-lifetime-checks.csv")
    Require(checks, f"{directory}: lifetime assertion log is empty")
    failures = [row for row in checks if row.get("status") == "FAIL"]
    unexpected = [row for row in checks if row.get("status") not in ("PASS", "ApplicationFinalize")]
    Require(not failures and not unexpected,
            f"{directory}: lifetime assertion log contains failed or unrecognized rows")

    payloads = {
        "gpu-heap-life-b-first.csv": (0x3000, 64),
        "gpu-heap-life-a-late.csv": (0x1000, 64),
        "gpu-heap-life-c-gated.csv": (0x5000, 64),
        "gpu-heap-life-c-reused.csv": (0x6000, 64),
        "gpu-heap-life-e-preexecute-retry.csv": (0x7000, 64),
    }
    payload_count = 0
    for filename, (salt, count) in payloads.items():
        payload_count += VerifyNumericCsv(
            directory / filename,
            lambda index, salt=salt: LifetimeWord(seed, salt, index),
            count,
        )

    rows = ReadRows(directory / "gpu-heap-lifetime-allocations.csv")
    Require(rows, f"{directory}: lifetime allocation trace is empty")
    by_id = {}
    for row in rows:
        allocation_id = int(row["allocation_id"])
        heap_id = int(row["heap_id"])
        offset = int(row["offset"])
        size = int(row["size"])
        Require(all(0 < value < 1 << 64 for value in (allocation_id, heap_id, size)),
                f"{directory}: zero/out-of-range lifetime allocation identity or size")
        Require(0 <= offset < 1 << 64 and size <= (1 << 64) - 1 - offset,
                f"{directory}: lifetime range arithmetic overflow")
        previous = by_id.setdefault(allocation_id, (heap_id, offset, size))
        Require(previous == (heap_id, offset, size),
                f"{directory}: allocation ID {allocation_id} changed backing/range metadata")

    def RowNamed(name):
        found = [row for row in rows if row["case"] == name]
        Require(found, f"{directory}: missing allocation event {name}")
        return found[0]

    creation_cases = (
        "LIFE-A-raw", "LIFE-A-blocker", "LIFE-A-reused",
        "LIFE-B-old-recorded", "LIFE-B-replacement",
        "LIFE-C-used", "LIFE-C-unused-sibling", "LIFE-C-pressure", "LIFE-C-reused",
        "LIFE-D-uav", "LIFE-D-alias", "LIFE-D-native-retain", "LIFE-D-view",
        "LIFE-D-post-submit-callback", "LIFE-D-rewrapped", "LIFE-D-next-identity",
        "LIFE-E-pre-execute", "LIFE-E-invalid-max", "LIFE-E-reinitialized", "LIFE-F-after-execute",
    )
    creation_ids = [RowNamed(name)["allocation_id"] for name in creation_cases]
    creation_ids.extend(row["allocation_id"] for row in rows if row["case"] == "concurrent_retire")
    Require(len(set(creation_ids)) == len(creation_ids),
            f"{directory}: distinct native creations reused an allocation ID")

    def Nonoverlap(a, b):
        return (
            int(a["heap_id"]) != int(b["heap_id"])
            or int(a["offset"]) + int(a["size"]) <= int(b["offset"])
            or int(b["offset"]) + int(b["size"]) <= int(a["offset"])
        )

    raw = RowNamed("LIFE-A-raw")
    blocker = RowNamed("LIFE-A-blocker")
    raw_reuse = RowNamed("LIFE-A-reused")
    Require(Nonoverlap(raw, blocker), f"{directory}: raw COM range overlapped live blocker")
    Require((raw["heap_id"], raw["offset"], raw["size"]) ==
            (raw_reuse["heap_id"], raw_reuse["offset"], raw_reuse["size"]) and
            raw["allocation_id"] != raw_reuse["allocation_id"],
            f"{directory}: raw COM range did not return under a new allocation identity")
    Require(Nonoverlap(RowNamed("LIFE-B-old-recorded"), RowNamed("LIFE-B-replacement")),
            f"{directory}: early-recorded A overlapped its replacement")
    for group_names in (("LIFE-C-used", "LIFE-C-unused-sibling", "LIFE-C-pressure"),
                        ("LIFE-D-uav", "LIFE-D-alias", "LIFE-D-native-retain")):
        group = [RowNamed(name) for name in group_names]
        for i, left in enumerate(group):
            for right in group[i + 1:]:
                Require(Nonoverlap(left, right), f"{directory}: simultaneously live lifetime allocations overlap")
    concurrent = [row for row in rows if row["case"] == "concurrent_retire"]
    Require(len(concurrent) == 32, f"{directory}: expected 32 concurrently retained retirements")
    Require(len({row["allocation_id"] for row in concurrent}) == 32,
            f"{directory}: concurrent wave reused allocation identities")
    for i, left in enumerate(concurrent):
        for right in concurrent[i + 1:]:
            Require(Nonoverlap(left, right), f"{directory}: concurrent live ranges overlap")
    release_order = [row for row in rows if row["case"] == "concurrent_release_order"]
    Require(len(release_order) == 32 and
            [int(row["allocation_id"]) for row in release_order] ==
            [int(row["allocation_id"]) for row in reversed(concurrent)],
            f"{directory}: concurrent release order is incomplete or not reversed")

    life_b_submit = RowNamed("LIFE-B-B-first")
    life_a_submit = RowNamed("LIFE-B-A-delayed")
    Require(int(life_b_submit["submitted"]) > 0 and int(life_a_submit["submitted"]) > int(life_b_submit["submitted"]),
            f"{directory}: B-first/A-late queue fence ordering is invalid")
    life_c_submit = RowNamed("LIFE-C-gated-submit")
    life_c_retiring = RowNamed("LIFE-C-retiring")
    life_c_reuse = RowNamed("LIFE-C-reused")
    Require(int(life_c_submit["submitted"]) > int(life_c_submit["completed"]),
            f"{directory}: QueueGate did not preserve submitted > completed")
    Require(int(life_c_retiring["submitted"]) > int(life_c_retiring["completed"]) and
            int(life_c_retiring["retiring_count"]) > 0,
            f"{directory}: unused sibling lacks a pending safe-fence retirement record")
    Require((life_c_retiring["heap_id"], life_c_retiring["offset"], life_c_retiring["size"]) ==
            (life_c_reuse["heap_id"], life_c_reuse["offset"], life_c_reuse["size"]) and
            life_c_retiring["allocation_id"] != life_c_reuse["allocation_id"],
            f"{directory}: QueueGate range was not safely reused under a new identity")
    Require(int(life_c_reuse["completed"]) >= int(life_c_reuse["submitted"]),
            f"{directory}: QueueGate reuse record lacks real completion")

    sentinel = RowNamed("LIFE-E-invalid-max-pinned")
    Require(int(sentinel["submitted"]) == (1 << 64) - 1 and int(sentinel["completed"]) == 0,
            f"{directory}: UINT64_MAX fail-stop scenario is not represented")
    reinitialized = RowNamed("LIFE-E-reinitialized")
    invalid_id = RowNamed("LIFE-E-invalid-max")["allocation_id"]
    Require(reinitialized["allocation_id"] != invalid_id,
            f"{directory}: allocation ID was reused across standalone allocator reinitialization")
    Require(summary.get("after_execute_signal_failure") is True and
            summary.get("application_finalize_owns_failed_allocator_shutdown") is True,
            f"{directory}: after-execute failure was not left for normal application shutdown")
    pinned = RowNamed("LIFE-F-after-execute-pinned")
    Require(pinned["allocation_id"] == RowNamed("LIFE-F-after-execute")["allocation_id"],
            f"{directory}: post-execute fail-stop lost the native allocation identity")

    return {
        "directory": str(directory),
        "seed": seed,
        "checks": int(summary.get("checks", 0)),
        "unique_allocation_ids": len(by_id),
        "concurrent_retirements": len(concurrent),
        "independent_payload_values": payload_count,
        "queuegate_submitted": int(life_c_submit["submitted"]),
        "queuegate_completed_while_blocked": int(life_c_submit["completed"]),
    }


def VerifyActivation(directory, summary, seed):
    Require(summary.get("status") == "PASS", f"{directory}: activation fixture result is not PASS")
    Require(int(summary.get("checks", 0)) > 0 and int(summary.get("activation_barriers", 0)) > 0,
            f"{directory}: activation summary has no checks/barriers")
    Require(int(summary.get("activation_commits", 0)) >= int(summary.get("activation_barriers", 0)),
            f"{directory}: successful activation commit count is below the recorded barrier count")
    word_specs = {
        "copy-readback.csv": (0, 1024),
        "repeat-readback.csv": (0, 1024),
        "zero-transition-readback.csv": (0x812B, 64),
        "raw-retain-readback.csv": (0x513B, 64),
        "reverse-record-readback.csv": (0xA551, 64),
        "retry-readback.csv": (0x31F7, 64),
        "compute-readback.csv": (0x77AA, 64),
        "committed-readback.csv": (0x29F5, 64),
        "range-old-readback.csv": (0x4A31, 64),
        "range-new-readback.csv": (0x4A31, 64),
    }
    payload_count = 0
    for filename, (salt, count) in word_specs.items():
        payload_count += VerifyNumericCsv(
            directory / filename,
            lambda index, salt=salt: WordPattern(seed ^ salt, index),
            count,
        )

    raster = ReadRows(directory / "raster-texture-readback.csv")
    Require(len(raster) == 4 * 4 * 4, f"{directory}: raster UAV texture sample row count is incomplete")
    seen = set()
    for row in raster:
        x, y, channel = int(row["x"]), int(row["y"]), int(row["channel"])
        key = (x, y, channel)
        Require(key not in seen and 0 <= x < 4 and 0 <= y < 4 and 0 <= channel < 4,
                f"{directory}: invalid raster pixel/channel index {key}")
        seen.add(key)
        expected = ((x + 1) / 4.0, (y + 1) / 4.0, 0.75 if seed & 1 else 0.5, 1.0)[channel]
        bits = struct.unpack("<I", struct.pack("<f", expected))[0]
        Require(int(row["expected_bits"]) == bits and int(row["actual_bits"]) == bits,
                f"{directory}: raster UAV texture did not match independent float32 oracle at {key}")
        Require(float(row["expected"]) == expected and float(row["actual"]) == expected,
                f"{directory}: raster UAV texture numeric values differ at {key}")
    payload_count += len(raster)

    trace = ReadRows(directory / "activation-trace.csv")
    Require(trace, f"{directory}: activation trace is empty")
    expected_activation = {
        "tracked_copy", "zero_transition", "raw_retain", "reverse_record_batch", "pre_execute_retry",
        "compute_uav_first_use", "raster_uav_texture_first_use", "old_range_first_use", "replacement_new_identity",
    }
    expected_none = {"repeat_use", "cancelled_recording", "pre_execute_rejected", "committed_control"}
    by_case = {}
    native_by_allocation = {}
    for row in trace:
        case = row["case"]
        by_case.setdefault(case, []).append(row)
        if int(row["is_activation"]) == 1:
            Require(int(row["allocation_id"]) > 0 and int(row["native_resource"]) > 0 and
                    int(row["before_native_resource"]) == 0 and int(row["submitted_fence"]) > 0 and
                    int(row["barrier_type"]) == 1,
                    f"{directory}: activation row is not a successful null-to-native alias barrier")
            allocation_id = int(row["allocation_id"])
            native_resource = int(row["native_resource"])
            Require(native_by_allocation.setdefault(allocation_id, native_resource) == native_resource,
                    f"{directory}: one allocation ID maps to multiple native resources in its trace")
    Require(expected_activation <= set(by_case), f"{directory}: activation trace is missing required cases")
    covered = set(summary.get("covered_cases", []))
    Require({"cancel", "pre-execute-retry", "committed-control"} <= covered,
            f"{directory}: activation result summary omits negative/retry cases")
    activation_count = 0
    for case in expected_activation:
        rows = by_case[case]
        acts = [row for row in rows if int(row["is_activation"]) == 1]
        Require(len(acts) == 1, f"{directory}: {case} emitted {len(acts)} activation barriers")
        activation_count += 1
        activation = acts[0]
        later_transitions = [row for row in rows if int(row["allocation_id"]) == int(activation["allocation_id"]) and
                             int(row["list_index"]) == int(activation["list_index"]) and
                             int(row["barrier_type"]) == 0]
        if later_transitions:
            Require(int(activation["barrier_index"]) < min(int(row["barrier_index"]) for row in later_transitions),
                    f"{directory}: {case} transition precedes activation")
    Require(activation_count == int(summary["activation_barriers"]),
            f"{directory}: activation summary count differs from the exported native barrier trace")
    for case in expected_none:
        Require(not any(int(row["is_activation"]) == 1 for row in by_case.get(case, [])),
                f"{directory}: negative case {case} unexpectedly activated a resource")

    return {
        "directory": str(directory),
        "seed": seed,
        "checks": int(summary["checks"]),
        "activation_barriers_summary": int(summary["activation_barriers"]),
        "activation_barrier_rows": activation_count,
        "independent_payload_values": payload_count,
        "trace_rows": len(trace),
    }


def VerifyProduction(directory, summary, expected_mode, seed):
    mode = summary.get("mode")
    Require(summary.get("status") == "PASS" and mode == expected_mode,
            f"{directory}: production mode/status {mode!r}/{summary.get('status')!r} is unexpected")
    allocation_rows = ReadRows(directory / "production-allocation-records.csv")
    Require(len(allocation_rows) == int(summary.get("record_count", -1)),
            f"{directory}: allocation record CSV count differs from fixture JSON")
    ids = set()
    heaps = {}
    placed_by_class = {}
    eligible_names = {
        "device_buffer_a", "device_buffer_b", "legacy_structured_buffer",
        "legacy_counter_parent", "legacy_counter_native", "device_vertex_buffer",
        "device_index_buffer", "device_indirect_buffer", "device_compute_output", "device_texture_2d",
        "legacy_texture_2d", "device_texture_array", "device_texture_cube", "device_texture_3d",
        "frame_pool_texture_a", "frame_pool_texture_b",
    }
    special_reason_by_name = {
        "cpu_upload_excluded": kAllocatorReasons["upload"],
        "cpu_readback_excluded": kAllocatorReasons["readback"],
        "rtds_committed": kAllocatorReasons["rtds"],
        "msaa_committed": kAllocatorReasons["msaa"],
    }
    for row in allocation_rows:
        name = row["name"]
        allocation_id, heap_id, offset, size, alignment = (
            int(row[key]) for key in ("id", "heap_id", "offset", "size", "alignment")
        )
        heap_class, kind, reason = (int(row[key]) for key in ("heap_class", "kind", "reason"))
        activated = int(row["activated"])
        Require(all(0 < value < 1 << 64 for value in (allocation_id, heap_id, size)) and
                0 <= offset < 1 << 64 and size <= (1 << 64) - 1 - offset,
                f"{directory}: invalid/overflowing allocation row {name}")
        Require(allocation_id not in ids, f"{directory}: duplicate live production allocation ID {allocation_id}")
        ids.add(allocation_id)
        Require(alignment > 0 and alignment & (alignment - 1) == 0 and offset % alignment == 0,
                f"{directory}: invalid alignment/offset for {name}")
        Require(heap_class in (0, 1, 2) and kind in (0, 1) and reason in range(max(kAllocatorReasons.values()) + 1),
                f"{directory}: unknown class/kind/reason for {name}")
        expected_activated = kind == 1 or name == "legacy_counter_native"
        Require(activated == int(expected_activated),
                f"{directory}: factory published an invalid pre-use activation state for {name}")
        previous_class = heaps.setdefault(heap_id, heap_class)
        Require(previous_class == heap_class, f"{directory}: incompatible production Heap classes share heap_id={heap_id}")
        if name in eligible_names and expected_mode == "placed-enabled":
            Require(kind == 0 and reason == kAllocatorReasons["none"],
                    f"{directory}: eligible resource {name} did not use Placed allocation")
        elif name in eligible_names and expected_mode == "committed-only":
            Require(kind == 1 and reason == kAllocatorReasons["disabled"],
                    f"{directory}: committed-only eligible resource {name} lacks disabled reason")
        elif name in special_reason_by_name:
            Require(kind == 1 and reason == special_reason_by_name[name],
                    f"{directory}: special resource {name} used the wrong committed reason")
        if kind == 0:
            placed_by_class.setdefault(heap_class, []).append((heap_id, offset, offset + size, allocation_id, name))
    for heap_class, ranges in placed_by_class.items():
        by_heap = {}
        for row in ranges:
            by_heap.setdefault(row[0], []).append(row)
        for heap_id, entries in by_heap.items():
            ordered = sorted(entries, key=lambda item: item[1])
            for left, right in zip(ordered, ordered[1:]):
                Require(left[2] <= right[1],
                        f"{directory}: placed production ranges overlap: {left[4]} and {right[4]}")

    placed_enabled = expected_mode == "placed-enabled"
    if placed_enabled:
        Require(int(summary.get("placed_buffer_count", 0)) >= 5 and
                int(summary.get("placed_texture_count", 0)) >= 6,
                f"{directory}: production placed matrix is incomplete")
        Require(int(summary.get("activation_commits_after", 0)) >
                int(summary.get("activation_commits_before", 0)),
                f"{directory}: placed production submissions did not commit activation")
    else:
        Require(int(summary.get("placed_buffer_count", -1)) == 0 and
                int(summary.get("placed_texture_count", -1)) == 0,
                f"{directory}: committed-only mode created placed production resources")
        Require(int(summary.get("disabled_fallbacks", 0)) >= 10,
                f"{directory}: committed-only disabled fallback count is too small")
    Require(int(summary.get("upload_fallbacks", 0)) > 0 and int(summary.get("readback_fallbacks", 0)) > 0,
            f"{directory}: CPU heap exclusion fallback counters are absent")

    payload_log = ReadRows(directory / "production-payload-index.csv")
    payload_assertions = [row for row in payload_log if row and row.get("case") == "ASSERT"]
    Require(not payload_assertions, f"{directory}: production-payload-index.csv contains assertions")
    payload_count = 0
    for label in ("rhi_device", "legacy_buffer"):
        payload_count += VerifyNumericCsv(
            directory / f"{label}-buffer-readback.csv",
            lambda index: (seed * 11 + index * 17) & 255,
            1024,
            key_columns=("index",),
        )

    for label in ("rhi_device", "legacy_texture2d", "frame_pool_a", "frame_pool_b"):
        path = directory / (f"{label}-rendergraph-pool-readback.csv" if label.startswith("frame_pool") else
                            f"{label}-texture-readback.csv")
        rows = ReadRows(path)
        Require(len(rows) == 64 and {int(row["index"]) for row in rows} == set(range(64)),
                f"{path.name}: byte indices are not the complete 64-byte payload")
        for row in rows:
            pixel = int(row["index"])
            expected = MakeRgba(seed + 43, pixel // 4)[pixel % 4]
            Require(int(row["expected"]) == expected and int(row["actual"]) == expected,
                    f"{path.name}: independent RGBA sentinel mismatch at byte {pixel}")
        payload_count += 64

    compute_rows = ReadRows(directory / "production-texture-sample-compute.csv")
    Require(len(compute_rows) == 16, f"{directory}: production texture compute sample is incomplete")
    expected_rgba = [MakeRgba(seed + 43, pixel) for pixel in range(16)]
    Require({int(row["pixel"]) for row in compute_rows} == set(range(16)),
            f"{directory}: production texture sample indices are incomplete or duplicated")
    for row in compute_rows:
        pixel = int(row["pixel"])
        packed = sum(expected_rgba[pixel][channel] << (channel * 8) for channel in range(4))
        Require(int(row["expected"]) == packed and int(row["actual"]) == packed,
                f"{directory}: production Texture2D::Load sample differs at pixel {pixel}")
    payload_count += 16
    Require(summary.get("gpu_payload_cases"), f"{directory}: fixture omitted payload coverage")
    payload_cases = " ".join(summary["gpu_payload_cases"]).lower()
    for expected_case in ("rhidevice buffer", "legacy gpubuffer", "compute/readback",
                          "legacy texture2d", "frameresourcemanager"):
        Require(expected_case in payload_cases,
                f"{directory}: production payload summary omits {expected_case}")
    Require(summary.get("msaa_coverage") in ("msaa_created_committed", "msaa_sample2_not_supported_by_adapter"),
            f"{directory}: special MSAA coverage is missing or ambiguous")
    shape_summary_path = directory / "shape-payload-summary.json"
    Require(shape_summary_path.is_file(), f"{directory}: integrated shape validation evidence is missing")
    shape_report = VerifyShape(directory, expected_mode, seed)
    return {
        "directory": str(directory),
        "mode": mode,
        "seed": seed,
        "checks": int(summary.get("checks", 0)),
        "allocation_rows": len(allocation_rows),
        "unique_allocation_ids": len(ids),
        "placed_buffer_count": int(summary.get("placed_buffer_count", 0)),
        "placed_texture_count": int(summary.get("placed_texture_count", 0)),
        "independent_payload_values": payload_count,
        "fallback_counts": {
            "disabled": int(summary.get("disabled_fallbacks", 0)),
            "upload": int(summary.get("upload_fallbacks", 0)),
            "readback": int(summary.get("readback_fallbacks", 0)),
        },
        "shape_validation": shape_report,
    }


def VerifyShape(directory, expected_mode, seed):
    summary = ReadJson(directory / "shape-payload-summary.json")
    Require(summary.get("status") == "PASS" and summary.get("mode") == expected_mode,
            f"{directory}: shape payload summary does not match production mode")
    allocation_rows = ReadRows(directory / "shape-allocation-records.csv")
    Require(len(allocation_rows) == 4, f"{directory}: expected exactly four shape allocation records")
    shape_seeds = {
        "array_rgba8": seed,
        "cube_rgba8": seed + 97,
        "volume_rgba8": seed + 194,
        "legacy_cube_rgba8": seed + 291,
    }
    shapes = {
        "array_rgba8": {"width": 8, "height": 8, "depth": 1, "layers": 3, "mips": 4, "volume": False,
                        "initially_activated": False},
        "cube_rgba8": {"width": 8, "height": 8, "depth": 1, "layers": 6, "mips": 4, "volume": False,
                       "initially_activated": False},
        "volume_rgba8": {"width": 8, "height": 8, "depth": 4, "layers": 1, "mips": 3, "volume": True,
                         "initially_activated": False},
        "legacy_cube_rgba8": {"width": 8, "height": 8, "depth": 1, "layers": 6, "mips": 4,
                              "volume": False, "initially_activated": True},
    }
    allocations = {}
    for row in allocation_rows:
        name = row["name"]
        Require(name in shapes and name not in allocations, f"{directory}: unexpected/duplicate shape allocation {name}")
        allocation_id, heap_id, offset, size, alignment = (
            int(row[key]) for key in ("id", "heap_id", "offset", "size", "alignment")
        )
        heap_class, kind, reason, activated = (
            int(row[key]) for key in ("heap_class", "kind", "reason", "activated")
        )
        Require(all(0 < value < 1 << 64 for value in (allocation_id, heap_id, size)) and
                0 <= offset < 1 << 64 and size <= (1 << 64) - 1 - offset,
                f"{directory}: invalid shape allocation range for {name}")
        Require(alignment > 0 and alignment & (alignment - 1) == 0 and offset % alignment == 0,
                f"{directory}: shape offset is not API-aligned for {name}")
        expected_kind = 0 if expected_mode == "placed-enabled" else 1
        expected_reason = kAllocatorReasons["none"] if expected_kind == 0 else kAllocatorReasons["disabled"]
        expected_activated = expected_kind == 1 or shapes[name]["initially_activated"]
        Require(heap_class == 1 and kind == expected_kind and reason == expected_reason and
                activated == int(expected_activated),
                f"{directory}: shape allocation policy/reason/initial activation mismatch for {name}")
        allocations[name] = (allocation_id, heap_id, offset, size, alignment)
    Require(set(allocations) == set(shapes), f"{directory}: shape allocation matrix is incomplete")
    Require(len({entry[0] for entry in allocations.values()}) == 4,
            f"{directory}: shape native resources reused allocation IDs")
    if expected_mode == "placed-enabled":
        entries = list(allocations.values())
        for i, left in enumerate(entries):
            for right in entries[i + 1:]:
                Require(left[1] == right[1] and
                        (left[2] + left[3] <= right[2] or right[2] + right[3] <= left[2]),
                        f"{directory}: live placed shape textures do not share one compatible nonoverlapping heap")

    payload_log = ReadRows(directory / "shape-payload-index.csv")
    Require(not any(row.get("case") == "ASSERT" for row in payload_log),
            f"{directory}: shape-payload-index.csv contains a fixture assertion")
    all_subresources = 0
    compute_samples = 0
    for name, shape in shapes.items():
        shape_seed = shape_seeds[name]
        width, height = shape["width"], shape["height"]
        layers, mip_count = shape["layers"], shape["mips"]
        is_volume = shape["volume"]
        rows = ReadRows(directory / f"{name}-all-subresources.csv")
        expected_row_count = 0
        keys = set()
        for mip in range(mip_count):
            mip_width = max(1, width >> mip)
            mip_height = max(1, height >> mip)
            item_count = max(1, shape["depth"] >> mip) if is_volume else layers
            expected_row_count += mip_width * mip_height * item_count
            for row in rows:
                if row["shape"] != name or int(row["mip"]) != mip:
                    continue
                item, y, x = int(row["layer_or_depth"]), int(row["y"]), int(row["x"])
                key_tuple = (mip, item, y, x)
                Require(key_tuple not in keys, f"{name}: duplicate subresource texel {key_tuple}")
                keys.add(key_tuple)
                Require(0 <= item < item_count and 0 <= y < mip_height and 0 <= x < mip_width,
                        f"{name}: subresource coordinate outside the independently derived mip extent")
                subresource = mip if is_volume else mip + item * mip_count
                pixel = (item * mip_height + y) * mip_width + x if is_volume else y * mip_width + x
                expected = ShapeRgba(shape_seed, subresource, pixel)
                Require(ParseRgba(row["expected_rgba"]) == expected and ParseRgba(row["actual_rgba"]) == expected,
                        f"{name}: actual all-subresource bytes differ at {key_tuple}")
        Require(len(rows) == expected_row_count and len(keys) == expected_row_count,
                f"{name}: expected {expected_row_count} subresource texels, got {len(rows)}")
        all_subresources += len(rows)

        sample_rows = ReadRows(directory / f"{name}-sample-compute.csv")
        expected_samples = []
        for mip in range(mip_count):
            mip_width = max(1, width >> mip)
            mip_height = max(1, height >> mip)
            item_count = max(1, shape["depth"] >> mip) if is_volume else layers
            for item in range(item_count):
                subresource = mip if is_volume else mip + item * mip_count
                pixel = item * mip_height * mip_width if is_volume else 0
                expected_samples.append(ShapeRgba(shape_seed, subresource, pixel))
        Require(len(sample_rows) == len(expected_samples),
                f"{name}: compute sample count differs from mip/layer/depth coverage")
        for index, row in enumerate(sample_rows):
            Require(int(row["index"]) == index and ParseRgba(row["expected_rgba"]) == expected_samples[index] and
                    ParseRgba(row["actual_rgba"]) == expected_samples[index],
                    f"{name}: Texture2DArray/Texture3D.Load oracle differs at item {index}")
        compute_samples += len(sample_rows)

    shape_names = summary.get("shapes", [])
    Require(shape_names == ["2D array: 3 layers x 4 mips", "RHIDevice cube: 6 faces x 4 mips",
                            "legacy CubeMap: 6 faces x 4 mips", "3D: 4-depth x 3 mips"] and
            "all subresources upload" in summary.get("payload", "") and
            "Texture2DArray.Load/Texture3D.Load" in summary.get("payload", ""),
            f"{directory}: shape summary omitted its declared upload/readback/compute coverage")
    return {
        "status": "PASS",
        "mode": expected_mode,
        "allocation_count": len(allocations),
        "all_subresource_texels": all_subresources,
        "compute_mip_layer_depth_samples": compute_samples,
        "shapes": shape_names,
        "checks": int(summary.get("checks", 0)),
    }


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("m4_root", type=Path, help="M4 artifact root containing LIFE/ACT and production run directories")
    parser.add_argument("--output", type=Path, help="write aggregate JSON report (default: <m4_root>/m4-analysis.json)")
    parser.add_argument("--allow-missing-gbv", action="store_true",
                        help="report GBV coverage without requiring at least one lifetime and activation GBV run")
    parser.add_argument("--partial-life-act", action="store_true",
                        help="analyze available LIFE/ACT cases only; do not require or claim production coverage")
    args = parser.parse_args()
    root = args.m4_root.resolve()
    report = {
        "status": "FAIL",
        "m4_root": str(root),
        "runtime_cases": [],
        "limitations": [
            "This analyzer recomputes expected payloads from the RhiValidation seed and source-defined formulas, then compares exported GPU readback values.",
            "It trusts the native fixture to identify the selected D3D adapter; run-summary GPU is a system adapter inventory, not necessarily the adapter selected by D3D12.",
            "It does not query D3D12 allocation requirements, residency, or queue state independently; those API checks remain native fixture responsibilities.",
            "GitSHA identifies repository HEAD but does not attest the full dirty source tree; the runner integrity report covers only its explicit protected-file list.",
        ],
    }
    try:
        Require(root.is_dir(), f"M4 artifact root does not exist: {root}")
        lifetime_runs = DiscoverRuns(root, "gpu-heap-lifetime-results.json", "GPU-HEAP-LIFETIME")
        activation_runs = DiscoverRuns(root, "gpu-heap-activation-results.json", "GPU-HEAP-ACTIVATION")
        production_runs = DiscoverRuns(root, "production-results.json", "GPU-HEAP-PRODUCTION")
        Require(lifetime_runs, "no GPU-HEAP-LIFETIME runs found")
        Require(activation_runs, "no GPU-HEAP-ACTIVATION runs found")
        if not args.partial_life_act:
            Require(production_runs, "no GPU-HEAP-PRODUCTION runs found")

        selected_runs = lifetime_runs + activation_runs
        if not args.partial_life_act:
            selected_runs += production_runs
        all_runs = [item[1] for item in selected_runs]
        exe_hashes = {item["executable_sha256"] for item in all_runs}
        engine_hashes = {item["engine_sha256"] for item in all_runs}
        git_shas = {item["git_sha"] for item in all_runs}
        gpu_inventories = {json.dumps(item["gpu_inventory"], sort_keys=True) for item in all_runs}
        windows_versions = {json.dumps(item["windows"], sort_keys=True) for item in all_runs}
        Require(len(engine_hashes) == 1, "M4 native cases do not share one Engine DLL SHA")
        Require(len(git_shas) == 1, "M4 native cases were not produced from one source GitSHA")
        Require(len(gpu_inventories) == 1 and len(windows_versions) == 1,
                "M4 native cases do not share one host/GPU inventory")
        gbv_coverage = {
            "lifetime": sum(1 for _, runtime, _ in lifetime_runs if runtime["gbv"]),
            "activation": sum(1 for _, runtime, _ in activation_runs if runtime["gbv"]),
            "production": 0 if args.partial_life_act else sum(1 for _, runtime, _ in production_runs if runtime["gbv"]),
        }
        Require(any(not runtime["gbv"] for _, runtime, _ in lifetime_runs),
                "lifetime fixture has no non-GBV baseline run")
        Require(any(not runtime["gbv"] for _, runtime, _ in activation_runs),
                "activation fixture has no non-GBV baseline run")
        if not args.allow_missing_gbv:
            Require(gbv_coverage["lifetime"] > 0 and gbv_coverage["activation"] > 0,
                    "M4 requires both lifetime and activation GBV reports")

        lifetime_reports = [VerifyLifetime(directory, summary, runtime["seed"])
                            for directory, runtime, summary in lifetime_runs]
        activation_reports = [VerifyActivation(directory, summary, runtime["seed"])
                              for directory, runtime, summary in activation_runs]
        production_reports = []
        production_modes = {}
        if not args.partial_life_act:
            for directory, runtime, summary in production_runs:
                mode = summary.get("mode")
                Require(mode in ("committed-only", "placed-enabled"),
                        f"{directory}: unknown production allocation mode {mode!r}")
                production_modes.setdefault((mode, runtime["gbv"]), []).append((directory, runtime, summary))
                production_reports.append(VerifyProduction(directory, summary, mode, runtime["seed"]))
            Require(any(not run["gbv"] for _, run, _ in production_modes.get(("committed-only", False), [])),
                    "production committed-only baseline is missing")
            Require(any(not run["gbv"] for _, run, _ in production_modes.get(("placed-enabled", False), [])),
                    "production placed-enabled run is missing")
        production_binary_pairs = {}
        for gbv in (False, True):
            committed = production_modes.get(("committed-only", gbv), [])
            placed = production_modes.get(("placed-enabled", gbv), [])
            if committed and placed:
                committed_exes = {run["executable_sha256"] for _, run, _ in committed}
                placed_exes = {run["executable_sha256"] for _, run, _ in placed}
                Require(committed_exes == placed_exes and len(committed_exes) == 1,
                        f"production committed/placed {('GBV' if gbv else 'normal')} pair uses different RhiValidation binaries")
                production_binary_pairs["gbv" if gbv else "normal"] = next(iter(committed_exes))

        report.update({
            "status": "PARTIAL_PASS" if args.partial_life_act else "PASS",
            "source_git_sha": next(iter(git_shas)),
            "binary_versions": {
                "rhi_validation_exe_sha256": sorted(exe_hashes),
                "engine_dll_sha256": next(iter(engine_hashes)),
                "production_pair_exe_sha256": production_binary_pairs,
            },
            "analysis_scope": "LIFE+ACT only; production pending" if args.partial_life_act else "LIFE+ACT+PRODUCTION",
            "runtime_case_count": len(all_runs),
            "runtime_cases": all_runs,
            "native_debug_error_rows": sum(item["debug_errors"] for item in all_runs),
            "complete_teardown_evidence_count": sum(1 for item in all_runs if item["complete_message_evidence"]),
            "gbv_coverage": gbv_coverage,
            "lifetime": lifetime_reports,
            "activation": activation_reports,
            "production": production_reports,
            "host_inventory": all_runs[0]["gpu_inventory"],
            "windows": all_runs[0]["windows"],
            "independent_payload_value_count": sum(item["independent_payload_values"] for item in
                                                   lifetime_reports + activation_reports + production_reports),
            "shape_payload_value_count": sum(
                (item["shape_validation"]["all_subresource_texels"] +
                 item["shape_validation"]["compute_mip_layer_depth_samples"])
                for item in production_reports
            ),
        })
    except (OSError, ValueError, KeyError, TypeError, AnalysisError, json.JSONDecodeError) as error:
        report["error"] = str(error)

    text = json.dumps(report, indent=2, sort_keys=True)
    print(text)
    output = args.output.resolve() if args.output else root / "m4-analysis.json"
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(text + "\n", encoding="utf-8")
    return 0 if report["status"] in ("PASS", "PARTIAL_PASS") else 1


if __name__ == "__main__":
    raise SystemExit(Main())
