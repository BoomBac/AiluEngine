"""M4 real Editor/Player frames. All normalization and golden IO run after the native process exits."""
import csv
import ctypes
import hashlib
import json
import math
import os
import re
import shutil
import statistics
import struct
import subprocess
import time
import uuid
from pathlib import Path

from BenchmarkData import Percentile, ReadJson, WriteJson, kMetrics as kLegacyMetrics
from CpuBenchmark import CheckCpuIdle, CpuIdleAccepted


kMetrics = {
    "cpu_frame_wall_ms": ("ms", "before_update to after_update; excludes window message pump and sample bookkeeping"),
    "frame_interval_ms": ("ms", "consecutive before_update boundaries, including message pump and capture bookkeeping"),
    "cpu_main_work_ms": ("ms", "before_update to PrepareRender; serialized main thread, includes marker/camera setup"),
    "cpu_render_work_ms": ("ms", "production CommandRecordingTimeMs: native recorder work sum; not full RenderPipeline wall"),
    "cpu_wait_ms": ("ms", "production GpuLatency: single-window MoveToNextFrame call wall, including frame-fence wait/bookkeeping"),
    "cpu_render_frontend_ms": ("ms", "PrepareRender to after_update; includes native drain, Present API and waits; overlaps other metrics"),
    "ui_prepare_record_ms": ("ms", "UIRenderer paint-build/upload/submit CPU counters; excludes GPU UI execution"),
    "gpu_queue_elapsed_ms": ("ms", "DIRECT markers around frame/Present; includes CPU/measurement-induced queue gaps; not GPU busy"),
    "draw_count": ("count", "published RenderingStates snapshot from this serialized Present"),
    "scene_draw_count": ("count", "published SceneDrawCount; independent of UI/fullscreen draws"),
    "dispatch_count": ("count", "published RenderingStates DispatchCall"),
    "pass_count": ("count", "Renderer(0) compiled RenderGraph pass count; UI/immediate work is separate"),
    "entity_count": ("count", "active Scene register EntityNum = serialized fixture entities + runtime SceneRoot"),
    "working_set_bytes": ("bytes", "GetProcessMemoryInfo after CPU timing; capture overhead remains in frame interval"),
    "private_commit_bytes": ("bytes", "GetProcessMemoryInfo PrivateUsage after CPU timing"),
    "render_texture_bytes": ("bytes", "RenderTexture allocation counter, not total adapter memory"),
}
kSources = ("Test/E2eFrameCapture.h", "Test/E2eBenchmark.py", "Test/E2eBenchmarkCases.json", "Test/E2eBenchmarkTests.py",
            "Test/BenchmarkGpuQueries.h", "Test/BenchmarkData.py", "Test/BenchmarkSchema.json", "Test/BenchmarkCases.json",
            "Test/CpuBenchmark.py", "Test/RunBenchmark.py", "Editor/Src/EditorMain.cpp", "Player/Src/PlayerMain.cpp",
            "Player/Src/PlayerApp.cpp", "Engine/Inc/Framework/Common/Application.h", "Engine/Src/Framework/Common/Application.cpp",
            "Editor/Inc/EditorApp.h", "Editor/Src/Dock/DockManager.cpp", "Engine/Src/Scene/Scene.cpp",
            "Engine/Inc/Render/Camera.h", "Engine/Src/Render/Camera.cpp", "Editor/Inc/Common/CameraControllers.h",
            "Editor/Src/Common/CameraControllers.cpp", "Engine/Inc/Render/ShaderInterop.h", "Editor/Inc/Common/EditorIconAtlasData.h",
            "Editor/Res/UI/EditorStyle.json", "Editor/Res/UI/UITheme_Dark.json", "Editor/Res/UI/main_widget.json",
            "Editor/Res/Icons/B1Controls.png", "Editor/Res/Icons/B1Controls.alasset", "Editor/Res/Icons/B1Controls.json",
            "Engine/Inc/RHI/DX12/D3DContext.h", "Engine/Src/RHI/DX12/D3DContext.cpp", "Engine/Inc/Render/RenderingStates.h",
            "Engine/Src/Render/RenderPipeline.cpp", "Engine/Src/Render/Renderer.cpp", "Engine/Src/UI/UIRenderer.cpp", "CMakePresets.json")


