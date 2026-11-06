"""M4 isolated Player prerequisite probe. This is correctness evidence, never a performance sample."""
import argparse
import ctypes
import json
import os
import shutil
import subprocess
import time
from pathlib import Path

from BenchmarkData import ReadJson, WriteJson
from RunBenchmark import Hash, GpuLock, kProtected, kRepo


def Stage(options):
    output = Path(options.output_directory).resolve()
    artifact_root = Path("F:/AiluEngine/TestArtifacts").resolve()
    if not output.is_relative_to(artifact_root) or output == artifact_root:
        raise ValueError("Use a fresh task directory under F:/AiluEngine/TestArtifacts")
    output.mkdir(parents=True, exist_ok=False)
    executable = Path(options.executable).resolve(strict=True)
    fixture = Path(options.fixture_root).resolve(strict=True)
    build = Path(options.build_directory).resolve(strict=True)
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    entries = dict(line.split("=", 1) for line in cache.splitlines() if "=" in line and not line.startswith(("//", "#")))
    if Path(entries["CMAKE_HOME_DIRECTORY:INTERNAL"]).resolve() != kRepo:
        raise ValueError("Build cache belongs to another checkout")
    engine = Path(entries["AiluBuildPath:PATH"]) / "out/engine/lib/x64/Debug/Engine_d.dll"
    runtime = output / "runtime"
    runtime.mkdir()
    shutil.copy2(executable, runtime / "Player.exe")
    for dll in executable.parent.glob("*.dll"):
        shutil.copy2(dll, runtime / dll.name)
    # Explicitly stage the just-built owning Engine, rather than trusting a stale Player-side copy.
    shutil.copy2(engine, runtime / "Engine_d.dll")
    for name in ("dxcompiler.dll", "dxil.dll"):
        shutil.copy2(kRepo / "Engine/Ext/Packages/dxc/bin/x64" / name, runtime / name)
    shutil.copy2(kRepo / "Engine/Ext/Packages/fbxsdk/lib/vs2019/x64/debug/libfbxsdk.dll", runtime / "libfbxsdk.dll")
    shutil.copytree(fixture / "Engine/Res", runtime / "Data/Engine")
    shutil.copytree(fixture / "Assets", runtime / "Data/Project")
    shutil.copy2(fixture / "Library/AssetDatabase.json", runtime / "Data/Project/AssetDatabase.json")
    (runtime / "Data/Inc/Render").mkdir(parents=True)
    shutil.copy2(kRepo / "Engine/Inc/Render/ShaderInterop.h", runtime / "Data/Inc/Render/ShaderInterop.h")
    shutil.copy2(kRepo / "Engine/Inc/Render/ShaderInterop.h", runtime / "Data/Engine/Shaders/ShaderInterop.h")
    config = ReadJson(kRepo / "Editor/EngineConfig.json")
    config.update(isMultiThreadRender=False, enable_graphics_job=False, _enable_vsync=False,
                  _enable_d3d12_debug_layer=True, _enable_pix=False, _enable_rdc=False,
                  _enable_async_pso_compilation=False, PrewarmRecipe=False, CaptureRecipe=False)
    WriteJson(runtime / "EngineConfig.json", config)
    WriteJson(runtime / "player.json", dict(version=1, assetMode="loose_compat", engineRoot="Data/Engine",
              projectRoot="Data/Project", startupScene="project://Scenes/Baseline3D.almap", windowWidth=704,
              windowHeight=384, developmentMode=True, userDataRoot=str(output / "user-data")))
    fingerprints = {str(path.relative_to(runtime)): Hash(path) for path in runtime.rglob("*") if path.is_file()}
    WriteJson(output / "stage.json", dict(executable=str(executable), executable_sha256=Hash(executable),
              engine=str(engine), engine_sha256=Hash(engine), source_checkout=str(kRepo),
              build_directory=str(build), fixture=str(fixture), files=fingerprints))
    return output, runtime


