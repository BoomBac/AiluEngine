"""Native M5 scene visual recipes, fixed-camera captures and persistence checks."""
import argparse
import copy
import ctypes
from ctypes import wintypes
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import traceback

sys.dont_write_bytecode = True
from acceptance import Fixture, RunEditor, Write

kLight = "Ailu.ECS.LightComponent"
kTransform = "Ailu.ECS.TransformComponent"
kCamera = "Ailu.ECS.CCamera"
kIntensity = "_light._intensity"
kRotation = "_local_transform._rotation"
kProjection = "_camera._type"


def Digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def Equivalent(left, right):
    if type(left) in (int, float) and type(right) in (int, float):
        return math.isclose(left, right, rel_tol=1e-5, abs_tol=1e-6)
    if isinstance(left, dict) and isinstance(right, dict):
        return left.keys() == right.keys() and all(Equivalent(left[k], right[k]) for k in left)
    if isinstance(left, list) and isinstance(right, list):
        return len(left) == len(right) and all(Equivalent(a, b) for a, b in zip(left, right))
    return left == right


def Fields(scene, guid, requested):
    entity = scene.Inspect(guid, components=[dict(type=kind, property_paths=paths) for kind, paths in requested.items()])
    components = {component["type"]: component.get("properties", {}) for component in entity["components"]}
    return {kind: {path: components[kind][path] for path in paths} for kind, paths in requested.items()}


def Audit(project, label, row):
    session = json.loads((project / ".ailu/editor_session.json").read_text(encoding="utf-8-sig"))
    user = ctypes.WinDLL("user32", use_last_error=True)
    user.GetForegroundWindow.restype = wintypes.HWND
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.IsWindowVisible.argtypes = [wintypes.HWND]
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    windows = []

    def Owner(handle):
        pid = wintypes.DWORD()
        user.GetWindowThreadProcessId(handle, ctypes.byref(pid))
        return pid.value

    @callback
    def Visit(handle, _):
        if Owner(handle) == session["pid"]:
            windows.append(dict(handle=int(handle), visible=bool(user.IsWindowVisible(handle))))
        return True

    user.EnumWindows(Visit, 0)
    foreground = Owner(user.GetForegroundWindow())
    row.setdefault("desktop", []).append(dict(label=label, pid=session["pid"], foreground_pid=foreground, windows=windows))
    assert foreground != session["pid"] and windows and not any(window["visible"] for window in windows)


