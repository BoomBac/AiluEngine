"""Validate all RG/UAV captures against a CPU reference independent of resource/state tracking."""
import csv
import json
import struct
import sys
from pathlib import Path
import math

# Keep task artifacts out of the checkout when dispatching to case-specific analyzers.
sys.dont_write_bytecode = True


def AnalyzeBaseline(directory, result):
    case = result["case_id"]
    failures = []
    if result["validation"]["errors"]:
        failures.append("D3D12 Error/Corruption")
    if case == "BASE-01":
        rows = list(csv.DictReader((directory / "submission.csv").open()))
        if len(rows) != result["iterations"] * 2 + 1 or {int(row["split"]) for row in rows} != {0, 1, 2}:
            failures.append("Missing combined/split/COPY queue variants")
        previous = 0
        for row in rows:
            first, last, completed = (int(row[key]) for key in ("first_fence", "last_fence", "completed"))
            if not (last > previous and completed >= last and int(row["words_checked"]) == 64):
                failures.append("Submission payload/Fence assertion mismatch")
            if int(row["split"]) and not (0 < first < last):
                failures.append("Split/cross-queue Fence was not monotonic")
            previous = last
    elif case in ("BASE-02", "BASE-03"):
        rows = list(csv.DictReader((directory / "barriers.csv").open()))
        mismatches = [row for row in rows if row["matches"] != "1"]
        if not rows:
            failures.append("Empty Barrier oracle trace")
        if case == "BASE-02":
            if mismatches or not {"0", "1", "2", "3"}.issubset({row["subresource"] for row in rows}):
                failures.append("Subresource oracle/queue commit mismatch")
        elif result["status"] == "EXPECTED_FAIL":
            actual = {(row["phase"], int(row["oracle_before"]), int(row["emitted_before"])) for row in mismatches}
            if actual != {("commit", 2755, 128), ("queue", 2755, 128)} or len(mismatches) != 2:
                failures.append("Failure differed from the known GenericRead narrowing sequence")
        elif mismatches:
            failures.append("Unexpected state oracle failure")
    elif case in ("BASE-04", "BASE-05"):
        finding = json.loads((directory / "finding.json").read_text())
        events = list(csv.DictReader((directory / "descriptor-events.csv").open()))
        if events and "begin" in events[0]:
            if not all(int(row["end"]) == int(row["begin"]) + 1 for row in events):
                failures.append("Descriptor span size mismatch")
            submitted = [row for row in events if row["phase"] == "submitted" and row["owner"] == "A"]
            recording = [row for row in events if row["phase"] == "recording-owned" and row["owner"] == "B"]
            allocations = [row for row in events if row["owner"] == "allocator"]
            if len(submitted) != 1 or len(recording) != 1 or not allocations:
                failures.append("Missing submitted/recording-owned descriptor reservations")
            elif not all(int(row["completed"]) < int(row["submitted"]) for row in submitted + recording + allocations):
                failures.append("Descriptor reservation interval was not in flight")
        if not (finding["first_iteration"] == 0 and finding["seed"] == result["seed"]
                and finding["blocked_completed"] < finding["submitted"] <= finding["readback_fence"]
                and finding["end"] == finding["begin"] + 1):
            failures.append("Descriptor risk probe did not establish an in-flight interval")
        if result["status"] == "EXPECTED_FAIL":
            if not (finding["overlap"] and finding["observed_a"] == finding["observed_b"] == finding["seed"] + 100):
                failures.append("Missing deterministic GPU replacement-data evidence")
            if case == "BASE-04":
                if not (finding["ring_capacity"] == 4 and finding["observed_uav_a"] == finding["seed"] + 100
                        and finding["observed_uav_b"] == finding["sentinel"]):
                    failures.append("Ring overwrite/UAV control differed")
            elif not (finding["old_srv"] == finding["new_srv"] and finding["old_uav"] == finding["new_uav"]
                      and finding["observed_uav_a"] == finding["sentinel"] and finding["observed_uav_b"] == finding["seed"] + 100):
                failures.append("Bindless SRV/UAV reuse/write-target evidence differed")
        elif finding["overlap"]:
            failures.append("Unsafe overlap was reported as PASS")
    elif case in ("BASE-06", "BASE-07"):
        rows = list(csv.DictReader((directory / "churn.csv").open()))
        if not rows or int(rows[-1]["created"]) != result["iterations"]:
            failures.append("Missing resource-churn iterations")
        for row in rows:
            if not 1 <= int(row["active_resources"]) <= 16 or int(row["peak_entries"]) < int(row["state_entries"]):
                failures.append("Active resource or peak counter mismatch")
        if case == "BASE-07":
            samples = list(csv.DictReader((directory / "submit-samples.csv").open()))
            groups = {(int(row["history_resources"]), int(row["touched"])) for row in samples}
            expected = {(history, touched) for history in (1000, 10000) if history <= result["iterations"] for touched in (1, 4)}
            if groups != expected or len(samples) != len(expected) * 100:
                failures.append("Missing fixed-touched submit samples/warmup removal")
            for row in samples:
                if (not 0 <= int(row["sample"]) < 100 or int(row["completed"]) < int(row["submitted"])
                        or not all(math.isfinite(float(row[key])) and float(row[key]) >= 0 for key in ("submit_cpu_ms", "resolve_cpu_ms"))):
                    failures.append("Invalid submit CPU/Fence sample")
            names = json.loads((directory / "thread-name-lookup.json").read_text())
            if names != dict(workers=8, lookups=160000, failures=0):
                failures.append("Thread-name concurrency regression failed")
    elif case == "BASE-08":
        rows = list(csv.DictReader((directory / "async-resize.csv").open()))
        if len(rows) != result["iterations"]:
            failures.append("Missing async resize iterations")
        previous_size = None
        for index, row in enumerate(rows):
            old = int(row["old_width"]), int(row["old_height"])
            new = int(row["new_width"]), int(row["new_height"])
            if not (int(row["iteration"]) == index and int(row["blocked_completed"]) < int(row["submitted"]) <= int(row["completed"])
                    and int(row["pixels_checked"]) == old[0] * old[1] and new == ((127, 65) if index % 2 else (63, 33))):
                failures.append("Async resize/readback/Fence mismatch")
            if previous_size is not None and old != previous_size:
                failures.append("Resize dimensions were not continuous")
            previous_size = new
    else:
        failures.append("Unknown baseline case")
    if result["status"] not in ("PASS", "EXPECTED_FAIL", "BASELINE"):
        failures.append("Runtime failed")
    status = "FAIL" if failures else result["status"]
    analysis = dict(case_id=case, status=status, failures=failures)
    (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
    print(json.dumps(analysis))
    return 1 if failures else 3 if status == "EXPECTED_FAIL" else 0


def Analyze(directory):
    result = json.loads((directory / "result.json").read_text())
    if result["case_id"] == "TEXTURE-CPU":
        summary = json.loads((directory / "texture-cpu-summary.json").read_text())
        rows = list(csv.DictReader((directory / "texture-cpu-readback.csv").open()))
        failures = []
        expected = {("volume-single", 0): (3, 9, 5, 540)}
        for mip in range(4):
            width, height, depth = max(1, 3 >> mip), max(1, 9 >> mip), max(1, 5 >> mip)
            expected["volume-full", mip] = width, height, depth, width * height * depth * 4
        for face in range(6):
            for mip in range(3):
                width = 4 >> mip
                expected["cube", face * 3 + mip] = width, width, 1, width * width * 4
        expected["artifact-partial", 0] = 8, 8, 1, 256
        expected["artifact-partial", 1] = 4, 4, 1, 64
        if result["status"] != "PASS" or result["validation"]["errors"] or summary["status"] != "PASS":
            failures.append("Runtime or D3D12 validation failed")
        if (summary["color_formats"] != 10 or summary["rejections"] < 60 or summary["checks"] < 553
                or summary["volume_mips"] != 5 or summary["cube_subresources"] != 18 or summary["partial_artifact_mips"] != 2):
            failures.append("Missing CPU channel/boundary rejection, non-cubic volume, cube face or exact partial-mip coverage")
        if len(rows) != len(expected) or {(row["kind"], int(row["subresource"])) for row in rows} != set(expected):
            failures.append("Missing, duplicated or unexpected independently checked GPU subresources")
        previous_fence = 0
        placed_end = 0
        previous_kind = None
        for row in rows:
            key = row["kind"], int(row["subresource"])
            dimensions = tuple(int(row[field]) for field in ("width", "height", "depth", "bytes"))
            if row["result"] != "PASS" or expected.get(key) != dimensions:
                failures.append(f"{key}: original dimensions/bytes or independent payload comparison differs")
            submitted, completed = int(row["submitted"]), int(row["completed"])
            if submitted < previous_fence or submitted <= 0 or completed < submitted:
                failures.append(f"{key}: payload was not submitted and complete before mapping")
            if row["kind"] != previous_kind:
                if submitted <= previous_fence:
                    failures.append(f"{key}: separate resource readback did not advance the submission fence")
                placed_end = 0
            offset, row_pitch = int(row["placed_offset"]), int(row["row_pitch"])
            if offset < placed_end or offset % 512 != 0 or row_pitch % 256 != 0 or row_pitch < dimensions[0] * 4:
                failures.append(f"{key}: backend placed footprint overlaps or violates row/subresource alignment")
            placed_end = offset + row_pitch * dimensions[1] * dimensions[2]
            previous_fence, previous_kind = submitted, row["kind"]
        analysis = dict(case_id="TEXTURE-CPU", status="FAIL" if failures else "PASS", checks=summary["checks"],
                        color_formats=summary["color_formats"], rejections=summary["rejections"], subresources=len(rows),
                        independent_payload_bytes=sum(value[3] for value in expected.values()), failures=failures)
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 1 if failures else 0
    if result["case_id"] == "TEXTURE-INTEGRATION":
        summary = json.loads((directory / "texture-integration-summary.json").read_text())
        rows = list(csv.DictReader((directory / "texture-integration-observations.csv").open()))
        failures = []
        expected_sizes = ((63, 33), (127, 65), (63, 33))
        expected_pixels = sum(((width + 1) // 2) * ((height + 3) // 4) + 5 * 3 for width, height in expected_sizes)
        if result["status"] != "PASS" or result["validation"]["errors"] or summary["status"] != "PASS":
            failures.append("Runtime or D3D12 validation failed")
        if (len(rows) != 3 or summary["resize_frames"] != 3 or summary["external_import_frames"] != 3
                or summary["swapchain_import_frames"] != 3 or summary["checks"] <= expected_pixels):
            failures.append("Missing resize/import frames, adapter assertions or complete per-pixel float4 checks")
        if summary.get("readback") != "all float4 pixels match independent clear oracle":
            failures.append("Missing full-image independent clear/readback oracle")
        previous_submitted = previous_completed = 0
        for index, row in enumerate(rows):
            width, height = int(row["viewport_width"]), int(row["viewport_height"])
            relative = int(row["relative_width"]), int(row["relative_height"])
            if (index >= len(expected_sizes) or int(row["iteration"]) != index or (width, height) != expected_sizes[index]
                    or relative != ((width + 1) // 2, (height + 3) // 4)):
                failures.append(f"Frame {index}: viewport, iteration or relative ceil dimensions mismatch")
            transient_id, external_id = int(row["transient_id"]), int(row["external_id"])
            if transient_id <= 0 or external_id <= 0 or transient_id == external_id:
                failures.append(f"Frame {index}: external owner and active transient allocation alias")
            submitted, completed = int(row["submitted"]), int(row["completed"])
            if submitted <= previous_submitted or submitted <= previous_completed or completed < submitted:
                failures.append(f"Frame {index}: submitted/completed Fence sequence is invalid")
            previous_submitted, previous_completed = submitted, completed
        analysis = dict(case_id="TEXTURE-INTEGRATION", status="FAIL" if failures else "PASS", checks=summary["checks"],
                        resize_frames=len(rows), float4_pixels_checked=expected_pixels,
                        import_assertion="external owner/native identity survives EndFrame; swapchain owner requests PRESENT",
                        state_validation="D3D12 debug/GBV errors in runtime result; no direct native state introspection", failures=failures)
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 1 if failures else 0
    if result["case_id"] == "TEXTURE-POOL":
        summary = json.loads((directory / "texture-pool-summary.json").read_text())
        failures = []
        if result["status"] != "PASS" or result["validation"]["errors"] or summary["status"] != "PASS":
            failures.append("Runtime or D3D12 validation failed")
        if summary["checks"] < 40 or summary["forced_hash"] != 17:
            failures.append("Missing collision, expansion, attachment or lease checks")
        if (summary["collision_first"] == summary["collision_second"] or summary["attachment_reused"] <= 0
                or summary["frame"] <= 0):
            failures.append("Physical collision identities or reused attachment are invalid")
        if not 0 <= summary["blocked_completed"] < summary["submitted"] <= summary["completed"]:
            failures.append("Missing incomplete-to-completed production fence interval")
        analysis = dict(case_id="TEXTURE-POOL", status="FAIL" if failures else "PASS", checks=summary["checks"],
                        submitted=summary["submitted"], blocked_completed=summary["blocked_completed"], completed=summary["completed"],
                        failures=failures)
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 1 if failures else 0
    if result["case_id"] == "FORMAT-LEGACY":
        rows = list(csv.DictReader((directory / "legacy-format-gpu.csv").open()))
        failures = []
        artifacts = [row for row in rows if row["kind"] == "artifact"]
        ordinary = [row for row in rows if row["kind"] == "ordinary"]
        depth = [row for row in rows if row["kind"] == "depth"]
        negative = [row for row in rows if row["kind"] == "negative"]
        expected_formats = {28, 29, 10, 41, 71, 72, 77, 83, 95, 96, 98, 99}
        if (len(artifacts) != 13 or {int(row["legacy_format"]) for row in artifacts} != expected_formats
                or sum(int(row["mips"]) for row in artifacts) != 55):
            failures.append("Missing legacy artifact format/mip/readback coverage")
        if len(depth) != 4 or {int(row["legacy_format"]) for row in depth} != {55, 45, 40, 20}:
            failures.append("Missing production depth resources/DSVs")
        if (len(ordinary) != 4 or {int(row["legacy_format"]) for row in ordinary} != {49, 50, 51, 52}
                or any(int(row["mips"]) != 1 or int(row["bytes"]) != 70 for row in ordinary)):
            failures.append("Missing ordinary RG8 allocation/upload/readback regression")
        if len(negative) != 5 or any(row["result"] != "PASS" for row in rows):
            failures.append("Missing production rejection or failed payload assertion")
        if any(int(row["fence"]) <= 0 or int(row["bytes"]) <= 0 for row in artifacts + ordinary):
            failures.append("Missing submitted legacy readback/payload")
        accounting = list(csv.DictReader((directory / "format-rejection-accounting.csv").open()))
        staged_rejection = bool(accounting) and all("rejection_stage" in row for row in accounting)
        recreated = [row for row in rows if row["kind"] == "recreate-negative"]
        if staged_rejection and (len(recreated) != 4 or {int(row["legacy_format"]) for row in recreated} != {49, 50, 51, 52}
                or any(row["result"] != "PASS" or row["rejection_stage"] != "recreate" or int(row["bytes"]) != 70
                       or int(row["fence"]) <= 0 for row in recreated)):
            failures.append("Missing live RG8 invalid-ReCreate preservation coverage")
        expected_accounting = {(0, "sampled"): 0 if staged_rejection else 4, (27, "sampled"): 0 if staged_rejection else 4, (29, "storage"): 64,
                               (71, "storage"): 4, (71, "attachment"): 4}
        if len(accounting) != 5 or {(int(row["format"]), row["usage"]) for row in accounting} != set(expected_accounting):
            failures.append("Missing rejected-format base bookkeeping coverage")
        for row in accounting:
            expected = expected_accounting.get((int(row["format"]), row["usage"]))
            if int(row["after"]) - int(row["before"]) != expected or int(row["expected_delta"]) != expected:
                failures.append("Rejected-format base bookkeeping delta mismatch")
            if staged_rejection:
                expected_stage = "constructor" if int(row["format"]) in (0, 27) else "factory" if row["usage"] == "attachment" else "upload"
                if row["rejection_stage"] != expected_stage:
                    failures.append("Rejected-format creation stage mismatch")
        if result["status"] != "PASS" or result["validation"]["errors"]:
            failures.append("Runtime/native validation failed")
        analysis = dict(status="FAIL" if failures else "PASS", artifact_uploads=len(artifacts), ordinary_uploads=len(ordinary),
                        artifact_mip_readbacks=sum(int(row["mips"]) for row in artifacts),
                        ordinary_mip_readbacks=sum(int(row["mips"]) for row in ordinary),
                        mip_readbacks=sum(int(row["mips"]) for row in artifacts + ordinary),
                        depth_resources=len(depth), rejected_creates=len(negative), rejection_accounting_checks=len(accounting),
                        invalid_recreates_preserved=len(recreated), failures=failures)
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 1 if failures else 0
    if result["case_id"] in ("CMD-WORKER", "CMD-POSTSUBMIT", "CMD-RESIZE-STOP"):
        from AnalyzeRhiCommandPacket import Analyze as AnalyzeCommandPacket
        return AnalyzeCommandPacket(directory)
    if result["case_id"] == "DESC-IMGUI":
        oracle = json.loads((directory / "imgui-oracle.json").read_text())
        rows = list(csv.DictReader((directory / "imgui-descriptors.csv").open()))
        valid = (result["status"] == oracle["status"] == "PASS" and not result["validation"]["errors"]
                 and oracle["rounds"] == len(rows) == 3 and oracle["pixels_checked"] == 432
                 and oracle["platform_windows"] > 0 and oracle["format"] in (10, 28))
        for index, row in enumerate(rows):
            valid &= (int(row["round"]) == index and int(row["handle"]) > 0 and int(row["ring_before"]) >= 1
                      and int(row["ring_after"]) == 0 and int(row["owners_after"]) == 1
                      and int(row["pixels_checked"]) == (index + 1) * 144)
        analysis = dict(case_id="DESC-IMGUI", status="PASS" if valid else "FAIL", pixels_checked=oracle["pixels_checked"],
                        platform_window_visits=oracle["platform_windows"], assertion="Released Texture2D / replaced RenderTexture still render original red pixels")
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 0 if valid else 1
    if result["case_id"] == "DESC-WORKER":
        rows = list(csv.DictReader((directory / "worker-stop.csv").open()))
        valid = result["status"] == "PASS" and not result["validation"]["errors"] and len(rows) == result["iterations"]
        for row in rows:
            valid &= (int(row["entered"]) == 6 and int(row["before_used"]) >= 1
                      and int(row["before_owners"]) >= int(row["after_owners"]) + 6
                      and int(row["after_used"]) == 0 and int(row["after_owners"]) == 1
                      and int(row["canceled_delta"]) >= 6 and int(row["submitted_delta"]) == 0
                      and 0 <= float(row["stop_ms"]) < 5000)
        analysis = dict(case_id="DESC-WORKER", status="PASS" if valid else "FAIL", cycles=len(rows),
                        assertion="Six actual JobSystem recordings canceled per Stop; no submission or leaked ring space; one current producer remains")
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 0 if valid else 1
    if result["case_id"] == "DESC-BINDLESS":
        failures = []
        if result["status"] != "PASS" or result["validation"]["errors"]:
            failures.append("Runtime or D3D12 validation failed")
        limits = json.loads((directory / "bindless-limits.json").read_text())
        if limits != dict(status="PASS", srv_capacity=65536, uav_capacity=16384, rejected=6):
            failures.append("Full bindless regions or negative API cases were not covered")
        rename = json.loads((directory / "resource-rename.json").read_text())
        if result.get("descriptor_rename_exhaustion"):
            exhausted = json.loads((directory / "rename-exhaustion.json").read_text())
            if not (exhausted["status"] == "PASS" and exhausted["rejected"] and exhausted["index_after_failure"] == -1
                    and exhausted["filled"] > 0 and exhausted["active_before"] == exhausted["active_after"]
                    and not exhausted["pending_after"]):
                failures.append("Failed production rename retained or leaked a retired bindless index")
        if not (rename["status"] == "PASS" and rename["old_buffer"] != rename["new_buffer"]
                and rename["old_texture"] != rename["new_texture"] and rename["blocked_completed"] < rename["submitted"] <= rename["completed"]
                and rename["values"] == [result["seed"], 0x3E800000, result["seed"], 0x3E800000]):
            failures.append("Production Buffer/Texture version or prepared-index readback mismatch")
        for name, first_owner in (("forward", "A"), ("reverse", "B")):
            finding = json.loads((directory / name / "finding.json").read_text())
            events = list(csv.DictReader((directory / name / "descriptor-events.csv").open()))
            submitted = [row for row in events if row["phase"] == "submitted"]
            if not (finding["observed_a"] == finding["observed_b"] == finding["observed_uav_a"] == result["seed"]
                    and finding["observed_uav_b"] == finding["sentinel"] and not finding["overlap"]
                    and finding["old_srv"] != finding["new_srv"] and finding["old_uav"] != finding["new_uav"]
                    and finding["rewrite_rejections"] == 2 and finding["blocked_completed"] < finding["submitted"] <= finding["readback_fence"]
                    and len(submitted) == 1 and submitted[0]["owner"] == first_owner):
                failures.append(f"{name}: bindless reuse/rewrite/GPU payload mismatch")
        rows = list(csv.DictReader((directory / "bindless-churn.csv").open()))
        if len(rows) != (result["iterations"] + 31) // 32 or int(rows[-1]["created"]) != result["iterations"]:
            failures.append("Texture churn was incomplete")
        for row in rows:
            if not (int(row["active"]) == int(row["pending"]) == int(row["recording_owners"]) == 0
                    and int(row["free"]) == 65536 and int(row["peak_pending"]) <= 32 and int(row["completed"]) >= int(row["submitted"])):
                failures.append("Texture slot conservation, bounded retention or Fence mismatch")
        analysis = dict(case_id="DESC-BINDLESS", status="FAIL" if failures else "PASS", failures=failures,
                        textures=result["iterations"], submissions=len(rows), pending_peak=max(int(row["peak_pending"]) for row in rows))
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 1 if failures else 0
    if result["case_id"] == "DESC-RING":
        failures = []
        if result["status"] != "PASS" or result["validation"]["errors"]:
            failures.append("Runtime or D3D12 validation failed")
        api = json.loads((directory / "ring-api.json").read_text())
        shared = result.get("descriptor_cache") == "shared"
        if not (api["status"] == "PASS" and api["capacity"] == api["peak"] == 8 and api["used"] == api["owners"] == 0
                and api["overflow"] == api["submitted"] == 1 and api["canceled"] >= 4 and api["retired"] >= 6):
            failures.append("Actual allocator ownership/cancel/cache counters differ")
        for name, submitted_owner, recording_owner in (("forward", "A", "B"), ("reverse", "B", "A")):
            finding = json.loads((directory / name / "finding.json").read_text())
            if not (finding["seed"] == result["seed"] == finding["observed_a"] == finding["observed_b"] == finding["observed_uav_a"]
                    and finding["observed_uav_b"] == finding["sentinel"] and finding["capacity_failures"] == (1 if shared else 2)
                    and not finding["overlap"] and finding["blocked_completed"] < finding["submitted"] <= finding["readback_fence"]):
                failures.append(f"{name}: unique GPU payload/capacity/Fence mismatch")
            events = list(csv.DictReader((directory / name / "descriptor-events.csv").open()))
            submitted = [row for row in events if row["phase"] == "submitted"]
            recording = [row for row in events if row["phase"] == "recording-owned" and int(row["sequence"]) == 3]
            allocations = [row for row in events if row["phase"] == "ring-allocate"]
            rejected = [row for row in events if row["phase"] == "capacity-exceeded-protected"]
            if not (len(submitted) == len(recording) == 1 and len(allocations) == (3 if shared else 2) and len(rejected) == (1 if shared else 2)
                    and submitted[0]["owner"] == submitted_owner and recording[0]["owner"] == recording_owner):
                failures.append(f"{name}: incomplete owner/overflow trace")
            protected = {int(row["begin"]) for row in submitted + recording}
            if len(protected) != (1 if shared else 2) or any(int(row["begin"]) in protected for row in allocations):
                failures.append(f"{name}: descriptor interval overlapped a live user")
        analysis = dict(case_id="DESC-RING", status="FAIL" if failures else "PASS", failures=failures, allocator=api)
        full_capacity = directory / "ring-full-capacity.json"
        if full_capacity.exists():
            full = json.loads(full_capacity.read_text())
            if full != dict(status="PASS", capacity=49151, overflow=1, used_after_cancel=0):
                failures.append("Real MainHeap ring capacity/cancel mismatch")
                analysis["status"] = "FAIL"
            analysis["full_capacity"] = full
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 1 if failures else 0
    if result["case_id"].startswith("BASE-"):
        return AnalyzeBaseline(directory, result)
    if result["case_id"] == "FRAME-POOL":
        rows = list(csv.DictReader((directory / "pool-observations.csv").open()))
        valid = (result["status"] == "PASS" and not result["validation"]["errors"] and len(rows) == result["iterations"])
        for index, row in enumerate(rows):
            valid &= (int(row["iteration"]) == index and int(row["blocked_completed"]) < int(row["submitted"])
                      <= int(row["retired_completed"]))
            for resource in ("buffer", "texture"):
                valid &= row[f"old_{resource}"] != row[f"new_{resource}"] and row[f"old_{resource}"] == row[f"reused_{resource}"]
        analysis = dict(status="PASS" if valid else "FAIL", iterations=len(rows),
                        assertion="No reuse while fence is pending; exact resource reuse after completion; GPU buffer data checked by runtime")
        (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
        print(json.dumps(analysis))
        return 0 if valid else 1
    rows = list(csv.DictReader((directory / "observations.csv").open()))
    failures = []
    max_error = 0.0
    last_fence = 0
    for index, row in enumerate(rows):
        width, height, seed = (int(row[key]) for key in ("width", "height", "seed"))
        manifests = list((directory / f"frame_{index:04}").glob("session_*/capture.json"))
        if len(manifests) != 1:
            failures.append(f"Frame {index}: expected one manifest")
            continue
        manifest = json.loads(manifests[0].read_text())
        frames = manifest["frames"]
        if (manifest["state"] != "completed" or manifest["format"] != 2 or len(frames) != 1
                or manifest["width"] != width or manifest["height"] != height
                or manifest["mip_count"] != 1 or manifest["array_size"] != 1
                or frames[0]["capture_index"] != 0 or frames[0]["engine_frame"] != index):
            failures.append(f"Frame {index}: invalid capture metadata")
            continue
        data = (manifests[0].parent / frames[0]["file"]).read_bytes()
        # DirectXTex may encode RGBA32F as legacy D3DFMT_A32B32G32R32F (116), or as a DX10 header.
        fourcc = data[84:88]
        header_size = 148 if fourcc == b"DX10" else 128
        valid_format = (fourcc == struct.pack("<I", 116) or
                        (fourcc == b"DX10" and len(data) >= 148 and struct.unpack_from("<I", data, 128)[0] == 2))
        if (data[:4] != b"DDS " or not valid_format or len(data) != header_size + width * height * 16
                or struct.unpack_from("<2I", data, 12) != (height, width)):
            failures.append(f"Frame {index}: invalid DDS size/header")
            continue
        for pixel, actual in enumerate(struct.iter_unpack("<4f", data[header_size:])):
            x, y = pixel % width, pixel // width
            expected = ((x + 1) / 128, (y + 1) * 3 / 256, ((seed % 251 + index) % 251) / 64, 1.0)
            error = max(abs(a - b) for a, b in zip(actual, expected))
            if not all(a == b for a, b in zip(actual, expected)):
                failures.append(f"Frame {index} pixel ({x},{y}): {actual} != {expected}")
                break
            max_error = max(max_error, error)
        submitted, completed = int(row["submitted"]), int(row["completed"])
        if submitted <= last_fence or completed < submitted or int(row["passes"]) != 3 or int(row["iteration"]) != index:
            failures.append(f"Frame {index}: fence/pass/iteration mismatch")
        if int(row["engine_frame"]) != index:
            failures.append(f"Frame {index}: unexpected engine frame gap")
        if row["source_id"] == row["output_id"]:
            failures.append(f"Frame {index}: active resources alias")
        alternate = result["case_id"] == "RESIZE-CHURN" and (index + result["seed"]) % 2 != 0
        if seed != result["seed"] or (width, height) != ((127, 65) if alternate else (63, 33)):
            failures.append(f"Frame {index}: requested seed/dimensions mismatch")
        last_fence = submitted
    if result["status"] != "PASS" or result["validation"]["errors"] or len(rows) != result["iterations"]:
        failures.append("Runtime result, debug errors, or observation count failed")
    sizes = {(int(row["width"]), int(row["height"])) for row in rows}
    if result["case_id"] == "RESIZE-CHURN" and len(sizes) != 2:
        failures.append("Resize did not exercise both dimensions")
    analysis = dict(status="FAIL" if failures else "PASS", frames=len(rows), sizes=sorted(sizes),
                    max_abs_error=max_error, failures=failures)
    (directory / "numeric_analysis.json").write_text(json.dumps(analysis, indent=2))
    print(json.dumps(analysis))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(Analyze(Path(sys.argv[1])))