def Probe(options):
    if os.name != "nt": raise ValueError("Windows Player required")
    output, runtime = Stage(options)
    protected = {relative: Hash(kRepo / relative) if (kRepo / relative).is_file() else None for relative in kProtected}
    result = dict(status="FAIL", measurement_tier="Debug correctness prerequisite only", timed_out=False,
                  natural_exit=False, close_requested=False, startup_scene_loaded=False, foreground_observed=False)
    from ctypes import wintypes
    user = ctypes.WinDLL("user32", use_last_error=True)
    enum_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user.EnumWindows.argtypes = [enum_type, wintypes.LPARAM]
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.GetForegroundWindow.restype = wintypes.HWND
    user.SetForegroundWindow.argtypes = [wintypes.HWND]
    user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    user.IsWindowVisible.argtypes = [wintypes.HWND]
    prior_foreground = user.GetForegroundWindow()
    process = None
    deadline = time.monotonic() + options.timeout_seconds
    scene_loaded_at = None
    try:
        with GpuLock(), (output / "stdout.log").open("wb") as stdout, (output / "stderr.log").open("wb") as stderr:
            process = subprocess.Popen([str(runtime / "Player.exe")], cwd=output, stdout=stdout, stderr=stderr)
            result.update(pid=process.pid, started_unix=time.time(), arguments=[str(runtime / "Player.exe")])
            WriteJson(output / "process.json", result)
            windows = []
            @enum_type
            def ObserveWindow(window, unused):
                owner = wintypes.DWORD()
                user.GetWindowThreadProcessId(window, ctypes.byref(owner))
                if owner.value == process.pid and user.IsWindowVisible(window): windows.append(window)
                return True
            while process.poll() is None:
                if time.monotonic() >= deadline:
                    result["timed_out"] = True
                    break
                log = output / "FileAppender_log.txt"
                text = log.read_text(encoding="utf-8-sig", errors="replace") if log.exists() else ""
                if "Player startup scene loaded:" in text:
                    result["startup_scene_loaded"] = True
                    if scene_loaded_at is None: scene_loaded_at = time.monotonic()
                windows.clear()
                user.EnumWindows(ObserveWindow, 0)
                if windows:
                    user.SetForegroundWindow(windows[0])
                    result["foreground_observed"] |= user.GetForegroundWindow() == windows[0]
                    if scene_loaded_at is not None and time.monotonic() - scene_loaded_at >= options.observe_seconds:
                        if not result["close_requested"]:
                            result["close_requested"] = bool(user.PostMessageW(windows[0], 0x10, 0, 0))
                time.sleep(.25)
            if process.poll() is not None:
                result["exit_code"] = process.returncode
                result["natural_exit"] = True
    finally:
        if process is not None and process.poll() is None:
            process.kill()  # Exact Popen handle, not a process-name or process-tree kill.
            process.wait(timeout=10)
            result["exit_code"] = process.returncode
        user.SetForegroundWindow(prior_foreground)
        result["workspace_integrity"] = {relative: (Hash(kRepo / relative) if (kRepo / relative).is_file() else None) == value
                                         for relative, value in protected.items()}
        result["ended_unix"] = time.time()
        result["status"] = "PASS" if (result.get("exit_code") == 0 and result["startup_scene_loaded"]
            and result["close_requested"] and result["natural_exit"] and not result["timed_out"]
            and all(result["workspace_integrity"].values())) else "FAIL"
        WriteJson(output / "validation.json", result)
    print(json.dumps(result, ensure_ascii=True))
    return 0 if result["status"] == "PASS" else 1


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True)
    parser.add_argument("--build-directory", required=True)
    parser.add_argument("--fixture-root", required=True)
    parser.add_argument("--output-directory", required=True)
    parser.add_argument("--timeout-seconds", type=int, default=120)
    parser.add_argument("--observe-seconds", type=int, default=10)
    options = parser.parse_args()
    if not 1 <= options.timeout_seconds <= 600 or not 1 <= options.observe_seconds <= 60:
        raise ValueError("Invalid bounded timeout/observation period")
    return Probe(options)


if __name__ == "__main__":
    raise SystemExit(Main())