def Numeric(paths, pairs, sprite=False):
    from PIL import Image, ImageChops, ImageStat
    result = dict(images={}, differences={})
    images = {}
    for label, path in paths.items():
        with Image.open(path) as source:
            image = source.convert("RGB")
        assert image.size == (960, 540), (label, image.size)
        images[label] = image
        result["images"][label] = dict(sha256=Digest(path), size=list(image.size),
                                       mean=ImageStat.Stat(image).mean, stddev=ImageStat.Stat(image).stddev)
    for first, second in pairs:
        box = (432, 222, 528, 318) if sprite else (0, 0, 960, 540)
        difference = ImageChops.difference(images[first].crop(box), images[second].crop(box))
        result["differences"][first + "-" + second] = dict(box=list(box), mean=ImageStat.Stat(difference).mean)
    if sprite:
        center = ImageStat.Stat(images["unlit"].crop((432, 222, 528, 318))).mean
        corner = ImageStat.Stat(images["unlit"].crop((0, 0, 96, 96))).mean
        result["sprite_center"] = center
        result["background_corner"] = corner
        assert max(abs(a - b) for a, b in zip(center, corner)) > 8, result
        assert max(result["differences"]["unlit-lit"]["mean"]) < 3, result
    else:
        for pair in pairs:
            key = "-".join(pair)
            assert max(result["differences"][key]["mean"]) > 0.1, result
    return result


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "editor", "mcp", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    repo, output = args.repo.resolve(), args.output.resolve()
    assert output.is_relative_to(Path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m5").resolve())
    sys.path[:0] = [str(repo / "Tools/GameCreation"), str(repo / "Tools/GameCreation/examples"), str(repo / "Test")]
    from ailu import connect
    from ui_kit.author import Build, Build2D

    runner = ["dotnet", str(args.mcp.resolve())]
    report = dict(result="FAIL", source="PASS", native_runtime="NOT_RUN", capture_transport="NOT_RUN",
                  numeric="NOT_RUN", visual_review="NOT_RUN", projects={}, command=sys.argv,
                  editor_sha256=Digest(args.editor), mcp_sha256=Digest(args.mcp),
                  engine_sha256=Digest(args.editor.parent / "Engine_d.dll"))
    diff = subprocess.check_output(["git", "-C", str(repo), "diff", "--binary"])
    (output / "source.diff").write_bytes(diff)
    report["source_diff_sha256"] = hashlib.sha256(diff).hexdigest()
    hashes = {str(path.relative_to(repo)): Digest(path) for path in (repo / "Tools/GameCreation").rglob("*")
              if path.is_file() and "__pycache__" not in path.parts}
    Write(output / "tool-source-hashes.json", hashes)
    report["commit"] = subprocess.check_output(["git", "-C", str(repo), "rev-parse", "HEAD"], text=True).strip()

    try:
        for kind in ("park", "sprite"):
            root = output / kind
            root.mkdir()
            project, descriptor, runtime = Fixture(repo, root)
            row = report["projects"][kind] = dict(result="FAIL", project=str(project))
            authored = {}
            persisted = {}
            captures = {}

            def Capture(game, label, camera):
                path = root / (label + ".png")
                response = game.Capture(view="camera", camera_guid=camera, output=path, width=960, height=540)
                captures[label] = path
                row.setdefault("captures", {})[label] = dict(response=response, sha256=Digest(path))
                return path

            def Author():
                Audit(project, "author", row)
                with connect(project=project, runner=runner, allow_write=True, trace_path=root / "author.trace.jsonl") as game:
                    authored.update(Build(game, repo) if kind == "park" else Build2D(game, repo))
                    row["authored"] = authored
                    scene, visuals = game.Scene(), game.Visuals()
                    state = authored["visual_state"]
                    sun = state["light_guid"]
                    camera = authored["entities"]["camera"]
                    requested = {kLight: ["_type", "_light._light_color", "_light._use_color_temperature", kIntensity,
                                          "_light._intensity_unit", "_shadow._is_cast_shadow"], kTransform: [kRotation]}
                    if kind == "park":
                        state = visuals.Restore(scene, state)
                        baseline = Fields(scene, sun, requested)
                        Capture(game, "baseline", camera)
                        change = visuals.Preview("stylized-outdoor", scene, state=state)
                        row["outdoor_preview"] = dict(fields=change.affected_fields, diagnostics=change.diagnostics,
                                                      preview=change.preview)
                        state = visuals.Apply(change)
                        Capture(game, "outdoor", camera)
                        repeat = visuals.Preview("stylized-outdoor", scene, state=state)
                        assert repeat.preview.get("no_change") and not repeat.affected_fields
                        count_before = scene.Query(required_components=[kLight])["items"]
                        state = visuals.Apply(repeat)
                        count_after = scene.Query(required_components=[kLight])["items"]
                        assert count_before == count_after and state["light_guid"] == sun and any(item["entity_guid"] == sun for item in count_after)
                        row["repeat"] = dict(preview=repeat.preview, count_before=len(count_before), count_after=len(count_after))
                        state = visuals.Apply(visuals.Preview("cozy-interior", scene, state=state))
                        Capture(game, "cozy", camera)
                        state = visuals.Restore(scene, state)
                        assert Equivalent(baseline, Fields(scene, sun, requested)), "Light restoration differs"
                        row["restore_fields"] = "PASS"
                        stale = copy.deepcopy(state)
                        plan = scene.Plan()
                        plan.SetProperty(sun, kLight, "_shadow._is_cast_shadow",
                                         not baseline[kLight]["_shadow._is_cast_shadow"])
                        plan.Apply()
                        revision = scene.revision
                        try:
                            visuals.Preview("stylized-outdoor", scene, state=stale)
                        except ValueError as error:
                            row["manual_conflict"] = str(error)
                        else:
                            raise AssertionError("Manual edit accepted stale visual receipt")
                        assert game.Call("editor.get_state")["scene_edit_revision"] == revision
                        state = visuals.Capture(scene, sun)
                        state = visuals.Apply(visuals.Preview("stylized-outdoor", scene, state=state))
                    else:
                        requested[kCamera] = [kProjection]
                        camera_fields = Fields(scene, camera, {kCamera: [kProjection]})
                        assert camera_fields[kCamera][kProjection] == 0
                        Capture(game, "unlit", camera)
                        # A separate ordinary transaction changes the sun only. The sprite shader
                        # samples its texture and color without evaluating scene lights.
                        plan = scene.Plan()
                        plan.SetProperty(sun, kLight, kIntensity, 3000.0)
                        plan.Apply()
                        Capture(game, "lit", camera)
                        plan = scene.Plan()
                        plan.SetProperty(sun, kLight, kIntensity, 0.0)
                        plan.Apply()
                    persisted["light"] = Fields(scene, sun, {kLight: requested[kLight], kTransform: requested[kTransform]})
                    persisted["camera"] = Fields(scene, camera, {kCamera: [kProjection]})
                    persisted["sun"] = sun
                    persisted["camera_guid"] = camera
                    persisted["scene_guid"] = scene.guid
                    scene.Save()
                    row["persisted"] = copy.deepcopy(persisted)
                    Audit(project, "author-finished", row)

            def Reopen():
                Audit(project, "reopen", row)
                with connect(project=project, runner=runner, allow_write=True, trace_path=root / "reopen.trace.jsonl") as game:
                    scene = game.Scene()
                    assert scene.guid == persisted["scene_guid"]
                    light = Fields(scene, persisted["sun"], {kLight: list(persisted["light"][kLight]), kTransform: [kRotation]})
                    camera = Fields(scene, persisted["camera_guid"], {kCamera: [kProjection]})
                    assert Equivalent(light, persisted["light"]), (light, persisted["light"])
                    assert Equivalent(camera, persisted["camera"]), (camera, persisted["camera"])
                    row["reopen_fields"] = "PASS"
                    Capture(game, "reopened", persisted["camera_guid"])
                    Audit(project, "reopen-finished", row)

            RunEditor(args.editor, descriptor, runtime, True, "author", root, Author)
            RunEditor(args.editor, descriptor, runtime, True, "reopen", root, Reopen)
            row["native_runtime"] = "PASS"
            row["capture_transport"] = "PASS"
            row["numeric"] = Numeric(captures, [("unlit", "lit")] if kind == "sprite" else
                                     [("baseline", "outdoor"), ("outdoor", "cozy")], sprite=kind == "sprite")
            row["result"] = "AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED"
            Write(root / "report.json", row)
        report.update(native_runtime="PASS", capture_transport="PASS", numeric="PASS",
                      result="AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED")
    except BaseException:
        report["error"] = traceback.format_exc()
        raise
    finally:
        Write(output / "report.json", report)


if __name__ == "__main__":
    Main()
