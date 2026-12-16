"""M2 file-first iteration against a task-owned Editor. Run through run_lua_iteration.ps1."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import subprocess
import json
import os
from pathlib import Path
import sys
import time
import traceback
import uuid

sys.dont_write_bytecode = True
from acceptance import Fixture, RunEditor, Write


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "editor", "mcp", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    repo, output = args.repo.resolve(), args.output.resolve()
    sys.path[:0] = [str(repo / "Tools/GameCreation"), str(repo / "Test")]
    from ailu import connect
    from ailu.transport import McpError
    from NativeUIAuthoringAcceptance import Node, NormalizeChildReferences

    project, descriptor, runtime = Fixture(repo, output)
    runner = ["dotnet", str(args.mcp.resolve())]
    diff = subprocess.check_output(["git", "-C", str(repo), "diff", "--binary"])
    (output / "source.diff").write_bytes(diff)
    report = dict(result="FAIL", project=str(project), steps={}, timings={}, command=sys.argv,
                  editor_sha256=hashlib.sha256(args.editor.read_bytes()).hexdigest(),
                  engine_sha256=hashlib.sha256((args.editor.parent / "Engine_d.dll").read_bytes()).hexdigest(),
                  mcp_sha256=hashlib.sha256(args.mcp.read_bytes()).hexdigest(),
                  source_diff_sha256=hashlib.sha256(diff).hexdigest())
    source_template = (repo / "Tools/GameCreation/examples/lua_iteration/mover.lua").read_text(encoding="utf-8-sig")
    mover_uri = "project://Scripts/Mover.alasset"
    shared_uri = "project://Scripts/Shared.alasset"
    consumer_uri = "project://Scripts/Consumer.alasset"
    other_uri = "project://Scripts/Other.alasset"
    source_path = project / "Assets/Scripts/Mover.lua"
    identities = {}
    hud = {}
    overlay = {}

    def Source(version, speed):
        return source_template.replace('local version = "v1"', f'local version = "{version}"').replace("local speed = 1.0", f"local speed = {speed}")

    def Wait(read, predicate, label, seconds=45):
        deadline = time.monotonic() + seconds
        last = None
        while time.monotonic() < deadline:
            last = read()
            if predicate(last):
                return last
            time.sleep(0.2)
        raise TimeoutError(f"{label}: {str(last)[:1200]}")

    def Snapshot(game):
        return game.Call("gameplay.snapshot", dict(domains=["ui"], max_items=16, max_elements=256,
                                                   max_events=128, max_entities=64))

    def Events(snapshot, phase=None, version=None, name=None):
        result = []
        for event in snapshot["events"]:
            if event["type"] != "M2Iteration":
                continue
            payload = json.loads(event["payload"])
            if (phase is None or payload["phase"] == phase) and (version is None or payload["version"] == version) and (
                name is None or payload["name"] == name
            ):
                result.append(dict(event, decoded=payload))
        return result

    def Step(game, count):
        status = game.Call("gameplay.status")
        target = status["step_index"] + count
        game.Call("gameplay.step", dict(steps=count))
        return Wait(lambda: game.Call("gameplay.status"), lambda s: s["step_index"] >= target or not s["active"], "fixed steps")

    def AdvanceUntil(game, uri, predicate, label):
        # The deterministic gameplay owner drains ScriptSystem reloads on a requested step.
        deadline = time.monotonic() + 45
        last = None
        for _ in range(60):
            last = game.ScriptStatus(uri)
            if predicate(last):
                return last
            if time.monotonic() >= deadline:
                break
            Step(game, 1)
            time.sleep(0.2)
        raise TimeoutError(f"{label}: {last}")

    def Widget(snapshot, asset):
        widgets = snapshot["domains"]["ui"]["widgets"]
        matches = [w for w in widgets if w["asset_guid"] == asset["asset_guid"]]
        assert len(matches) == 1, matches
        return matches[0]

    def Element(widget, name):
        matches = [e for e in widget["layout"]["elements"] if e["name"] == name]
        assert len(matches) == 1, matches
        return matches[0]

    def StaleUI(game, handles):
        try:
            result = game.Call("ui.inspect", dict(widget_handles=handles, max_items=16, max_elements=64))
        except McpError as error:
            assert error.code == "invalid_handle", error
            return dict(rejected=error.code, details=error.details)
        assert not result["widgets"], result
        return result

    def Click(game, snapshot):
        deadline = time.monotonic() + 10
        attempts = []
        while time.monotonic() < deadline:
            widget = Widget(snapshot, hud)
            status = snapshot["status"]
            result = game.Call("ui.interact", dict(widget_handle=widget["handle"], element_guid=Element(widget, "Probe")["guid"],
                               action="pointer_click", expected_layout_revision=widget["layout"]["layout_revision"],
                               run_id=status["run_id"], run_instance=status["run_instance"]))
            attempts.append(result)
            if result["applied"]:
                assert result["clicked"], result
                report.setdefault("click_receipts", []).append(attempts)
                return
            # A rejected revision conflict has no input side effect. Re-observe before retrying.
            assert result["reason"] == "layout_revision_conflict", result
            snapshot = Snapshot(game)
            time.sleep(0.1)
        raise TimeoutError(f"HUD layout did not settle: {attempts[-3:]}")

    def CreateWidget(game, name, controls):
        schema = {item["type"].split("::")[-1]: item for item in game.Call("ui.describe")["controls"]}
        root = Node(schema, "Canvas", name + "Root")
        root["_children"] = []
        for index, (kind, label) in enumerate(controls):
            child = Node(schema, kind, label, "Canvas", (240, 40), (40, 40 + index * 60))
            if kind == "Button":
                child["_children"][0]["_text"] = label
            root["_children"].append(child)
        NormalizeChildReferences(root)
        uri = f"project://UI/{name}.alasset"
        created = game.Call("asset.create", dict(kind="widget", asset_path=uri, widget=dict(_design_size=[1280, 720], _root=root)))
        return dict(asset_guid=created["asset_guid"], path=uri)

    def AuditDesktop(label):
        # Read-only observation of the owned Editor window and current foreground owner.
        session = json.loads((project / ".ailu/editor_session.json").read_text(encoding="utf-8-sig"))
        pid = session["pid"]
        user32 = ctypes.WinDLL("user32", use_last_error=True)
        user32.GetForegroundWindow.restype = wintypes.HWND
        user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        user32.IsWindowVisible.argtypes = [wintypes.HWND]
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        windows = []
        def Owner(handle):
            owner = wintypes.DWORD()
            user32.GetWindowThreadProcessId(handle, ctypes.byref(owner))
            return owner.value
        @callback_type
        def Visit(handle, _):
            if Owner(handle) == pid:
                windows.append(dict(handle=int(handle), visible=bool(user32.IsWindowVisible(handle))))
            return True
        user32.EnumWindows(Visit, 0)
        foreground_pid = Owner(user32.GetForegroundWindow())
        observation = dict(label=label, startup="SW_HIDE", editor_pid=pid, foreground_pid=foreground_pid, windows=windows)
        report.setdefault("desktop_observations", []).append(observation)
        assert foreground_pid != pid and windows and not any(w["visible"] for w in windows), observation

    def AuthorAndRun():
        AuditDesktop("started")
        with connect(project=project, runner=runner, allow_write=True, trace_path=output / "iteration.trace.jsonl") as game:
            hud.update(CreateWidget(game, "Hud", [("ProgressBar", "Speed"), ("Button", "Probe")]))
            overlay.update(CreateWidget(game, "Overlay", [("Text", "OwnedLabel")]))
            identities["mover_asset"] = game.ScriptCreate(mover_uri, Source("v1", 1.0))["asset_guid"]
            identities["shared_asset"] = game.ScriptCreate(shared_uri, "return { speed = 1.0 }\n")["asset_guid"]
            consumer = '''local shared = require("Shared")
local script = {}
function script:on_create()
    gameplay.emit_event("M2Module", self.entity:get_name() .. ":create")
end
function script:on_update(dt)
    local t = self.entity:get_transform()
    local p = t:get_local_position()
    t:set_local_position(Vec3(p.x + shared.speed * dt, p.y, p.z))
end
return script
'''
            other = '''local script = {}
function script:on_create() gameplay.emit_event("M2Other", "create") end
function script:on_destroy() gameplay.emit_event("M2Other", "destroy") end
return script
'''
            game.ScriptCreate(consumer_uri, consumer)
            game.ScriptCreate(other_uri, other)
            scene = game.Scene()
            plan = scene.Plan()
            refs = {}
            for name, uri in (("MoverA", mover_uri), ("MoverB", mover_uri), ("ConsumerA", consumer_uri),
                              ("ConsumerB", consumer_uri), ("Other", other_uri)):
                if name in ("MoverA", "MoverB"):
                    entity = plan.Spawn(name, mesh="engine://Meshs/src_res/cube.alasset", position=(0, 1 if name == "MoverA" else 2, 0),
                                        scale=(0.6, 0.6, 0.6), local_id=name)
                else:
                    entity = plan.CreateEntity(name, local_id=name)
                refs[name] = entity
                plan.AddComponent(entity, "Ailu.ECS.ScriptComponent")
                script = game.ResolveAsset(uri, "Ailu.ScriptAsset")
                plan.SetProperty(entity, "Ailu.ECS.ScriptComponent", "_script_asset", script["asset_guid"])
            camera = plan.CreateEntity("Camera", local_id="camera")
            plan.AddComponent(camera, "Ailu.ECS.CCamera")
            plan.SetProperty(camera, "Ailu.ECS.TagComponent", "_tag", "MainCamera")
            plan.SetProperty(camera, "Ailu.ECS.TransformComponent", "_local_transform._position", [0, 2, -8])
            light = plan.CreateEntity("Sun", local_id="sun")
            plan.AddComponent(light, "Ailu.ECS.LightComponent")
            plan.SetProperty(light, "Ailu.ECS.LightComponent", "_type", "kDirectional")
            plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity_unit", "kLux")
            plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity", 50000.0)
            receipt = plan.Apply()
            identities.update(receipt["entity_guids"])
            state = game.Call("editor.get_state")
            game.Call("scene.set_hud", dict(scene_guid=state["scene_guid"], expected_scene_revision=state["scene_edit_revision"],
                                           widget_asset_guid=hud["asset_guid"]))
            game.Scene().Save()
            scene_guid = game.Call("editor.get_state")["scene_guid"]
            active = False
            try:
                start = game.Call("gameplay.start", dict(scene_guid=scene_guid, run_id="M2Iteration", observe_domains=["ui"]))
                active = True
                run_instance = start["run_instance"]
                Step(game, 30)
                before = Wait(lambda: Snapshot(game), lambda s: bool(Events(s, "update", "v1", "MoverA")), "v1 first update")
                assert before["status"]["run_instance"] == run_instance
                assert Events(before, "create", "v1", "MoverA") and Events(before, "create", "v1", "MoverB")
                tick_a = Events(before, "update", "v1", "MoverA")[-1]["decoded"]["ticks"]
                tick_b = Events(before, "update", "v1", "MoverB")[-1]["decoded"]["ticks"]
                assert tick_b - tick_a == 105, (tick_a, tick_b)
                before_a = next(e for e in before["entities"] if e["entity_guid"] == identities["MoverA"])
                assert before_a["position"][0] > 0, before_a
                initial_hud = Widget(before, hud)
                initial_overlay = Widget(before, overlay)["handle"]
                assert abs(Element(initial_hud, "Speed")["value"] - 0.25) < 0.001
                game.Call("editor.activate_panel", dict(type_name="Ailu::Editor::GameView"))
                AuditDesktop("gameview_active")
                before = Wait(lambda: Snapshot(game), lambda s: Widget(s, hud)["layout"]["interaction_enabled"], "HUD input ready")
                Click(game, before)
                clicked = Wait(lambda: Snapshot(game), lambda s: len(Events(s, "click", "v1", "MoverA")) == 1, "first callback")
                report["steps"]["initial"] = dict(status=before["status"], entity=before_a, overlay=initial_overlay,
                                                   hud=initial_hud["handle"], events=Events(clicked, "click"))
                status = game.ScriptStatus(mover_uri)
                assert status["asset_guid"] == identities["mover_asset"], status
                assert status["status"] == "ready" and status["instance_count"] == 2 and status["observed_count"] == 2, status
                t0 = time.monotonic()
                valid = game.ScriptValidate(mover_uri, Source("v2", 3.0))
                t1 = time.monotonic()
                assert valid["valid"], valid
                update = game.ScriptUpdate(mover_uri, Source("v2", 3.0), status["source_hash"],
                                           expected_asset_guid=identities["mover_asset"])
                t2 = time.monotonic()
                ready = AdvanceUntil(game, mover_uri,
                                     lambda s: s["status"] == "ready" and s["active_hash"] == s["source_hash"] and
                                               s["generation"] > status["generation"] and s["adopted_count"] == 2, "v2 adopted")
                t_adopt = time.monotonic()
                Step(game, 30)
                after = Wait(lambda: Snapshot(game), lambda s: bool(Events(s, "update", "v2", "MoverA")), "v2 first update")
                t3 = time.monotonic()
                assert after["status"]["run_instance"] == run_instance
                reload_a = Events(after, "reload", "v2", "MoverA")[-1]["decoded"]["ticks"]
                reload_b = Events(after, "reload", "v2", "MoverB")[-1]["decoded"]["ticks"]
                assert reload_a >= tick_a and reload_b - reload_a == 105, (reload_a, reload_b, tick_a, tick_b)
                observed = game.ScriptStatus(mover_uri)
                assert observed["observed_count"] == 2, observed
                assert abs(Element(Widget(after, hud), "Speed")["value"] - 0.75) < 0.001
                after_a = next(e for e in after["entities"] if e["entity_guid"] == identities["MoverA"])
                assert after_a["position"][0] > before_a["position"][0] + 1, (before_a, after_a)
                assert Widget(after, overlay)["handle"] != initial_overlay
                Click(game, after)
                clicked_after = Wait(lambda: Snapshot(game), lambda s: len(Events(s, "click", "v2", "MoverA")) == 1, "rebound callback")
                assert len(Events(clicked_after, "click", "v1", "MoverA")) == 1
                report["timings"] = dict(validation=t1-t0, apply=t2-t1, adoption=t_adopt-t2,
                                         first_observation=t3-t_adopt, total=t3-t0,
                                         observation_scope="30 manual steps and telemetry polling")
                report["steps"]["v2"] = dict(status=ready, receipt=update, entity=after_a, run_instance=run_instance,
                                               click_events=Events(clicked_after, "click"))
                capture_status = game.Call("gameplay.status")
                report["capture"] = game.Capture(view="game", output=output / "v2.png", width=960, height=540)
                capture_after = game.Call("gameplay.status")
                assert (capture_status["run_instance"], capture_status["step_index"]) == (
                    capture_after["run_instance"], capture_after["step_index"])
                report["capture"]["run"] = capture_status
                bad = "local broken = function(\n"
                bad_validation = game.ScriptValidate(mover_uri, bad)
                assert not bad_validation["valid"] and bad_validation.get("message") and bad_validation["line"] > 0, bad_validation
                original = source_path.read_text(encoding="utf-8-sig")
                assert game.ScriptValidate(mover_uri, 'error("compile only")')["valid"]
                try:
                    game.ScriptUpdate(mover_uri, bad, ready["source_hash"], expected_asset_guid=identities["mover_asset"])
                except McpError as error:
                    assert error.code == "script_compile_failed", error
                    report["steps"]["invalid_tool"] = dict(code=error.code, details=error.details, validation=bad_validation)
                else:
                    raise AssertionError("Invalid Lua accepted by write owner")
                assert source_path.read_text(encoding="utf-8-sig") == original
                try:
                    game.ScriptUpdate(mover_uri, Source("v3", 2.0), ready["source_hash"], expected_asset_guid=str(uuid.uuid4()))
                except McpError as error:
                    assert error.code == "asset_conflict", error
                    report["steps"]["wrong_identity"] = dict(code=error.code, details=error.details)
                else:
                    raise AssertionError("Wrong asset GUID accepted")
                assert source_path.read_text(encoding="utf-8-sig") == original
                try:
                    game.ScriptUpdate(mover_uri, Source("v3", 2.0), status["source_hash"], expected_asset_guid=identities["mover_asset"])
                except McpError as error:
                    assert error.code == "asset_conflict", error
                    report["steps"]["stale_hash"] = dict(code=error.code, details=error.details)
                else:
                    raise AssertionError("Stale source hash accepted")
                assert source_path.read_text(encoding="utf-8-sig") == original

                # Only this test edits the registered source directly. The watcher owns reload.
                source_path.write_text(bad, encoding="utf-8", newline="\n")
                failed = AdvanceUntil(game, mover_uri, lambda s: s["status"] in ("failed", "restart_required"), "watcher invalid source")
                assert source_path.read_text(encoding="utf-8") == bad
                assert failed["active_hash"] != failed["source_hash"] and failed.get("message"), failed
                report["steps"]["disk_bad"] = failed
                Step(game, 15)
                old_live = Wait(lambda: Snapshot(game), lambda s: bool(Events(s, "update", "v2", "MoverA")), "old prototype remains live")
                source_path.write_text(Source("v3", 2.0), encoding="utf-8", newline="\n")
                repaired = AdvanceUntil(game, mover_uri, lambda s: s["status"] == "ready" and
                                        s["active_hash"] == s["source_hash"] and s["generation"] > ready["generation"], "watcher repaired")
                Step(game, 30)
                fixed = Wait(lambda: Snapshot(game), lambda s: bool(Events(s, "update", "v3", "MoverA")), "v3 first update")
                assert fixed["status"]["run_instance"] == run_instance
                assert abs(Element(Widget(fixed, hud), "Speed")["value"] - 0.5) < 0.001
                report["steps"]["disk_repaired"] = dict(status=repaired, event=Events(fixed, "update", "v3", "MoverA")[-1])
                assert Events(fixed, "create", None, "Other") == []  # Other has its own event type.
                other_events = [e for e in fixed["events"] if e["type"] == "M2Other" and e["payload"] == "create"]
                assert len(other_events) == 1, other_events
                shared = game.ScriptStatus(shared_uri)
                assert shared["asset_guid"] == identities["shared_asset"], shared
                consumer_before = game.ScriptStatus(consumer_uri)
                other_before = game.ScriptStatus(other_uri)
                game.ScriptUpdate(shared_uri, "return { speed = 4.0 }\n", shared["source_hash"],
                                  expected_asset_guid=identities["shared_asset"])
                module = Wait(lambda: game.ScriptStatus(consumer_uri), lambda s: s["status"] == "restart_required", "module restart policy")
                assert module["generation"] == consumer_before["generation"], (module, consumer_before)
                other_after = game.ScriptStatus(other_uri)
                assert other_before["generation"] == other_after["generation"], (other_before, other_after)
                Step(game, 15)
                unchanged = Snapshot(game)
                before_positions = {e["entity_guid"]: e["position"][0] for e in fixed["entities"]}
                after_positions = {e["entity_guid"]: e["position"][0] for e in unchanged["entities"]}
                for name in ("ConsumerA", "ConsumerB"):
                    delta = after_positions[identities[name]] - before_positions[identities[name]]
                    assert abs(delta - 0.25) < 0.05, (name, delta)
                assert len([e for e in unchanged["events"] if e["type"] == "M2Other" and e["payload"] == "create"]) == 1
                report["steps"]["module_pending"] = dict(consumer_before=consumer_before, consumer_after=module,
                                                        shared=game.ScriptStatus(shared_uri),
                                                        unrelated_before=other_before, unrelated_after=other_after)
                old_hud, old_overlay = Widget(unchanged, hud)["handle"], Widget(unchanged, overlay)["handle"]
                stopped = game.Call("gameplay.stop")
                active = False
                assert not stopped["active"], stopped
                restarted = game.Call("gameplay.start", dict(scene_guid=scene_guid, run_id="M2Restart", observe_domains=["ui"]))
                active = True
                assert restarted["run_instance"] != run_instance
                Step(game, 30)
                restarted_snapshot = Wait(lambda: Snapshot(game), lambda s: len([e for e in s["events"] if e["type"] == "M2Module"]) >= 2,
                                          "module consumers after explicit restart")
                assert Widget(restarted_snapshot, hud)["handle"] != old_hud
                assert Widget(restarted_snapshot, overlay)["handle"] != old_overlay
                stale_ui = StaleUI(game, [old_hud, old_overlay])
                Click(game, restarted_snapshot)
                rebound = Wait(lambda: Snapshot(game), lambda s: len(Events(s, "click", "v3", "MoverA")) == 1, "restart callback")
                assert len(Events(rebound, "click", "v3", "MoverA")) == 1
                assert len([e for e in restarted_snapshot["events"] if e["type"] == "M2Other" and e["payload"] == "create"]) == 1
                assert len([e for e in restarted_snapshot["events"] if e["type"] == "M2Module" and e["payload"].endswith(":create")]) == 2
                module_positions = {e["entity_guid"]: e["position"][0] for e in restarted_snapshot["entities"]}
                assert all(module_positions[identities[name]] > 1.5 for name in ("ConsumerA", "ConsumerB")), module_positions
                report["steps"]["restart"] = dict(status=restarted_snapshot["status"], old_hud=old_hud,
                                                   old_overlay=old_overlay, stale_ui=stale_ui, positions=module_positions)
                # The new initialization executes a side effect before failing. The caller stops
                # the task-owned run when the owner reports the fault; no rollback is claimed.
                current = game.ScriptStatus(mover_uri)
                init_error = """local script = {}
