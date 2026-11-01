"""Check packet lifetime, real GPU submission order, and native Fence gate evidence."""
import csv
import json
import math
from pathlib import Path


def Analyze(directory):
    directory = Path(directory)
    result = json.loads((directory / "result.json").read_text())
    failures = []
    if result["case_id"] == "CMD-RESIZE-STOP":
        if result["status"] != "PASS" or result["validation"]["errors"]:
            failures.append("Resize/Stop runtime or D3D12 validation failure")
        rows = list(csv.DictReader((directory / "command-resize-stop.csv").open()))
        if len(rows) != result["iterations"]:
            failures.append("Missing combined Resize/Stop cycles")
        dimensions = {}
        previous = None
        for index, row in enumerate(rows):
            old = int(row["old_width"]), int(row["old_height"])
            new = int(row["new_width"]), int(row["new_height"])
            submitted = int(row["submitted"])
            if not (int(row["iteration"]) == index and new == ((127, 65) if index % 2 else (63, 33))
                    and int(row["stop_completed"]) < submitted and int(row["release_completed"]) < submitted <= int(row["resize_completed"])
                    and int(row["entered"]) == 6 and int(row["destroyed"]) == 7 and int(row["queued_executed"]) == 0
                    and int(row["pinned_at_stop"]) == 1 and int(row["ready_at_release"]) == 0
                    and int(row["pixels_checked"]) == old[0] * old[1]):
                failures.append("Combined Worker Stop/Fence/backbuffer resize assertion mismatch")
            if previous is not None and old != previous:
                failures.append("Backbuffer resize dimensions were not continuous")
            previous = new
            dimensions[index] = old
        pixels = list(csv.DictReader((directory / "command-resize-pixels.csv").open()))
        observed = set()
        for pixel in pixels:
            iteration, x, y = (int(pixel[key]) for key in ("iteration", "x", "y"))
            key = iteration, x, y
            width, height = dimensions.get(iteration, (0, 0))
            if key in observed or not (0 <= x < width and 0 <= y < height):
                failures.append("Repeated or out-of-range resized backbuffer pixel")
            observed.add(key)
            if [int(pixel[channel]) for channel in ("r", "g", "b", "a")] != [0x3400, 0x3800, 0x3A00, 0x3C00]:
                failures.append("Old backbuffer content changed across in-flight Worker Stop and resize")
        expected_pixels = sum(width * height for width, height in dimensions.values())
        if len(observed) != expected_pixels:
            failures.append("Missing old backbuffer readback pixels")
        analysis = dict(case_id="CMD-RESIZE-STOP", status="FAIL" if failures else "PASS", failures=failures,
                        iterations=len(rows), pixels_checked=len(observed),
                        assertion="Stop cancels six active and one queued Packet while native old-backbuffer copy remains Fence-pinned; pending resize waits then preserves readback")
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return int(bool(failures))
    if result["case_id"] == "CMD-POSTSUBMIT":
        postsubmit = json.loads((directory / "command-postsubmit.json").read_text())
        valid = (result["status"] == "PASS" and not result["validation"]["errors"] and postsubmit["rejected"] == 1
                 and postsubmit["stopped"] == 0 and postsubmit["blocked_completed"] < postsubmit["submitted"] <= postsubmit["completed"]
                 and postsubmit["all_published"] == postsubmit["all_pinned"] == 1 and postsubmit["callbacks"] == 3
                 and postsubmit["words_checked"] == 128 and postsubmit["healthy_retry"])
        analysis = dict(case_id="CMD-POSTSUBMIT", status="PASS" if valid else "FAIL", gpu_words_checked=128,
                        assertion="All list fences published before throwing callback; remaining callbacks run once and healthy queue remains usable")
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return int(not valid)
    if result["case_id"] != "CMD-WORKER" or result["status"] != "PASS" or result["validation"]["errors"]:
        failures.append("Runtime/D3D12 validation failed")
    iterations = result["iterations"]
    gpu_words = list(csv.DictReader((directory / "command-gpu-words.csv").open()))
    expected_keys = {(iteration, parallel, group, word) for iteration in range(iterations)
                     for parallel, groups in ((0, range(3)), (1, range(3)), (-1, (3,))) for group in groups for word in range(64)}
    actual_keys = set()
    for row in gpu_words:
        iteration, parallel, group, word = (int(row[key]) for key in ("iteration", "parallel", "group", "word"))
        key = iteration, parallel, group, word
        if key in actual_keys:
            failures.append("Duplicate GPU word")
        actual_keys.add(key)
        expected = (result["seed"] + iteration + word if parallel == -1 else
                    result["seed"] + iteration * 100 + (group - 1 if group else 3) * 10000 + word)
        expected &= 0xFFFFFFFF
        if int(row["observed"]) != expected:
            failures.append("GPU submission order/payload differs from independent Python chain oracle")
    if actual_keys != expected_keys:
        failures.append("Missing/unexpected GPU word range")
    ordering = list(csv.DictReader((directory / "command-ordering.csv").open()))
    if len(ordering) != iterations * 2:
        failures.append("Missing serial/parallel ordering cycles")
    timing = {False: [], True: []}
    for row_index, row in enumerate(ordering):
        parallel = row_index % 2 == 1
        expected = [2, 1, 0] if parallel else [0, 1, 2]
        if not (int(row["iteration"]) == row_index // 2 and int(row["parallel"]) == parallel
                and [int(row[f"completion_{index}"]) for index in range(3)] == expected
                and int(row["destroyed"]) == 3 and int(row["words_checked"]) == 192):
            failures.append("Parallel completion order/GPU chain/Packet owner mismatch")
        elapsed = float(row["record_ms"])
        if not math.isfinite(elapsed) or elapsed < 0:
            failures.append("Invalid recording timing")
        timing[parallel].append(elapsed)
    fences = list(csv.DictReader((directory / "command-native-fence.csv").open()))
    if len(fences) != iterations:
        failures.append("Missing native Fence cycles")
    for index, row in enumerate(fences):
        if not (int(row["iteration"]) == index and int(row["blocked_completed"]) < int(row["submitted"]) <= int(row["completed"])
                and int(row["old_native"]) != int(row["next_native"]) and int(row["tracked_before"]) == 1
                and int(row["tracked_after"]) == 0 and int(row["words_checked"]) == 64):
            failures.append("Native allocator/COM lifetime crossed incomplete Fence")
    stops = list(csv.DictReader((directory / "command-stop.csv").open()))
    if len(stops) != iterations:
        failures.append("Missing Worker Stop cycles")
    for index, row in enumerate(stops):
        if not (int(row["iteration"]) == index and int(row["entered"]) == 6 and int(row["destroyed_before"]) == 0
                and int(row["destroyed_after"]) == 8 and int(row["queued_executed"]) == int(row["early_destroy"]) == 0
                and int(row["submitted_delta"]) == 0 and 0 <= float(row["stop_ms"]) < 5000):
            failures.append("Worker Stop did not join active jobs and cancel unread Packets")
    exception = json.loads((directory / "command-exception.json").read_text())
    if not (exception["rejected"] == 1 and exception["entered"] == exception["destroyed"] == 3
            and exception["before_fence"] == exception["after_fence"] and exception["recovered"] == 1):
        failures.append("Recording exception failed to cancel the whole batch or permit healthy retry")
    completion = json.loads((directory / "command-job-completion.json").read_text())
    if completion != dict(entered_destructor=1, ready_before=0, teardown_finished=1, timeouts=0, abandoned_destroyed=1):
        failures.append("Job completion preceded capture teardown or abandoned frontend leaked callback")
    mutation = json.loads((directory / "command-mutation.json").read_text())
    if mutation != dict(rejected=1, clear_finished=1, recovered=True):
        failures.append("Overlapping frontend mutation was not rejected or failed to recover")
    borrow = json.loads((directory / "command-immediate-borrow.json").read_text())
    if borrow != dict(entered=1, clear_rejected=1, timeouts=0, constructed=1, destroyed_before_clear=0, destroyed_after_clear=1, recovered=True):
        failures.append("Immediate recording did not hold exclusive Packet borrow until callback finished")
    leases = list(csv.DictReader((directory / "command-temp-leases.csv").open()))
    if {row["case"] for row in leases} != {"frontend-destructor", "frontend-clear", "queued-stop", "immediate-exception"} or len(leases) != 4:
        failures.append("Missing TempRT lease cancel branches")
    for row in leases:
        if row.get("released_before_frame") != "1":
            failures.append("Canceled TempRT lease was retained until the completion wait")
        if row["old_handle"] != row["reused_handle"]:
            failures.append("Canceled TempRT lease was not reusable")
        if row["case"] == "immediate-exception" and not (int(row["recorded_native"]) > 0 and row["recorded_native"] == row["reused_native"]):
            failures.append("Immediate recording exception leaked native pool slot")
    frame_capture = json.loads((directory / "command-frame-capture.json").read_text())
    if frame_capture != dict(groups=4, dispatches=3, capture_callbacks=3, canceled_recording=1, abort_idle=1,
                             recovered_capture_callbacks=1, stale_writers=0, active_session=False):
        failures.append("FrameDebugger session/group/canceled writer lifetime mismatch")
    events = list(csv.DictReader((directory / "command-frame-events.csv").open()))
    by_id = {int(row["event"]): row for row in events}
    if len(by_id) != len(events) or sum(int(row["type"]) == 2 for row in events) != 4 or sum(int(row["type"]) == 7 for row in events) != 3:
        failures.append("FrameDebugger event identity/type coverage mismatch")
    for event in events:
        if int(event["type"]) != 2:
            parent = by_id.get(int(event["parent"]))
            if parent is None or int(parent["type"]) != 2 or parent["submission"] != event["submission"]:
                failures.append("FrameDebugger child event detached from its command group")
    percentiles = {}
    for parallel, samples in timing.items():
        if samples:
            samples.sort()
            percentiles["parallel" if parallel else "serial"] = {
                "samples": len(samples), "p50_ms": samples[(len(samples) - 1) // 2],
                "p95_ms": samples[math.ceil(len(samples) * .95) - 1]}
    analysis = dict(case_id="CMD-WORKER", status="FAIL" if failures else "PASS", failures=failures,
                    iterations=iterations, gpu_words_checked=iterations * 448,
                    recording=percentiles, timing_scope="Whole EndFrame CPU wall time, including JobSystem waits; not isolated per-Draw recording")
    (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
    print(json.dumps(analysis))
    return int(bool(failures))


if __name__ == "__main__":
    import sys
    sys.exit(Analyze(sys.argv[1]))
