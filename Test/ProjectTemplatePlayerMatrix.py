"""Create/build/verify shipped templates, then separately exercise their standard packaged Players with ordinary input."""

import sys
sys.dont_write_bytecode = True

import argparse
import ctypes
from ctypes import wintypes
import math
from pathlib import Path
import shutil
import subprocess
import time
import traceback

from PlayerDeliverySmoke import CleanEnvironment, Fingerprint, Inventory, PlayerRun, ReadJson, RejectLinks, SaveJson
from PlayerDeliveryE2E import HiddenSources
from PlayerRelativeMouseAcceptance import MouseRun
from TemplateAdventureAcceptance import RunPlatformer, RunRpg
from TemplateArenaCombatAcceptance import RunArenaCombat
from TemplateArcadeAcceptance import RunArcade
from WidgetAuthoringEditorAcceptance import NativeInput


kSamples = ("space-shooter", "top-down-shooter", "platformer", "first-person", "third-person", "rendering-showcase", "rpg", "ui-showcase")


def FreshOutput(path):
    path = path.resolve()
    RejectLinks(path)
    assert path.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()) and not path.exists(), "Use a fresh F: artifact directory"
    path.mkdir(parents=True)
    return path


def Invoke(command, directory, label, timeout=1200):
    directory.mkdir(parents=True, exist_ok=True)
    record = dict(command=[str(value) for value in command], status="FAIL")
    SaveJson(directory / (label + ".command.json"), record)
    with (directory / (label + ".stdout.log")).open("wb") as stdout, (directory / (label + ".stderr.log")).open("wb") as stderr:
        result = subprocess.run(record["command"], cwd=directory, env=CleanEnvironment(), stdout=stdout, stderr=stderr,
                                timeout=timeout, creationflags=subprocess.CREATE_NO_WINDOW)
    record.update(exit_code=result.returncode, status="PASS" if result.returncode == 0 else "FAIL")
    SaveJson(directory / (label + ".command.json"), record)
    assert result.returncode == 0, (label, record)
    return record


