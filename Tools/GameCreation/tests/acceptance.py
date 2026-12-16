"""Run the M1 acceptance in a task-owned Empty project. Launch through run_acceptance.ps1."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback
import uuid

sys.dont_write_bytecode = True


def Write(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding="utf-8")


def WaitSession(process, path, project):
    deadline = time.monotonic() + 150
    while time.monotonic() < deadline:
        if process.poll() is not None:
            raise RuntimeError(f"Owned Editor exited with {process.returncode}")
        if path.exists():
            try:
                session = json.loads(path.read_text(encoding="utf-8-sig"))
            except json.JSONDecodeError:
                time.sleep(0.2)
                continue
            assert session["pid"] == process.pid
            assert Path(session["project_path"]).resolve() == project.resolve()
            return session
        time.sleep(0.2)
    raise TimeoutError("Owned Editor did not publish a session")


def Stop(process):
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]

    @callback_type
    def Close(handle, _):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
        if pid.value == process.pid:
            user32.PostMessageW(handle, 0x0010, 0, 0)
        return True

    user32.EnumWindows(Close, 0)
    process.wait(timeout=30)
    assert process.returncode == 0, process.returncode


def Fixture(repo, root):
    project = root / "project"
    shutil.copytree(repo / "Engine/Res/ProjTemplate/empty", project)
    descriptor = project / "empty.ailuproject"
    data = json.loads(descriptor.read_text(encoding="utf-8-sig"))
    data.update(_project_name="GameCreationM1", _project_guid=str(uuid.uuid4()))
    Write(descriptor, data)
    runtime = root / "runtime"
    runtime.mkdir()
    for name in ("EngineConfig.json", "EditorConfig.json", "dock_layout.json", "imgui.ini"):
        shutil.copy2(repo / "Editor" / name, runtime / name)
    config = runtime / "EditorConfig.json"
    settings = json.loads(config.read_text(encoding="utf-8-sig"))
    settings["_scene_path"] = ""
    Write(config, settings)
    return project, descriptor, runtime


def RunEditor(editor, descriptor, runtime, grant, label, root, work):
    session_path = descriptor.parent / ".ailu/editor_session.json"
    assert not session_path.exists(), "Refuse to replace an existing session"
    args = [str(editor), str(descriptor), "--editor-user-dir", str(runtime), "--dock-layout", str(runtime / "dock_layout.json")]
    if grant:
        args.append("--automation-grant=all")
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 0
    with (root / f"{label}.stdout.log").open("wb") as stdout, (root / f"{label}.stderr.log").open("wb") as stderr:
        process = subprocess.Popen(args, cwd=runtime, stdout=stdout, stderr=stderr, startupinfo=startup)
        session = None
        try:
            session = WaitSession(process, session_path, descriptor.parent)
            Write(root / f"{label}.session.json", session)
            work()
        finally:
            if process.poll() is None:
                try:
                    Stop(process)
                except Exception:
                    process.kill()
                    process.wait(timeout=20)
                    raise
            if session and process.returncode == 0 and session_path.exists():
                actual = json.loads(session_path.read_text(encoding="utf-8-sig"))
                assert all(actual.get(key) == session.get(key) for key in ("pid", "session_id", "pipe_name", "project_path"))
                session_path.unlink()


def Reject(call, expected_type, code=None):
    try:
        call()
    except expected_type as error:
        if code is not None:
            assert getattr(error, "code", None) == code, error
        return dict(type=type(error).__name__, code=getattr(error, "code", None), message=str(error),
                    details=getattr(error, "details", None))
    raise AssertionError("Expected rejection")


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "editor", "mcp", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    repo, root = args.repo.resolve(), args.output.resolve()
    sys.path.insert(0, str(repo / "Tools/GameCreation"))
    sys.path.insert(0, str(repo / "Tools/GameCreation/examples"))
    from ailu import connect
    from ailu.transport import McpError
    from cold_courtyard import Build, Adjust

    project, descriptor, runtime = Fixture(repo, root)
    runner = ["dotnet", str(args.mcp.resolve())]
    report = dict(result="FAIL", project=str(project), editor=str(args.editor), mcp=str(args.mcp))
    saved = {}

    def Digest(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()

    def Git(*arguments):
        return subprocess.check_output(["git", "-C", str(repo), *arguments], text=True, encoding="utf-8").strip()

    diff = subprocess.check_output(["git", "-C", str(repo), "diff", "--binary"])
    (root / "source.diff").write_bytes(diff)
    source_hashes = {str(p.relative_to(repo)): Digest(p) for p in (repo / "Tools/GameCreation").rglob("*")
                     if p.is_file() and "__pycache__" not in p.parts}
    Write(root / "tool-source-hashes.json", source_hashes)
    report["provenance"] = dict(source_diff="source.diff", source_diff_sha256=hashlib.sha256(diff).hexdigest(),
                                tool_source_hashes="tool-source-hashes.json",
                                commit=Git("rev-parse", "HEAD"), status=Git("status", "--porcelain"),
                                editor_sha256=Digest(args.editor), mcp_sha256=Digest(args.mcp),
                                engine_sha256=Digest(args.editor.parent / "Engine_d.dll"),
                                command=sys.argv, python=sys.version)

    def ReadOnly():
        with connect(project=project, runner=runner) as game:
            report["local_write_denied"] = Reject(lambda: game.Call("scene.create_entity", {"name": "Forbidden"}), PermissionError)
        impostor = root / "other-project"
        (impostor / ".ailu").mkdir(parents=True)
        shutil.copy2(project / ".ailu/editor_session.json", impostor / ".ailu/editor_session.json")
        def WrongProject():
            with connect(project=impostor, runner=runner):
                raise AssertionError("Mismatched session was accepted")
        report["cross_project_session"] = Reject(WrongProject, McpError, "session_invalid")
        with connect(project=project, runner=runner, allow_write=True) as game:
            report["host_write_denied"] = Reject(lambda: game.Call("scene.create_entity", {"name": "Forbidden"}), McpError, "permission_denied")
            assert not game.Call("scene.query_entities", {"name": "Forbidden", "name_match": "exact"})["items"]

    def Cli():
        import os
        recipe_path = root / "cli-preview.json"
        Write(recipe_path, dict(id="CliPreview", entities=[dict(id="one", name="CliPreview")]))
        environment = os.environ.copy()
        environment["PYTHONPATH"] = str(repo / "Tools/GameCreation")
        base = [sys.executable, "-B", "-m", "ailu", "--project", str(project), "--runner", json.dumps(runner)]
        report["cli"] = {}
        for label, command in (("inspect", ["inspect"]), ("preview", ["apply", str(recipe_path), "--preview"])):
            result = subprocess.run(base + command, capture_output=True, text=True, encoding="utf-8", timeout=120, env=environment)
            (root / f"cli-{label}.stdout.json").write_text(result.stdout, encoding="utf-8")
            (root / f"cli-{label}.stderr.log").write_text(result.stderr, encoding="utf-8")
            data = json.loads(result.stdout)
            assert result.returncode == 0 and data["ok"], (result.returncode, data)
            report["cli"][label] = dict(exit_code=result.returncode, result=data)
        with connect(project=project, runner=runner) as game:
            assert not game.Call("scene.query_entities", dict(name="CliPreview", name_match="exact"))["items"]

    def Compare():
        import inspect
        comparison_count = 64

        def Raw(game):
            state = game.Call("editor.get_state")
            for index in range(comparison_count):
                entity = game.Call("scene.create_entity", {"name": f"Raw_{index}"})["entity_guid"]
                target = dict(kind="component", scene_guid=state["scene_guid"], entity_guid=entity,
                              component_type="Ailu.ECS.TransformComponent")
                game.Call("scene.set_property", dict(target=target, property_path="_local_transform._position", value=[index, 1, 0]))
            for _ in range(comparison_count * 2):
                game.Call("editor.undo")

        def Sdk(game):
            plan = game.Scene().Plan()
            for index in range(comparison_count):
                entity = plan.CreateEntity(f"Sdk_{index}")
                plan.SetProperty(entity, "Ailu.ECS.TransformComponent", "_local_transform._position", [index, 1, 0])
            plan.Apply()
            game.Call("editor.undo")

        report["comparison"] = {}
        for name, operation in (("raw", Raw), ("sdk", Sdk)):
            trace = root / f"comparison-{name}.jsonl"
            start = time.monotonic()
            with connect(project=project, runner=runner, allow_write=True, trace_path=trace) as game:
                operation(game)
            records = [json.loads(line) for line in trace.read_text(encoding="utf-8").splitlines()]
            calls = [record for record in records if record["request"].get("method") == "tools/call"]
            report["comparison"][name] = dict(objects=comparison_count, seconds=time.monotonic() - start, rpc_calls=len(calls),
                                               source_lines=len(inspect.getsourcelines(operation)[0]), trace=str(trace))
    def Create():
        start = time.monotonic()
        with connect(project=project, runner=runner, allow_write=True, trace_path=root / "create.trace.jsonl") as game:
            before = game.Call("scene.query_entities", {"name": "M1_", "name_match": "prefix", "limit": 256})
            plan = Build(game.Scene(), prefix="M1")
            preview = plan.Preview()
            after_preview = game.Call("scene.query_entities", {"name": "M1_", "name_match": "prefix", "limit": 256})
            assert before == after_preview, "Preview mutated the scene"
            receipt = plan.Apply()
            items = game.Call("scene.query_entities", {"name": "M1_", "name_match": "prefix", "limit": 256})["items"]
            assert len(items) >= 64, len(items)
            saved.update({item["name"]: item["entity_guid"] for item in items})
            report["created"] = dict(count=len(items), seconds=time.monotonic() - start, receipt=receipt, preview=preview)
            game.Call("editor.undo")
            assert not game.Call("scene.query_entities", {"name": "M1_", "name_match": "prefix"})["items"]
            game.Call("editor.redo")
            redone = game.Call("scene.query_entities", {"name": "M1_", "name_match": "prefix", "limit": 256})["items"]
            assert {item["name"]: item["entity_guid"] for item in redone} == saved
            manual = game.Call("scene.create_entity", {"name": "ManualKeep"})["entity_guid"]
            manual_plan = game.Scene().Plan()
            manual_plan.SetProperty(manual, "Ailu.ECS.TransformComponent", "_local_transform._position", [2, 3, 4])
            manual_plan.Apply()
            saved["ManualKeep"] = manual
            scene = game.Scene()
            edit = Adjust(scene, saved["M1_Camera"])
            edit.Preview()
            edit.Apply()
            table = saved["M1_Table_0_0"]
            # Use a registered material with an authored shader and color. Shader parameters are not exposed
            # by the current asset.set_property adapter.
            material = game.ResolveAsset("engine://Materials/MAT_Red.alasset", "Ailu.Render.Material")
            report["material_source"] = dict(uri=material["path"], guid=material["asset_guid"],
                                               shader_parameter_edit="UNSUPPORTED; see acceptance-final-02")
            table_edit = game.Scene().Plan()
            table_edit.SetProperty(table, "Ailu.ECS.TransformComponent", "_local_transform._position", [-4, 1, -3])
            table_edit.SetProperty(table, "Ailu.ECS.StaticMeshComponent", "_material_guids", [material["asset_guid"]])
            table_edit.Preview()
            table_edit.Apply()
            report["edited"] = game.Call("scene.inspect_entity", {"entity_guid": table, "include_mesh_summary": True,
                                                                  "include_properties": True})
            assert report["edited"]["entity_guid"] == table
            saved["MaterialGuid"] = material["asset_guid"]
            saved["CubeGuid"] = game.ResolveAsset("engine://Meshs/src_res/cube.alasset", "Ailu.Render.Mesh")["asset_guid"]
            state = game.Call("editor.get_state")
            bad = [
                {"operation": "scene.create_entity", "temporary_id": "rollback", "arguments": {"name": "M1_Rollback"}},
                {"operation": "scene.set_property", "arguments": {"target": {"kind": "component", "scene_guid": state["scene_guid"],
                  "entity_guid": "$rollback", "component_type": "Ailu.ECS.TransformComponent"}, "property_path": "_invalid", "value": 1}}
            ]
            report["rollback"] = Reject(lambda: game.Call("editor.apply_transaction",
                {"expected_scene_guid": state["scene_guid"], "expected_scene_revision": state["scene_edit_revision"], "operations": bad}), McpError, "property_not_editable")
            assert report["rollback"]["details"]["state_restored"] is True, report["rollback"]
            failure = report["rollback"]["details"]
            assert (failure["failed_operation_index"], failure["operation"], failure["failed_stage"], failure["property_path"]) == (
                1, "scene.set_property", "execute", "_invalid"), failure
            assert not game.Call("scene.query_entities", {"name": "M1_Rollback", "name_match": "exact"})["items"]
            after = game.Call("editor.get_state")
            assert after["scene_edit_revision"] == state["scene_edit_revision"], (state, after)
            valid_operation = [{"operation": "scene.create_entity", "arguments": {"name": "M1_Guard"}}]
            recipe = {"id": "guard_check", "entities": [{"id": "guard", "name": "M1_Guard"}]}
            report["guards"] = []
            files_before = {str(p.relative_to(project)): Digest(p) for p in (project / "Assets").rglob("*") if p.is_file()}
            for guid, revision in ((str(uuid.uuid4()), state["scene_edit_revision"]),
                                   (state["scene_guid"], state["scene_edit_revision"] + 1)):
                guard = dict(expected_scene_guid=guid, expected_scene_revision=revision)
                for method, arguments in (("editor.apply_transaction", dict(guard, operations=valid_operation)),
                                          ("game.recipe.apply", dict(guard, recipe=recipe)), ("scene.save", guard)):
                    rejection = Reject(lambda: game.Call(method, arguments), McpError, "scene_revision_conflict")
                    assert rejection["code"] == "scene_revision_conflict", (method, rejection)
                    report["guards"].append(dict(method=method, **rejection))
            assert not game.Call("scene.query_entities", {"name": "M1_Guard", "name_match": "exact"})["items"]
            assert game.Call("editor.get_state")["scene_edit_revision"] == state["scene_edit_revision"]
            assert files_before == {str(p.relative_to(project)): Digest(p) for p in (project / "Assets").rglob("*") if p.is_file()}
            target = dict(kind="component", scene_guid=state["scene_guid"], entity_guid=table,
                          component_type="Ailu.ECS.StaticMeshComponent")
            wrong_type = [dict(operation="scene.set_property",
                               arguments=dict(target=target, property_path="_material_guids", value=[saved["CubeGuid"]]))]
            report["native_typed_ref"] = Reject(lambda: game.Call("editor.apply_transaction",
                dict(expected_scene_guid=state["scene_guid"], expected_scene_revision=state["scene_edit_revision"],
                     operations=wrong_type)), McpError, "command_failed")
            assert report["native_typed_ref"]["details"]["state_restored"] is True
            failure = report["native_typed_ref"]["details"]
            assert (failure["failed_operation_index"], failure["operation"], failure["property_path"]) == (
                0, "scene.set_property", "_material_guids"), failure
            bad_component = [dict(operation="scene.create_entity", temporary_id="bad", arguments=dict(name="BadComponent")),
                             dict(operation="scene.add_component", arguments=dict(entity_guid="$bad", component_type="Ailu.ECS.DoesNotExist"))]
            report["native_component"] = Reject(lambda: game.Call("editor.apply_transaction",
                dict(expected_scene_guid=state["scene_guid"], expected_scene_revision=state["scene_edit_revision"],
                     operations=bad_component)), McpError, "component_not_found")
            assert report["native_component"]["details"]["state_restored"] is True
            failure = report["native_component"]["details"]
            assert (failure["failed_operation_index"], failure["operation"], failure["failed_stage"]) == (
                1, "scene.add_component", "validate"), failure
            assert not game.Call("scene.query_entities", dict(name="BadComponent", name_match="exact"))["items"]
            assert game.Call("editor.get_state")["scene_edit_revision"] == state["scene_edit_revision"]
            report["bad_typed_ref"] = Reject(lambda: game.ResolveAsset("engine://Meshs/src_res/cube.alasset", "Ailu.Render.Material"), ValueError)
            report["cross_project"] = Reject(lambda: game.ResolveAsset("project://../outside.alasset", "Ailu.Render.Mesh"), ValueError)
            overflow = game.Scene().Plan()
            for index in range(256):
                overflow.CreateEntity(f"Overflow_{index}")
            report["over_limit"] = Reject(lambda: overflow.CreateEntity("Overflow"), ValueError)
            cyclic = game.Scene().Plan()
            first, second = cyclic.CreateEntity("CycleA"), cyclic.CreateEntity("CycleB")
            cyclic.SetParent(first, second)
            report["cycle"] = Reject(lambda: cyclic.SetParent(second, first), ValueError)
            asset_overflow = dict(id="too_many", assets=[dict(id=f"a{i}", kind="material", path=f"project://M{i}.alasset")
                                                        for i in range(65)])
            report["asset_limit"] = Reject(lambda: game.RecipePreview(asset_overflow), ValueError)
            script = game.ScriptCreate("project://Scripts/Standalone.alasset", "function OnUpdate() end\n")
            report["script_create"] = script
            recipe = dict(id="M1Recipe", version=1,
                          scripts=[dict(id="controller", path="project://Scripts/Recipe.alasset",
                                        source="function OnUpdate() end\n")],
                          entities=[dict(id="actor", name="RecipeProbe",
                                         components={"Ailu.ECS.ScriptComponent": {"_script_asset": "$controller"}})])
            recipe_state = game.Call("editor.get_state")
            preview = game.RecipePreview(recipe)
            assert preview["valid"], preview
            assert not game.Call("scene.query_entities", dict(name="RecipeProbe", name_match="exact"))["items"]
            applied = game.RecipeApply(recipe, scene_guid=recipe_state["scene_guid"],
                                       expected_scene_revision=recipe_state["scene_edit_revision"])
            assert applied["valid"], applied
            actor = game.Call("scene.query_entities", dict(name="RecipeProbe", name_match="exact"))["items"]
            assert len(actor) == 1
            recipe_state = game.Call("editor.get_state")
            replay = game.RecipeApply(recipe, scene_guid=recipe_state["scene_guid"],
                                      expected_scene_revision=recipe_state["scene_edit_revision"])
            assert replay["valid"], replay
            assert game.Call("scene.query_entities", dict(name="RecipeProbe", name_match="exact"))["items"] == actor
            source = project / "Assets/Scripts/Recipe.lua"
            source_hash = Digest(source)
            changed = json.loads(json.dumps(recipe))
            changed["scripts"][0]["source"] = "function OnUpdate() return 1 end\n"
            conflict = game.RecipePreview(changed)
            assert not conflict["valid"] and conflict["conflicts"], conflict
            recipe_state = game.Call("editor.get_state")
            rejection = Reject(lambda: game.RecipeApply(changed, scene_guid=recipe_state["scene_guid"],
                               expected_scene_revision=recipe_state["scene_edit_revision"]), McpError, "recipe_conflict")
            assert Digest(source) == source_hash
            assert game.Call("scene.query_entities", dict(name="RecipeProbe", name_match="exact"))["items"] == actor
            report["recipe"] = dict(preview=preview, applied=applied, replay=replay, conflict=rejection, source_sha256=source_hash)
            saved["RecipeProbe"] = actor[0]["entity_guid"]
            saved["RecipeScriptGuid"] = game.ResolveAsset("project://Scripts/Recipe.alasset", "Ailu.ScriptAsset")["asset_guid"]
            game.Scene().Save()
            report["capture"] = game.Capture(view="camera", camera_guid=saved["M1_Camera"], output=root / "garden.png",
                                               width=960, height=540)
        Write(root / "identities.json", saved)

    def Reopen():
        with connect(project=project, runner=runner, trace_path=root / "reopen.trace.jsonl") as game:
            items = game.Call("scene.query_entities", {"name": "M1_", "name_match": "prefix", "limit": 256})["items"]
            expected = {name: guid for name, guid in saved.items() if name.startswith("M1_")}
            assert {item["name"]: item["entity_guid"] for item in items} == expected
            table = game.Call("scene.inspect_entity", {"entity_guid": saved["M1_Table_0_0"], "include_mesh_summary": True,
                                                      "include_properties": True})
            assert table["entity_guid"] == saved["M1_Table_0_0"]
            assert table["mesh_data"]["mesh_guid"] == saved["CubeGuid"], table["mesh_data"]
            assert table["mesh_data"]["material_slots"][0]["asset_guid"] == saved["MaterialGuid"], table["mesh_data"]
            def Position(guid, position, parent=None):
                item = game.Call("scene.inspect_entity", dict(entity_guid=guid, include_properties=True))
                transform = next(c["properties"] for c in item["components"] if c["type"] == "Ailu.ECS.TransformComponent")
                actual = transform["_local_transform._position"]
                assert all(abs(a - b) < 1e-4 for a, b in zip(actual, position)), (actual, position)
                if parent:
                    assert item["parent_guid"] == parent, item
                return item
            Position(saved["M1_Table_0_0"], [-4, 1, -3])
            Position(saved["M1_Camera"], [0, 7.5, -16])
            Position(saved["ManualKeep"], [2, 3, 4])
            leg = game.Call("scene.inspect_entity", dict(entity_guid=saved["M1_TableLeg_0_0_-0.65_-0.4"]))
            assert leg["parent_guid"] == saved["M1_Table_0_0"], leg
            actual = leg["world_transform"]["position"]
            assert all(abs(a - b) < 1e-3 for a, b in zip(actual, [-4.65, 0.53, -3.4])), actual
            actor = game.Call("scene.inspect_entity", dict(entity_guid=saved["RecipeProbe"], include_properties=True))
            assert actor["entity_guid"] == saved["RecipeProbe"]
            script = next(c["properties"] for c in actor["components"] if c["type"] == "Ailu.ECS.ScriptComponent")
            assert script["_script_asset"] == saved["RecipeScriptGuid"], script
            report["reopened"] = dict(count=len(items), table=table, leg=leg, actor=actor)

    try:
        RunEditor(args.editor, descriptor, runtime, False, "readonly", root, ReadOnly)
        RunEditor(args.editor, descriptor, runtime, True, "create", root, lambda: (Cli(), Compare(), Create()))
        RunEditor(args.editor, descriptor, runtime, False, "reopen", root, Reopen)
        report["result"] = "PASS"
    except Exception:
        report["error"] = traceback.format_exc()
        raise
    finally:
        Write(root / "report.json", report)


if __name__ == "__main__":
    Main()
