"""Isolated Debug/Develop asynchronous Editor CPU captures; no GPU queries or image capture."""
import argparse
import csv
import json
import math
import os
import shutil
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from pathlib import Path
from types import SimpleNamespace

from BenchmarkData import Percentile, ReadJson, WriteJson
from E2eBenchmark import Stage
from RunBenchmark import BuildInfo, Environment, GpuLock, Hash, kRepo, kProtected
from CpuBenchmark import CheckCpuIdle, CpuIdleAccepted


def Analyze(directory, samples):
    path = directory / "profile.submission.csv"
    rows = list(csv.DictReader(path.open(encoding="utf-8-sig", newline="")))
    if len(rows) != samples:
        raise ValueError(f"Expected {samples} completed-frame snapshots, got {len(rows)}")
    frame_ids = [int(row["snapshot_frame_id"]) for row in rows]
    if frame_ids != list(range(frame_ids[0], frame_ids[0] + samples)):
        raise ValueError("Completed-frame snapshot IDs are not contiguous")
    if any(row["async_rendering"] != "1" or row["graphics_jobs"] != "1" or int(row["pso_skip_count"]) != 0 for row in rows):
        raise ValueError("Wrong worker mode or skipped PSO draws")
    metrics = {}
    for key in rows[0]:
        if key == "build_configuration":
            continue
        values = [float(row[key]) for row in rows]
        if not all(math.isfinite(value) for value in values):
            raise ValueError("Nonfinite submission metric: " + key)
        metrics[key] = dict(p50=Percentile(values, .5), p95=Percentile(values, .95), p99=Percentile(values, .99),
                            min=min(values), max=max(values), mean=sum(values) / len(values))
    return dict(status="PASS", samples=len(rows), metrics=metrics, build_configurations=sorted({row["build_configuration"] for row in rows}),
                scope="Asynchronous CPU diagnostics; native recording sums can overlap, frame intervals include waits and Present")


def BuildBaseline(options):
    configuration = "Debug" if options.configuration == "Debug" else "RelWithDebInfo"
    build = BuildInfo(Path(options.build_directory), Path(options.executable).resolve(), dict(configuration=configuration))
    build["preset"] = "debug" if configuration == "Debug" else "develop"
    build["engine"] = str(Path(options.executable).parent / ("Engine_d.dll" if configuration == "Debug" else "Engine.dll"))
    build["optimization"] = {}
    for name in ("Engine", "Editor"):
        project_path = Path(options.build_directory) / name / (name + ".vcxproj")
        root = ET.parse(project_path).getroot()
        groups = [group for group in root if group.tag.endswith("ItemDefinitionGroup") and configuration + "|x64" in group.get("Condition", "")]
        build["optimization"][name] = [{node.tag.split("}")[-1]: node.text for node in group.iter()
                                        if node.tag.split("}")[-1] in ("Optimization", "InlineFunctionExpansion", "DebugInformationFormat")}
                                       for group in groups]
    return build


def FreezeAutoloadPlugins(configuration, output):
    plugins = []
    config = "debug" if configuration == "Debug" else "relwithdebinfo"
    for manifest_path in sorted((kRepo / "Plugins").glob("*/plugin.json")):
        manifest = ReadJson(manifest_path)
        if not manifest.get("autoload", False):
            continue
        relative = Path(manifest["library"].replace("{config}", config))
        library = manifest_path.parent / relative
        archive = output / "autoload-plugins" / manifest_path.parent.name
        (archive / relative).parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(manifest_path, archive / "plugin.json")
        shutil.copy2(library, archive / relative)
        plugins.append(dict(id=manifest["id"], version=manifest["version"], library=str(library), sha256=Hash(library),
                            manifest_sha256=Hash(manifest_path), archive=str(archive / relative)))
    return plugins