def Prepare(args):
    root = FreshOutput(args.output)
    projects = root / "projects"
    projects.mkdir()
    report = dict(status="FAIL", templates={}, runtime="NOT_RUN", standard_profile="windows_development")
    shader_cache = args.shader_cache.resolve(strict=True) if args.shader_cache else None
    try:
        for sample in args.samples:
            print("PREPARE", sample, flush=True)
            evidence = root / sample
            name = sample.replace("-", "_")
            if sample == args.selector_template and args.selector_project:
                selected = args.selector_project.resolve(strict=True)
                assert selected.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve())
                RejectLinks(selected)
                source_root = selected.parent
                descriptor = ReadJson(selected)
                assert descriptor["_asset_directory"] == "Assets" and descriptor["_config_directory"] == "Config"
                assert descriptor["_library_directory"] == "Library"
                relative_inputs = [selected.name, "Library/AssetDatabase.json"]
                for directory in ("Assets", "Config"):
                    RejectLinks(source_root / directory)
                    relative_inputs.extend(path.relative_to(source_root).as_posix() for path in (source_root / directory).rglob("*") if path.is_file())
                before = {relative: Fingerprint(source_root / relative) for relative in relative_inputs}
                for relative in relative_inputs:
                    RejectLinks(source_root / relative)
                    destination = projects / name / relative
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(source_root / relative, destination)
                copied = {relative: Fingerprint(projects / name / relative) for relative in relative_inputs}
                assert before == copied == {relative: Fingerprint(source_root / relative) for relative in relative_inputs}, "Selector project changed during copy"
                project = projects / name / selected.name
                SaveJson(evidence / "selector-project-source.json", dict(source=str(selected), isolated_project=str(project),
                         input_sha256=before, copied_only="Assets, Config, Library/AssetDatabase.json and descriptor", cache_copied=False))
            else:
                Invoke([args.fixture_tool, args.repository / "Engine/Res/ProjTemplate", projects, name, sample], evidence, "create")
                project = projects / name / (name + ".ailuproject")
            # The production publisher requires output under this project's declared Build directory.
            package = project.parent / "Build/TemplateMatrix" / root.name
            local_shader_cache = project.parent / "Intermediate/Build/ShaderCache"
            if shader_cache:
                RejectLinks(shader_cache)
                seed_inventory = Inventory(shader_cache)
                assert seed_inventory and (shader_cache / "shader_artifacts").is_dir(), "Expected a production ShaderCache root"
                shutil.copytree(shader_cache, local_shader_cache)
                assert Inventory(local_shader_cache) == seed_inventory
                SaveJson(evidence / "shader-cache-seed.json", dict(source=str(shader_cache), destination=str(local_shader_cache),
                         inventory=seed_inventory, policy="Production shader cache validates compiler/config/dependency content before reuse"))
            Invoke([args.build_tool, "build", "--project", project, "--profile", "windows_development", "--engine-root",
                    args.repository / "Engine/Res", "--player", args.suite / "Player.exe", "--engine-config", args.suite / "EngineConfig.json",
                    "--output", package, "--report", evidence / "build-report.json", "--build-id", root.name + "-" + sample, "--no-build-player"],
                   evidence, "build")
            Invoke([args.build_tool, "verify", "--package", package, "--report", evidence / "verify-report.json"], evidence, "verify")
            verification = ReadJson(evidence / "verify-report.json")["verification"]
            assert verification["success"] and verification["runtime"] == "not_run"
            assert not (package / "Data/Engine/ProjTemplate").exists(), "Player must not include all Editor game templates"
            report["templates"][sample] = dict(project=str(project), package=str(package), static="PASS", runtime="NOT_RUN",
                                               scene_sha256=Fingerprint(project.parent / "Assets/Scenes/Main.almap"),
                                               scene_guid=ReadJson(project.parent / "Assets/Scenes/Main.almap")["_header"]["_guid"],
                                               asset_registry=ReadJson(project.parent / "Library/AssetDatabase.json")["assets"],
                                               lua_sha256={"project://" + path.relative_to(project.parent / "Assets").as_posix(): Fingerprint(path)
                                                           for path in (project.parent / "Assets").rglob("*.lua")})
            # Only a cache produced by a successful strict package build becomes the next project's seed.
            assert local_shader_cache.is_dir()
            shader_cache = local_shader_cache
            SaveJson(root / "matrix-preparation.json", report)
        report["status"] = "PASS"
    except BaseException:
        report["failure"] = traceback.format_exc()
        raise
    finally:
        SaveJson(root / "matrix-preparation.json", report)


