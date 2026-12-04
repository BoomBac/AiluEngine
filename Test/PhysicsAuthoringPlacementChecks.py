"""Public M1 Mesh placement/physics acceptance; invoked only by the task-private MCP client."""
import itertools
import json
import math
import time
import uuid


def RunPlacementChecks(request, run):
    report = {"result": "RUNNING", "checks": [], "computer_use": False}

    def Call(name, arguments=None, failure=False):
        result = request("tools/call", {"name": name, "arguments": arguments or {}})
        if failure:
            assert result.get("isError"), (name, "unexpected success")
            return result
        assert not result.get("isError"), (name, result)
        return json.loads(result["content"][0]["text"])

    def Equal(actual, expected):
        if isinstance(expected, list):
            assert len(actual) == len(expected)
            for first, second in zip(actual, expected):
                Equal(first, second)
        else:
            assert math.isclose(actual, expected, rel_tol=2e-5, abs_tol=2e-5), (actual, expected)

    def State():
        state = Call("editor.get_state")
        assert state["editor_mode"] == "edit" and not state["physics3d_failed"]
        return state

    def Inspect():
        return Call("physics.inspect", {"entity_guids": [entity_guid]})["bodies"][0]

    def WaitApplied():
        deadline = time.monotonic() + 10
        while True:
            body = Inspect()
            assert body["configured"] and not body["diagnostics"], body
            if body["body_created"]:
                assert body["availability"] == "available" and body["applied"] is not None
                return body
            assert body["availability"] == "not_ready" and time.monotonic() < deadline, body
            time.sleep(.05)

    try:
        before = State()
        meshes = Call("asset.query", {"type": "Ailu.Render.Mesh", "name": "Cube", "limit": 32})["items"]
        mesh = next(item for item in meshes if item["name"] == "Cube" and item["type"] == "Ailu.Render.Mesh")
        placement = {"scene_guid": before["scene_guid"], "expected_scene_revision": before["scene_edit_revision"],
            "mesh_guid": mesh["asset_guid"], "name": "S1-M1-AutomatedFitCube", "position": [0, 1, 0],
            "rotation": [0, 0, 0, 1], "scale": [2, 3, 4], "select_created": True}
        for changes in [{"scale": [1, 0, 1]}, {"rotation": [0, 0, 0, 2]}, {"unexpected": True},
            {"mesh_path": mesh["path"]}, {"mesh_guid": str(uuid.uuid4())},
            {"scene_guid": str(uuid.uuid4())}, {"expected_scene_revision": before["scene_edit_revision"] + 100}]:
            Call("scene.place_mesh", placement | changes, failure=True)
            current = State()
            assert current["entity_count"] == before["entity_count"]
            assert current["scene_edit_revision"] == before["scene_edit_revision"]
            assert current["selection"] == before["selection"]
        report["checks"].append("placement rejects invalid pose/unknown fields/selector/asset/scene/revision without mutation")
        placed = Call("scene.place_mesh", placement)
        entity_guid = placed["entity_guid"]
        assert placed["scene_guid"] == before["scene_guid"] and placed["mesh_guid"] == mesh["asset_guid"]
        assert placed["source"] == "authored" and placed["selected"]
        placed_state = State()
        assert placed_state["entity_count"] == before["entity_count"] + 1
        assert placed_state["selection"] == [entity_guid]
        assert placed_state["scene_edit_revision"] == placed["scene_revision"] > before["scene_edit_revision"]
        inspected = Call("scene.inspect_entity", {"entity_guid": entity_guid, "include_mesh_data": True})
        mesh_data = inspected["mesh_data"]
        assert mesh_data["mesh_guid"] == mesh["asset_guid"] and mesh_data["vertex_count"] > 0
        vertices = mesh_data["vertices"]
        assert vertices and mesh_data["material_slots"] and all(mesh_data["material_slots"])
        minimum = [min(vertex[axis] for vertex in vertices) for axis in range(3)]
        maximum = [max(vertex[axis] for vertex in vertices) for axis in range(3)]
        center = [(first + second) * .5 for first, second in zip(minimum, maximum)]
        report.update({"entity_guid": entity_guid, "mesh": mesh, "local_min": minimum, "local_max": maximum,
            "placement": placed, "base_entity_count": before["entity_count"]})
        Call("editor.undo")
        deadline = time.monotonic() + 10
        while True:
            removed = request("tools/call", {"name": "scene.inspect_entity", "arguments": {"entity_guid": entity_guid}})
            if removed.get("isError"):
                assert removed["content"][0]["text"].startswith("entity_not_found:"), removed
                break
            assert time.monotonic() < deadline, "Placement Undo never removed the actual entity"
            time.sleep(.05)
        assert State()["entity_count"] == before["entity_count"]
        deadline = time.monotonic() + 10
        while True:
            result = request("tools/call", {"name": "editor.redo", "arguments": {}})
            if not result.get("isError"):
                break
            # The owning command explicitly defers Redo until its own deletion safe point; no global flush is used.
            assert "not_ready" in result["content"][0]["text"], result
            assert time.monotonic() < deadline, "Placement Redo never became ready"
            time.sleep(.05)
        restored = Call("scene.inspect_entity", {"entity_guid": entity_guid, "include_mesh_data": True})
        assert restored["mesh_data"]["mesh_guid"] == mesh["asset_guid"]
        assert restored["mesh_data"]["vertices"] == vertices
        assert State()["entity_count"] == before["entity_count"] + 1
        report["checks"].append("placement Undo/Redo preserves exact persistent identity and actual Mesh")
        preview_revision = State()["scene_edit_revision"]
        for shape in ["box", "sphere", "capsule"]:
            preview = Call("physics.fit_collider", {"entity_guids": [entity_guid], "shape": shape, "motion": "dynamic",
                "padding": .02, "axis": 1})
            assert preview["valid"] and preview["scene_revision"] == preview_revision
            collider = preview["proposals"][0]["collider"]
            Equal(collider["_center"], center)
            for corner in itertools.product(*zip(minimum, maximum)):
                delta = [corner[axis] - center[axis] for axis in range(3)]
                if shape == "box":
                    assert all(abs(value) <= extent + 1e-6 for value, extent in zip(delta, collider["_param"]))
                elif shape == "sphere":
                    assert sum(value * value for value in delta) <= collider["_param"][0] ** 2 + 1e-5
                else:
                    radius, length, axis = collider["_param"]
                    axis = int(axis)
                    distance = sum(delta[index] ** 2 for index in range(3) if index != axis)
                    distance += max(abs(delta[axis]) - length * .5, 0) ** 2
                    assert distance <= radius ** 2 + 1e-5
                    assert "nonuniform" in preview["proposals"][0]["warning"]
            assert State()["scene_edit_revision"] == preview_revision
            assert not Inspect()["configured"]
        report["checks"].append("all three previews enclose independently read local vertex corners and do not mutate")
        fit = {"entity_guids": [entity_guid], "shape": "box", "motion": "dynamic", "padding": .02,
            "scene_guid": before["scene_guid"], "expected_scene_revision": preview_revision}
        Call("physics.apply_collider_fit", fit)
        applied = WaitApplied()
        assert applied["body_created"] and applied["availability"] == "available" and not applied["diagnostics"]
        half_extents = [(maximum[axis] - minimum[axis]) * .5 + .02 for axis in range(3)]
        Equal(applied["authored"]["collider"]["_center"], center)
        Equal(applied["authored"]["collider"]["_param"], half_extents)
        Equal(applied["applied"]["half_extents"], [half_extents[axis] * placement["scale"][axis] for axis in range(3)])
        Equal(applied["applied"]["center"], [center[axis] * placement["scale"][axis] for axis in range(3)])
        assert applied["applied"]["motion"] == "kDynamic"
        revision = State()["scene_edit_revision"]
        fit["expected_scene_revision"] = revision
        for overwrite in [False, True]:
            Call("physics.apply_collider_fit", fit | {"overwrite": overwrite})
            assert State()["scene_edit_revision"] == revision
            assert Inspect()["authored"] == applied["authored"]
        Call("physics.apply_collider_fit", fit | {"expected_scene_revision": preview_revision}, failure=True)
        assert State()["scene_edit_revision"] == revision
        Call("editor.undo")
        assert not Inspect()["configured"]
        Call("editor.redo")
        reapplied = WaitApplied()
        assert reapplied["authored"] == applied["authored"]
        Equal(reapplied["applied"]["half_extents"], applied["applied"]["half_extents"])
        report["checks"].append("box authored/applied scale once, idempotence, stale rejection and fit Undo/Redo")
        Call("scene.save")
        report.update({"result": "PASS", "final_state": State(), "authored": Inspect()["authored"],
            "applied": Inspect()["applied"], "remaining": ["native Inspector/Gizmo capture", "cold process reload"]})
    except Exception as error:
        report.update({"result": "FAIL", "error": str(error)})
        raise
    finally:
        (run / "placement-checks.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