-- @property
script.overlay = Widget("project://UI/Overlay.alasset")
function script:on_create()
    self.owned = ui.create_widget(self.overlay)
    gameplay.emit_event("M2Init", "before_error")
    error("M2_INIT_FAILURE")
end
function script:on_reload() self:on_create() end
return script
"""
                assert game.ScriptValidate(mover_uri, init_error)["valid"]
                game.ScriptUpdate(mover_uri, init_error, current["source_hash"], expected_asset_guid=identities["mover_asset"])
                fault = AdvanceUntil(game, mover_uri,
                                     lambda s: s["status"] in ("failed", "restart_required") and "M2_INIT_FAILURE" in s.get("message", ""),
                                     "initialization fault")
                assert fault["failed_count"] > 0, fault
                run_fault = game.Call("gameplay.status")
                assert run_fault["active"] and run_fault["run_instance"] == restarted["run_instance"], run_fault
                fault_snapshot = Snapshot(game)
                assert any(e["type"] == "M2Init" and e["payload"] == "before_error" for e in fault_snapshot["events"]), fault_snapshot
                fault_widgets = [w["handle"] for w in fault_snapshot["domains"]["ui"]["widgets"]]
                stopped_fault = game.Call("gameplay.stop", dict(cancel=True))
                active = False
                assert not stopped_fault["active"], stopped_fault
                stale_ui = StaleUI(game, fault_widgets)
                authored = game.Call("scene.inspect_entity", dict(entity_guid=identities["MoverA"], include_properties=True))
                transform = next(c["properties"] for c in authored["components"] if c["type"] == "Ailu.ECS.TransformComponent")
                assert transform["_local_transform._position"] == [0, 1, 0], transform
                report["steps"]["init_failure"] = dict(script=fault, run_before_stop=run_fault, caller_stop=stopped_fault,
                                                            stale_ui=stale_ui, authored_position=transform["_local_transform._position"])
                # Revert with the current hash, then start a new task run to verify clean recovery.
                current = game.ScriptStatus(mover_uri)
                game.ScriptUpdate(mover_uri, Source("v3", 2.0), current["source_hash"], expected_asset_guid=identities["mover_asset"])
                clean = game.Call("gameplay.start", dict(scene_guid=scene_guid, run_id="M2Recovered", observe_domains=["ui"]))
                active = True
                Step(game, 15)
                recovered = Wait(lambda: Snapshot(game), lambda s: bool(Events(s, "update", "v3", "MoverA")), "clean recovery")
                assert recovered["status"]["run_instance"] == clean["run_instance"]
                report["steps"]["recovered"] = dict(status=recovered["status"], hud=Widget(recovered, hud)["handle"])
            finally:
                if active:
                    stop = game.Call("gameplay.stop")
                    assert not stop["active"], stop
                    report["final_stop"] = stop
                AuditDesktop("stopped")

    def Cli():
        environment = os.environ.copy()
        environment["PYTHONPATH"] = str(repo / "Tools/GameCreation")
        base = [sys.executable, "-B", "-m", "ailu", "--project", str(project), "--runner", json.dumps(runner)]
        invalid = output / "cli-invalid.lua"
        invalid.write_text("local broken = function(\n", encoding="utf-8")
        original = source_path.read_bytes()
        def Invoke(label, arguments, expected_exit):
            process = subprocess.run(base + arguments, capture_output=True, text=True, encoding="utf-8", env=environment,
                                     timeout=120, creationflags=subprocess.CREATE_NO_WINDOW)
            (output / f"cli-{label}.stdout.json").write_text(process.stdout, encoding="utf-8")
            (output / f"cli-{label}.stderr.log").write_text(process.stderr, encoding="utf-8")
            result = json.loads(process.stdout)
            assert process.returncode == expected_exit, (process.returncode, result)
            return result
        status = Invoke("status", ["script-status", mover_uri], 0)
        assert status["ok"] and status["result"]["asset_guid"] == identities["mover_asset"], status
        invalid_result = Invoke("validate", ["script-validate", mover_uri, "--source", str(invalid)], 1)
        assert not invalid_result["ok"] and not invalid_result["result"]["valid"] and invalid_result["result"]["line"] > 0, invalid_result
        assert source_path.read_bytes() == original
        reviewed = status["result"]
        update = Invoke("update", ["--allow-write", "script-update", mover_uri, "--source", str(source_path),
                                  "--expected-hash", reviewed["source_hash"], "--expected-guid", reviewed["asset_guid"]], 0)
        assert update["ok"] and update["result"]["asset_guid"] == reviewed["asset_guid"], update
        assert source_path.read_bytes() == original
        report["steps"]["cli"] = dict(status=status, invalid=invalid_result, update=update)
        AuditDesktop("cli_complete")

    def Workflow():
        AuthorAndRun()  # Close the SDK connection before starting the CLI sidecars.
        Cli()

    try:
        RunEditor(args.editor, descriptor, runtime, True, "iteration", output, Workflow)
        report["result"] = "PASS"
    except Exception:
        report["error"] = traceback.format_exc()
        raise
    finally:
        Write(output / "report.json", report)


if __name__ == "__main__":
    Main()