def Golden(directory):
    from RunBenchmark import Hash
    manifests = list((Path(directory) / "native").glob("session_*/capture.json"))
    if len(manifests) != 1: raise ValueError("Expected one native scene golden")
    manifest = ReadJson(manifests[0])
    if manifest["state"] != "completed" or len(manifest["frames"]) != 1: raise ValueError("Incomplete scene golden")
    path = (manifests[0].parent / manifest["frames"][0]["file"]).resolve()
    if not path.is_relative_to(manifests[0].parent.resolve()): raise ValueError("Golden path escape")
    data = path.read_bytes()
    if len(data) < 148 or data[:4] != b"DDS " or data[84:88] != b"DX10": raise ValueError("Invalid native DDS")
    width, height, format_id = (int(manifest[key]) for key in ("width", "height", "format"))
    if format_id != 26 or len(data[148:]) != width * height * 4: raise ValueError("Scene golden format/size mismatch")
    words = [word for word, in struct.iter_unpack("<I", data[148:])]
    if any(((word >> 6) & 31) == 31 or ((word >> 17) & 31) == 31 or ((word >> 27) & 31) == 31 for word in words):
        raise ValueError("Scene golden contains NaN/Inf")
    pngs = list((Path(directory) / "png").glob("session_*/*.png"))
    if len(pngs) != 1: raise ValueError("Missing independently viewable scene PNG")
    windows = list((Path(directory) / "window").glob("session_*/capture.json"))
    if len(windows) != 1: raise ValueError("Missing composed-window capture")
    window = ReadJson(windows[0])
    if window["state"] != "completed" or len(window["frames"]) != 1 or window.get("tone_map_hdr") is not False:
        raise ValueError("Incomplete/wrong-tone-map composed-window capture")
    window_png = (windows[0].parent / window["frames"][0]["file"]).resolve()
    if not window_png.is_relative_to(windows[0].parent.resolve()) or not window_png.is_file(): raise ValueError("Invalid window capture path")
    return dict(width=width, height=height, format=format_id, native_dds=str(path), payload_sha256=hashlib.sha256(data[148:]).hexdigest(),
                distinct_pixels=len(set(words)), png=str(pngs[0]), png_sha256=Hash(pngs[0]), window_png=str(window_png),
                window_width=window["width"], window_height=window["height"], capture_frame_id=int(manifest["frames"][0]["engine_frame"]),
                window_capture_frame_id=int(window["frames"][0]["engine_frame"]))



def CompareGolden(image, reference, policy=None):
    if any(image[key] != reference[key] for key in ("width", "height", "format")):
        raise ValueError("Independent Debug scene golden differs: dimensions/format")
    policy = policy or {"mode": "exact"}
    if policy["mode"] not in ("exact", "r11g11b10_ulp"):
        raise ValueError("Unknown golden comparison policy")
    if policy["mode"] == "r11g11b10_ulp" and policy.get("max_channel_ulp") != 1:
        raise ValueError("Only the user-authorized one-ULP golden policy is supported")
    if image["payload_sha256"] == reference["payload_sha256"]:
        return dict(mode=policy["mode"], exact=True, changed_pixels=0, max_channel_ulp=[0, 0, 0], passed=True)
    if policy["mode"] == "exact": raise ValueError("Independent Debug scene golden differs")
    def ReadWords(item):
        path = item.get("native_dds")
        if not path:
            paths = list((Path(item["png"]).parents[2] / "native").glob("session_*/*.dds"))
            if len(paths) != 1: raise ValueError("Missing reference native golden payload")
            path = paths[0]
        data = Path(path).read_bytes()
        if data[:4] != b"DDS " or data[84:88] != b"DX10" or len(data) != 148 + item["width"] * item["height"] * 4:
            raise ValueError("Invalid comparison DDS")
        payload = data[148:]
        if hashlib.sha256(payload).hexdigest() != item["payload_sha256"]: raise ValueError("Golden payload hash changed")
        words = [word for word, in struct.iter_unpack("<I", payload)]
        if any(((w >> 6) & 31) == 31 or ((w >> 17) & 31) == 31 or ((w >> 27) & 31) == 31 for w in words):
            raise ValueError("Golden comparison contains NaN/Inf")
        return words
    actual_words, expected_words = ReadWords(image), ReadWords(reference)
    maximum = [0, 0, 0]
    for actual, expected in zip(actual_words, expected_words):
        for index, (shift, bits) in enumerate(((0, 11), (11, 11), (22, 10))):
            mask = (1 << bits) - 1
            maximum[index] = max(maximum[index], abs(((actual >> shift) & mask) - ((expected >> shift) & mask)))
    result = dict(mode=policy["mode"], exact=False, max_channel_ulp=maximum,
                  changed_pixels=sum(a != b for a, b in zip(actual_words, expected_words)), passed=max(maximum) <= 1)
    if not result["passed"]: raise ValueError("Independent Debug scene golden differs: exceeds one channel ULP")
    return result


