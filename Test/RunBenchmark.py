"""Windows benchmark orchestration. Native evidence stays intact; normalization happens after process exit."""
import argparse
import contextlib
import ctypes
import hashlib
import json
import os
import re
import shutil
import statistics
import subprocess
import sys
import time
import uuid
from pathlib import Path
from BenchmarkData import Analyze, ReadGolden, ReadJson, WriteJson, kExitCodes


kRepo = Path(__file__).resolve().parent.parent
kHiddenProcessFlags = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0
kProtected = ("Editor/EngineConfig.json", "Editor/EditorConfig.json", "Editor/dock_layout.json", "Editor/Res/UI/main_widget.json",
              "Engine/Res/Materials/StandardPBR.alasset", "FileAppender_log.txt", "imgui.ini", "render_graph.dot", "render_graph_timeline.dot")
kSourceFiles = ("Test/RunBenchmark.py", "Test/RunBenchmark.ps1", "Test/BenchmarkData.py", "Test/AnalyzeBenchmark.py", "Test/BenchmarkSchema.json",
                "Test/BenchmarkCases.json", "Test/RunRhiValidation.ps1", "Test/RunRhiEditorBaseline.ps1", "Test/AnalyzeRhiPerformance.py",
                "Test/CompareBenchmark.py", "Test/PlayerBenchmarkManifest.py", "Editor/Src/EditorMain.cpp", "Editor/Inc/Automation/BenchmarkFrameCapture.h",
                "Test/RhiValidation.cpp", "Test/RhiPerformanceValidation.h", "Test/RenderCpuBenchmarkDriver.h",
                "Engine/Inc/Render/ShaderInterop.h", "Engine/Inc/Render/ShaderInteropTypes.h", "CMakePresets.json")