class TemplateInput(MouseRun):
    def Samples(self):
        return self.EventSamples("first_person_state")

    def Check(self, name, condition, evidence=None):
        self.checks[name] = dict(passed=bool(condition), evidence=evidence)
        SaveJson(self.run.root / "template-player-report.json", self.report)
        assert condition, (name, evidence)

    def Hold(self, key, seconds):
        try:
            self.Key(key)
            self.Rest(seconds)
        finally:
            self.Key(key, True)

    def Entity(self, name):
        self.Guard()
        return next(entity for entity in self.run.Snapshot()["entities"] if entity["name"] == name)

    def Event(self, name, after=0, timeout=5):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.Guard()
            events = [event for event in self.run.Events()[after:] if event["type"] == name]
            if events:
                return events[-1]
            self.Rest(.05)
        raise TimeoutError("Missing ordinary input event: " + name)

    def FirstPerson(self):
        latest = self.Latest()
        if latest["state"] == "paused":
            self.Tap(0x0D)
        before = self.Latest(lambda sample: sample["state"] == "playing" and sample["active"])
        self.Check("relative_capture", not self.Cursor()["showing"] and self.Clip() != self.desktop_clip, before)
        self.Capture("before-turns")
        counts = max(12000, self.native.user32.GetSystemMetrics(78) * 4)
        checkpoints = []
        for packet in range(math.ceil(counts / 120)):
            self.Move(120)
            self.Rest(.025)
            if packet % 20 == 19:
                checkpoints.append(self.Latest())
        after = self.Latest(after=before["frame"])
        observed = [sample for sample in self.Samples() if before["frame"] < sample["frame"] <= after["frame"]]
        self.Check("continuous_multiple_turns", after["yaw"] - before["yaw"] >= 1080 and
                   all(right["yaw"] > left["yaw"] for left, right in zip(checkpoints, checkpoints[1:])),
                   dict(before=before, after=after, checkpoints=checkpoints))
        self.Check("raw_delta_conservation", abs(after["yaw"] - before["yaw"] - sum(sample["mx"] for sample in observed) * .12) < .2,
                   dict(yaw_delta=after["yaw"] - before["yaw"], raw_count_sum=sum(sample["mx"] for sample in observed)))
        self.Move(0, 100)
        vertical = self.Latest(lambda sample: sample["pitch"] > after["pitch"] + 5, after=after["frame"])
        self.Check("vertical_mouse", vertical["pitch"] <= 85, vertical)
        self.Capture("after-turns")
        self.Tap(0x1B)
        paused = self.Latest(lambda sample: sample["state"] == "paused")
        self.Check("pause_releases_cursor", not paused["active"] and not paused["requested"] and self.Cursor()["showing"] and
                   self.Clip() == self.desktop_clip, dict(sample=paused, cursor=self.Cursor()))
        self.Move(500, 100)
        self.Rest(.2)
        frozen = self.Latest(after=paused["frame"])
        self.Check("paused_view_freezes", frozen["yaw"] == paused["yaw"] and frozen["pitch"] == paused["pitch"], frozen)
        self.Capture("paused")
        self.Tap(0x0D)
        resumed = self.Latest(lambda sample: sample["state"] == "playing" and sample["active"])
        self.Check("enter_resumes_without_jump", abs(resumed["yaw"] - frozen["yaw"]) < .01 and
                   abs(resumed["pitch"] - frozen["pitch"]) < .01, resumed)
        self.Hold(0x27, .2)
        keyboard = self.Latest(after=resumed["frame"])
        self.Check("keyboard_turn_retained", keyboard["yaw"] > resumed["yaw"] + 5, keyboard)
        self.Tap(ord("R"))
        reset = self.Latest(lambda sample: abs(sample["yaw"]) < .01 and abs(sample["pitch"]) < .01 and sample["z"] < -3.9)
        self.Check("restart_resets_camera_body", reset["active"], reset)
        self.Hold(ord("W"), .45)
        moved = self.Latest(after=reset["frame"])
        self.Check("ordinary_forward_movement", moved["z"] - reset["z"] > .8, dict(before=reset, after=moved))
        self.Move(0, 700)
        looking_down = self.Latest(lambda sample: sample["pitch"] > 70, after=moved["frame"])
        self.Tap(ord("E"))
        floor_indicator = self.Entity("Indicator")
        self.Check("floor_ray_does_not_open_switch", floor_indicator["position"][1] < 1.1 and
                   not any(event["type"] == "interaction" for event in self.run.Events()),
                   dict(sample=looking_down, indicator=floor_indicator))
        self.Capture("floor-ray-rejected")
        self.Tap(ord("R"))
        floor_reset = self.Latest(lambda sample: abs(sample["yaw"]) < .01 and abs(sample["pitch"]) < .01 and sample["z"] < -3.9,
                                  after=looking_down["frame"])
        self.Hold(ord("W"), .45)
        self.Latest(lambda sample: sample["z"] - floor_reset["z"] > .8, after=floor_reset["frame"])
        self.Tap(ord("E"))
        self.Event("interaction")
        indicator = self.Entity("Indicator")
        deadline = time.monotonic() + 3
        while indicator["position"][1] <= 1.9 and time.monotonic() < deadline:
            self.Rest(.05)
            indicator = self.Entity("Indicator")
        self.Check("real_raycast_switch", indicator["position"][1] > 1.9, indicator)
        self.Capture("switch-on")
        self.Hold(ord("W"), 1.5)
        self.Event("wall_contact")
        wall = self.Latest()
        self.Rest(.2)
        stable = self.Latest(after=wall["frame"])
        self.Check("real_wall_collision", stable["z"] < -.2, stable)
        self.Capture("wall-contact")
        RunArenaCombat(self)

    def Actions(self, sample):
        self.Rest(.5)
        self.Capture("initial")
        if sample == "first-person":
            return self.FirstPerson()
        if sample == "platformer":
            return RunPlatformer(self)
        if sample in {"space-shooter", "top-down-shooter"}:
            return RunArcade(self, sample)
        elif sample == "rendering-showcase":
            for index in range(2):
                count = len(self.run.Events())
                self.Tap(0x20)
                self.Event("view_changed", count)
                self.Capture("view-" + str(index + 2))
            for mode in ("roughness", "metalness"):
                count = len(self.run.Events())
                self.Tap(ord("C"))
                event = self.Event("material_comparison", count)
                self.Check(mode + "_comparison", mode in event["payload"], event["payload"])
                self.Capture(mode + "-study")
            count = len(self.run.Events())
            self.Tap(0x20)
            self.Check("sixth_view", self.Event("view_changed", count)["payload"] == "6")
            self.Capture("reflection-detail")
            self.Tap(ord("O"))
            self.Event("orbit_changed")
            self.Rest(.7)
            self.Capture("orbit")
        elif sample == "ui-showcase":
            self.Tap(ord("M"))
            self.Event("menu_opened")
            self.Tap(0x0D)
            self.Event("button_clicked")
            self.Capture("menu-applied")
            self.Tap(0x09)
            self.Tap(0x0D)
            self.Event("reset_clicked")
            self.Tap(0x1B)
            self.Event("menu_closed")
            for index, target in enumerate(("Europa", "Io", "Ganymede"), 1):
                count = len(self.run.Events())
                self.Tap(ord(str(index)))
                self.Check("atlas_select_" + target, self.Event("survey_target", count)["payload"] == target)
                self.Tap(ord("M"))
                self.Tap(0x0D)
                self.Event("scan_started", count)
                self.Tap(0x1B)
                self.Rest(.65)
                self.Capture("survey-" + target)
                self.Check("atlas_filed_" + target, self.Event("survey_filed", count, 12)["payload"] == target)
            self.Event("atlas_complete")
            self.Check("atlas_audio", any(e["type"] == "console_audio" and e["payload"] == "telemetry:played" for e in self.run.Events()))
            self.Capture("atlas-complete")
            client = wintypes.RECT()
            assert self.native.user32.GetClientRect(self.native.handle, ctypes.byref(client))
            def click_atlas(x, y):
                self.Guard()
                self.native.Click([x * client.right / 1280, y * client.bottom / 720, 1, 1])
            count = len(self.run.Events())
            click_atlas(295, 657)
            self.Check("atlas_mouse_select", self.Event("survey_target", count)["payload"] == "Io")
            click_atlas(181, 541)
            self.Event("menu_opened", count)
            click_atlas(639, 482)
            self.Event("reset_clicked", count)
            click_atlas(906, 482)
            self.Event("menu_closed", count)
            self.Capture("atlas-record-cleared")
        elif sample == "rpg":
            return RunRpg(self)