def AnalyzeE2e(directory):
    directory = Path(directory)
    run = ReadJson(directory / "run.json")
    failures = []
    raw = []
    rows = []
    image = None
    image_comparison = None
    metric_specs = dict(kMetrics)
    for name, (_, unit, scope) in kLegacyMetrics.items(): metric_specs.setdefault(name, (unit, scope))
    metric_specs["gpu_pass_elapsed_ms"] = ("ms", "production RenderGraph individual pass")
    metric_specs["gpu_busy_ms"] = ("ms", "GPU engine busy duration")
    unavailable = {name: "Not collected by the end-to-end adapter" for name in metric_specs if name not in kMetrics}
    unavailable.pop("native_record_cpu_ms", None)
    unavailable["gpu_pass_elapsed_ms"] = "M3 ring validates tool-owned passes; production rolling timer lacks acceptable per-frame identity"
    unavailable["gpu_busy_ms"] = "DIRECT marker interval includes queue gaps; no PIX/ETW busy trace collected"
    try:
        if run["launch"].get("status") == "BLOCKED": raise ValueError(run["launch"].get("reason", "Native launch blocked"))
        with (directory / "native.csv").open(encoding="utf-8", newline="") as source:
            raw = list(csv.DictReader(source))
        if not run.get("source_unchanged", True): raise ValueError("Source changed during native execution")
        if len(raw) != run["warmup"] + run["samples"]: raise ValueError("Incomplete raw frame count")
        integer_fields = ("frame_id", "gpu_frame_id", "warmup", "draw_count", "scene_draw_count", "dispatch_count", "pso_misses",
                          "pso_skips", "entity_count", "pass_count", "render_width", "render_height", "foreground", "working_set_bytes",
                          "private_commit_bytes", "render_texture_bytes", "marker_submit_id", "marker_fence", "completed_fence",
                          "timestamp_frequency", "tick0", "tick1", "tick2", "tick3", "production_fence", "query_slot", "adapter_luid")
        float_fields = tuple(key for key, value in kMetrics.items() if value[0] == "ms" and key != "gpu_queue_elapsed_ms") + (
            "camera_x", "camera_y", "camera_z")
        for index, row in enumerate(raw):
            parsed = {}
            for key in integer_fields:
                value = row[key]
                if not re.fullmatch(r"[0-9]+", value): raise ValueError("Invalid integer identity/counter: " + key)
                parsed[key] = int(value)
                if parsed[key] > (1 << 64) - 1: raise ValueError("Integer overflow")
            for key in float_fields:
                value = float(row[key])
                if not math.isfinite(value) or (key not in ("camera_x", "camera_y", "camera_z") and value < 0):
                    raise ValueError("Nonfinite/negative timing: " + key)
                parsed[key] = value
            sample = index >= run["warmup"]
            if parsed["warmup"] != int(not sample): raise ValueError("Warmup/sample boundary mismatch")
            if index and any(parsed[key] != rows[-1][key] + 1 for key in ("frame_id", "gpu_frame_id", "marker_submit_id", "marker_fence")):
                raise ValueError("Nonconsecutive logical/GPU/marker identity")
            if index and parsed["production_fence"] <= rows[-1]["production_fence"]: raise ValueError("Missing production submission")
            ticks = [parsed["tick" + str(number)] for number in range(4)]
            if parsed["completed_fence"] == (1 << 64) - 1 or parsed["completed_fence"] < parsed["marker_fence"] or not (
                    0 < ticks[0] <= ticks[1] <= ticks[2] <= ticks[3]):
                raise ValueError("GPU query unfinished/missing/reversed")
            if not parsed["timestamp_frequency"] or parsed["query_slot"] != index % 8: raise ValueError("Invalid query frequency/slot")
            if index and any(parsed[key] != rows[0][key] for key in ("timestamp_frequency", "adapter_luid")):
                raise ValueError("GPU identity changed")
            parsed["gpu_queue_elapsed_ms"] = (ticks[3] - ticks[0]) * 1000 / parsed["timestamp_frequency"]
            parsed["stage"] = "sample" if sample else "warmup"
            parsed.update(source_frame_id=parsed["frame_id"], source_frame_kind="engine", engine_frame_id=parsed["frame_id"],
                          queue_id="DIRECT/0", submit_id=parsed["marker_submit_id"], submitted_fence=parsed["marker_fence"],
                          query_completed=True, query_pair=parsed["query_slot"] * 4, valid=True, invalid_reason="", sample=sample,
                          warmup=not sample, row_index=index, native_record_cpu_ms=parsed["cpu_render_work_ms"])
            for name in metric_specs:
                if name in unavailable: parsed[name] = None
                parsed[name + "_availability"] = "unavailable" if name in unavailable else "available"
                parsed[name + "_reason"] = unavailable.get(name, "")
            if sample:
                if not parsed["foreground"]: raise ValueError("Sample window lost foreground")
                if (parsed["render_width"], parsed["render_height"]) != tuple(run["expected_render_size"]):
                    raise ValueError("Actual render dimensions differ from declared workload")
                if parsed["entity_count"] != run["expected_entities"]: raise ValueError("Actual scene entity count mismatch")
                if not parsed["draw_count"] or not parsed["pass_count"]: raise ValueError("Missing actual render work")
                if run["scene"] == "Baseline3D" and not parsed["scene_draw_count"]: raise ValueError("Raster fixture rendered no scene geometry")
                if parsed["pso_misses"] or parsed["pso_skips"]: raise ValueError("PSO/Shader workload not warmed up")
                for key, bounds in run.get("reference_workload_counts", {}).items():
                    if not bounds[0] <= parsed[key] <= bounds[1]: raise ValueError("Debug reference workload count differs: " + key)
                expected_x = math.sin(index % 120 * math.tau / 120) if run["dynamic"] else 0
                if not math.isclose(parsed["camera_x"], expected_x, abs_tol=2e-5) or not math.isclose(parsed["camera_y"], 3, abs_tol=2e-5):
                    raise ValueError("Actual camera trajectory mismatch")
                if not math.isclose(parsed["camera_z"], -10, abs_tol=2e-5): raise ValueError("Actual camera depth mismatch")
            rows.append(parsed)
        image = Golden(directory / "golden")
        if min(image["capture_frame_id"], image["window_capture_frame_id"]) <= rows[-1]["gpu_frame_id"]:
            raise ValueError("Image capture overlaps measured GPU frames")
        if [image["width"], image["height"]] != run["expected_render_size"]: raise ValueError("Golden dimensions mismatch")
        if run["scene"] == "Baseline3D" and image["distinct_pixels"] < 32: raise ValueError("Blank raster golden")
        reference = run.get("golden_reference")
        if reference: image_comparison = CompareGolden(image, reference, run.get("golden_comparison_policy"))
        if run["configuration"] == "Release" and not CpuIdleAccepted(run["cpu_idle_preflight"]):
            raise ValueError("Missing valid CPU-idle launch gate")
        if run["launch"]["exit_code"] != 0 or run["launch"]["timed_out"]: raise ValueError("Native nonzero exit/timeout")
        if not all(run["launch"]["workspace_integrity"].values()): raise ValueError("Protected workspace changed")
        if run.get("debug_report_required"):
            debug = ReadJson(directory / "d3d-validation.json")
            if debug.get("completed") is not True or debug.get("errors") != 0: raise ValueError("Incomplete/failed D3D correctness report")
        log = directory / "FileAppender_log.txt"
        if log.exists() and re.search(r"\[(?:ERROR|FATAL)\]", log.read_text(encoding="utf-8-sig", errors="replace")):
            raise ValueError("Native error diagnostics present")
    except (ValueError, KeyError, OSError, TypeError, csv.Error) as error:
        failures.append(str(error))
    decoded_count = len(rows)
    def RawInteger(row, key):
        value = row.get(key, "")
        return int(value) if isinstance(value, str) and re.fullmatch(r"[0-9]+", value) and int(value) < 1 << 64 else None
    for index in range(decoded_count, len(raw)):
        row = raw[index]
        frame_id = RawInteger(row, "frame_id")
        item = dict(frame_id=frame_id, source_frame_id=frame_id, source_frame_kind="engine", engine_frame_id=frame_id,
                    gpu_frame_id=RawInteger(row, "gpu_frame_id"), queue_id="DIRECT/0", submit_id=RawInteger(row, "marker_submit_id"),
                    submitted_fence=RawInteger(row, "marker_fence"), completed_fence=RawInteger(row, "completed_fence"),
                    query_completed=None, query_pair=None, stage="warmup" if index < run["warmup"] else "sample",
                    warmup=index < run["warmup"], sample=index >= run["warmup"], valid=False, row_index=index,
                    invalid_reason="Not validated after rejection: " + ";".join(failures))
        for name in metric_specs:
            item[name] = None
            item[name + "_availability"] = "unavailable"
            item[name + "_reason"] = "invalid_or_unvalidated_row; original retained in native.csv"
        rows.append(item)
    sample_rows = [row for row in rows if row["stage"] == "sample" and row["valid"]]
    invalid_samples = sum(row["stage"] == "sample" and not row["valid"] for row in rows)
    missing_samples = max(0, run["samples"] - len(sample_rows) - invalid_samples)
    metrics = {}
    for key, (unit, scope) in metric_specs.items():
        values = [row[key] for row in sample_rows if row[key] is not None]
        source_key = "cpu_render_work_ms" if key == "native_record_cpu_ms" else key
        metrics[key] = dict(unit=unit, scope=scope, source="unavailable_in_e2e" if key in unavailable else "native.csv/" + source_key,
                            availability="available" if values else "unavailable", unavailable_reason=unavailable.get(key) if key in unavailable else
                            (None if values else "No valid samples"), count=len(values), invalid_count=invalid_samples,
                            unavailable_count=len(sample_rows) - len(values), missing_count=missing_samples,
                            mean=statistics.mean(values) if values else None,
                            p50=Percentile(values, .5) if values else None, p95=Percentile(values, .95) if values else None,
                            p99=Percentile(values, .99) if values else None, min=min(values) if values else None, max=max(values) if values else None)
    status = "BLOCKED" if run["launch"].get("status") == "BLOCKED" else "INVALID" if failures else "PASS"
    validation = dict(schema_version=1, status=status, failures=failures,
                      expected_samples=run["samples"], samples=len(sample_rows), raw_rows=len(raw), decoded_rows=decoded_count,
                      row_count=len(rows), invalid_count=sum(not row["valid"] for row in rows),
                      unvalidated_rows=len(raw) - decoded_count, slow_frames_removed=0)
    summary = dict(schema_version=1, status=validation["status"], case_id=run["case_id"], measurement_tier=run["measurement_tier"],
                   percentile_method="sorted linear interpolation at (n-1)*p", percentile_definition="sorted linear interpolation at (n-1)*p",
                   sample_count=len(sample_rows), warmup_count=sum(row["stage"] == "warmup" for row in rows),
                   invalid_count=validation["invalid_count"], metrics=metrics, golden=image, golden_comparison=image_comparison,
                   native_identity=dict(adapter_luid=rows[0]["adapter_luid"], queue_id="DIRECT/0") if rows and "adapter_luid" in rows[0] else None)
    with (directory / "frames.csv").open("w", encoding="utf-8", newline="") as target:
        fields = list(dict.fromkeys(key for row in rows for key in row)) if rows else [
            "frame_id", "source_frame_id", "source_frame_kind", "engine_frame_id", "gpu_frame_id", "queue_id", "submit_id",
            "submitted_fence", "completed_fence", "query_completed", "stage", "warmup", "sample", "valid", "invalid_reason"] + [
            column for name in metric_specs for column in (name, name + "_availability", name + "_reason")]
        writer = csv.DictWriter(target, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)
    WriteJson(directory / "summary.json", summary)
    WriteJson(directory / "validation.json", validation)
    return validation, summary


