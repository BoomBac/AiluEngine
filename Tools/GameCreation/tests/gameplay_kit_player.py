"""Cook and play the M4 park using the relocated standard Player and background native key messages."""

import ctypes
from contextlib import contextmanager
from ctypes import wintypes
import json
import math
import subprocess
from pathlib import Path
import time
import traceback

from PlayerDeliverySmoke import Fingerprint, Inventory, PlayerRun, RejectLinks, SaveJson
from ProjectTemplatePlayerMatrix import Invoke


@contextmanager
def HiddenProjectSources(project, report):
    """Hide only the private fixture's source roots, restoring exact bytes even on failure."""
    project = Path(project).resolve(strict=True)
    artifacts = Path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m4").resolve(strict=True)
    assert project.is_relative_to(artifacts) and project != artifacts
    RejectLinks(project)
    retained = []
    try:
        for name in ("Assets", "Library", "Config"):
            source = project / name
            destination = project / (name + ".m4-hidden")
            assert source.resolve().parent == project and destination.resolve().parent == project
            assert source.is_dir() and not destination.exists()
            RejectLinks(source)
            fingerprint = Inventory(source)
            source.rename(destination)
            retained.append((source, destination, fingerprint))
        report["source_isolation"] = dict(roots=[str(item[0]) for item in retained], unavailable=True)
        yield [item[0] for item in retained]
    finally:
        failures = []
        for source, destination, fingerprint in reversed(retained):
            try:
                assert destination.resolve().parent == project and source.resolve().parent == project
                assert not source.exists() and destination.is_dir()
                destination.rename(source)
                assert Inventory(source) == fingerprint
            except Exception:
                failures.append(dict(source=str(source), destination=str(destination), error=traceback.format_exc()))
        report["source_restored"] = not failures and len(retained) == 3
        if failures:
            report["restore_failures"] = failures
            raise RuntimeError(("Private source restoration incomplete", failures))


class BackgroundKeys:
    def __init__(self, run, report):
        self._run = run
        self._report = report
        self._user = ctypes.WinDLL("user32", use_last_error=True)
        self._user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        self._user.GetForegroundWindow.restype = wintypes.HWND
        self._user.IsWindow.argtypes = [wintypes.HWND]
        self._user.IsWindowVisible.argtypes = [wintypes.HWND]
        self._user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        self._user.PostMessageW.restype = wintypes.BOOL
        self._user.MapVirtualKeyW.argtypes = [wintypes.UINT, wintypes.UINT]
        self._user.MapVirtualKeyW.restype = wintypes.UINT
        self._window = run.window_handle
        self._foreground = self._user.GetForegroundWindow()
        self._held = set()
        report["input"] = dict(method="targeted WM_KEYDOWN/WM_KEYUP", foreground_initial=int(self._foreground or 0), messages=[])
        self.Guard()

    def Guard(self):
        owner = wintypes.DWORD()
        self._user.GetWindowThreadProcessId(self._window, ctypes.byref(owner))
        foreground = self._user.GetForegroundWindow()
        visible = bool(self._user.IsWindowVisible(self._window))
        assert self._user.IsWindow(self._window) and owner.value == self._run.pid
        assert not visible and foreground != self._window, ("Player window became visible or foreground", visible, foreground)
        # Record any user change in foreground without attempting to restore or claim it.
        if foreground != self._foreground:
            self._report["input"].setdefault("foreground_changes", []).append(int(foreground or 0))
            self._foreground = foreground

    def Key(self, key, up=False):
        self.Guard()
        scan = self._user.MapVirtualKeyW(key, 0)
        lparam = 1 | (scan << 16) | ((1 << 30) | (1 << 31) if up else 0)
        message = 0x0101 if up else 0x0100
        if not up:
            self._held.add(key)
        if not self._user.PostMessageW(self._window, message, key, lparam):
            raise OSError(ctypes.get_last_error(), "PostMessageW failed")
        self._report["input"]["messages"].append(dict(key=key, up=up, time=time.time()))
        if up:
            self._held.discard(key)

    def Tap(self, key, duration=0.22):
        try:
            self.Key(ord(key))
            time.sleep(duration)
        finally:
            self.Release()

    def Release(self):
        for key in tuple(self._held):
            self.Key(key, True)


