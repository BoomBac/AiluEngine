"""Independently inspect M15 runtime evidence; never grant milestone acceptance."""
import argparse
import csv
import hashlib
import json
import math
import re
from pathlib import Path


def ReadJson(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest().upper()


def ExpectedSteps(group):
    if group == "cpu":
        return set(("public-header-dependencies packet-type-coverage buffer-hash buffer-pool texture-pool DescriptorLifetimeModelSmoke "
                    "GfxCommandLifetimeSmoke RhiFormatTypesSmoke RhiLegacyFormatSmoke RhiSamplerTypesSmoke RhiTextureTypesSmoke "
                    "RhiBufferTypesSmoke RhiBufferLegacySmoke RhiViewTypesSmoke RhiBindingTypesSmoke RhiPipelineTypesSmoke "
                    "RhiPipelineLegacySmoke RhiCommandTypesSmoke RhiStateMappingSmoke RhiDeviceCapsSmoke PsoKeySmoke PsoRecipeSmoke "
                    "PsoRuntimeLifecycleSmoke PsoKeySmokeReverse PsoRecipeCacheSmoke RhiTextureCreationLifetimeSmoke").split())
    if group == "native":
        cases = ("RhiFormatDx12Smoke RhiSamplerDx12Smoke RhiTextureDx12Smoke RhiBufferDx12Smoke RhiViewDx12Smoke "
                 "RhiPipelineNativeSmoke RhiCommandSyncNativeSmoke D3DDebugMessageCaptureSmoke").split()
        analyzers = set()
    elif group == "lifetime":
        cases, analyzers = ["STATE-LIFETIME", "RG-STATIC"], {"STATE-LIFETIME"}
    else:
        cases = ("BASE-01 BASE-02 BASE-03 BASE-04 BASE-05 BASE-06 BASE-07 BASE-08 RG-UAV RESIZE-CHURN FRAME-POOL DESC-RING DESC-BINDLESS "
                 "DESC-WORKER DESC-IMGUI STATE-CORRECTNESS STATE-OVERLAY STATE-SUBMIT-FAILURE RG-IMPORT CMD-WORKER CMD-POSTSUBMIT CMD-RESIZE-STOP "
                 "FORMAT-LEGACY TEXTURE-POOL TEXTURE-INTEGRATION TEXTURE-CPU BUFFER-READBACK BUFFER-POOL BUFFER-DYNAMIC VIEW-INTEGRATION "
                 "VIEW-MIPMAP BIND-INTEGRATION BIND-GRAPHICS-UAV BIND-LIBRARY DEVICE-INTEGRATION SKY-CUBEMAP COLOR-ONLY RG-CONTRACT BUSINESS-BRIDGE").split()
        analyzers = set(cases) - {"BUFFER-READBACK", "BUFFER-POOL", "BUFFER-DYNAMIC", "VIEW-INTEGRATION", "VIEW-MIPMAP", "DEVICE-INTEGRATION",
                                  "SKY-CUBEMAP", "COLOR-ONLY", "RG-CONTRACT", "BUSINESS-BRIDGE"}
    return {f"{case}-{mode}{suffix}" for mode in ("Debug", "GBV") for case in cases
            for suffix in (("", "-analysis") if case in analyzers else ("",))}


class Evidence:
    def __init__(self, engine, binary_archive=None):
        self._engine_hash = Digest(engine)
        self._failures, self._missing, self._reviews, self._separate, self._rows = [], [], [], set(), []
        self._binary_archive = binary_archive.resolve() if binary_archive is not None else None
        self._binary_evidence = []
        self._schema_observations = []

    def Check(self, condition, label):
        if not condition:
            self._failures.append(label)

    def ResolveBinary(self, original, expected_hash, label):
        verified = original if original.is_file() and Digest(original) == expected_hash else None
        if verified is None and self._binary_archive is not None and original.suffix.lower() == ".exe":
            candidate = self._binary_archive / original.name
            if candidate.resolve().is_relative_to(self._binary_archive) and candidate.is_file() and Digest(candidate) == expected_hash:
                verified = candidate
        self.Check(verified is not None, f"{label}: executable missing/hash differs (including exact-basename archive lookup)")
        if verified is not None:
            self._binary_evidence.append({"step": label, "original_path": str(original), "verified_path": str(verified),
                                          "sha256": expected_hash, "archived": verified != original})
        return str(verified) if verified is not None else None

    def Csv(self, directory, filename):
        with (directory / filename).open(encoding="utf-8-sig", newline="") as stream:
            rows = list(csv.DictReader(stream))
        self.Check(bool(rows) and all(None not in row for row in rows), f"{directory}: empty/malformed {filename}")
        return rows

    def Assertions(self, directory, json_name, csv_name, sequence=None, boolean=False, markers=False):
        detail = ReadJson(directory / json_name)
        status = detail.get("status", detail.get("result", "PASS" if detail.get("passed") is True else None))
        self.Check(status == "PASS" and not detail.get("failures"), f"{directory}: detail failed: {json_name}")
        rows = self.Csv(directory, csv_name)
        if markers:
            assertions, progress, open_case, completed_cases = [], [], None, []
            for row in rows:
                if row.get("result") in ("BEGIN", "END"):
                    progress.append(row)
                    self.Check(int(row["check"]) == len(assertions), f"{directory}: progress marker check counter")
                    if row["result"] == "BEGIN":
                        self.Check(open_case is None, f"{directory}: nested device boundary BEGIN")
                        open_case = (row["case"], len(assertions))
                    else:
                        self.Check(open_case is not None and open_case[0] == row["case"] and len(assertions) > open_case[1],
                                   f"{directory}: unmatched/empty device boundary END")
                        completed_cases.append(row["case"])
                        open_case = None
                else:
                    assertions.append(row)
            self.Check(open_case is None and len(completed_cases) == len(set(completed_cases)) == detail["texture_boundary_cases"] and
                       len(progress) == 2 * detail["texture_boundary_cases"], f"{directory}: device boundary progress inventory")
            self._schema_observations.append({"directory": str(directory), "file": csv_name, "raw_rows": len(rows),
                                              "assertion_rows": len(assertions), "progress_markers": progress})
            rows = assertions
        self.Check(isinstance(detail.get("checks"), int) and detail["checks"] > 0 and len(rows) == detail["checks"],
                   f"{directory}: assertion count differs: {csv_name}")
        self.Check(all(row.get("passed") == "1" if boolean else row.get("result") == "PASS" for row in rows),
                   f"{directory}: failed assertion in {csv_name}")
        if sequence:
            self.Check([int(row[sequence]) for row in rows] == list(range(1, len(rows) + 1)), f"{directory}: assertion sequence {sequence}")
        return detail, rows

    def CaseDetail(self, directory, case, runtime):
        specs = {
            "BUFFER-POOL": ("buffer-pool-summary.json", "buffer-pool-observations.csv", None),
            "BUFFER-DYNAMIC": ("buffer-dynamic.json", "buffer-dynamic.csv", "checks"),
            "BUFFER-READBACK": ("buffer-readback-summary.json", "buffer-readback.csv", "checks"),
            "VIEW-INTEGRATION": ("view-integration.json", "view-integration.csv", "check"),
            "DEVICE-INTEGRATION": ("device-integration.json", "device-integration.csv", "check"),
            "SKY-CUBEMAP": ("sky-cubemap.json", "sky-cubemap.csv", "check"),
            "COLOR-ONLY": ("color-only.json", "color-only.csv", "check"),
            "RG-CONTRACT": ("rendergraph-summary.json", "rendergraph-cases.csv", None),
            "BUSINESS-BRIDGE": ("business-bridge-summary.json", "business-bridge.csv", None),
        }
        if case == "RG-STATIC":
            self.Static(directory, runtime)
            return True
        if case == "VIEW-MIPMAP":
            self.Mipmap(directory)
            return True
        if case not in specs:
            return False
        json_name, csv_name, sequence = specs[case]
        detail, _ = self.Assertions(directory, json_name, csv_name, sequence, case == "RG-CONTRACT", case == "DEVICE-INTEGRATION")
        if case == "BUFFER-POOL":
            self.Check(detail["slot_wait_observed"] is True and 0 <= detail["blocked_completed"] < detail["submitted"] <=
                       detail["completed_on_slot_return"] and detail["forced_hash"] == 17 and detail["gpu_words"] == 64 and
                       detail["gpu_constant_byte"] == 165, f"{directory}: real buffer-pool Fence/payload")
        elif case == "BUFFER-DYNAMIC":
            self.Check(detail["gated_rebuilds"] == 2, f"{directory}: dynamic gated rebuilds")
        elif case == "BUFFER-READBACK":
            self.Check(detail["iterations"] == runtime["iterations"], f"{directory}: readback iteration count")
        elif case == "VIEW-INTEGRATION":
            self.Check(detail["threads_per_resource"] == 8 and detail["concurrent_hits_per_resource"] == 1024 and
                       detail["gated_recreates"] >= 3 and detail["gpu_cases"] >= 4 and detail["native_retired"] is True and
                       set(detail["coverage"]) == {f"VIEW-{index:02}" for index in range(9, 13)}, f"{directory}: View concurrency/Fence coverage")
        elif case == "DEVICE-INTEGRATION":
            windows = self.Csv(directory, "device-windows.csv")
            count = max(runtime["iterations"], 16) + 2
            self.Check(len(windows) == detail["window_cycles"] == count and detail["resizes"] == 2 * count,
                       f"{directory}: multiwindow/resize count")
            self.Check([int(row["iteration"]) for row in windows] == list(range(count)) and all(
                int(row["registered"]) == int(row["unregistered"]) + 2 and int(row["completed"]) >= int(row["submitted"])
                for row in windows), f"{directory}: multiwindow registry/Fence oracle")
            self.Check(detail["handle_final"] <= detail["handle_baseline"] + 4 and detail["handle_peak"] <= detail["handle_baseline"] + 4,
                       f"{directory}: window handle working set")
            self._reviews.append({"directory": str(directory), "scope": "Hidden window fixture; actual Editor focus/capture remains separate."})
        elif case == "RG-CONTRACT":
            self.Check(detail["gpu_subresources"] == 12 and detail["exact_updated_subresources"] == 1 and detail["immediate_interleave"] is True,
                       f"{directory}: RG selected-subresource/interleave coverage")
        elif case == "BUSINESS-BRIDGE":
            self.Business(directory, detail)
        elif case == "SKY-CUBEMAP":
            pixels = self.Csv(directory, "sky-cubemap-pixels.csv")
            routes = {"legacy-initial", "rendergraph-initial", "legacy-reordered", "rendergraph-reordered", "legacy-color-fallback", "rendergraph-color-fallback"}
            points = {(8, 8), (4, 4), (12, 4), (4, 12), (12, 12)}
            expected = {(route, face, x, y) for route in routes for face in range(6) for x, y in points}
            actual = {(row["route"], int(row["face"]), int(row["x"]), int(row["y"])) for row in pixels}
            self.Check(detail["source_runs"] == 6 and detail["faces_checked"] == 36 and
                       len(pixels) == detail["pixels_checked"] == len(expected) and actual == expected and
                       all(int(row["packed_r11g11b10"]) == ((15 << 6) << 11) for row in pixels), f"{directory}: dedicated sky source pixels")
            self._reviews.append({"directory": str(directory), "scope": "Source-cubemap oracle only; filter pixel and Editor visual acceptance are explicitly false."})
        elif case == "COLOR-ONLY":
            self.Check(detail["color_only_pipelines"] > 0 and detail["depth_required_pipelines"] == detail["missing_depth_rejections"] > 0,
                       f"{directory}: color/depth pipeline creation and rejection coverage")
            cloud, _ = self.Assertions(directory, "cloud-composite.json", "cloud-composite.csv", "check")
            pixels = self.Csv(directory, "cloud-composite-pixels.csv")
            expected = {(x, y, channel) for y in range(4) for x in range(4) for channel in range(3)}
            self.Check(len(pixels) == cloud["rgb_values_checked"] == 48 and
                       {(int(row["x"]), int(row["y"]), int(row["channel"])) for row in pixels} == expected and
                       all(math.isfinite(float(row["actual"])) and abs(float(row["actual"]) - float(row["expected"])) <= 1e-6 for row in pixels),
                       f"{directory}: cloud composite RGB pixels")
            self.Check(cloud["pixels_checked"] == 16 and cloud["foreground_pixels"] == cloud["sky_pixels"] == 8 and
                       cloud["production_shader"] is True and cloud["full_cloud_feature_acceptance"] is False,
                       f"{directory}: cloud composite scope")
            self._reviews.append({"directory": str(directory), "scope": "Composite fixture is not full Cloud signal-quality acceptance or Editor visual acceptance."})
        return True

    def Business(self, directory, detail):
        self.Check(detail["hot_publications"] == detail["inflight_replacements"] == 2 and detail["gpu_cases"] == 6 and
                   detail["volume_words"] == detail["legacy_volume_words"] == 4 and detail["raster_channels"] == 256,
                   f"{directory}: publication/volume/raster coverage")
        for filename in ("business-volume-samples.csv", "business-legacy-volume-samples.csv"):
            rows = self.Csv(directory, filename)
            self.Check(len(rows) == 4 and {int(row["channel"]) for row in rows} == set(range(4)) and
                       all(float(row["actual"]) == (.25, .5, .75, 1.)[int(row["channel"])] for row in rows), f"{directory}: {filename}")
        for iteration in range(2):
            for label in ("old-inflight", "new"):
                rows = self.Csv(directory, f"business-{label}-pixels-{iteration}.csv")
                color = (1., 0., 0., 1.) if (iteration == 0) == (label == "old-inflight") else (0., 1., 0., 1.)
                expected = {(x, y, channel) for y in range(4) for x in range(4) for channel in range(4)}
                self.Check(len(rows) == 64 and {(int(row["x"]), int(row["y"]), int(row["channel"])) for row in rows} == expected and
                           all(math.isfinite(float(row["actual"])) and float(row["actual"]) == color[int(row["channel"])] for row in rows),
                           f"{directory}: {label} publication {iteration}")

    def Static(self, directory, runtime):
        detail = ReadJson(directory / "rendergraph-static-summary.json")
        bootstrap = ReadJson(directory / "rendergraph-static-bootstrap.json")
        rows = self.Csv(directory, "rendergraph-static-observations.csv")
        frames, resident, allocations = detail["static_frames"], detail["resident_before"], detail["transient_allocations"]
        self.Check(detail["status"] == "PASS" and frames == runtime["iterations"] == len(rows) == 1000 and detail["gpu_pixels"] == frames * 32 and
                   detail["final_subresources_verified"] == 6, f"{directory}: static1000/all-subresources inventory")
        self.Check(bootstrap["state_entries_after"] == resident and bootstrap["completed_after"] >= bootstrap["submitted_after"],
                   f"{directory}: measured resident baseline after bootstrap drain")
        self.Check([int(row["frame"]) for row in rows] == list(range(frames)) and
                   len({row["source_id"] for row in rows}) == 1 and all(int(row["source_id"]) > 0 for row in rows),
                   f"{directory}: persistent source identity/continuous frames")
        submitted = [int(row["submitted"]) for row in rows]
        self.Check(all(a < b for a, b in zip(submitted, submitted[1:])) and all(
            row["pixels_match"] == "1" and int(row["pending"]) == 0 and int(row["completed"]) >= int(row["submitted"]) and
            int(row["state_entries"]) <= resident + allocations and row["source_id"] != row["transient_id"] for row in rows),
            f"{directory}: static GPU pattern/Fence/state bound")
        self.Check(0 < allocations <= 4 and len({row["transient_id"] for row in rows}) == allocations and
                   detail["peak_state_entries"] <= resident + allocations and detail["final_state_entries"] <= resident + allocations and
                   detail["pending_retire"] == 0 and detail["completed"] >= detail["submitted"] >= max(submitted),
                   f"{directory}: final working-set/Fence bound")

    def Mipmap(self, directory):
        detail = ReadJson(directory / "view-mipmap.json")
        rows = self.Csv(directory, "view-mipmap.csv")
        numeric = [row for row in rows if row["kind"] != "undispatched-existing-floor-policy"]
        tails = [row for row in rows if row["kind"] == "undispatched-existing-floor-policy"]
        self.Check(detail["status"] == "PASS" and detail["checks"] > 0 and detail["cases"] == 8 and len(numeric) == 25 and
                   detail["numerically_verified_generated_mips"] == sum(int(row["mip"]) != 0 for row in numeric) == 17 and
                   detail["undispatched_tail_mips"] == len(tails) == 10 and all(row["result"] == "NOT_NUMERICALLY_VALIDATED" for row in tails),
                   f"{directory}: mipgen numeric/tail inventory")
        self.Check(all(row["result"] == "PASS" and int(row["submitted"]) > 0 and int(row["completed"]) >= int(row["submitted"])
                       for row in numeric) and detail["verified_texels"] == sum(int(row["width"]) * int(row["height"]) * int(row["depth"]) for row in numeric),
                   f"{directory}: generated mip Fence/texel coverage")
        self._reviews.append({"directory": str(directory), "scope": "Ten undispatched mip tails remain NOT_NUMERICALLY_VALIDATED under existing floor-dispatch policy."})

    def TextureCreation(self, directory, row):
        output = directory / "output"
        self.Check(row["Arguments"] == ["--output", str(output)], f"{directory}: CPU constructor fixture output binding")
        result = ReadJson(output / "result.json")
        rows = self.Csv(output, "constructor-accounting.csv")
        self.Check(result["status"] == "PASS" and result["checks"] == len(rows) == 8 and result["failures"] == 0 and
                   result["runtime_failed"] is False and result["gpu_created"] is False, f"{directory}: CPU failed-constructor check inventory")
        self.Check({row["dimension"] for row in rows} == {"2D", "3D", "RT", "Cube"} and
                   all(sum(row["dimension"] == dimension for row in rows) == 2 for dimension in ("2D", "3D", "RT", "Cube")) and
                   len({(row["dimension"], row["format"]) for row in rows}) == 8 and all(
                       row["result"] == "PASS" and row["rejected"] == row["native_absent"] == "1" and int(row["expected_delta"]) == 0 and
                       int(row["before"]) == int(row["after"]) and int(row["rt_before"]) == int(row["rt_after"]) for row in rows),
                   f"{directory}: failed constructors preserve exact resource and RenderTexture accounting")

    def NativeLog(self, directory, result, program_name):
        lines = (directory / "tests.log").read_text(encoding="utf-8-sig").splitlines()
        assertions = [line for line in lines if line.startswith(("PASS ", "FAIL "))]
        diagnostics = [line for line in lines if not line.startswith(("PASS ", "FAIL "))]
        self.Check(len(assertions) == result["checks"] and all(line.startswith("PASS ") for line in assertions),
                   f"{directory}: native assertion completeness")
        patterns = {
            "RhiTextureDx12Smoke": [r"TEX-06 sample_count=(?:1|2|4|8) first_pixel=\d+,\d+,\d+,\d+"],
            "RhiViewDx12Smoke": [r"WARP raytracing_tier=\d+ as=[01] pipeline=[01] inline=[01]"],
            "D3DDebugMessageCaptureSmoke": [
                r"ORIGINAL_STORAGE_FILTER allow_categories=\d+ allow_severities=\d+ allow_ids=\d+ deny_categories=\d+ deny_severities=\d+ deny_ids=\d+",
                r"ORIGINAL_STORAGE_DENIED_SEVERITY [0-4]", r"ORIGINAL_INFO_INJECTION stored_delta=\d+ denied_delta=\d+",
                r"TRANSPORT (?:info_queue_poll|info_queue_callback) force_polling=[01]",
                r"SKIP callback-only checks: actual device does not expose InfoQueue1",
            ],
        }.get(program_name, [])
        for line in diagnostics:
            self.Check(any(re.fullmatch(pattern, line) for pattern in patterns), f"{directory}: unknown native log line: {line}")
        skipped = [line for line in diagnostics if line.startswith("SKIP ")]
        if skipped:
            self.Check(program_name == "D3DDebugMessageCaptureSmoke" and result.get("callback_exercised") is False and len(skipped) == 1,
                       f"{directory}: callback capability skip contradicts runtime evidence")
            self._reviews.append({"directory": str(directory), "scope": "Callback-only subchecks unavailable; retained as SKIP, not counted as passing assertions.",
                                  "raw_lines": skipped})
        detail = {"directory": str(directory), "file": "tests.log", "raw_lines": len(lines), "assertion_lines": len(assertions),
                  "diagnostic_lines": diagnostics, "skipped_subchecks": skipped}
        self._schema_observations.append(detail)
        return detail

    def Row(self, group_root, row):
        label = f"{group_root.name}/{row.get('Name', '<unnamed>')}"
        before = len(self._failures)
        self.Check(row["Status"] == "PASS" and row["ExitCode"] == 0 and row["TimedOut"] is False, f"{label}: process status/exit/timeout")
        self.Check(row["EngineSHA256"] == row["EngineSHA256After"] == self._engine_hash, f"{label}: Engine version differs")
        program, directory = Path(row["Program"]), Path(row["WorkingDirectory"])
        program_evidence_path = self.ResolveBinary(program, row["ProgramSHA256"], label)
        runtime_executable_evidence_path = None
        self.Check(directory.resolve().is_relative_to(group_root.resolve()), f"{label}: working directory outside selected group")
        self.Check(all((directory / name).is_file() for name in ("closure.stdout.log", "closure.stderr.log")), f"{label}: raw process logs absent")
        reviewed = False
        if row["Name"] == "RhiTextureCreationLifetimeSmoke":
            self.Check(program.stem == row["Name"], f"{label}: constructor fixture executable")
            self.TextureCreation(directory, row)
            reviewed = True
        if row.get("ResultPath"):
            result_path = Path(row["ResultPath"])
            result = ReadJson(result_path)
            self.Check(result_path.resolve().is_relative_to(directory.resolve()), f"{label}: result outside step")
            if "case_id" in result:
                case, validation = result["case_id"], result["validation"]
                mode = "GBV" if row["Name"].endswith("-GBV") else "Debug"
                expected_status = "BASELINE" if case in ("BASE-06", "BASE-07") else "PASS"
                self.Check(row["Name"] == f"{case}-{mode}" and result["status"] == expected_status and validation["debug_layer"] is True and validation["errors"] == 0 and
                           validation["gpu_based_validation"] is (mode == "GBV") and validation["complete_message_evidence"] is True,
                           f"{label}: production status/complete Debug evidence")
                if result["status"] == "BASELINE":
                    self._reviews.append({"step": label, "scope": "BASELINE is preserved; this is not correctness PASS."})
                run = ReadJson(result_path.parent / "run-summary.json")
                self.Check(run["ExitCode"] == row["ExitCode"] == 0 and run["TimedOut"] is False and run["EngineSHA256"] == self._engine_hash,
                           f"{label}: native Engine/exit binding")
                runtime_executable_evidence_path = self.ResolveBinary(Path(run["Executable"]), run["ExecutableSHA256"], label + "/runtime-executable")
                integrity = ReadJson(result_path.parent / "workspace-integrity.json")
                self.Check(bool(integrity) and all(item["Unchanged"] is True and item["Before"] == item["After"] for item in integrity), f"{label}: workspace integrity")
                if case == "STATE-LIFETIME":
                    self.Check(result["iterations"] == (10000 if mode == "GBV" else 100000), f"{label}: D033 lifetime count")
                reviewed = self.CaseDetail(result_path.parent, case, result)
            else:
                mode = "GBV" if row["Name"].endswith("-GBV") else "Debug"
                self.Check(row["Name"] == f"{program.stem}-{mode}" and result["status"] == "PASS" and result["checks"] > 0 and result["failures"] == 0 and result["runtime_failed"] is False and
                           result["gbv"] is (mode == "GBV") and result.get("debug_errors", 0) == 0, f"{label}: native assertions/Debug/GBV")
                if program.stem in ("RhiFormatDx12Smoke", "RhiSamplerDx12Smoke", "RhiTextureDx12Smoke", "RhiBufferDx12Smoke", "RhiViewDx12Smoke"):
                    self.Check(result.get("complete_message_evidence") is True and
                               result.get("message_transport") in ("info_queue_callback", "info_queue_poll") and result.get("debug_errors") == 0,
                               f"{label}: scoped native message evidence incomplete/unavailable")
                self.NativeLog(result_path.parent, result, program.stem)
        if row.get("Name", "").endswith("-analysis"):
            target = Path(row["Arguments"][-1])
            script = Path(row["Arguments"][1]).name
            filename = {"AnalyzeRhiBinding.py": "binding-analysis.json", "AnalyzeRhiGraphicsUav.py": "binding-graphics-uav-analysis.json",
                        "AnalyzeRhiBindingLibrary.py": "binding-library-analysis.json"}.get(script, "numeric_analysis.json")
            analysis = ReadJson(target / filename)
            target_result = ReadJson(target / "result.json")
            expected_status = "BASELINE" if target_result.get("case_id") in ("BASE-06", "BASE-07") else "PASS"
            self.Check(analysis["status"] == expected_status and not analysis.get("failures"), f"{label}: independent analyzer output")
        if row.get("ReviewRequired"):
            self._reviews.append({"step": label, "runner_reason": row.get("ReviewReason"), "case_csv_review_completed": reviewed})
        self._rows.append({"step": label, "status": "FAIL" if len(self._failures) > before else "EVIDENCE_CHECKED", "runtime_status": row.get("RuntimeStatus"),
                          "case_detail_checked": reviewed, "program_sha256": row["ProgramSHA256"], "engine_sha256": row["EngineSHA256"],
                          "program_evidence_path": program_evidence_path, "runtime_executable_evidence_path": runtime_executable_evidence_path})


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--engine", type=Path, required=True)
    parser.add_argument("--binary-archive", type=Path, help="Exact-basename SHA-matched old executables if the recorded executable was replaced")
    parser.add_argument("--group", action="append", default=[], metavar="NAME=PATH", help="Override cpu/native/production/lifetime group directory or summary path")
    parser.add_argument("--output", type=Path, help="Default: ROOT/closure-validation.json")
    args = parser.parse_args()
    if args.binary_archive is not None and not args.binary_archive.is_dir():
        parser.error("--binary-archive must name an existing directory")
    evidence = Evidence(args.engine, args.binary_archive)
    groups = {name: args.root / (name + "-01") / "closure-summary.json" for name in ("cpu", "native", "production", "lifetime")}
    for item in args.group:
        name, separator, path = item.partition("=")
        if not separator or name.lower() not in groups:
            parser.error("--group must be cpu|native|production|lifetime=PATH")
        target = Path(path)
        groups[name.lower()] = target if target.suffix.lower() == ".json" else target / "closure-summary.json"
    group_reports = []
    for name, path in groups.items():
        if not path.is_file():
            evidence._missing.append({"group": name, "path": str(path)})
            continue
        try:
            summary = ReadJson(path)
            evidence.Check(summary["Group"].lower() == name and summary["EngineSHA256"] == evidence._engine_hash,
                           f"{name}: group label/Engine binding")
            evidence.Check(summary["Status"] in ("SELECTED_RUNTIME_CHECKS_PASSED", "COMPLETED_REVIEW_REQUIRED"),
                           f"{name}: failed/unknown/skipped aggregate status")
            if name != "cpu" and summary["ValidationMode"] != "Both":
                evidence._missing.append({"group": name, "validation_mode": summary["ValidationMode"], "required": "Both"})
            rows = summary["Runs"]
            evidence.Check(bool(rows) and len({row["Name"] for row in rows}) == len(rows), f"{name}: empty or duplicate steps")
            for missing_step in sorted(ExpectedSteps(name) - {row["Name"] for row in rows}):
                evidence._missing.append({"group": name, "step": missing_step})
            evidence._separate.update(summary.get("SeparateAcceptance", []))
            group_reports.append({"group": name, "path": str(path), "sha256": Digest(path), "recorded_status": summary["Status"], "steps": len(rows)})
            for row in rows:
                try:
                    evidence.Row(path.parent, row)
                except (OSError, ValueError, KeyError, TypeError, IndexError) as error:
                    evidence._failures.append(f"{name}/{row.get('Name')}: missing/malformed evidence: {error}")
        except (OSError, ValueError, KeyError, TypeError) as error:
            evidence._failures.append(f"{name}: malformed group summary: {error}")
    output = args.output or args.root / "closure-validation.json"
    output_resolved = output.resolve()
    artifact_root = Path("F:/AiluEngine/TestArtifacts").resolve()
    if not output_resolved.is_relative_to(artifact_root):
        parser.error("Output must be under F:/AiluEngine/TestArtifacts")
    report = {"status": "FAIL" if evidence._failures else "INCOMPLETE" if evidence._missing else "RUNTIME_EVIDENCE_REVIEWED",
              "milestone_acceptance": "NOT_GRANTED", "engine": str(args.engine), "engine_sha256": evidence._engine_hash,
              "groups": group_reports, "missing_groups_or_modes": evidence._missing, "failures": evidence._failures,
              "review_required": evidence._reviews, "separate_acceptance": sorted(evidence._separate), "rows": evidence._rows,
              "binary_archive": str(args.binary_archive) if args.binary_archive is not None else None, "binary_evidence": evidence._binary_evidence,
              "schema_observations": evidence._schema_observations,
              "limits": ["CPU exit codes are recorded process evidence; the closure runner has no independent per-process exit file.",
                         "Source/SDK/build/Editor/asset/Player/capture/golden/performance acceptance needs separately bound evidence.",
                         "CSV passed/pixel flags validate the fixture assertions; static raw GPU pixel payloads are not persisted.",
                         "No summary grants M15 acceptance or rewrites historical failures and user releases."]}
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(json.dumps(report, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({"status": report["status"], "failures": len(evidence._failures), "missing": len(evidence._missing), "report": str(output)}, indent=2))
    return bool(evidence._failures or evidence._missing)


if __name__ == "__main__":
    raise SystemExit(Main())