def Build(options, case):
    from RunBenchmark import Hash, kRepo
    build = Path(options.build_directory).resolve()
    entries = dict(re.findall(r"^([^#/:\n]+):[^=\n]+=(.*)$", (build / "CMakeCache.txt").read_text(encoding="utf-8"), re.MULTILINE))
    if Path(entries["CMAKE_HOME_DIRECTORY"]).resolve() != kRepo: raise ValueError("Build belongs to another checkout")
    executable = Path(options.executable).resolve(strict=True)
    root = Path(entries["AiluBuildPath"]).resolve()
    if not executable.is_relative_to(root): raise ValueError("Executable outside current build artifact root")
    config = case["configuration"]
    if case["host"] == "Editor": expected_executable = root / "out/editor/bin/x64" / config.lower() / "Editor.exe"
    else: expected_executable = Path(entries["AILU_PLAYER_ARTIFACT_ROOT"]) / "out/player/bin/x64" / config.lower() / "Player.exe"
    if executable != expected_executable.resolve(): raise ValueError("Executable is not the selected build's host target")
    engine = root / "out/engine/lib/x64" / config / ("Engine_d.dll" if config == "Debug" else "Engine.dll")
    flags = {key: value for key, value in entries.items() if key.startswith(("AILU_ENABLE_", "AILU_TRACY_"))}
    if config == "Release" and any(flags.get(key) != "OFF" for key in (
            "AILU_ENABLE_TRACY", "AILU_ENABLE_ENGINE_PROFILER", "AILU_ENABLE_D3D_DEBUG_LAYER", "AILU_ENABLE_PIX_MARKERS")):
        raise ValueError("Release instrumentation flags must all be OFF")
    project = (build / "Engine/Engine.vcxproj").read_text(encoding="utf-8-sig")
    if config == "Release" and "<Optimization>MaxSpeed</Optimization>" not in project: raise ValueError("Missing optimized Engine build")
    cmake_version = ".".join(entries["CMAKE_CACHE_" + key + "_VERSION"] for key in ("MAJOR", "MINOR", "PATCH"))
    compiler = (build / "CMakeFiles" / cmake_version / "CMakeCXXCompiler.cmake").read_text(encoding="utf-8")
    compiler_version = re.search(r'set\(CMAKE_CXX_COMPILER_VERSION "([^"]+)"', compiler).group(1)
    sdk = re.search(r"<WindowsTargetPlatformVersion>([^<]+)", project).group(1)
    return dict(directory=str(build), source_checkout=str(kRepo), executable=str(executable), executable_sha256=Hash(executable),
                engine=str(engine), engine_sha256=Hash(engine), configuration=config, flags=flags,
                compiler=compiler_version, sdk=sdk, cmake=cmake_version,
                engine_project_sha256=Hash(build / "Engine/Engine.vcxproj"))


