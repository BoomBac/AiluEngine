"""S1 M2 real public gameplay replay; private MCP client only, no UI automation."""
import hashlib
import json
import math
import time


def RunObservationChecks(request, run, manifest):
    report = {"result": "RUNNING", "checks": [], "computer_use": False, "runs": []}
    scene_file = __import__("pathlib").Path(manifest["project"]) / "Assets/Scenes/Main.almap"
    saved_hash = hashlib.sha256(scene_file.read_bytes()).hexdigest()
    created = False
    repair_applied = False

    def Call(name, arguments=None, failure=False):
        result = request("tools/call", {"name": name, "arguments": arguments or {}})
        if failure:
            assert result.get("isError"), (name, result)
            return result
        assert not result.get("isError"), (name, result)
        return json.loads(result["content"][0]["text"])

    def State():
        state = Call("editor.get_state")
        assert state["editor_mode"] == "edit", state
        return state

    def Target(scene, entity, component):
        return {"kind": "component", "scene_guid": scene, "entity_guid": entity, "component_type": component}

    def Set(scene, entity, component, field, value):
        return {"operation": "scene.set_property", "arguments": {
            "target": Target(scene, entity, component), "property_path": field, "value": value}}

    def WaitSteps(target):
        deadline = time.monotonic() + 25
        while True:
            status = Call("gameplay.status")
            assert status["active"] and not status.get("error_code"), status
            if status["step_index"] == target:
                return status
            assert status["step_index"] < target and time.monotonic() < deadline, status
            time.sleep(.05)

    def Snapshot(ids):
        return Call("gameplay.snapshot", {"domains": ["physics"], "max_items": 64, "entity_guids": ids, "max_events": 128})

    def Guards(snapshot):
        status = snapshot["status"]
        return {"run_id": status["run_id"], "run_instance": status["run_instance"], "scene_guid": status["scene_guid"],
            "expected_step": status["step_index"], "expected_scene_revision": status["scene_revision"]}

    def Assertion(snapshot, fields):
        status = snapshot["status"]
        return {"run_id": status["run_id"], "run_instance": status["run_instance"], "scene_guid": status["scene_guid"], "step_index": status["step_index"],
            "scene_revision": status["scene_revision"]} | fields

    def Start(steps, observe=False):
        arguments = {"scene_guid": scene_guid, "run_id": "s1m2_" + run.name + "_" + str(len(report["runs"])),
            "fixed_delta_time": 1 / 60, "max_steps": 240, "steps_per_tick": 16}
        if observe:
            arguments["observe_domains"] = ["physics"]
        started = Call("gameplay.start", arguments)
        report["runs"].append(started["run_id"])
        Call("gameplay.input", {"action": "HarnessMove", "value": {"type": "axis1d", "value": 1.0}, "step": 1, "hold_steps": steps})
        Call("gameplay.step", {"steps": steps})
        WaitSteps(steps)
        return Snapshot([force_guid, fixed_guid, moving_guid])

    def CheckForce(snapshot):
        domain = snapshot["domains"]["physics"]
        assert domain["available"] and not domain["truncated"], domain
        force = next(body for body in domain["bodies"] if body["entity_guid"] == force_guid and body["dimension"] == 3)
        applied = force["applied"]
        assert force["configured"] and force["body_created"] and math.isclose(applied["linear_damping"], .05, abs_tol=1e-8), force
        velocity, position = 0.0, 0.0
        for _ in range(60):
            velocity = (velocity + 4 / 2 / 60) * (1 - .05 / 60)
            position += velocity / 60
        assert math.isclose(applied["linear_velocity"][0], velocity, rel_tol=0, abs_tol=2e-4), applied
        assert math.isclose(applied["position"][0], 100 + position, rel_tol=0, abs_tol=5e-4), applied
        assert int(applied["physics_step"]) == 60, applied
        completed = [event for event in snapshot["events"] if event["type"] == "s1_m2_force_calls"]
        assert len(completed) == 1 and completed[0]["step"] == 60 and completed[0]["payload"] == "60", completed
        assertions = [{"type": "physics_body_created", "dimension": 3, "entity_guid": force_guid, "expected": True},
            {"type": "physics_velocity_near", "dimension": 3, "entity_guid": force_guid,
                "expected": [velocity, 0, 0], "tolerance": .0002, "units": "m/s"},
            {"type": "physics_pose_near", "dimension": 3, "entity_guid": force_guid,
                "expected": [100 + position, 100, 100], "tolerance": .0005, "units": "m"}]
        checked = Call("gameplay.assert", {"assertions": [Assertion(snapshot, item) for item in assertions]})
        assert checked["passed"], checked
        duplicate = Snapshot([force_guid, fixed_guid, moving_guid])
        assert duplicate["state_hash"] == snapshot["state_hash"], "read-only domain must not change legacy state hash"
        report["checks"].append({"force_steps": 60, "force_calls": 60, "mass_kg": 2, "force_N": 4,
            "linear_damping": .05, "expected_velocity": velocity, "actual_velocity": applied["linear_velocity"][0]})
        return force

    try:
        before = State()
        scene_guid = before["scene_guid"]
        script_source = """local fixture = {}
function fixture:on_create()
    self.body = physics3d.body(self.entity)
    self.calls = 0
end
function fixture:on_fixed_update(dt)
    if input:axis("HarnessMove") > 0.5 then
        physics3d.add_force(self.body, Vec3(4,0,0))
        self.calls = self.calls + 1
        if self.calls == 60 then gameplay.emit_event("s1_m2_force_calls", tostring(self.calls)) end
    end
end
return fixture
"""
        script = Call("asset.create", {"kind": "script", "asset_path": "project://Scripts/S1M2Force_" + run.name + ".alasset", "source": script_source})
        script_state = Call("asset.inspect", {"asset_guid": script["asset_guid"]})
        Call("asset.save", {"asset_guid": script["asset_guid"], "expected_revision": script_state["revision"]})
        operations = []
        for key, position, dynamic in [("force", [100, 100, 100], True), ("fixed", [200, 0, 0], False), ("moving", [200, 0, .8], True)]:
            entity = "$" + key
            operations.append({"operation": "scene.create_entity", "temporary_id": key, "arguments": {"name": "S1-M2-" + key}})
            operations.append(Set(scene_guid, entity, "Ailu.ECS.TransformComponent", "_local_transform._position", position))
            operations.append({"operation": "scene.add_component", "arguments": {"entity_guid": entity, "component_type": "Ailu.ECS.CCollider"}})
            if key != "force":
                operations.append(Set(scene_guid, entity, "Ailu.ECS.CCollider", "_layer", 31))
            if dynamic:
                operations.append({"operation": "scene.add_component", "arguments": {"entity_guid": entity, "component_type": "Ailu.ECS.CRigidBody"}})
                operations.append(Set(scene_guid, entity, "Ailu.ECS.CRigidBody", "_mass", 2))
                operations.append(Set(scene_guid, entity, "Ailu.ECS.CRigidBody", "_gravity_scale", 0))
            if key == "force":
                operations.append({"operation": "scene.add_component", "arguments": {"entity_guid": entity, "component_type": "Ailu.ECS.ScriptComponent"}})
                operations.append(Set(scene_guid, entity, "Ailu.ECS.ScriptComponent", "_script_asset", script["asset_guid"]))
        Call("editor.apply_transaction", {"expected_scene_revision": State()["scene_edit_revision"], "operations": operations})
        created = True
        items = Call("scene.query_entities", {"name": "S1-M2-", "limit": 32})["items"]
        by_name = {item["name"]: item["entity_guid"] for item in items}
        force_guid, fixed_guid, moving_guid = [by_name["S1-M2-" + name] for name in ["force", "fixed", "moving"]]
        bad = Start(60)
        force = CheckForce(bad)
        query = {"dimension": 3, "kind": "raycast", "world_epoch": force["applied"]["world_epoch"],
            "origin": [200, 0, 4], "direction": [0, 0, -1], "max_distance": 10, "layer_mask": 1}
        result = Call("physics.query", Guards(bad) | query)
        assert result["available"] and not result["hits"], result
        checked = Call("gameplay.assert", {"assertions": [Assertion(bad, {"type": "physics_query_hit", "query": query, "expected": True})]})
        assert not checked["passed"], checked
        report["checks"].append("actual authored layer31 produces expected failing layer0 query assertion")
        Call("physics.query", Guards(bad) | query | {"expected_step": 59}, failure=True)
        Call("gameplay.stop")
        Call("physics.query", Guards(bad) | query, failure=True)
        repair = Set(scene_guid, fixed_guid, "Ailu.ECS.CCollider", "_layer", 0)
        Call("editor.apply_transaction", {"expected_scene_revision": State()["scene_edit_revision"], "operations": [repair]})
        repair_applied = True
        good = Start(60)
        fixed_force = CheckForce(good)
        query["world_epoch"] = fixed_force["applied"]["world_epoch"]
        assert query["world_epoch"] != force["applied"]["world_epoch"], "new run requires new world epoch"
        result = Call("physics.query", Guards(good) | query)
        assert len(result["hits"]) == 1 and result["hits"][0]["entity_guid"] == fixed_guid, result
        assert result["hits"][0]["normal"][2] > .9, result
        checked = Call("gameplay.assert", {"assertions": [Assertion(good, {"type": "physics_query_hit", "query": query, "expected": True})]})
        assert checked["passed"], checked
        Call("physics.query", Guards(good) | query | {"run_id": bad["status"]["run_id"]}, failure=True)
        assert good["status"]["run_instance"] != bad["status"]["run_instance"], "new run requires unique instance token"
        Call("physics.query", Guards(good) | query | {"run_instance": bad["status"]["run_instance"]}, failure=True)
        stale_assertion = Assertion(good, {"type": "physics_body_created", "dimension": 3, "entity_guid": force_guid, "expected": True})
        stale_assertion["run_instance"] = bad["status"]["run_instance"]
        assert not Call("gameplay.assert", {"assertions": [stale_assertion]})["passed"], "stale run instance predicate must fail"
        report["checks"].append("repair real layer through transaction; same replay and query assertion PASS; stale run rejected")
        Call("gameplay.stop")
        contact = Start(1, observe=True)
        events = [event for event in contact["events"] if event.get("domain") == "physics" and event.get("dimension") == 3
            and {event["entity_guid"], event["other_entity_guid"]} == {fixed_guid, moving_guid}]
        assert len(events) == 1 and len(events[0]["normal3"]) == 3 and abs(events[0]["normal3"][2]) > .9, events
        assert not contact["events_truncated"], contact
        count_assertion = Assertion(contact, {"type": "physics_contact_count", "dimension": 3, "phase": "begin", "from_step": 0,
            "to_step": 1, "expected": 1, "entity_guid": fixed_guid, "other_entity_guid": moving_guid, "is_trigger": False})
        checked = Call("gameplay.assert", {"assertions": [count_assertion]})
        assert checked["passed"], checked
        report["checks"].append("explicit physics trace: first-step contact exactly once with normal3 Z")
        Call("gameplay.stop")
        report["result"] = "PASS"
    except Exception as error:
        report.update({"result": "FAIL", "error": str(error)})
        raise
    finally:
        try:
            status = Call("gameplay.status")
            if status.get("active"):
                Call("gameplay.stop")
            if repair_applied:
                Call("editor.undo")
            if created:
                Call("editor.undo")
                deadline = time.monotonic() + 10
                while State()["entity_count"] != before["entity_count"]:
                    assert time.monotonic() < deadline, "normal transaction Undo cleanup timed out"
                    time.sleep(.05)
                Call("scene.save")
            assert hashlib.sha256(scene_file.read_bytes()).hexdigest() == saved_hash, "existing saved Scene bytes changed"
            report["original_scene_sha256"] = saved_hash
            report["cleanup"] = "standard Undo/save; saved Scene bytes unchanged"
        except Exception as error:
            report.update({"result": "FAIL", "cleanup_error": str(error)})
            raise
        finally:
            (run / "m2-public-observation-oracle.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