def Hash(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest().upper()


def ShaderHash():
    digest = hashlib.sha256()
    paths = [path for path in (kRepo / "Engine/Res").rglob("*") if path.is_file() and path.suffix.lower() in (".hlsl", ".hlsli", ".shader")]
    paths.extend((kRepo / "Engine/Inc/Render/ShaderInterop.h", kRepo / "Engine/Inc/Render/ShaderInteropTypes.h"))
    for path in sorted(paths):
        digest.update(str(path.relative_to(kRepo)).replace("\\", "/").encode())
        digest.update(path.read_bytes())
    return digest.hexdigest().upper()


def StopOwnedChild(owner_path, expected_executable):
    """No image-name/tree kill: match the child identity against a live process handle before terminating."""
    if os.name != "nt" or not owner_path.exists(): return False
    from ctypes import wintypes
    owner = ReadJson(owner_path)
    if Path(owner["Executable"]).resolve() != Path(expected_executable).resolve(): return False
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.GetProcessTimes.argtypes = [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4
    kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
    kernel.TerminateProcess.argtypes = [wintypes.HANDLE, wintypes.UINT]
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x1000 | 0x100000 | 1, False, int(owner["PID"]))
    if not handle: return False
    try:
        times = [wintypes.FILETIME() for _ in range(4)]
        if not kernel.GetProcessTimes(handle, *(ctypes.byref(value) for value in times)): return False
        ticks = (times[0].dwHighDateTime << 32) + times[0].dwLowDateTime + 504911232000000000
        buffer, size = ctypes.create_unicode_buffer(32768), wintypes.DWORD(32768)
        if not kernel.QueryFullProcessImageNameW(handle, 0, buffer, ctypes.byref(size)): return False
        if ticks != int(owner["StartTimeUtcTicks"]) or Path(buffer.value).resolve() != Path(expected_executable).resolve(): return False
        if not kernel.TerminateProcess(handle, 124): return False
        kernel.WaitForSingleObject(handle, 5000)
        return True
    finally:
        kernel.CloseHandle(handle)


def RunProcess(arguments, directory, timeout, protected=(), owner_path=None, child_executable=None):
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    backups = [(Path(path), Path(path).read_bytes() if Path(path).is_file() else None) for path in protected]
    process = None
    result = dict(arguments=[str(value) for value in arguments], working_directory=str(kRepo), pid=None, exit_code=None,
                  timed_out=False, started_unix=time.time(), status="FAIL", reason=None, restored=[], owned_child_terminated=False)
    try:
        with (directory / "stdout.log").open("wb") as stdout, (directory / "stderr.log").open("wb") as stderr:
            process = subprocess.Popen(result["arguments"], cwd=kRepo, stdout=stdout, stderr=stderr,
                                       creationflags=kHiddenProcessFlags)
            result["pid"] = process.pid
            WriteJson(directory / "process.json", result)
            try:
                result["exit_code"] = process.wait(timeout=timeout)
            except subprocess.TimeoutExpired:
                result["timed_out"] = True
                if owner_path and child_executable:
                    result["owned_child_terminated"] = StopOwnedChild(Path(owner_path), child_executable)
                process.kill()  # Popen retains the exact wrapper handle; never a global process-name kill.
                result["exit_code"] = process.wait(timeout=10)
            result["status"] = "PASS" if result["exit_code"] == 0 and not result["timed_out"] else "FAIL"
            result["reason"] = None if result["status"] == "PASS" else "Child timeout/nonzero exit"
    except (OSError, ValueError) as error:
        result.update(status="BLOCKED", reason=str(error))
    finally:
        if process is not None and process.poll() is None:
            if owner_path and child_executable: StopOwnedChild(Path(owner_path), child_executable)
            process.kill()
            process.wait(timeout=10)
        for path, original in backups:
            try:
                current = path.read_bytes() if path.is_file() else None
                if current != original:
                    if original is None: path.unlink()
                    else: path.write_bytes(original)
                restored = (path.read_bytes() if path.is_file() else None) == original
            except OSError:
                restored = False
            result["restored"].append(dict(path=str(path), restored=restored))
        if not all(item["restored"] for item in result["restored"]): result.update(status="FAIL", reason="Protected-file restore failed")
        result["ended_unix"] = time.time()
        WriteJson(directory / "process.json", result)
    return result


@contextlib.contextmanager
def FailureEvidence(directory):
    try:
        yield
    except Exception as error:
        expected = isinstance(error, (OSError, ValueError, KeyError, StopIteration, subprocess.SubprocessError))
        WriteJson(directory / "validation.json", dict(schema_version=1, status="BLOCKED" if expected else "FAIL",
                                                     phase="preflight_or_runner", reason=str(error)))
        raise


@contextlib.contextmanager
def GpuLock():
    if os.name != "nt": raise ValueError("Windows runner required")
    from ctypes import wintypes
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateMutexW.argtypes = [ctypes.c_void_p, wintypes.BOOL, wintypes.LPCWSTR]
    kernel.CreateMutexW.restype = wintypes.HANDLE
    kernel.ReleaseMutex.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    name = "Local\\AiluBenchmarkGPU_" + hashlib.sha256(str(kRepo).lower().encode()).hexdigest()[:20]
    handle = kernel.CreateMutexW(None, True, name)
    if not handle: raise OSError(ctypes.get_last_error(), "GPU mutex creation failed")
    busy = ctypes.get_last_error() == 183
    try:
        if busy: raise ValueError("Another benchmark owns the GPU case mutex")
        yield
    finally:
        if not busy: kernel.ReleaseMutex(handle)
        kernel.CloseHandle(handle)


def Environment(pwsh):
    command = """$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.UTF8Encoding]::new($false); @{
        OS=(Get-CimInstance Win32_OperatingSystem | Select-Object Caption,Version,BuildNumber);
        CPU=(Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors);
        GPU=@(Get-CimInstance Win32_VideoController | Select-Object Name,DriverVersion,PNPDeviceID,CurrentRefreshRate);
        Adapters=@(Get-ChildItem HKLM:\\SOFTWARE\\Microsoft\\DirectX | ForEach-Object {Get-ItemProperty $_.PSPath} |
            Select-Object Description,AdapterLuid,VendorId,DeviceId);
        PowerPlan=(Get-ItemPropertyValue -LiteralPath 'HKLM:\\SYSTEM\\CurrentControlSet\\Control\\Power\\User\\PowerSchemes' -Name ActivePowerScheme);
        Shell=$PSVersionTable.PSVersion.ToString()
    } | ConvertTo-Json -Depth 5 -Compress"""
    result = subprocess.run([pwsh, "-NoProfile", "-Command", command], capture_output=True, timeout=45,
                            creationflags=kHiddenProcessFlags)
    if result.returncode: raise ValueError("Hardware query failed: " + result.stderr.decode("utf-8", "replace")[-500:])
    return json.loads(result.stdout)


def CpuLock():
    # CPU and GPU benchmark processes share the experiment lock to avoid mutual measurement interference.
    return GpuLock()


def ClockObservation():
    executable = shutil.which("nvidia-smi")
    if not executable: return dict(availability="unavailable", reason="nvidia-smi not installed/in PATH")
    try:
        result = subprocess.run([executable, "--query-gpu=name,temperature.gpu,clocks.current.graphics,clocks.current.memory,pstate",
                                 "--format=csv,noheader,nounits"], capture_output=True, timeout=5, creationflags=kHiddenProcessFlags)
        return dict(availability="available" if result.returncode == 0 else "unavailable",
                    value=result.stdout.decode("utf-8", "replace").strip(), reason=result.stderr.decode("utf-8", "replace").strip())
    except (OSError, subprocess.TimeoutExpired) as error:
        return dict(availability="unavailable", reason=str(error))


def BuildInfo(directory, executable, case):
    directory, executable = Path(directory).resolve(), Path(executable).resolve(strict=True)
    cache = (directory / "CMakeCache.txt").read_text(encoding="utf-8")
    entries = dict(re.findall(r"^([^#/:\n]+):[^=\n]+=(.*)$", cache, re.MULTILINE))
    if Path(entries["CMAKE_HOME_DIRECTORY"]).resolve() != kRepo: raise ValueError("Build cache belongs to another checkout")
    if not executable.is_relative_to(Path(entries["AiluBuildPath"]).resolve()): raise ValueError("Executable outside build artifact root")
    configuration = case["configuration"]
    engine = executable.parent / ("Engine_d.dll" if configuration == "Debug" else "Engine.dll")
    canonical_engine = Path(entries["AiluBuildPath"]) / "out/engine/lib/x64" / configuration / engine.name
    if Hash(engine) != Hash(canonical_engine): raise ValueError("Stale runtime Engine copy; rebuild the selected target")
    flags = {key: value for key, value in entries.items() if key.startswith(("AILU_ENABLE_", "AILU_TRACY_"))}
    if configuration == "Release" and any(flags.get(key) != "OFF" for key in
        ("AILU_ENABLE_TRACY", "AILU_ENABLE_ENGINE_PROFILER", "AILU_ENABLE_D3D_DEBUG_LAYER", "AILU_ENABLE_PIX_MARKERS")):
        raise ValueError("Optimized case requires profiler/Tracy/debug layer/PIX OFF")
    cmake_version = ".".join(entries["CMAKE_CACHE_" + name + "_VERSION"] for name in ("MAJOR", "MINOR", "PATCH"))
    compiler_path = directory / "CMakeFiles" / cmake_version / "CMakeCXXCompiler.cmake"
    compiler = compiler_path.read_text(encoding="utf-8")
    version = re.search(r'set\(CMAKE_CXX_COMPILER_VERSION "([^"]+)"', compiler).group(1)
    project = (directory / "Engine/Engine.vcxproj").read_text(encoding="utf-8-sig")
    sdk = re.search(r"<WindowsTargetPlatformVersion>([^<]+)", project).group(1)
    return dict(configuration=configuration, preset="build-debug" if configuration == "Debug" else "build-benchmark",
                directory=str(directory), executable=str(executable), executable_sha256=Hash(executable), engine_sha256=Hash(engine),
                compiler=version, compiler_metadata=str(compiler_path), sdk=sdk, flags=flags, source_checkout=str(kRepo))


def Main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--case", required=True)
    parser.add_argument("--executable", required=True)
    parser.add_argument("--build-directory", required=True)
    parser.add_argument("--output-root", required=True)
    parser.add_argument("--fixture-root")
    parser.add_argument("--golden-reference")
    parser.add_argument("--seed", type=int, default=17)
    parser.add_argument("--warmup-frames", type=int, default=120)
    parser.add_argument("--sample-frames", type=int, default=120)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--timeout-seconds", type=int, default=300)
    parser.add_argument("--no-statistics", action="store_true")
    parser.add_argument("--gbv", action="store_true", help="GPU Debug correctness adapter only")
    parser.add_argument("--background", action="store_true", help="Hidden-window CPU Renderer E2E; does not change foreground state")
    parser.add_argument("--size", type=int, default=1000)
    parser.add_argument("--workers", type=int, default=4)
    parser.add_argument("--regression-rounds", type=int, default=0, help="CPU-only measured fault-injection work, zero normally")
    options = parser.parse_args(argv)
    cases = ReadJson(kRepo / "Test/BenchmarkCases.json")["cases"]
    case = cases.get(options.case)
    if case is None: raise ValueError("Unknown benchmark case")
    if not 1 <= options.repeats <= 100 or not 1 <= options.sample_frames <= case.get("sample_limit", 100000): raise ValueError("Invalid repeat/sample count")
    if not 1 <= options.warmup_frames <= 10000 or not 1 <= options.timeout_seconds <= 3600 or not 0 <= options.seed <= 4294967295:
        raise ValueError("Invalid warmup/timeout/seed")
    if not 0 <= options.regression_rounds <= 1000000 or (options.regression_rounds and case["adapter"] != "cpu"):
        raise ValueError("Regression injection requires a CPU case and at most1000000 rounds")
    if options.background and (case["adapter"] != "e2e" or not case.get("fixture_case", "").startswith("render.cpu.")):
        raise ValueError("--background is supported only by render.cpu.* Editor E2E cases")
    if case["adapter"] == "e2e":
        from E2eBenchmark import RunE2e
        fixture_case = ReadJson(kRepo / "Test/E2eBenchmarkCases.json")["cases"][case["fixture_case"]]
        return RunE2e(options, dict(fixture_case, **{key: value for key, value in case.items() if key not in fixture_case}))[0]
    if case["adapter"] == "memory":
        from MemoryBenchmark import RunMemoryBenchmark
        mem_case = ReadJson(kRepo / case.get("cases_file", "Test/MemoryBenchmarkCases.json"))["cases"][options.case]
        options.vmmap = getattr(options, "vmmap", None)
        options.baseline_dir = getattr(options, "baseline_dir", None)
        options.save_baseline = getattr(options, "save_baseline", False)
        options.cycles = getattr(options, "cycles", None)
        options.duration_sec = getattr(options, "duration_sec", None)
        return RunMemoryBenchmark(options, dict(mem_case, id=options.case))[0]
    if case["adapter"] in ("gpu", "gpu-suite"):
        from GpuBenchmark import RunGpu, RunGpuSuite
        if options.sample_frames > 10000: raise ValueError("GPU collector limited to10000 samples")
        if case["adapter"] == "gpu-suite": return RunGpuSuite(options, cases)
        if options.size not in case["sizes"]: raise ValueError("GPU size must match declared manifest scales")
        if options.gbv and case["configuration"] != "Debug": raise ValueError("GBV requires Debug correctness case")
        return RunGpu(options, case)[0]
    if options.gbv: raise ValueError("--gbv is supported only by the M3 GPU Debug adapter")
    if case["adapter"] in ("cpu", "cpu-suite"):
        from CpuBenchmark import RunCpu, RunSuite
        if not 1 <= options.workers <= 32: raise ValueError("CPU workers must be1..32")
        if options.sample_frames > 10000: raise ValueError("CPU samples exceed the bounded10000-iteration collector")
        if case["adapter"] == "cpu-suite": return RunSuite(options, cases)
        if options.size not in case["sizes"]: raise ValueError("CPU size must match declared manifest scales")
        return RunCpu(options, case)[0]
    if case["adapter"] != "rhi" and not options.fixture_root: raise ValueError("Editor case requires --fixture-root")
    if case["adapter"] == "wall" and not options.golden_reference: raise ValueError("Wall case requires --golden-reference Debug summary.json")
    output_root = Path(options.output_root).resolve()
    output_root.mkdir(parents=True, exist_ok=True)
    run_id = time.strftime("%Y%m%d-%H%M%S") + "-" + uuid.uuid4().hex[:8]
    suite = output_root / run_id / options.case
    suite.mkdir(parents=True, exist_ok=False)
    pwsh = shutil.which("pwsh")
    if not pwsh: raise ValueError("PowerShell 7 required")
    reports = []
    WriteJson(suite / "invocation.json", vars(options))
    with FailureEvidence(suite), GpuLock():
        build = BuildInfo(options.build_directory, options.executable, case)
        environment = Environment(pwsh)
        reference = ReadJson(options.golden_reference) if options.golden_reference else None
        if reference and reference.get("status") != "PASS": raise ValueError("Golden reference did not pass")
        git_sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=kRepo, text=True, creationflags=kHiddenProcessFlags).strip()
        dirty = subprocess.check_output(["git", "status", "--short"], cwd=kRepo, text=True, creationflags=kHiddenProcessFlags).splitlines()
        for repeat in range(1, options.repeats + 1):
            directory = suite / f"{repeat:02d}"
            directory.mkdir()
            native = directory / "native"
            adapter = case["adapter"]
            command = [pwsh, "-NoProfile", "-File", str(kRepo / "Test" / ("RunRhiValidation.ps1" if adapter == "rhi" else "RunRhiEditorBaseline.ps1"))]
            if adapter == "rhi":
                command += ["-Executable", str(Path(options.executable).resolve()), "-Case", case["native_case"], "-Seed", str(options.seed),
                            "-Iterations", str(options.sample_frames)]
            else:
                command += ["-EditorExecutable", str(Path(options.executable).resolve()), "-SceneFixtureRoot", str(Path(options.fixture_root).resolve()),
                            "-Scene", case["scene"], "-Samples", str(options.sample_frames)]
                if adapter == "wall": command += ["-FrameWall"]
            command += ["-OutputDirectory", str(native), "-ArtifactRoot", str(output_root), "-Warmup", str(options.warmup_frames),
                        "-TimeoutSeconds", str(options.timeout_seconds)]
            if options.no_statistics: command += ["-NoStatistics"]
            workload = dict(manifest_sha256=Hash(kRepo / "Test/BenchmarkCases.json"), seed=options.seed, case=case, shader_tree_sha256=ShaderHash(),
                            config_hashes={path: Hash(kRepo / path) for path in kProtected[:4]})
            if options.fixture_root:
                scene = Path(options.fixture_root) / "Assets/Scenes" / (case["scene"] + ".almap")
                workload["scene_sha256"] = Hash(scene)
                if reference:
                    reference_run = ReadJson(Path(options.golden_reference).parent / "run.json")
                    if reference_run["case"]["id"] != "editor.empty" or reference_run["workload"]["scene_sha256"] != workload["scene_sha256"]:
                        raise ValueError("Optimized golden reference must be the same EmptyEditor scene from the Debug adapter")
                    if reference_run["workload"]["shader_tree_sha256"] != workload["shader_tree_sha256"]:
                        raise ValueError("Optimized correctness reference uses different shader sources")
            else: workload["shader_sha256"] = Hash(kRepo / "Test/RhiValidation.hlsl")
            run = dict(schema_version=1, run_id=run_id, repeat_id=repeat, case=dict(id=options.case, **case), git_sha=git_sha, dirty=dirty,
                       build=build, hardware=dict(environment=environment, gpu_luid=None), workload=workload,
                       warmup_frames=options.warmup_frames, sample_frames=options.sample_frames,
                       statistics_enabled=not options.no_statistics if adapter != "wall" else False,
                       collection=dict(worker_mode="serialized_main", graphics_jobs=False, window_mode="hidden" if adapter == "rhi" else "foreground_window",
                                       vsync=None if adapter == "rhi" else ReadJson(kRepo / "Editor/EngineConfig.json").get("_enable_vsync", True),
                                       vsync_reason="no normal Present loop" if adapter == "rhi" else None,
                                       debug_layer=adapter != "wall", gbv=False, pix=False, renderdoc=False,
                                       frame_limit=None, frame_limit_reason="no additional runner frame limit", render_width=None, render_height=None),
                       measurement_tier="optimized_cpu_wall" if adapter == "wall" else "serialized_debug_diagnostic",
                       golden_reference=reference["golden"] if reference else None,
                       launch=dict(status="BLOCKED", reason="not_started"), clock_before=ClockObservation(),
                       warnings=["Clocks/temperature/background load not controlled; endpoints only", "No performance threshold evaluation",
                                 "Debug probes perturb execution" if adapter != "wall" else "GPU time unavailable; native capture after measurement"])
            run["source_hashes"] = {}
            for relative in kSourceFiles:
                source = kRepo / relative
                destination = directory / "source" / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                data = source.read_bytes()
                destination.write_bytes(data)
                run["source_hashes"][relative] = hashlib.sha256(data).hexdigest().upper()
            WriteJson(directory / "run.json", run)
            child = Path(options.executable).resolve() if adapter == "rhi" else native / "runtime/Editor.exe"
            run["launch"] = RunProcess(command, directory, options.timeout_seconds + 120, [kRepo / path for path in kProtected],
                                       Path(str(native) + ".process.json"), child)
            run["clock_after"] = ClockObservation()
            native_summary = native / "run-summary.json"
            if native_summary.exists():
                native_result = ReadJson(native_summary)
                run["native_process"] = {key: native_result.get(key) for key in ("PID", "ExitCode", "TimedOut", "Executable", "Arguments")}
            if run["launch"]["status"] == "PASS" and adapter != "wall":
                analysis = RunProcess([sys.executable, "-B", str(kRepo / "Test/AnalyzeRhiPerformance.py"), str(native)], directory / "legacy-analysis", 120)
                run["launch"]["legacy_analysis_exit"] = analysis["exit_code"]
            log = native / "FileAppender_log.txt"
            if log.exists():
                matches = re.findall(r"luid=0x([0-9a-fA-F]+)", log.read_text(encoding="utf-8-sig", errors="replace"))
                run["hardware"]["gpu_luid"] = "0x" + matches[-1].upper().zfill(16) if matches else None
            luid = run["hardware"]["gpu_luid"]
            selected = next((item for item in environment["Adapters"] if item.get("AdapterLuid") == int(luid, 16)), None) if luid else None
            run["hardware"]["gpu_name"] = selected.get("Description") if selected else None
            run["hardware"]["driver"] = next((item.get("DriverVersion") for item in environment["GPU"]
                                                 if item.get("Name") == run["hardware"]["gpu_name"]), None)
            try:
                image = ReadGolden(native, adapter)
                run["collection"].update(render_width=image["width"], render_height=image["height"])
            except (OSError, ValueError, KeyError):
                pass  # Analyzer records missing/corrupt golden as INVALID, retaining the launch evidence.
            if not run["hardware"]["gpu_luid"] and run["launch"]["status"] == "PASS":
                run["launch"].update(status="BLOCKED", reason="Actual adapter LUID unavailable")
            if any(Hash(kRepo / path) != value for path, value in run["source_hashes"].items()):
                run["launch"].update(status="INVALID", reason="Measurement source changed during run")
            WriteJson(directory / "run.json", run)
            validation = Analyze(directory)
            reports.append(dict(directory=str(directory), workload=workload, validation=validation, summary=ReadJson(directory / "summary.json")))
            WriteJson(suite / "repeats.json", dict(schema_version=1, order="sequential independent processes", runs=reports))
            print(json.dumps(dict(directory=str(directory), status=validation["status"])), flush=True)
            if validation["status"] != "PASS": return kExitCodes[validation["status"]]
        metric = "cpu_frame_wall_ms" if case["adapter"] == "wall" else "cpu_probe_frame_ms"
        values = [report["summary"]["metrics"][metric]["p50"] for report in reports]
        golden = [report["summary"]["golden"] for report in reports]
        same_golden = all(image == golden[0] for image in golden)
        same_workload = all(report["workload"] == reports[0]["workload"] for report in reports)
        WriteJson(suite / "summary.json", dict(schema_version=1, status="PASS" if same_golden and same_workload else "INVALID", repeats=len(reports),
                   metric=metric, p50_runs=values, mean=statistics.mean(values), min=min(values), max=max(values),
                   standard_deviation=statistics.stdev(values) if len(values) > 1 else None, golden=golden[0], golden_identical=same_golden,
                   workload_identical=same_workload, comparability="COMPARABLE" if same_workload else "INCOMPARABLE",
                   noise_inference="No significance/regression threshold in M1"))
        return 0 if same_golden and same_workload else kExitCodes["INVALID"]


if __name__ == "__main__":
    try:
        raise SystemExit(Main())
    except (OSError, ValueError, KeyError, StopIteration, subprocess.SubprocessError) as error:
        print("Benchmark BLOCKED: " + str(error), file=sys.stderr)
        raise SystemExit(kExitCodes["BLOCKED"])