def Stage(directory, options, case, build):
    from RunBenchmark import kRepo, Hash
    fixture = Path(options.fixture_root).resolve(strict=True)
    runtime, project = directory / "runtime", directory / "project"
    runtime.mkdir()
    host = case["host"]
    shutil.copy2(options.executable, runtime / (host + ".exe"))
    for dll in Path(options.executable).parent.glob("*.dll"): shutil.copy2(dll, runtime / dll.name)
    shutil.copy2(build["engine"], runtime / Path(build["engine"]).name)
    if Hash(runtime / (host + ".exe")) != build["executable_sha256"] or Hash(runtime / Path(build["engine"]).name) != build["engine_sha256"]:
        raise ValueError("Selected build binary changed before runtime staging")
    for dll in ("dxcompiler.dll", "dxil.dll"):
        shutil.copy2(kRepo / "Engine/Ext/Packages/dxc/bin/x64" / dll, runtime / dll)
    shutil.copy2(kRepo / ("Engine/Ext/Packages/fbxsdk/lib/vs2019/x64/" + case["configuration"].lower() + "/libfbxsdk.dll"),
                 runtime / "libfbxsdk.dll")
    for name in ("Assets", "Library", "Engine"):
        shutil.copytree(fixture / name, project / name)
    config = ReadJson(kRepo / "Editor/EngineConfig.json")
    config.update(isMultiThreadRender=False, enable_graphics_job=False, _enable_vsync=False, _enable_pix=False, _enable_rdc=False,
                  _enable_d3d12_debug_layer=case["configuration"] == "Debug", _enable_async_pso_compilation=False,
                  CaptureRecipe=False, PrewarmRecipe=False)
    WriteJson(runtime / "EngineConfig.json", config)
    native = directory / "native.csv"
    if host == "Editor":
        config = ReadJson(kRepo / "Editor/EditorConfig.json")
        config.update(_window_size=[1280, 720], _position=[0., 3., -10.], _rotation=[0., 0., 0., 1.], _controller_rot=[0., 0.],
                      _scene_path="project://Scenes/" + case["scene"] + ".almap")
        WriteJson(runtime / "EditorConfig.json", config)
        shutil.copy2(kRepo / "Editor/dock_layout.json", runtime / "dock_layout.json")
        project_config = ReadJson(fixture / "RhiValidation.ailuproject")
        project_config["_startup_scene"] = config["_scene_path"]
        WriteJson(project / "Benchmark.ailuproject", project_config)
        command = [str(runtime / "Editor.exe"), str(project / "Benchmark.ailuproject"), "--scene", config["_scene_path"],
                   "--engine-res-root", str(project / "Engine/Res"), "--e2e-capture", str(options.warmup_frames),
                   str(options.sample_frames), str(native)]
        if case.get("dynamic"): command.append("--e2e-dynamic")
    else:
        # Package-relative layout, isolated user data, explicit loose-compatible runtime mode.
        (runtime / "Data/Inc/Render").mkdir(parents=True)
        shutil.copy2(kRepo / "Engine/Inc/Render/ShaderInterop.h", runtime / "Data/Inc/Render/ShaderInterop.h")
        shutil.copy2(kRepo / "Engine/Inc/Render/ShaderInterop.h", project / "Engine/Res/Shaders/ShaderInterop.h")
        # Directory junctions are unnecessary: use package-relative directories inside this owned runtime.
        shutil.copytree(project / "Engine/Res", runtime / "Data/Engine")
        shutil.copytree(project / "Assets", runtime / "Data/Project")
        shutil.copy2(project / "Library/AssetDatabase.json", runtime / "Data/Project/AssetDatabase.json")
        WriteJson(runtime / "player.json", dict(version=1, assetMode="loose_compat", engineRoot="Data/Engine", projectRoot="Data/Project",
            startupScene="project://Scenes/Baseline3D.almap", windowWidth=704, windowHeight=384, developmentMode=True,
            userDataRoot=str(directory / "user-data")))
        command = [str(runtime / "Player.exe"), "--e2e-capture", str(options.warmup_frames), str(options.sample_frames), str(native)]
    source_scene = project / "Assets/Scenes" / (case["scene"] + ".almap")
    inputs = directory / "inputs"
    inputs.mkdir()
    shutil.copy2(source_scene, inputs / "scene.almap")
    for name in ("EngineConfig.json", "EditorConfig.json", "dock_layout.json", "player.json"):
        if (runtime / name).exists(): shutil.copy2(runtime / name, inputs / name)
    hashes = {str(path.relative_to(directory)): Hash(path) for base in (project, runtime) for path in base.rglob("*") if path.is_file()}
    WriteJson(directory / "stage.json", dict(files=hashes, scene_sha256=Hash(source_scene), source_fixture=str(fixture),
              inputs={path.name: Hash(path) for path in inputs.iterdir()}))
    return command, len(ReadJson(source_scene)["_entities"]) + 1