def CheckLogs(run, report):
    prefixes = ("[ERROR]", "Lua Error [", "RunFile failed", "LoadComponentInstance failed", "hot reload failed", "Lua script must return a table")
    errors, logs = [], []
    for path in [*run.cwd.rglob("*"), run.probe_directory / "FileAppender_log.txt"]:
        if path.is_file() and (path.suffix.lower() == ".log" or path.name == "FileAppender_log.txt"):
            logs.append(dict(path=str(path), sha256=Fingerprint(path)))
            for number, line in enumerate(path.read_text(encoding="utf-8-sig", errors="replace").splitlines(), 1):
                if any(prefix.casefold() in line.casefold() for prefix in prefixes):
                    errors.append(dict(path=str(path), line=number, message=line[:1000]))
    report["logs"] = logs
    assert logs and not errors, errors


def CursorSnapshot(native):
    class CursorInfo(ctypes.Structure):
        _fields_ = [("cbSize", wintypes.DWORD), ("flags", wintypes.DWORD), ("hCursor", wintypes.HANDLE), ("point", wintypes.POINT)]
    cursor = CursorInfo()
    cursor.cbSize = ctypes.sizeof(cursor)
    clip = wintypes.RECT()
    assert native.user32.GetCursorInfo(ctypes.byref(cursor)) and native.user32.GetClipCursor(ctypes.byref(clip))
    return dict(hwnd=int(native.handle), foreground=int(native.user32.GetForegroundWindow() or 0), showing=bool(cursor.flags & 1),
                screen=[cursor.point.x, cursor.point.y], clip=[clip.left, clip.top, clip.right, clip.bottom])


