"""S1 M3 public authoring/InputAction replay and fresh-process persistence oracles."""
import copy
import hashlib
import json
import math
from pathlib import Path
import time


def RunCharacterChecks(request, run, manifest, baseline_oracle=None):
    cold = baseline_oracle is not None
    report = {"result": "RUNNING", "phase": "cold" if cold else "authoring", "checks": [], "runs": [], "computer_use": False}
    scene_file = Path(manifest["project"]) / "Assets/Scenes/Main.almap"
    asset_directory = (Path(manifest["project"]) / "Assets").resolve()
    prior = json.loads(Path(baseline_oracle).read_text(encoding="utf-8-sig")) if cold else None
    fixture_ids = {}
    active = False

    def SaveReport():
        (run / ("m3-cold-character-oracle.json" if cold else "m3-public-character-oracle.json")).write_text(
            json.dumps(report, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    def Call(name, arguments=None):
        result = request("tools/call", {"name": name, "arguments": arguments or {}})
        assert not result.get("isError"), (name, result)
        return json.loads(result["content"][0]["text"])

    def State():
        state = Call("editor.get_state")
        assert state["editor_mode"] == "edit", state
        return state

    def Set(entity, component, field, value):
        return {"operation": "scene.set_property", "arguments": {"target": {"kind": "component", "scene_guid": scene_guid,
            "entity_guid": entity, "component_type": "Ailu.ECS." + component}, "property_path": field, "value": value}}

    def LayerArguments(configuration, pair=None):
        value = {"scene_guid": scene_guid, "expected_scene_revision": State()["scene_edit_revision"],
            "names": configuration["names"], "masks": configuration["masks"]}
        if pair:
            value["pair_entity_guids"] = pair
        return value

    def Layers(configuration):
        return Call("physics.apply_layers", LayerArguments(configuration))

    def Snapshot():
        return Call("gameplay.snapshot", {"domains": ["physics"], "entity_guids": list(fixture_ids.values()), "max_items": 16, "max_events": 128})

    def Step(count):
        current = Call("gameplay.status")["step_index"]
        target = current + count
        Call("gameplay.step", {"steps": count})
        deadline = time.monotonic() + 30
        while True:
            status = Call("gameplay.status")
            assert status["active"] and not status.get("error_code"), status
            if status["step_index"] == target:
                return Snapshot()
            assert status["step_index"] < target and time.monotonic() < deadline, status
            time.sleep(.05)

    def Character(snapshot, complete=True):
        domain = snapshot["domains"]["physics"]
        assert domain["available"] and not domain["truncated"], domain
        character = next(item for item in domain["characters"] if item["entity_guid"] == fixture_ids["character"])
        assert character["configured"] and character["character_created"] and character["availability"] == "available", character
        authored = character["authored"]
        expected_config = {"radius": .3, "cylinder_half_height": .6, "center": [0, .9, 0], "step_height": .3,
            "max_slope_degrees": 45, "gravity": 9.81, "max_speed": 6, "jump_speed": 5, "layer": 1, "mask": 4294967295}
        assert set(authored) == set(expected_config), authored
        for field, expected in expected_config.items():
            values = zip(authored[field], expected) if isinstance(expected, list) else [(authored[field], expected)]
            assert all(math.isclose(value, wanted, rel_tol=0, abs_tol=1e-5) for value, wanted in values), (field, authored)
        applied = character["applied"]
        assert int(applied["physics_step"]) == snapshot["status"]["step_index"], applied
        assert all(math.isfinite(value) for field in ["position", "velocity"] for value in applied[field]), applied
        if complete:
            assert applied["contacts_available"] and not applied["contacts_truncated"], applied
        return applied

    def Assert(snapshot, field, expected, should_pass=True, **extra):
        status = snapshot["status"]
        assertion = {"type": "physics_character_state", "run_id": status["run_id"], "run_instance": status["run_instance"],
            "scene_guid": status["scene_guid"], "step_index": status["step_index"], "scene_revision": status["scene_revision"],
            "entity_guid": fixture_ids["character"], "field": field, "expected": expected} | extra
        checked = Call("gameplay.assert", {"assertions": [assertion]})
        assert checked["passed"] is should_pass, checked
        return checked

    def Start():
        nonlocal active
        started = Call("gameplay.start", {"scene_guid": scene_guid, "run_id": "s1m3_" + run.name + "_" + str(len(report["runs"])),
            "fixed_delta_time": 1 / 60, "max_steps": 360, "steps_per_tick": 16})
        active = True
        actual_source_hash = hashlib.sha256(script_source_file.read_bytes()).hexdigest()
        assert actual_source_hash == script_record["file_sha256"], "run source changed after its freeze"
        report["runs"].append(started | {"script_source_sha256": actual_source_hash})
        Call("gameplay.input", {"action": "HarnessMove", "value": {"type": "axis1d", "value": 1}, "step": 1, "hold_steps": 60})

    def Stop():
        nonlocal active
        if active:
            Call("gameplay.stop")
            active = False

    def CheckCallbacks(snapshot, count):
        created = [event for event in snapshot["events"] if event["type"] == "s1_m3_created"]
        calls = [event for event in snapshot["events"] if event["type"] == "s1_m3_fixed"]
        event_bytes = json.dumps(snapshot["events"], sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
        details = {"status": snapshot["status"], "created": created, "fixed_calls": calls,
            "events_truncated": snapshot["events_truncated"], "events_sha256": hashlib.sha256(event_bytes).hexdigest(),
            "script_source_sha256": report["runs"][-1]["script_source_sha256"]}
        report["checks"].append({"lua_input_diagnostics": details})
        assert not snapshot["events_truncated"] and len(created) == 1 and created[0]["step"] <= 1, details
        assert len(calls) == count, details
        for index, event in enumerate(calls, 1):
            call, axis = event["payload"].split(":")
            assert event["step"] == index and int(call) == index and math.isclose(float(axis), 1, abs_tol=1e-6), event

    def Replay():
        Start()
        halfway = Step(30)
        CheckCallbacks(halfway, 30)
        actual = Character(halfway)
        Assert(halfway, "position", [301, 0, 0], tolerance=.08, units="m")
        Assert(halfway, "grounded", True)
        Assert(halfway, "support_entity_guid", fixture_ids["floor"])
        Assert(halfway, "trigger_overlap", True, other_entity_guid=fixture_ids["pickup"])
        arrived = Step(30)
        CheckCallbacks(arrived, 60)
        actual = Character(arrived)
        Assert(arrived, "position", [302, 0, 0], tolerance=.08, units="m")
        Assert(arrived, "grounded", True)
        Assert(arrived, "blocked", False)
        Assert(arrived, "trigger_overlap", False, other_entity_guid=fixture_ids["pickup"])
        layer_state = arrived["domains"]["physics"]["layers"]
        assert layer_state["authored_names"] == repaired["names"] and layer_state["authored_masks"] == repaired["masks"], layer_state
        assert layer_state["runtime_available"] and layer_state["runtime_masks"] == repaired["masks"], layer_state
        report["checks"].append({"moving_steps": 60, "speed_m_s": 2, "actual": actual, "snapshot_status": arrived["status"]})
        released = Step(30)
        Assert(released, "position", [302, 0, 0], tolerance=.08, units="m")
        # The solver may retain a small downward support velocity; release proves XZ stop directly.
        actual = Character(released)
        assert abs(actual["velocity"][0]) < .001 and abs(actual["velocity"][2]) < .001, actual
        Call("gameplay.input", {"action": "HarnessMove", "value": {"type": "axis1d", "value": -1}, "step": 91, "hold_steps": 1})
        airborne = Step(21)
        actual = Character(airborne)
        assert actual["position"][1] > .7, actual
        Assert(airborne, "grounded", False)
        # Jump is 5m/s at step91, then exactly21 gravity integrations through step111.
        Assert(airborne, "velocity", [0, 5 - 9.81 * 21 / 60, 0], tolerance=.02, units="m/s")
        landed = Step(69)
        Assert(landed, "grounded", True)
        Assert(landed, "position", [302, 0, 0], tolerance=.08, units="m")
        Call("gameplay.input", {"action": "HarnessMove", "value": {"type": "axis1d", "value": 1}, "step": 181, "hold_steps": 60})
        wall = Step(60)
        Assert(wall, "blocked", True)
        Assert(wall, "grounded", True)
        Assert(wall, "position", [303.45, 0, 0], tolerance=.08, units="m")
        report["checks"].append({"release_step": 90, "jump_airborne_step": 111, "land_step": 180, "wall_step": 240,
            "wall_actual": Character(wall)})
        Stop()

    def Normalized(document):
        result = copy.deepcopy(document)
        result["_entities"] = sorted(result["_entities"], key=lambda item: item["_entity_guid"])
        return result

    def Cleanup():
        # Only exact freshly-created GUID/name pairs recorded in this task are eligible for deletion.
        actual = {item["name"]: item["entity_guid"] for item in Call("scene.query_entities", {"name": prefix, "limit": 16})["items"]}
        expected = {prefix + key: value for key, value in fixture_ids.items()}
        assert actual == expected, (actual, expected)
        for guid in fixture_ids.values():
            assert guid not in original_guids, "refuse deletion of any original entity"
            Call("scene.delete_entity", {"entity_guid": guid})
        deadline = time.monotonic() + 10
        while State()["entity_count"] != original_count:
            assert time.monotonic() < deadline, "normal deferred deletion did not finish"
            time.sleep(.05)
        Layers(original_layers)
        Call("scene.save")
        current = json.loads(scene_file.read_text(encoding="utf-8-sig"))
        normalized = Normalized(current)
        baseline = Normalized(original_document)
        added = None
        if "_physics3d_collision" not in baseline and "_physics3d_collision" in normalized:
            added = normalized.pop("_physics3d_collision")
            assert added == {"_schema_version": 1, "_names": original_layers["names"], "_masks": original_layers["masks"]}, added
        assert normalized == baseline, "cleanup changed original Scene semantics beyond the approved optional default Layer field"
        report["cleanup"] = {"method": "exact own GUID deletion, normal layer transaction/save", "original_entities_unchanged": True,
            "added_optional_default_collision_document": added, "original_sha256": original_sha,
            "current_sha256": hashlib.sha256(scene_file.read_bytes()).hexdigest()}

    try:
        before = State()
        scene_guid = before["scene_guid"]
        assert Path(before["project_path"]).resolve() == Path(manifest["project"]).resolve(), before
        if cold:
            assert prior["result"] == "PASS" and prior["scene_guid"] == scene_guid, prior
            primary_ready = json.loads((Path(baseline_oracle).parent / "ready.json").read_text(encoding="utf-8-sig"))
            this_ready = json.loads((run / "ready.json").read_text(encoding="utf-8-sig"))
            assert (primary_ready["session_id"] != this_ready["session_id"] and
                primary_ready["editor_pid"] != this_ready["editor_pid"]), "requires fresh Editor process"
            assert hashlib.sha256(scene_file.read_bytes()).hexdigest() == prior["saved_scene_sha256"], "saved Scene changed before cold validation"
            # Edit previews legitimately synchronize configured bodies; neither preview nor cold inspection may advance time.
            assert before["physics3d_steps"] == 0, before
            fixture_ids = prior["fixture_ids"]
            prefix = prior["prefix"]
            original_document = prior["original_document"]
            original_sha = prior["original_scene_sha256"]
            original_layers = prior["original_layers"]
            original_count = prior["original_count"]
            repaired = prior["repaired_layers"]
            script_record = prior["script"]
            report["primary_oracle"] = str(Path(baseline_oracle))
        else:
            raw = scene_file.read_bytes()
            original_sha = hashlib.sha256(raw).hexdigest()
            (run / "original-main.almap").write_bytes(raw)
            original_document = json.loads(raw.decode("utf-8-sig"))
            original_count = before["entity_count"]
            prefix = "S1-M3-" + run.name + "-"
            original_layers = Call("physics.inspect_layers", {"scene_guid": scene_guid})
            original_layers = {key: original_layers[key] for key in ["names", "masks"]}
            assert len(original_layers["names"]) == len(original_layers["masks"]) == 32, original_layers
            repaired = copy.deepcopy(original_layers)
            repaired["names"][1:3] = ["S1Player", "S1Pickup"]
            # Only the fixture layers change; all unrelated authored matrix entries are retained.
            for first, second in [(0, 1), (1, 2)]:
                repaired["masks"][first] |= 1 << second
                repaired["masks"][second] |= 1 << first
            script_source = """local fixture = {}
function fixture:on_create()
    self.character = physics3d.character(self.entity)
    self.fixed_calls = 0
    gameplay.emit_event("s1_m3_created", "created")
end
function fixture:on_fixed_update(dt)
    local axis = input:axis("HarnessMove")
    self.fixed_calls = self.fixed_calls + 1
    if self.fixed_calls <= 60 then
        gameplay.emit_event("s1_m3_fixed", tostring(self.fixed_calls) .. ":" .. tostring(axis))
    end
    physics3d.move_character(self.character, Vec3(axis > 0.5 and 2 or 0,0,0), axis < -0.5)
end
return fixture
"""
            script = Call("asset.create", {"kind": "script", "asset_path": "project://Scripts/S1M3Character_" + run.name + ".alasset", "source": script_source})
            script_state = Call("asset.inspect", {"asset_guid": script["asset_guid"]})
            Call("asset.save", {"asset_guid": script["asset_guid"], "expected_revision": script_state["revision"]})
            assert script["source_path"].startswith("project://"), script
            relative_source = script["source_path"][len("project://"):]
            source_file = (asset_directory / relative_source).resolve()
            assert source_file.is_relative_to(asset_directory), source_file
            script_record = {"asset_guid": script["asset_guid"], "source_relative": relative_source,
                "file_sha256": hashlib.sha256(source_file.read_bytes()).hexdigest(),
                "submitted_source_sha256": hashlib.sha256(script_source.encode("utf-8")).hexdigest()}
            operations = []
            for key, position, size, layer in [("floor", [300, -.5, 0], [10, .5, 5], 0),
                    ("character", [300, .2, 0], None, 1), ("pickup", [301, 1, 0], [.3, 1, 1], 2), ("wall", [304, 1.5, 0], [.25, 1.5, 3], 0)]:
                entity = "$" + key
                operations.append({"operation": "scene.create_entity", "temporary_id": key, "arguments": {"name": prefix + key}})
                operations.append(Set(entity, "TransformComponent", "_local_transform._position", position))
                component = "CCharacterController3D" if key == "character" else "CCollider"
                operations.append({"operation": "scene.add_component", "arguments": {"entity_guid": entity, "component_type": "Ailu.ECS." + component}})
                operations.append(Set(entity, component, "_layer", layer))
                if size:
                    operations.append(Set(entity, component, "_param", size))
                if key == "pickup":
                    operations.append(Set(entity, component, "_is_trigger", True))
                if key == "character":
                    operations.append({"operation": "scene.add_component", "arguments": {"entity_guid": entity, "component_type": "Ailu.ECS.ScriptComponent"}})
                    operations.append(Set(entity, "ScriptComponent", "_script_asset", script["asset_guid"]))
            Call("editor.apply_transaction", {"expected_scene_revision": State()["scene_edit_revision"], "operations": operations})
            items = Call("scene.query_entities", {"name": prefix, "limit": 16})["items"]
            by_name = {item["name"]: item["entity_guid"] for item in items}
            assert len(by_name) == 4, by_name
            fixture_ids = {key: by_name[prefix + key] for key in ["floor", "character", "pickup", "wall"]}
        script_source_file = (asset_directory / script_record["source_relative"]).resolve()
        assert script_source_file.is_relative_to(asset_directory), script_source_file
        assert hashlib.sha256(script_source_file.read_bytes()).hexdigest() == script_record["file_sha256"], "saved script source drifted"
        report["script"] = script_record
        original_guids = {item["_entity_guid"] for item in original_document["_entities"]}
        assert len(set(fixture_ids.values())) == 4 and not original_guids.intersection(fixture_ids.values()), fixture_ids
        report.update({"scene_guid": scene_guid, "fixture_ids": fixture_ids, "prefix": prefix, "original_document": original_document,
            "original_scene_sha256": original_sha, "original_layers": original_layers, "original_count": original_count, "repaired_layers": repaired})
        if not cold:
            faulty = copy.deepcopy(repaired)
            faulty["masks"][0] &= ~(1 << 1)
            faulty["masks"][1] &= ~1
            preview = Call("physics.preview_layers", LayerArguments(faulty, [fixture_ids["floor"], fixture_ids["character"]]))
            assert not preview["pair"]["allowed"] and "layer_matrix" in preview["pair"]["reasons"], preview
            Layers(faulty)
            Start()
            faulty_snapshot = Step(60)
            CheckCallbacks(faulty_snapshot, 60)
            actual = Character(faulty_snapshot)
            assert actual["position"][1] < -3 and not actual["grounded"], actual
            expected_fall_y = .2 - 9.81 * (60 * 61 / 2) / (60 * 60)
            Assert(faulty_snapshot, "position", [302, expected_fall_y, 0], tolerance=.08, units="m")
            failed_oracle = Assert(faulty_snapshot, "grounded", True, should_pass=False)
            report["checks"].append({"actual_layer_fault": actual, "grounded_oracle_rejected": failed_oracle})
            Stop()
            Layers(repaired)
        else:
            persisted = Call("physics.inspect_layers", {"scene_guid": scene_guid})
            assert persisted["names"] == repaired["names"] and persisted["masks"] == repaired["masks"], persisted
            entities = Call("scene.query_entities", {"name": prefix, "limit": 16})["items"]
            assert {item["name"]: item["entity_guid"] for item in entities} == {prefix + key: guid for key, guid in fixture_ids.items()}, entities
        Replay()
        if cold:
            Cleanup()
        else:
            Call("scene.save")
            saved_bytes = scene_file.read_bytes()
            (run / "saved-character-main.almap").write_bytes(saved_bytes)
            saved = json.loads(saved_bytes.decode("utf-8-sig"))
            assert {item["_entity_guid"] for item in saved["_entities"]} == original_guids.union(fixture_ids.values()), saved
            report["saved_scene_sha256"] = hashlib.sha256(saved_bytes).hexdigest()
            report["cleanup"] = "saved fixture retained exclusively for next fresh-process cold replay"
        report["result"] = "PASS"
    except Exception as error:
        report.update({"result": "FAIL", "error": str(error)})
        raise
    finally:
        try:
            Stop()
        except Exception as error:
            report.update({"result": "FAIL", "stop_error": str(error)})
            raise
        finally:
            SaveReport()