def Launch(command, directory, timeout, gbv=False, debug=False):
    from ctypes import wintypes
    from RunBenchmark import Hash, kProtected, kRepo
    user = ctypes.WinDLL("user32", use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.IsWindowVisible.argtypes = [wintypes.HWND]
    user.SetForegroundWindow.argtypes = [wintypes.HWND]
    user.ShowWindowAsync.argtypes = [wintypes.HWND, ctypes.c_int]
    user.GetForegroundWindow.restype = wintypes.HWND
    previous_foreground = user.GetForegroundWindow()
    protected = {name: Hash(kRepo / name) if (kRepo / name).is_file() else None for name in kProtected}
    class KeyboardInput(ctypes.Structure):
        _fields_ = [("virtual_key", wintypes.WORD), ("scan_code", wintypes.WORD), ("flags", wintypes.DWORD),
                    ("time", wintypes.DWORD), ("extra_info", ctypes.c_size_t)]
    class InputUnion(ctypes.Union):
        _fields_ = [("keyboard", KeyboardInput), ("padding", ctypes.c_byte * 32)]
    class Input(ctypes.Structure):
        _fields_ = [("type", wintypes.DWORD), ("data", InputUnion)]
    user.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(Input), ctypes.c_int]
    user.SendInput.restype = wintypes.UINT
    result = dict(arguments=command, pid=None, exit_code=None, timed_out=False, foreground_activated=False,
                  foreground_alt_attempted=False, foreground_changes=[], started_unix=time.time())
    env = os.environ.copy()
    env.pop("AILU_D3D12_VALIDATION_REPORT", None)
    env.pop("AILU_D3D12_GBV", None)
    if debug:
        env["AILU_D3D12_VALIDATION_REPORT"] = str(directory / "d3d-validation.json")
    if gbv:
        env["AILU_D3D12_GBV"] = "1"
    process = None
    try:
        with (directory / "stdout.log").open("wb") as stdout, (directory / "stderr.log").open("wb") as stderr:
            process = subprocess.Popen(command, cwd=directory, stdout=stdout, stderr=stderr, env=env)
            result["pid"] = process.pid
            WriteJson(directory / "process.json", result)
            @callback_type
            def Activate(window, unused):
                owner = wintypes.DWORD()
                user.GetWindowThreadProcessId(window, ctypes.byref(owner))
                if owner.value == process.pid and user.IsWindowVisible(window):
                    user.ShowWindowAsync(window, 9)
                    user.SetForegroundWindow(window)
                    if user.GetForegroundWindow() != window and not result["foreground_alt_attempted"]:
                        # Same foreground-lock workaround as RunRhiEditorBaseline.ps1; no global policy change.
                        result["foreground_alt_attempted"] = True
                        inputs = (Input * 2)()
                        inputs[0].type = inputs[1].type = 1
                        inputs[0].data.keyboard.virtual_key = inputs[1].data.keyboard.virtual_key = 0x12
                        inputs[1].data.keyboard.flags = 2
                        result["foreground_alt_events_sent"] = int(user.SendInput(2, inputs, ctypes.sizeof(Input)))
                        user.SetForegroundWindow(window)
                    result["foreground_activated"] |= user.GetForegroundWindow() == window
                return True
            deadline = time.monotonic() + timeout
            last_foreground = None
            while process.poll() is None:
                ready_path = directory / "ready.json"
                if ready_path.exists():
                    foreground = int(user.GetForegroundWindow() or 0)
                    if foreground != last_foreground:
                        foreground_owner = wintypes.DWORD()
                        user.GetWindowThreadProcessId(foreground, ctypes.byref(foreground_owner))
                        result["foreground_changes"].append(dict(unix=time.time(), window_handle=foreground, pid=foreground_owner.value))
                        last_foreground = foreground
                if not result["foreground_activated"] and ready_path.exists():
                    ready = ReadJson(ready_path)
                    owner = wintypes.DWORD()
                    user.GetWindowThreadProcessId(ready["window_handle"], ctypes.byref(owner))
                    if ready["pid"] != process.pid or owner.value != process.pid:
                        if process.poll() is not None: break # A timed-out native handshake may already have destroyed its window.
                        raise ValueError("Foreground-ready window ownership mismatch")
                    result["ready"] = ready
                    Activate(ready["window_handle"], 0)
                if time.monotonic() >= deadline:
                    result["timed_out"] = True
                    process.kill()
                    break
                time.sleep(.1)
            result["exit_code"] = process.wait(timeout=10)
    finally:
        if process is not None and process.poll() is None:
            process.kill()
            process.wait(timeout=10)
        if process is not None: result["exit_code"] = process.returncode
        user.SetForegroundWindow(previous_foreground)
        result["workspace_integrity"] = {name: (Hash(kRepo / name) if (kRepo / name).is_file() else None) == value
                                          for name, value in protected.items()}
        result["ended_unix"] = time.time()
        result["status"] = "PASS" if result["exit_code"] == 0 and not result["timed_out"] and all(result["workspace_integrity"].values()) else "FAIL"
        WriteJson(directory / "process.json", result)
    return result