def StagePlayerSuite(repo, output, player_bin, build_tool):
    """Stage the standard paired suite into this run using the production CMake publisher."""
    repo, output, player_bin = Path(repo).resolve(), Path(output).resolve(), Path(player_bin).resolve()
    assert output.is_relative_to(Path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m4").resolve())
    assert not output.exists()
    RejectLinks(output)
    # Locate the suite tool only within this build's artifact tree.
    build_tool = Path(build_tool).resolve(strict=True)
    out_roots = [parent for parent in build_tool.parents if parent.name.lower() == "out"]
    assert len(out_roots) == 1, build_tool
    artifact_root = out_roots[0].parent
    assert artifact_root.is_relative_to(Path("F:/AiluEngine/TestArtifacts/game-creation-toolkit").resolve())
    assert player_bin.is_relative_to(artifact_root)
    suite_tool = out_roots[0] / "tools/runtime-suite/x64/debug/AiluRuntimeSuite.exe"
    assert suite_tool.is_file(), suite_tool
    assert Fingerprint(suite_tool.parent / "Engine_d.dll") == Fingerprint(player_bin / "Engine_d.dll"), "Suite tool and Player Engine differ"
    for path in (player_bin / "Player.exe", player_bin / "Engine_d.dll", suite_tool):
        assert path.is_file(), path
    output.mkdir(parents=True)
    database = output / "fixture-project.json"
    SaveJson(database, {"assets": [{"guid": "c5b9c9e1-21a2-4c3e-9bb5-cb4d1be9a0c1",
                                    "path": "project://Scenes/minimal_scene.almap", "type": "Ailu::SceneManagement::Scene"}]})
    parent = output / "package"
    values = dict(package_parent=parent, package_directory=parent / "debug", configuration="Debug",
                  player_file=player_bin / "Player.exe", player_name="Player.exe",
                  engine_file=player_bin / "Engine_d.dll", engine_name="Engine_d.dll",
                  dxc_directory=player_bin, pix_file=player_bin / "WinPixEventRuntime.dll",
                  fbx_file=player_bin / "libfbxsdk.dll", player_config=repo / "Player/player.package.json",
                  engine_config=repo / "Editor/EngineConfig.json", project_database=database,
                  scene_file=repo / "Player/RuntimeFixtures/minimal_scene.almap",
                  interop_directory=repo / "Engine/Inc/Render", engine_resources=repo / "Engine/Res", suite_tool=suite_tool)
    lines = []
    for name, value in values.items():
        value = value.as_posix() if isinstance(value, Path) else value
        assert "]==]" not in value
        lines.append(f"set({name} [==[{value}]==])")
    inputs = output / "suite-input.cmake"
    inputs.write_text("\n".join(lines) + "\n", encoding="utf-8")
    with (output / "stage.stdout.log").open("wb") as stdout, (output / "stage.stderr.log").open("wb") as stderr:
        result = subprocess.run(["cmake", "-Dsuite_input=" + inputs.as_posix(), "-P",
                                 str(repo / "Scripts/cmake/StagePlayerSuite.cmake")],
                                stdout=stdout, stderr=stderr, creationflags=subprocess.CREATE_NO_WINDOW, timeout=600)
    assert result.returncode == 0, ("Standard suite staging failed", output)
    assert (parent / "debug/RuntimeSuite.json").is_file()
    return parent / "debug"


def RunPark(repo, project, output, build_tool, player_suite, expected):
    """Build the actual profile, relocate the verified package, and exercise ordinary input."""
    repo, project, output = Path(repo).resolve(), Path(project).resolve(), Path(output).resolve()
    build_tool, player_suite = Path(build_tool).resolve(), Path(player_suite).resolve()
    root = Path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m4").resolve(strict=True)
    assert project.is_relative_to(root) and output.is_relative_to(root) and not output.exists()
    RejectLinks(project)
    RejectLinks(output)
    assert build_tool.is_file() and (player_suite / "Player.exe").is_file()
    output.mkdir(parents=True)
    descriptor, = project.glob("*.ailuproject")
    package = project / "Build/GameCreationM4" / output.name
    report = dict(result="FAIL", project=str(project), package=str(package), checks={}, events=[], captures={})
    run = None
    keys = None

    def Check(name, condition, evidence=None):
        report["checks"][name] = dict(passed=bool(condition), evidence=evidence)
        assert condition, (name, evidence)

    def WaitEvent(phase, after, predicate=lambda event: True, timeout=15):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            keys.Guard()
            if run.process.poll() is not None:
                raise RuntimeError("Owned Player exited during native input")
            events = []
            for item in run.Events():
                if item.get("type") == "M4Kit" and item.get("entity_guid") == expected["controller_guid"]:
                    payload = json.loads(item["payload"])
                    if payload.get("kind") == "park":
                        events.append(dict(payload=payload, frame=item.get("application_frame")))
            for event in events[after:]:
                if event["payload"].get("phase") == phase and predicate(event["payload"]):
                    report["events"] = events
                    return event, len(events)
            time.sleep(0.08)
        report["events"] = events
        raise TimeoutError(("No matching native Player event", phase, after, events[-8:]))

    def WaitEntity(guid, present, timeout=10):
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            keys.Guard()
            if run.process.poll() is not None:
                raise RuntimeError("Owned Player exited during entity observation")
            snapshot = run.Snapshot()
            matches = [entity for entity in snapshot["entities"] if (entity.get("guid") or entity.get("entity_guid")) == guid]
            assert len(matches) <= 1, matches
            last = dict(frame=snapshot.get("engine_frame"), entities=matches)
            if bool(matches) == present:
                return last
            time.sleep(0.08)
        raise TimeoutError(("Player entity observation did not reach expected state", guid, present, last))

    try:
        if not (player_suite / "RuntimeSuite.json").is_file():
            player_suite = StagePlayerSuite(repo, output / "standard-suite", player_suite, build_tool)
        report["standard_suite"] = str(player_suite)
        Invoke([build_tool, "build", "--project", descriptor, "--profile", "windows_development", "--engine-root",
                repo / "Engine/Res", "--player", player_suite / "Player.exe", "--engine-config", player_suite / "EngineConfig.json",
                "--output", package, "--report", output / "build-report.json", "--build-id", output.name, "--no-build-player"],
               output, "build")
        with HiddenProjectSources(project, report) as hidden:
            run = PlayerRun(package, output / "relocated-player", build_tool, expected_scene="project://Scenes/Main.almap",
                            unavailable_source_roots=hidden, graphics_mode="hidden-compat")
            try:
                run.Initialize()
                Check("scene_guid", run.expected_scene_guid == expected["scene_guid"], run.expected_scene_guid)
                keys = BackgroundKeys(run, report)
                ready, cursor = WaitEvent("ready", 0)
                Check("initial_balance", ready["payload"]["balance"] == 100 and ready["payload"]["count"] == 0, ready)
                report["captures"]["ready"] = run.Capture("ready")
                # Each transition must be caused by a new native key press and a new owner-tagged event.
                keys.Tap("P")
                placed, cursor = WaitEvent("place", cursor, lambda p: p["ok"] is True)
                Check("purchase", placed["payload"]["balance"] == 75 and placed["payload"]["count"] == 1 and
                      bool(placed["payload"].get("entity_guid")), placed)
                placed_guid = placed["payload"]["entity_guid"]
                placed_snapshot = WaitEntity(placed_guid, True)
                Check("placed_entity_world_position", math.dist(placed_snapshot["entities"][0]["position"], [0, 0.65, 0]) < 0.01,
                      placed_snapshot)
                report["captures"]["placed"] = run.Capture("placed")
                keys.Tap("P")
                duplicate, cursor = WaitEvent("place", cursor, lambda p: p["ok"] is False)
                Check("occupied_no_charge", duplicate["payload"]["balance"] == 75 and duplicate["payload"]["count"] == 1 and
                      duplicate["payload"]["reason"] == "occupied", duplicate)
                keys.Tap("R")
                removed, cursor = WaitEvent("remove", cursor)
                Check("remove_no_refund", removed["payload"]["ok"] is True and removed["payload"]["balance"] == 75 and
                      removed["payload"]["count"] == 0 and removed["payload"]["entity_guid"] == placed_guid, removed)
                Check("removed_entity_absent", True, WaitEntity(placed_guid, False))
                keys.Tap("C")
                canceled, cursor = WaitEvent("cancel", cursor)
                Check("cancel_no_charge", canceled["payload"]["balance"] == 75 and canceled["payload"]["count"] == 0, canceled)
                keys.Tap("P")
                replaced, cursor = WaitEvent("place", cursor, lambda p: p["ok"] is True)
                Check("released_cell_reusable", replaced["payload"]["balance"] == 50 and replaced["payload"]["count"] == 1 and
                      replaced["payload"]["entity_guid"] != placed_guid, replaced)
                Check("replacement_entity_present", True, WaitEntity(replaced["payload"]["entity_guid"], True))
                keys.Tap("E")
                interaction, cursor = WaitEvent("interact", cursor)
                Check("interact", interaction["payload"]["ok"] is True and
                      interaction["payload"]["entity_guid"] == replaced["payload"]["entity_guid"], interaction)
                keys.Tap("I")
                invalid, cursor = WaitEvent("place", cursor, lambda p: p["ok"] is False)
                Check("invalid_no_charge", invalid["payload"]["balance"] == 50 and invalid["payload"]["count"] == 1 and
                      invalid["payload"]["reason"] == "outside_grid", invalid)
                keys.Tap("N")
                selected, cursor = WaitEvent("select", cursor)
                Check("free_cell_selected", selected["payload"]["x"] == 1 and selected["payload"]["z"] == 0, selected)
                keys.Tap("F")
                failed, cursor = WaitEvent("place", cursor, lambda p: p["ok"] is False)
                Check("spawn_failure_no_charge", failed["payload"]["balance"] == 50 and failed["payload"]["count"] == 1 and
                      failed["payload"]["reason"] == "creation_failed", failed)
                keys.Tap("B")
                expensive, cursor = WaitEvent("place", cursor, lambda p: p["ok"] is False)
                Check("insufficient_no_charge", expensive["payload"]["balance"] == 50 and expensive["payload"]["count"] == 1 and
                      expensive["payload"]["reason"] == "insufficient_funds", expensive)
                def CameraPosition():
                    matches = [entity for entity in run.Snapshot()["entities"] if entity["name"] == "KitCamera"]
                    assert len(matches) == 1, matches
                    return matches[0]["position"]
                before_camera = CameraPosition()
                keys.Tap("Q", duration=0.5)
                camera_event, cursor = WaitEvent("camera", cursor)
                deadline = time.monotonic() + 5
                after_camera = CameraPosition()
                while math.dist(before_camera, after_camera) < 0.1 and time.monotonic() < deadline:
                    keys.Guard()
                    time.sleep(0.08)
                    after_camera = CameraPosition()
                Check("native_orbit", math.dist(before_camera, after_camera) >= 0.1,
                      dict(event=camera_event, before=before_camera, after=after_camera))
                keys.Guard()
                run.Close()
                report["player"] = run.record
            finally:
                if keys is not None:
                    keys.Release()
                if run is not None:
                    run.Cleanup()
                    report["player"] = run.record
        report["result"] = "PASS"
    except BaseException:
        report["error"] = traceback.format_exc()
        raise
    finally:
        SaveJson(output / "park-player-report.json", report)
    return report