def CursorSurface(report):
    code = ('import tkinter as t; r=t.Tk(); r.title("Ailu Template Cursor Acceptance Receiver"); '
            'r.geometry("900x650+80+80"); r.configure(cursor="arrow"); r.mainloop()')
    process = subprocess.Popen([sys.executable, "-c", code], creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        deadline = time.monotonic() + 5
        native = None
        while time.monotonic() < deadline:
            try:
                native = NativeInput(process.pid, report)
                break
            except AssertionError:
                time.sleep(.1)
        assert native, "Owned arrow receiver window did not appear"
        native.Foreground(resize=False)
        native.Move([450, 325, 0, 0])
        report["before_player"] = CursorSnapshot(native)
        assert report["before_player"]["showing"], "Controlled receiver must show its normal arrow before Player starts"
        return process, native
    except BaseException:
        process.terminate()
        process.wait(timeout=5)
        raise


def Play(args):
    root = FreshOutput(args.output)
    prepared = ReadJson(args.prepared / "matrix-preparation.json")
    for sample in args.samples:
        assert prepared["templates"].get(sample, {}).get("static") == "PASS", (sample, "Requires successful package publication and verification")
    matrix = dict(status="FAIL", templates={}, physical_input_tested=False, visual_review="PENDING")
    try:
        for sample in args.samples:
            print("PLAYER", sample, flush=True)
            source = prepared["templates"][sample]
            report = dict(status="FAIL", template=sample, visual_review="PENDING", physical_input_tested=False,
                          input="ordinary Win32 SendInput; no action overrides or fixed-step gameplay")
            run, driver, receiver, receiver_input = None, None, None, None
            try:
                with HiddenSources(Path(source["project"]).parent, report) as hidden:
                    run = PlayerRun(Path(source["package"]), root / sample, args.build_tool, "project://Scenes/Main.almap", hidden,
                                    desktop_modules=args.desktop_module)
                    try:
                        run.PrepareRun()
                        manifest_path = run.runtime_directory / run.config["manifest"]
                        manifest = ReadJson(manifest_path)
                        assert manifest["startupSceneGuid"] == source["scene_guid"]
                        packaged_assets = {asset["logicalPath"]: asset for asset in manifest["assets"]}
                        for asset in source["asset_registry"]:
                            assert packaged_assets[asset["path"]]["guid"] == asset["guid"], (sample, asset)
                        observed_lua = {}
                        for uri, expected in source["lua_sha256"].items():
                            script_asset = packaged_assets[uri.removesuffix(".lua") + ".alasset"]
                            document = manifest_path.parent / script_asset["payload"]
                            packaged_lua = document.parent / ReadJson(document)["_file"]
                            observed_lua[uri] = Fingerprint(packaged_lua)
                            assert observed_lua[uri] == expected, (sample, uri, "Package Lua differs from the selector/template source")
                        report["source_package_binding"] = dict(scene_guid=source["scene_guid"], lua_sha256=observed_lua,
                                                                 asset_guids_verified=len(source["asset_registry"]))
                        if sample == "first-person":
                            receiver_report = report["cursor_receiver"] = {}
                            receiver, receiver_input = CursorSurface(receiver_report)
                        desktop_clip = wintypes.RECT()
                        assert ctypes.windll.user32.GetClipCursor(ctypes.byref(desktop_clip))
                        report["first_frame"] = run.Initialize()
                        driver = TemplateInput(run, report)
                        driver.desktop_clip = [desktop_clip.left, desktop_clip.top, desktop_clip.right, desktop_clip.bottom]
                        driver.Actions(sample)
                        driver.Guard()
                        run.Close()
                        CheckLogs(run, report)
                        if sample == "first-person":
                            report["exit_cursor_before_receiver"] = driver.Cursor()
                            foreground = receiver_input.user32.GetForegroundWindow()
                            assert foreground in (receiver_input.handle, run.window_handle, 0), "Unexpected takeover after Player exit; no receiver reacquisition"
                            receiver_input.Foreground(resize=False)
                            receiver_input.Move([450, 325, 0, 0])
                            cursor = CursorSnapshot(receiver_input)
                            report["cursor_receiver"]["after_player"] = cursor
                            driver.Check("exit_restores_cursor", cursor["showing"] and cursor["clip"] == driver.desktop_clip and
                                         cursor["foreground"] == cursor["hwnd"], cursor)
                            report["samples"] = driver.Samples()
                        report["status"] = "PASS"
                    finally:
                        if driver:
                            driver.ReleaseHeld()
                        run.Cleanup()
                        report["process"] = run.record
                        if receiver is not None and receiver.poll() is None:
                            receiver.terminate()
                            receiver.wait(timeout=5)
            except Exception:
                report["failure"] = traceback.format_exc()
                print("PLAYER FAILED", sample, report["failure"].splitlines()[-1], flush=True)
            finally:
                matrix["templates"][sample] = report
                SaveJson(root / "matrix-player-report.json", matrix)
                if run is not None and run._owns_output:
                    SaveJson(run.root / "template-player-report.json", report)
        matrix["status"] = "PASS" if all(item["status"] == "PASS" for item in matrix["templates"].values()) else "FAIL"
    finally:
        SaveJson(root / "matrix-player-report.json", matrix)
    assert matrix["status"] == "PASS", "One or more Player rows failed; individual evidence was preserved"


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("prepare", "play"))
    parser.add_argument("--repository", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--build-tool", type=Path, required=True)
    parser.add_argument("--fixture-tool", type=Path)
    parser.add_argument("--suite", type=Path)
    parser.add_argument("--prepared", type=Path)
    parser.add_argument("--shader-cache", type=Path, help="Optional production ShaderCache root from a prior verified strict build")
    parser.add_argument("--selector-project", type=Path, help="Materialized project to test, copying only persistent project inputs into isolation")
    parser.add_argument("--selector-template", choices=kSamples, default="first-person", help="Template represented by --selector-project")
    parser.add_argument("--samples", choices=kSamples, nargs="+", default=list(kSamples))
    parser.add_argument("--desktop-module", type=Path, action="append", default=[])
    args = parser.parse_args()
    if args.action == "prepare":
        assert args.fixture_tool and args.suite
        Prepare(args)
    else:
        assert args.prepared
        Play(args)


if __name__ == "__main__":
    Main()