def RunE2e(options, case):
    from RunBenchmark import Environment, FailureEvidence, GpuLock, Hash, ClockObservation, kRepo
    if not options.fixture_root: raise ValueError("E2E cases require --fixture-root")
    if case["configuration"] == "Release" and (options.warmup_frames < 120 or options.sample_frames < 300 or options.repeats < 3):
        raise ValueError("Formal M4 requires >=120 warmup, >=300 samples, >=3 independent runs")
    if options.no_statistics: raise ValueError("M4 collector has no statistics-off mode")
    if options.seed != 17: raise ValueError("M4 fixed fixture seed is17")
    if options.gbv and case["configuration"] != "Debug": raise ValueError("GBV is correctness-only")
    root = Path(options.output_root).resolve()
    artifacts = Path("F:/AiluEngine/TestArtifacts").resolve()
    if not root.is_relative_to(artifacts): raise ValueError("Use F:/AiluEngine/TestArtifacts")
    root.mkdir(parents=True, exist_ok=True)
    suite = root / (time.strftime("%Y%m%d-%H%M%S") + "-e2e-" + uuid.uuid4().hex[:8]) / options.case
    suite.mkdir(parents=True)
    reports = []
    with FailureEvidence(suite), GpuLock():
        build = Build(options, case)
        environment = Environment(shutil.which("pwsh"))
        sources = {path: Hash(kRepo / path) for path in kSources}
        dirty = subprocess.check_output(["git", "status", "--porcelain=v1"], cwd=kRepo, text=True).splitlines()
        reference_report = ReadJson(options.golden_reference) if options.golden_reference else None
        if reference_report:
            reference_case = {"editor.idle": "editor.debug.idle", "editor.scene_dynamic": "editor.debug.scene_dynamic",
                              "player.raster": "player.debug.raster"}[case["fixture_case"]]
            if (reference_report["status"] != "PASS" or reference_report["measurement_tier"] != "Debug_correctness_only" or
                    reference_report["case_id"] != reference_case): raise ValueError("Reference must be the matching passed independent Debug case")
        reference = reference_report["golden"] if reference_report else None
        if case["configuration"] == "Release" and reference is None: raise ValueError("Release requires independent Debug --golden-reference summary.json")
        for repeat in range(options.repeats):
            directory = suite / ("%02d" % (repeat + 1))
            directory.mkdir()
            command, entities = Stage(directory, options, case, build)
            staged = ReadJson(directory / "stage.json")
            workload_files = {path.replace("\\", "/"): digest for path, digest in staged["files"].items()
                              if path.replace("\\", "/").startswith("project/")}
            workload_inputs = {name: digest for name, digest in staged["inputs"].items() if name != "player.json"}
            identity = dict(case=case, files=workload_files, inputs=workload_inputs)
            workload_fingerprint = hashlib.sha256(json.dumps(identity, sort_keys=True).encode("utf-8")).hexdigest()
            run = dict(schema_version=1, run_id=suite.parent.name, repeat_id=repeat + 1, case_id=options.case,
                       case=dict(id=options.case, **case), configuration=case["configuration"],
                       measurement_tier="optimized_end_to_end" if case["configuration"] == "Release" else "Debug_correctness_only",
                       warmup=options.warmup_frames, samples=options.sample_frames, scene=case["scene"], dynamic=bool(case.get("dynamic")),
                       expected_entities=entities, expected_render_size=[704, 384], build=build,
                       hardware=dict(environment=environment, gpu_luid=None), workload=dict(scene=case["scene"], seed=17,
                           render_width=704, render_height=384, fingerprint=workload_fingerprint, inputs=str(directory / "inputs")),
                       collection=dict(worker_mode="serialized_main", graphics_jobs=False, window_mode="foreground_window", vsync=False,
                           frame_limit=None, debug_layer=case["configuration"] == "Debug", gbv=options.gbv, pix=False, renderdoc=False),
                       warmup_frames=options.warmup_frames, sample_frames=options.sample_frames, statistics_enabled=True,
                       source_frame_kind="application_and_dx12_context_frames", gpu_frame_source="D3DContext::GetFrameCount at begin marker",
                       workload_fingerprint=workload_fingerprint,
                       source_sha256=sources, git_sha=subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=kRepo, text=True).strip(),
                       dirty=dirty, seed=17, window_mode="foreground_window", vsync=False, frame_limit=None,
                       queue_id="DIRECT/0", queue_identity_source="D3DContext production queue; native constructor requires DIRECT descriptor",
                       debug_report_required=case["configuration"] == "Debug",
                       worker_mode="serialized_main", worker_scope="Main/render loop and native recording; production UI may dispatch JobSystem jobs",
                       golden_reference=reference, golden_comparison_policy=case.get("golden_comparison_policy", {"mode": "exact"}),
                       reference_workload_counts={name: [reference_report["metrics"][name]["min"],
                           reference_report["metrics"][name]["max"]] for name in ("scene_draw_count", "dispatch_count", "pass_count")}
                           if reference_report else {}, gpu_clock_before=ClockObservation(), source_hashes=sources,
                       launch=dict(status="BLOCKED", exit_code=None, timed_out=False, workspace_integrity={},
                                   reason="CPU idle preflight failed; native not launched"), warnings=[
                           "No frequency lock or continuous clock/temperature/background-load control",
                           "Frame interval and queue elapsed include collector cost; no overhead-free claim",
                           "Scope is small raster fixture; no M5 regression or CPU/GPU bound conclusion"])
            run["cpu_idle_preflight"] = CheckCpuIdle() if case["configuration"] == "Release" else dict(status="NOT_REQUIRED", reason="Debug correctness only")
            if case["configuration"] == "Release" and not CpuIdleAccepted(run["cpu_idle_preflight"]):
                WriteJson(directory / "run.json", run)
                AnalyzeE2e(directory)
                WriteJson(suite / "report.json", dict(status="BLOCKED", runs=reports, blocked=str(directory)))
                return 3, suite
            run["launch"] = Launch(command, directory, options.timeout_seconds, options.gbv, case["configuration"] == "Debug")
            run["gpu_clock_after"] = ClockObservation()
            run["source_unchanged"] = all(Hash(kRepo / path) == digest for path, digest in sources.items())
            if (directory / "native.csv").exists():
                with (directory / "native.csv").open(encoding="utf-8", newline="") as stream:
                    first = next(csv.DictReader(stream), {})
                if first.get("adapter_luid", "").isdigit(): run["hardware"]["gpu_luid"] = "0x%016X" % int(first["adapter_luid"])
            WriteJson(directory / "run.json", run)
            validation, summary = AnalyzeE2e(directory)
            reports.append(dict(directory=str(directory), validation=validation, summary=summary,
                                workload_fingerprint=workload_fingerprint, git_sha=run["git_sha"]))
            if validation["status"] != "PASS": break
        status = "PASS" if len(reports) == options.repeats and all(item["validation"]["status"] == "PASS" for item in reports) else "INVALID"
        if status == "PASS" and case.get("golden_comparison_policy", {}).get("mode", "exact") == "exact" and len({
                item["summary"]["golden"]["payload_sha256"] for item in reports}) != 1: status = "INVALID"
        if status == "PASS" and (len({item["workload_fingerprint"] for item in reports}) != 1 or
                len({item["git_sha"] for item in reports}) != 1 or
                len({item["summary"]["native_identity"]["adapter_luid"] for item in reports}) != 1): status = "INCOMPARABLE"
        WriteJson(suite / "report.json", dict(schema_version=1, status=status, runs=reports,
                  scope="M4 measurement/correctness; no regression threshold or CPU/GPU bound claim"))
        print(json.dumps(dict(status=status, directory=str(suite))))
        return (0 if status == "PASS" else 2), suite