def Run(options):
    output = Path(options.output_root).resolve()
    if not output.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use F:/AiluEngine/TestArtifacts/<unique-task>")
    output.mkdir(parents=True, exist_ok=False)
    source = output / "source"
    source.mkdir()
    changed = subprocess.check_output(["git", "diff", "--name-only", "--ignore-submodules=all"], cwd=kRepo).decode().splitlines()
    untracked = subprocess.check_output(["git", "ls-files", "--others", "--exclude-standard"], cwd=kRepo).decode().splitlines()
    paths = sorted(set(changed + untracked + ["Editor/Src/EditorMain.cpp", "Test/RunStreamingSubmissionBaseline.py"]))
    hashes = {}
    for name in paths:
        original = kRepo / name
        if original.is_file() and original.suffix in (".cpp", ".h", ".py", ".md", ".json", ".txt"):
            target = source / name
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(original, target)
            hashes[name] = Hash(target)
    (source / "tracked.patch").write_bytes(subprocess.check_output(["git", "diff", "--binary", "--ignore-submodules=all"], cwd=kRepo))
    identity = dict(commit=subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=kRepo).decode().strip(),
                    dirty=True, source_hashes=hashes, environment=Environment(shutil.which("pwsh")),
                    status="IN_PROGRESS", configuration=options.configuration,
                    label=options.label + "; " + options.configuration,
                    runtime_environment={"AILU_BLENDER_LIVE_LINK_PORT": os.environ.get("AILU_BLENDER_LIVE_LINK_PORT")}, runs=[])
    identity["autoload_plugins"] = FreezeAutoloadPlugins(options.configuration, output)
    WriteJson(output / "baseline.json", identity)
    cases = ReadJson(kRepo / "Test/E2eBenchmarkCases.json")["cases"]
    with GpuLock():
        for fixture_case in ("editor.idle", "render.cpu.prepare.16k", "render.cpu.submission.4k.mixed"):
            fixture = Path(options.fixtures_root).resolve() / fixture_case if options.fixtures_root else output / "fixtures" / fixture_case
            if options.fixtures_root:
                if not (fixture / "RhiValidation.ailuproject").is_file():
                    raise ValueError("Missing frozen fixture: " + str(fixture))
            else:
                fixture.parent.mkdir(parents=True, exist_ok=True)
                command = [shutil.which("pwsh"), "-NoProfile", "-File", str(kRepo / "Test/RunRhiValidation.ps1"),
                           "-Executable", options.rhi_executable, "-Case", "CREATE-SCENES", "-Iterations", "1",
                           "-OutputDirectory", str(fixture)]
                if fixture_case.startswith("render.cpu."):
                    command += ["-RenderCpuCase", fixture_case]
                result = subprocess.run(command, capture_output=True, timeout=240, creationflags=subprocess.CREATE_NO_WINDOW)
                (fixture.parent / (fixture_case + ".generator.log")).write_bytes(result.stdout + result.stderr)
                if result.returncode:
                    raise ValueError("Fixture generation failed: " + fixture_case)
            for repeat in range(options.repeats):
                directory = output / fixture_case / f"repeat-{repeat + 1}"
                directory.mkdir(parents=True)
                case = dict(cases[fixture_case], configuration="Debug" if options.configuration == "Debug" else "Release")
                # Stage only; use the normal production camera/render path rather than E2E's serialized query driver.
                case.pop("render_cpu", None)
                local = SimpleNamespace(**vars(options), fixture_root=str(fixture))
                build = BuildBaseline(local)
                command, entity_count = Stage(directory, local, case, build)
                command[command.index("--e2e-capture")] = "--submission-profile-capture"
                command[-1] = str(directory / "profile.csv")
                command += ["--render-size", "704x384"]
                runtime = directory / "runtime"
                config = ReadJson(runtime / "EngineConfig.json")
                config.update(isMultiThreadRender=True, enable_graphics_job=True, _enable_vsync=False,
                              _enable_d3d12_debug_layer=False, CaptureRecipe=False, PrewarmRecipe=False,
                              _enable_async_pso_compilation=False)
                # Deliberately exercise individual Draw packets in the high-DrawCall case; retain batching elsewhere.
                config["EnableCpuStateBatchedSubmission"] = fixture_case != "render.cpu.submission.4k.mixed"
                WriteJson(runtime / "EngineConfig.json", config)
                camera = ReadJson(runtime / "EditorConfig.json")
                camera.update(_position=[0., 3., -10.], _rotation=[0., 0., 0., 1.], _controller_rot=[0., 0.], _far=100., _near=.1, _fov=60.)
                if fixture_case.startswith("render.cpu."):
                    camera["_position"] = cases[fixture_case]["render_cpu"]["camera_pose"]["position"]
                WriteJson(runtime / "EditorConfig.json", camera)
                stage = ReadJson(directory / "stage.json")
                for name in ("EngineConfig.json", "EditorConfig.json"):
                    shutil.copy2(runtime / name, directory / "inputs" / name)
                    stage["files"][str(Path("runtime") / name)] = Hash(runtime / name)
                    stage["inputs"][name] = Hash(runtime / name)
                WriteJson(directory / "stage.json", stage)
                protected = {name: Hash(kRepo / name) if (kRepo / name).is_file() else None for name in kProtected}
                launch = dict(command=command, cwd=str(runtime), build=build, expected_entities=entity_count,
                              engine_config=config, editor_config=camera, window_mode="hidden_launch_normal_window",
                              input_hashes={name: Hash(runtime / name) for name in ("EngineConfig.json", "EditorConfig.json", "dock_layout.json")})
                launch["autoload_plugins"] = identity["autoload_plugins"]
                launch["runtime_environment"] = identity["runtime_environment"]
                if any(Hash(plugin["library"]) != plugin["sha256"] for plugin in identity["autoload_plugins"]):
                    raise ValueError("Autoload plugin changed before capture")
                WriteJson(directory / "run.json", launch)
                idle = CheckCpuIdle()
                WriteJson(directory / "cpu-idle-preflight.json", idle)
                if not CpuIdleAccepted(idle):
                    raise ValueError("CPU idle preflight blocked " + fixture_case)
                startup = subprocess.STARTUPINFO()
                startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
                startup.wShowWindow = 0
                with (directory / "stdout.log").open("wb") as stdout, (directory / "stderr.log").open("wb") as stderr:
                    process = subprocess.Popen(command, cwd=runtime, startupinfo=startup, stdout=stdout, stderr=stderr)
                    launch.update(pid=process.pid, started_unix=time.time())
                    WriteJson(directory / "run.json", launch)
                    try:
                        launch["exit_code"] = process.wait(timeout=options.timeout_seconds)
                    finally:
                        if process.poll() is None:
                            process.kill()
                            process.wait(timeout=10)
                        launch["ended_unix"] = time.time()
                        WriteJson(directory / "run.json", launch)
                if launch["exit_code"] != 0:
                    raise ValueError(f"Native {fixture_case} exited {launch['exit_code']}")
                log = (runtime / "FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace")
                if any(marker in log for marker in ("[ERROR]", "[FATAL]", "ASSERT FAILED")):
                    raise ValueError("Runtime error marker: " + str(runtime / "FileAppender_log.txt"))
                for plugin in identity["autoload_plugins"]:
                    if "[Plugin] Loaded " + plugin["id"] not in log or Hash(plugin["library"]) != plugin["sha256"]:
                        raise ValueError("Autoload plugin missing/changed during capture: " + plugin["id"])
                    port = identity["runtime_environment"]["AILU_BLENDER_LIVE_LINK_PORT"]
                    if plugin["id"] == "com.ailu.blender_livelink" and port and "Server listening on 127.0.0.1:" + port not in log:
                        raise ValueError("Blender plugin did not honor the isolated listener endpoint")
                if any((Hash(kRepo / name) if (kRepo / name).is_file() else None) != value for name, value in protected.items()):
                    raise ValueError("Protected workspace changed during isolated capture")
                summary = Analyze(directory, options.sample_frames)
                if any(int(row["entity_count"]) != entity_count for row in csv.DictReader((directory / "profile.submission.csv").open())):
                    raise ValueError("Loaded entity count differs from fixture")
                if summary["build_configurations"] != [build["configuration"]]:
                    raise ValueError("Loaded Engine configuration differs from selected build")
                # SceneView quantizes its dock-derived target independently of the GameView --render-size.
                for metric, expected in (("render_width", 768), ("render_height", 384), ("vsync", 0)):
                    if summary["metrics"][metric]["min"] != expected or summary["metrics"][metric]["max"] != expected:
                        raise ValueError("Unexpected sampled control variable: " + metric)
                if fixture_case == "render.cpu.submission.4k.mixed" and summary["metrics"]["scene_draw_count"]["min"] < 3000:
                    raise ValueError("High-DrawCall workload did not record at least 3000 scene draws")
                WriteJson(directory / "summary.json", summary)
                identity["runs"].append(dict(case=fixture_case, repeat=repeat + 1, directory=str(directory), summary=summary))
                WriteJson(output / "baseline.json", identity)
                print(json.dumps(dict(case=fixture_case, repeat=repeat + 1, status="PASS", directory=str(directory))), flush=True)
    identity["status"] = "PASS"
    WriteJson(output / "baseline.json", identity)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--executable", required=True)
    parser.add_argument("--rhi-executable", required=True)
    parser.add_argument("--build-directory", required=True)
    parser.add_argument("--configuration", choices=("Debug", "Develop"), default="Debug")
    parser.add_argument("--label", default="M1 working-tree CPU baseline, before M2")
    parser.add_argument("--fixtures-root", help="Reuse the first configuration's exact frozen fixtures, including asset GUIDs")
    parser.add_argument("--output-root", required=True)
    parser.add_argument("--warmup-frames", type=int, default=180)
    parser.add_argument("--sample-frames", type=int, default=300)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--timeout-seconds", type=int, default=600)
    options = parser.parse_args()
    if options.warmup_frames < 1 or not 1 <= options.sample_frames <= 300 or not 1 <= options.repeats <= 10:
        parser.error("Use positive warmup, 1..300 samples and 1..10 independent repeats")
    if Path(options.output_root).exists():
        parser.error("Output already exists; use a fresh task directory")
    if options.configuration == "Develop" and not options.fixtures_root:
        parser.error("Develop must reuse the Debug baseline's --fixtures-root to preserve asset GUIDs")
    try:
        Run(options)
    except Exception as error:
        if Path(options.output_root).is_dir():
            WriteJson(Path(options.output_root) / "validation.json", dict(status="FAIL", reason=str(error)))
        print("Streaming baseline FAILED: " + str(error), file=sys.stderr)
        raise SystemExit(1)
