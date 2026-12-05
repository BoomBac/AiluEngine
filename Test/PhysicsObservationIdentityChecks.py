"""Focused S1 M2 public identity/bounds/completeness oracle; reuse the current private Editor."""
import hashlib
import json
from pathlib import Path
import time


def RunIdentityChecks(request, run, manifest):
    report = {"result": "RUNNING", "checks": [], "computer_use": False}
    scene = Path(manifest["project"]) / "Assets/Scenes/Main.almap"
    before_hash = hashlib.sha256(scene.read_bytes()).hexdigest()

    def Call(name, arguments=None, failure=False):
        result = request("tools/call", {"name": name, "arguments": arguments or {}})
        assert bool(result.get("isError")) == failure, (name, result)
        return result["content"][0]["text"] if failure else json.loads(result["content"][0]["text"])

    def WaitSteps(step):
        deadline = time.monotonic() + 25
        while True:
            status = Call("gameplay.status")
            assert status["active"] and not status.get("error_code"), status
            if status["step_index"] == step:
                return
            assert status["step_index"] < step and time.monotonic() < deadline, status
            time.sleep(.05)

    def Snapshot(extra=None):
        return Call("gameplay.snapshot", {"domains": ["physics"], "max_items": 128, "max_events": 128} | (extra or {}))

    def Token(snapshot):
        status = snapshot["status"]
        return {key: status[key] for key in ["run_id", "run_instance", "scene_guid", "step_index", "scene_revision"]}

    def QueryToken(token):
        return {"run_id": token["run_id"], "run_instance": token["run_instance"], "scene_guid": token["scene_guid"],
            "expected_step": token["step_index"], "expected_scene_revision": token["scene_revision"]}

    def Predicate(token, body):
        return token | {"type": "physics_body_created", "dimension": 3, "entity_guid": body["entity_guid"], "expected": True}

    try:
        state = Call("editor.get_state")
        assert state["editor_mode"] == "edit" and state["entity_count"] > 1, state
        caller = "s1_m2_identity_" + run.name
        starts = {"scene_guid": state["scene_guid"], "run_id": caller, "fixed_delta_time": 1 / 60, "max_steps": 240,
            "steps_per_tick": 16, "observe_domains": ["physics"]}
        snapshots = []
        for index in range(2):
            Call("gameplay.start", starts)
            Call("gameplay.step", {"steps": 1})
            WaitSteps(1)
            snapshots.append(Snapshot())
            if index == 0:
                Call("gameplay.stop")
        old, fresh = [Token(item) for item in snapshots]
        old_four = {key: old[key] for key in ["run_id", "scene_guid", "step_index", "scene_revision"]}
        fresh_four = {key: fresh[key] for key in old_four}
        assert old_four == fresh_four and old["run_instance"] != fresh["run_instance"], (old, fresh)
        bodies = snapshots[1]["domains"]["physics"]["bodies"]
        body = next(item for item in bodies if item["dimension"] == 3 and item["availability"] == "available")
        query = {"dimension": 3, "kind": "overlap_box", "world_epoch": body["applied"]["world_epoch"],
            "origin": body["applied"]["position"], "half_extents": [.1, .1, .1], "include_triggers": True}
        hit = Call("physics.query", QueryToken(fresh) | query)
        assert hit["available"] and any(item["entity_guid"] == body["entity_guid"] for item in hit["hits"]), hit
        assert Call("gameplay.assert", {"assertions": [Predicate(fresh, body)]})["passed"]
        stale = fresh | {"run_instance": old["run_instance"]}
        rejected_query = Call("physics.query", QueryToken(stale) | query, failure=True)
        rejected_predicate = Call("gameplay.assert", {"assertions": [Predicate(stale, body)]})
        assert not rejected_predicate["passed"], rejected_predicate
        report["checks"].append({"case": "same_caller_equal_old_four", "old_token": old, "new_token": fresh,
            "new_query_and_body": "PASS", "old_instance_query_rejected": rejected_query,
            "old_instance_predicate_rejected": rejected_predicate})
        empty = Snapshot({"entity_guids": []})
        assert empty["domains"]["physics"]["bodies"] == [] and len(empty["entities"]) == state["entity_count"], empty
        assert empty["state_hash"] == snapshots[1]["state_hash"], "new domain [] must preserve old entities/hash semantics"
        bounded = Snapshot({"max_items": 1})["domains"]["physics"]
        assert bounded["truncated"] and len(bounded["bodies"]) == 1, bounded
        Call("gameplay.snapshot", {"domains": ["physics"], "max_items": 0}, failure=True)
        report["checks"].append("empty domain whitelist, bounded truncation and invalid max_items preserve legacy behavior")
        Call("gameplay.step", {"steps": 120})
        WaitSteps(121)
        overflow = Snapshot()
        assert overflow["events_truncated"] and len(overflow["events"]) == 128, overflow
        count = Token(overflow) | {"type": "physics_contact_count", "dimension": 3, "phase": "end", "from_step": 0,
            "to_step": 121, "expected": 0, "entity_guid": body["entity_guid"]}
        rejected = Call("gameplay.assert", {"assertions": [count]})
        assert not rejected["passed"] and rejected["failures"][0]["code"] == "physics_trace_incomplete", rejected
        assert rejected["failures"][0]["details"]["reason"] == "truncated", rejected
        report["checks"].append({"case": "real_native_queue_overflow_refuses_count_zero", "events": len(overflow["events"]),
            "assertion": rejected})
        report["result"] = "PASS"
    except Exception as error:
        report.update(result="FAIL", error=str(error))
        raise
    finally:
        try:
            if Call("gameplay.status").get("active"):
                Call("gameplay.stop")
            final = Call("editor.get_state")
            assert final["editor_mode"] == "edit" and final["entity_count"] == state["entity_count"], final
            assert hashlib.sha256(scene.read_bytes()).hexdigest() == before_hash, "saved Scene bytes changed"
            report["original_scene_sha256"] = before_hash
            report["cleanup"] = "stop restores Edit; no authored mutation; original Scene bytes unchanged"
        except Exception as error:
            report.update(result="FAIL", cleanup_error=str(error))
            raise
        finally:
            (run / "m2-public-identity-oracle.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
