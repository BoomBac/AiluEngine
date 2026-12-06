"""Terrain M4 actual MCP stdio -> existing Editor named-pipe acceptance driver.

Editor startup/runtime/plugin isolation belongs to the owning milestone runner.
This driver attaches to the supplied project and never edits engine source or sends mouse input.
"""
import argparse
import base64
import json
from pathlib import Path
import queue
import re
import subprocess
import threading
import time
import uuid


class McpClient:
    def __init__(self, dll, project, output):
        self._output = output
        self._transcript = []
        self._next_id = 1
        self._errors = open(output / "mcp.stderr.log", "w", encoding="utf-8")
        self._process = subprocess.Popen(["dotnet", str(dll), "--project", str(project)], stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, stderr=self._errors, text=True, encoding="utf-8", bufsize=1)
        self._lines = queue.Queue()
        def read_lines():
            for line in self._process.stdout:
                self._lines.put(line)
            self._lines.put(None)
        threading.Thread(target=read_lines, daemon=True).start()
        self.rpc("initialize", {})

    def rpc(self, method, params, timeout=45):
        request = {"jsonrpc": "2.0", "id": self._next_id, "method": method, "params": params}
        self._next_id += 1
        self._process.stdin.write(json.dumps(request, separators=(",", ":")) + "\n")
        self._process.stdin.flush()
        try:
            line = self._lines.get(timeout=timeout)
        except queue.Empty as error:
            raise RuntimeError(f"MCP request timeout: {method}") from error
        if line is None:
            raise RuntimeError(f"MCP stdout closed: {method}")
        response = json.loads(line)
        self._transcript.append({"utc": time.time(), "request": request, "response": response})
        (self._output / "mcp-transcript.json").write_text(json.dumps(self._transcript, indent=2), encoding="utf-8")
        if "error" in response:
            raise RuntimeError(f"MCP RPC error: {response['error']}")
        return response["result"]

    def call(self, name, arguments, expect_error=None, image_name=None):
        response = self.rpc("tools/call", {"name": name, "arguments": arguments})
        texts = [part["text"] for part in response.get("content", []) if part.get("type") == "text"]
        text = texts[0] if texts else ""
        if expect_error is not None:
            if not response.get("isError") or not text.startswith(expect_error + ":"):
                raise AssertionError(f"{name} expected {expect_error}, received {response}")
            return {"error": text}
        if response.get("isError"):
            raise RuntimeError(f"{name}: {text}")
        if image_name:
            images = [part for part in response.get("content", []) if part.get("type") == "image"]
            assert len(images) == 1, f"{name} did not return exactly one MCP image content block"
            image = base64.b64decode(images[0]["data"], validate=True)
            assert image[:8] == b"\x89PNG\r\n\x1a\n", "MCP image is not PNG"
            (self._output / image_name).write_bytes(image)
        return json.loads(text)

    def close(self):
        if self._process.poll() is None:
            self._process.stdin.close()
            try:
                self._process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                self._process.kill()
                self._process.wait(timeout=5)
        self._errors.close()


def write_json(path, value):
    path.write_text(json.dumps(value, indent=2), encoding="utf-8")


def operation(op, **fields):
    return {"id": str(uuid.uuid4()), "op": op, **fields}


def describe(client, identity):
    return client.call("terrain.describe", {"asset_guid": identity["asset_guid"], "scene_guid": identity["scene_guid"],
                                            "entity_guid": identity["entity_guid"]})


def validate_derived(client, identity, timeout):
    deadline = time.monotonic() + timeout
    while True:
        result = client.call("terrain.validate", {"asset_guid": identity["asset_guid"], "scene_guid": identity["scene_guid"],
            "entity_guid": identity["entity_guid"], "checks": ["finite_heights", "weight_sum", "render_ready", "terrain_collision_ready"]})
        statuses = {item["check"]: item["status"] for item in result["checks"]}
        if all(statuses.get(name) == "pass" for name in ("finite_heights", "weight_sum", "render_ready", "terrain_collision_ready")):
            return result
        if any(status == "fail" for status in statuses.values()):
            raise AssertionError(f"derived validation failed: {result}")
        if time.monotonic() >= deadline:
            raise AssertionError(f"derived state did not become ready within {timeout}s: {result}")
        time.sleep(0.15)


def set_component_property(client, identity, component_type, path, value):
    return client.call("scene.set_property", {"target": {"kind": "component", "scene_guid": identity["scene_guid"],
        "entity_guid": identity["entity_guid"], "component_type": component_type}, "property_path": path, "value": value})


def component_properties(client, identity, component_type):
    inspected = client.call("scene.inspect_entity", {"entity_guid": identity["entity_guid"], "include_components": True,
        "include_properties": True})
    return next(item["properties"] for item in inspected["components"] if item["type"] == component_type)


def exercise_derived_states(client, identity, output, timeout, failure_probe=False):
    """Change real instance configuration, observe independent owner epochs, and restore it in finally."""
    target = {key: identity[key] for key in ("asset_guid", "scene_guid", "entity_guid")}
    baseline = describe(client, identity)
    assert baseline["derived_data"]["render"]["state"] == "ready", baseline
    assert baseline["derived_data"]["collision"]["state"] == "ready", baseline
    original_position = component_properties(client, identity, "Ailu.ECS.TransformComponent")["_local_transform._position"]
    original_terrain = component_properties(client, identity, "Ailu.ECS.TerrainComponent")
    assert original_terrain["_enable_collision"] is True, "the isolated native fixture must have collision enabled"
    inspected = client.call("scene.inspect_entity", {"entity_guid": identity["entity_guid"], "include_components": True})
    assert all(item["type"] != "Ailu.ECS.CCollider" for item in inspected["components"]), "fixture already has a Collider"
    report = {"baseline": baseline, "transform_observations": [], "restore_transform_observations": [], "restored": False, "failure_probe": failure_probe}
    moved = [original_position[0] + 7, original_position[1] + 3, original_position[2] + 11]
    changed_position = False
    changed_collision = False
    added_collider = False

    def poll_new_epochs(previous, list_key):
        deadline = time.monotonic() + timeout
        while True:
            observed = describe(client, identity)
            report[list_key].append(observed)
            assert observed["revision"] == baseline["revision"] and observed["content_hash"] == baseline["content_hash"]
            complete = True
            for owner in ("render", "collision"):
                state = observed["derived_data"][owner]
                if state["state"] == "ready":
                    assert int(state["instance_epoch"]) > int(previous["derived_data"][owner]["instance_epoch"]), \
                        f"{owner} returned ready using a stale pre-transform owner epoch: {state}"
                    assert state["observed_revision"] == observed["revision"], state
                    if owner == "collision":
                        assert state["applied_epoch"] == state["instance_epoch"] and state["applied_revision"] == observed["revision"], state
                    else:
                        assert state["ready_revision"] == observed["revision"], state
                else:
                    complete = False
                    assert state["state"] == "pending", f"unexpected owner state for valid translation: {state}"
            if complete:
                return observed
            assert time.monotonic() < deadline, "translated terrain did not reach new independent owner epochs"
            time.sleep(0.1)

    def collision_owner():
        raw = client.call("render.terrain_status", {})
        rows = [row for row in raw["collision_instances"] if row["asset_guid"] == identity["asset_guid"]
                and str(row["scene_identity"]) == baseline["derived_data"]["scene_lifetime"]]
        assert len(rows) == 1, f"raw owner status must identify exactly this single fixture instance: {raw}"
        return rows[0]

    try:
        unsupported = client.call("terrain.validate", {"asset_guid": identity["asset_guid"],
            "checks": ["render_ready", "terrain_collision_ready", "height_query_vs_collision", "instance_epoch"]})
        assert len(unsupported["checks"]) == 4 and all(check["status"] == "unsupported" for check in unsupported["checks"]), unsupported
        report["asset_only_unsupported"] = unsupported
        overlap = client.call("terrain.validate", {**target, "checks": ["height_query_vs_collision"]})
        assert overlap["checks"][0]["status"] == "unsupported", overlap
        report["collision_agreement_unsupported"] = overlap
        changed_position = True
        set_component_property(client, identity, "Ailu.ECS.TransformComponent", "_local_transform._position", moved)
        moved_state = poll_new_epochs(baseline, "transform_observations")
        report["translated_ready"] = moved_state
        set_component_property(client, identity, "Ailu.ECS.TransformComponent", "_local_transform._position", original_position)
        restored_state = poll_new_epochs(moved_state, "restore_transform_observations")
        changed_position = False
        report["transform_restored_ready"] = restored_state
        if failure_probe:
            changed_collision = True
            set_component_property(client, identity, "Ailu.ECS.TerrainComponent", "_enable_collision", False)
            deadline = time.monotonic() + timeout
            while True:
                disabled_owner = collision_owner()
                if disabled_owner["state"] == "not_required" and int(disabled_owner["applied_epoch"]) == 0:
                    break
                assert time.monotonic() < deadline, f"disabled collision body was not retired: {disabled_owner}"
                time.sleep(0.1)
            report["disabled_owner_after_body_removal"] = disabled_owner
            client.call("scene.add_component", {"entity_guid": identity["entity_guid"], "component_type": "Ailu.ECS.CCollider"})
            added_collider = True
            set_component_property(client, identity, "Ailu.ECS.TerrainComponent", "_enable_collision", True)
            deadline = time.monotonic() + timeout
            while True:
                conflict = describe(client, identity)
                collision = conflict["derived_data"]["collision"]
                if collision["state"] == "failed":
                    assert collision["reason"] == "Terrain collision conflicts with enabled Collider/Rigidbody/2D physics on the same Entity", collision
                    break
                assert collision["state"] in ("pending", "not_required"), f"expected real collision construction failure: {collision}"
                assert time.monotonic() < deadline, f"collision conflict never reached failed: {collision}"
                time.sleep(0.1)
            failure_check = client.call("terrain.validate", {**target, "checks": ["terrain_collision_ready", "instance_epoch"]})
            assert len(failure_check["checks"]) == 2 and all(check["status"] == "fail" for check in failure_check["checks"]), failure_check
            report["collision_failure"] = {"description": conflict, "raw_owner": collision_owner(), "validation": failure_check}
            client.call("scene.remove_component", {"entity_guid": identity["entity_guid"], "component_type": "Ailu.ECS.CCollider"})
            added_collider = False
            ready_after_failure = validate_derived(client, identity, timeout)
            final_state = describe(client, identity)
            assert int(final_state["derived_data"]["collision"]["instance_epoch"]) > int(collision["instance_epoch"])
            assert final_state["content_hash"] == baseline["content_hash"] and final_state["revision"] == baseline["revision"]
            report["recovered_after_real_failure"] = {"description": final_state, "validation": ready_after_failure}
    finally:
        try:
            if added_collider:
                client.call("scene.remove_component", {"entity_guid": identity["entity_guid"], "component_type": "Ailu.ECS.CCollider"})
            if changed_collision:
                set_component_property(client, identity, "Ailu.ECS.TerrainComponent", "_enable_collision", original_terrain["_enable_collision"])
            if changed_position:
                set_component_property(client, identity, "Ailu.ECS.TransformComponent", "_local_transform._position", original_position)
            report["final_validation"] = validate_derived(client, identity, timeout)
            report["final_description"] = describe(client, identity)
            assert component_properties(client, identity, "Ailu.ECS.TransformComponent")["_local_transform._position"] == original_position
            assert component_properties(client, identity, "Ailu.ECS.TerrainComponent")["_enable_collision"] == original_terrain["_enable_collision"]
            client.call("scene.save", {})
            report["restored"] = True
        finally:
            write_json(output / ("native-collision-failure-probe.json" if failure_probe else "native-derived-state-matrix.json"), report)
    return report


def classify_failure_probe_log(path, output):
    expected = "Terrain collision conflicts with enabled Collider/Rigidbody/2D physics on the same Entity"
    raw = path.read_text(encoding="utf-8-sig", errors="replace")
    (output / "native-failure-probe-log.raw.txt").write_text(raw, encoding="utf-8")
    expected_lines, allowed_error_lines, unexpected_error_lines = [], [], []
    for line in raw.splitlines():
        payload = line.split("Physics3D entity ", 1)[1] if "Physics3D entity " in line else ""
        exact_expected = re.fullmatch(r"\d+: " + re.escape(expected), payload) is not None
        if exact_expected:
            expected_lines.append(line)
        if re.search(r"\[(?:ERROR|FATAL)\]", line, re.IGNORECASE):
            (allowed_error_lines if exact_expected else unexpected_error_lines).append(line)
    report = {"source_log": str(path), "expected_exact_diagnostic": expected, "expected_diagnostic_lines": expected_lines,
        "allowed_exact_error_lines": allowed_error_lines, "unexpected_error_lines": unexpected_error_lines,
        "scope": "live log snapshot only; owning launcher must classify complete raw log again after normal process exit"}
    write_json(output / "native-failure-probe-log-classification.json", report)
    assert not unexpected_error_lines, report
    return report


def content_authoring_regression(client, output):
    """Exercise existing content-authoring transport with real Script and Prefab assets in the isolated project."""
    source = "local Controller = {}\nfunction Controller:on_create() end\nreturn Controller\n"
    updated_source = "local Controller = { answer = 7 }\nfunction Controller:on_create() end\nreturn Controller\n"
    script = client.call("asset.create", {"kind": "script", "asset_path": "project://Scripts/M4ContentRegression.alasset", "source": source})
    client.call("asset.write_script", {"asset_guid": script["asset_guid"], "source": updated_source, "expected_hash": "0000000000000000"},
                expect_error="asset_conflict")
    updated = client.call("asset.write_script", {"asset_guid": script["asset_guid"], "source": updated_source,
        "expected_hash": script["content_hash"]})
    assert updated["asset_guid"] == script["asset_guid"] and updated["content_hash"] != script["content_hash"]
    recipe = {"id": "terrain_m4_content_regression", "version": 1,
        "asset_refs": [{"id": "controller", "path": "project://Scripts/M4ContentRegression.alasset"}],
        "entities": [{"id": "marker", "name": "Terrain M4 Content Probe", "position": [-30, 0, 0],
            "components": {"Ailu.ECS.ScriptComponent": {"_script_asset": "$controller"}}}]}
    preview = client.call("game.recipe.preview", {"recipe": recipe})
    assert preview["valid"] is True, preview
    applied = client.call("game.recipe.apply", {"recipe": recipe})
    assert applied["valid"] is True, applied
    marker = next(entity for entity in applied["entities"] if entity["id"] == "marker")
    assert marker["entity_guid"], marker
    repeated = client.call("game.recipe.apply", {"recipe": recipe})
    repeated_marker = next(entity for entity in repeated["entities"] if entity["id"] == "marker")
    assert repeated_marker["entity_guid"] == marker["entity_guid"], repeated
    inspected_marker = client.call("scene.inspect_entity", {"entity_guid": marker["entity_guid"], "include_components": True, "include_properties": True})
    properties = next(item["properties"] for item in inspected_marker["components"] if item["type"] == "Ailu.ECS.ScriptComponent")
    assert properties["_script_asset"] == script["asset_guid"]
    conflicting_recipe = {"id": "terrain_m4_script_conflict", "version": 1, "assets": [{"id": "controller", "kind": "script",
        "path": "project://Scripts/M4ContentRegression.alasset", "source": "return { answer = 99 }\n"}]}
    conflict_preview = client.call("game.recipe.preview", {"recipe": conflicting_recipe})
    assert conflict_preview["valid"] is False and any(conflict["code"] == "script_content_conflict"
        for conflict in conflict_preview["conflicts"]), conflict_preview
    client.call("game.recipe.apply", {"recipe": conflicting_recipe}, expect_error="recipe_conflict")
    prefab = client.call("asset.create", {"kind": "prefab", "asset_path": "project://Prefabs/M4ContentProbe.alasset",
        "entity_guid": marker["entity_guid"]})
    inspected_prefab = client.call("asset.inspect", {"asset_guid": prefab["asset_guid"]})
    assert inspected_prefab["asset_guid"] == prefab["asset_guid"] and "Prefab" in inspected_prefab["type"]
    client.call("scene.save", {})
    report = {"script_created": script, "script_updated": updated, "recipe_preview": preview, "recipe_applied": applied,
        "recipe_repeated": repeated, "script_conflict": conflict_preview, "prefab_created": prefab, "prefab_inspected": inspected_prefab}
    write_json(output / "existing-content-authoring-mcp-regression.json", report)
    return {"script_guid": script["asset_guid"], "script_hash": updated["content_hash"], "entity_guid": marker["entity_guid"],
        "prefab_guid": prefab["asset_guid"]}


def capture_scene(client, output):
    original = client.call("editor.get_scene_camera", {})
    write_json(output / "camera-original.json", original)
    restore = {key: original[key] for key in ("position", "pitch_degrees", "yaw_degrees", "fov_degrees", "projection_type", "orthographic_size")
               if key in original}
    try:
        client.call("editor.set_scene_camera", {"position": [74, 135, -75], "pitch_degrees": 42, "yaw_degrees": 0, "snap": True})
        time.sleep(1)
        requested = client.call("render.capture_view", {"view_kind": "scene", "width": 960, "height": 640})
        capture_id = requested["capture_id"]
        deadline = time.monotonic() + 60
        while True:
            status = client.call("render.capture_view_status", {"capture_id": capture_id})
            if status["state"] == "completed":
                break
            assert status["state"] not in ("failed", "cancelled"), status
            assert time.monotonic() < deadline, "native SceneView capture timed out"
            time.sleep(0.15)
        read = client.call("render.capture_view_read", {"capture_id": capture_id, "max_bytes": 8388608}, image_name="terrain-scene.png")
        write_json(output / "scene-capture.json", {"request": requested, "status": status, "read": read})
    finally:
        if restore:
            client.call("editor.set_scene_camera", {**restore, "snap": True})


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mcp-dll", required=True, type=Path)
    parser.add_argument("--project", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--mode", choices=("author", "reopen", "read_only"), default="author")
    parser.add_argument("--identity", type=Path)
    parser.add_argument("--capture", action="store_true")
    parser.add_argument("--failure-probe", action="store_true", help="Separate reopen-session collision-failure probe; never part of default author run")
    parser.add_argument("--map-oracle", action="store_true", help="Reopen-session independent 3x3 height/PNG orientation oracle plus authored weights map")
    parser.add_argument("--native-log", type=Path, help="Optional current owned-Editor raw log for exact failure diagnostic classification")
    parser.add_argument("--derived-timeout", type=float, default=60)
    args = parser.parse_args()
    assert not args.failure_probe or args.mode == "reopen", "intentional failure probe requires its own reopen-mode Editor session"
    assert not args.map_oracle or args.mode == "reopen", "map oracle requires a reopen-mode session with the saved authored fixture identity"
    root = Path("F:/AiluEngine/TestArtifacts/Terrain/M4").resolve()
    output = args.output.resolve()
    assert output.is_relative_to(root) and output != root and not output.exists(), "output must be a fresh M4 artifact directory"
    assert args.project.resolve().is_relative_to(root), "project must be an isolated M4 artifact fixture"
    output.mkdir(parents=True)
    checks = []
    receipt = {"passed": False, "mode": args.mode, "scope": "actual MCP stdio and Editor named pipe; visual review is separate", "checks": checks}
    client = None
    try:
        client = McpClient(args.mcp_dll.resolve(), args.project.resolve(), output)
        required = ("terrain.describe", "terrain.query", "terrain.preview", "terrain.apply", "terrain.capture", "terrain.validate")
        discovery_deadline = time.monotonic() + 150
        discovery_attempts = []
        while True:
            tools = client.rpc("tools/list", {}, timeout=45)["tools"]
            names = {tool["name"]: tool for tool in tools}
            discovery_attempts.append({"utc": time.time(), "method_count": len(tools)})
            write_json(output / "discovery-readiness.json", discovery_attempts)
            if all(name in names for name in required):
                break
            assert time.monotonic() < discovery_deadline, "M4 tools missing after bounded native startup readiness retries"
            time.sleep(0.2)
        write_json(output / "mcp-tools.json", tools)
        assert names["terrain.apply"]["annotations"]["readOnlyHint"] is False
        assert names["terrain.preview"]["annotations"]["readOnlyHint"] is True
        checks.append("actual MCP tools discovery includes all six terrain methods and permission hints")
        identity = json.loads(args.identity.read_text(encoding="utf-8-sig")) if args.identity else None
        if args.mode == "read_only":
            assert identity is not None
            state = describe(client, identity)
            denied = {"asset_guid": identity["asset_guid"], "expected_revision": state["revision"],
                      "operations": [operation("add_height", height=1)]}
            client.call("terrain.apply", denied, expect_error="permission_denied")
            client.call("asset.create", {"kind": "terrain", "asset_path": "project://Terrain/ReadOnlyDenied.alasset"}, expect_error="permission_denied")
            assert describe(client, identity)["content_hash"] == state["content_hash"]
            checks.append("host read_only policy refuses apply and create through actual MCP")
        elif args.mode == "reopen":
            assert identity is not None
            state = describe(client, identity)
            assert state["asset_guid"] == identity["asset_guid"] and state["content_hash"] == identity["content_hash"]
            entity = client.call("scene.inspect_entity", {"entity_guid": identity["entity_guid"], "include_components": True, "include_properties": True})
            assert entity["scene_guid"] == identity["scene_guid"] and entity["entity_guid"] == identity["entity_guid"]
            checks.append("fresh Editor session preserves terrain asset/entity/scene GUIDs and durable content hash")
            write_json(output / "derived-ready.json", validate_derived(client, identity, args.derived_timeout))
            if args.failure_probe:
                exercise_derived_states(client, identity, output, args.derived_timeout, failure_probe=True)
                checks.append("isolated actual collision failed/validate fail/recovery case with exact conflict diagnostic and restoration")
                if args.native_log:
                    assert args.native_log.resolve().is_relative_to(root), "native log must belong to the isolated M4 run"
                    classify_failure_probe_log(args.native_log, output)
            if args.map_oracle:
                capture_map_oracle(client, identity, output)
                checks.append("independent known-height numeric/metadata/map transport oracle and second-layer weights capture; PNG pixels require root decode")
            if args.capture:
                capture_scene(client, output)
        else:
            assert identity is None, "author mode must use a fresh fixture identity"
            layer_base, layer_rock = str(uuid.uuid4()), str(uuid.uuid4())
            created = client.call("asset.create", {"kind": "terrain", "asset_path": "project://Terrain/M4Authoring.alasset",
                "terrain": {"size_x": 128, "size_z": 128, "height_resolution_x": 129, "height_resolution_z": 129, "base_height": 0,
                    "layers": [{"guid": layer_base, "name": "Ground"}, {"guid": layer_rock, "name": "Rock"}]}})
            recipe = {"id": "terrain_m4_fixture", "version": 1, "asset_refs": [{"id": "land", "guid": created["asset_guid"]}],
                "entities": [{"id": "terrain", "name": "Terrain M4 Authored", "position": [10, 2, 20],
                    "components": {"Ailu.ECS.TerrainComponent": {"_terrain_guid": "$land"}}},
                    {"id": "sun", "name": "Terrain M4 Sun", "rotation": [0.3826834324, 0, 0, 0.9238795325],
                     "components": {"Ailu.ECS.LightComponent": {"_type": "kDirectional", "_light._intensity": 3.0,
                        "_light._intensity_unit": "kUnitlessLegacy", "_light._light_color": [1.0, 0.97, 0.90, 1.0],
                        "_shadow._is_cast_shadow": True}}}],
                "camera": {"name": "Terrain M4 Main Camera", "position": [74, 135, -75],
                    "rotation": [0.3583679495, 0, 0, 0.9335804265], "projection": "perspective", "near": 0.1, "far": 1000, "fov": 65}}
            # asset_refs uses the existing stable project URI contract.
            recipe["asset_refs"][0] = {"id": "land", "path": "project://Terrain/M4Authoring.alasset"}
            recipe_preview = client.call("game.recipe.preview", {"recipe": recipe})
            assert recipe_preview["valid"] is True, recipe_preview
            applied_recipe = client.call("game.recipe.apply", {"recipe": recipe})
            assert applied_recipe["valid"] is True, applied_recipe
            entity = next(item for item in applied_recipe["entities"] if item["id"] == "terrain")
            identity = {"asset_guid": created["asset_guid"], "entity_guid": entity["entity_guid"], "scene_guid": applied_recipe["scene_guid"]}
            write_json(output / "created-identity.json", identity)
            initial = describe(client, identity)
            operations = [operation("noise", seed=2026, amplitude=15, wavelength=45, octaves=4),
                operation("flatten", height=8, region={"type": "circle", "center_x": 64, "center_z": 64, "radius": 35, "falloff": 8}),
                operation("paint_by_rule", rules=[{"layer_guid": layer_rock, "min_slope_deg": 25, "max_slope_deg": 90, "slope_feather_deg": 5}])]
            edit = {**identity, "expected_revision": initial["revision"], "operations": operations}
            bad = {**edit, "operations": [{"id": str(uuid.uuid4()), "op": "not_an_operation"}]}
            client.call("terrain.preview", bad, expect_error="invalid_argument")
            preview = client.call("terrain.preview", edit)
            after_preview = describe(client, identity)
            assert after_preview["revision"] == initial["revision"] and after_preview["content_hash"] == initial["content_hash"]
            mismatch = {**edit, "expected_candidate_hash": "0000000000000000"}
            client.call("terrain.apply", mismatch, expect_error="candidate_mismatch")
            committed = client.call("terrain.apply", {**edit, "expected_candidate_hash": preview["candidate_hash"]})
            assert committed["content_hash"] == preview["candidate_hash"]
            assert all(committed[key] == preview[key] for key in ("changed_samples", "changed_weight_texels", "dirty_tiles")), (preview, committed)
            assert all(committed["derived_data"][owner]["state"] == "pending" for owner in ("render", "collision")), committed
            write_json(output / "commit-derived-pending.json", committed)
            client.call("terrain.apply", edit, expect_error="revision_conflict")
            client.call("editor.undo", {})
            assert describe(client, identity)["content_hash"] == initial["content_hash"]
            client.call("editor.redo", {})
            state = describe(client, identity)
            assert state["content_hash"] == committed["content_hash"]
            checks.append("MCP preview is immutable, apply hash agrees, stale/mismatch/schema rejects, one Undo/Redo restores exact content")
            replay_request = {key: identity[key] for key in ("asset_guid", "scene_guid", "entity_guid")}
            replay_request["expected_revision"] = state["revision"]
            replay_request["recipe"] = {"base_hash": state["base_hash"], "version": 1, "algorithm_version": 1, "operations": operations}
            replayed = client.call("terrain.apply", replay_request)
            assert replayed["status"] == "no_change" and replayed["revision"] == state["revision"] and replayed["content_hash"] == state["content_hash"]
            manual_history_overwrite = json.loads(json.dumps(replay_request))
            manual_history_overwrite["recipe"]["operations"][0]["id"] = str(uuid.uuid4())
            client.call("terrain.apply", manual_history_overwrite, expect_error="revision_conflict")
            assert describe(client, identity)["content_hash"] == state["content_hash"]
            checks.append("actual MCP fixed-base Recipe no_change and existing/manual operation-ID history protection")
            points = [{"x": x, "z": z} for z in range(32, 97, 4) for x in range(32, 97, 4) if (x-64)**2 + (z-64)**2 <= 32**2]
            sampled = client.call("terrain.query", {"asset_guid": identity["asset_guid"], "kind": "sample", "points": points})
            assert not sampled["partial"] and all(sample["valid"] for sample in sampled["samples"])
            max_slope = max(sample["slope_deg"] for sample in sampled["samples"])
            assert max_slope <= 0.05, f"foundation geometric slope exceeds 0.05deg: {max_slope}"
            assert max(abs(sample["height"] - 8) for sample in sampled["samples"]) <= 0.0001
            world = client.call("terrain.query", {**identity, "kind": "sample", "coordinate_space": "world", "points": [{"x": 74, "z": 84}]})
            assert abs(world["samples"][0]["height"] - 10) <= 0.0001
            write_json(output / "foundation-metrics.json", {"max_slope_deg": max_slope, "threshold_deg": 0.05, "samples": len(points),
                "radius_m": 32, "authored_radius_m": 35, "height_m": 8, "world_translation": [10, 2, 20]})
            checks.append("structured query proves flat 35m authored foundation interior and translated world sample")
            client.call("terrain.capture", {"asset_guid": identity["asset_guid"], "kind": "height", "resolution_x": 128, "resolution_z": 128}, image_name="height-map.png")
            client.call("terrain.capture", {"asset_guid": identity["asset_guid"], "kind": "slope", "resolution_x": 128, "resolution_z": 128}, image_name="slope-map.png")
            client.call("terrain.capture", {"asset_guid": identity["asset_guid"], "kind": "dominant_layer", "resolution_x": 128, "resolution_z": 128}, image_name="layer-map.png")
            # Explicit no-change apply with save asks the same existing persistence path after publishing/Undo checks.
            state = describe(client, identity)
            save = client.call("terrain.apply", {"asset_guid": identity["asset_guid"], "expected_revision": state["revision"], "save": True,
                "operations": [operation("add_height", height=0)]})
            assert save["persistence"] == "saved", save
            client.call("scene.save", {})
            identity["content_hash"] = describe(client, identity)["content_hash"]
            identity["layer_guids"] = [layer_base, layer_rock]
            write_json(output / "identity.json", identity)
            write_json(output / "derived-ready.json", validate_derived(client, identity, args.derived_timeout))
            checks.append("explicit save and scene save followed by independently polled GPU/collision readiness")
            exercise_derived_states(client, identity, output, args.derived_timeout)
            checks.append("actual native derived pending/ready/unsupported paths, independent translated-instance epochs and full restoration")
            identity["content_regression"] = content_authoring_regression(client, output)
            write_json(output / "identity.json", identity)
            checks.append("existing content-authoring MCP Script/hash/Recipe reuse-conflict/Prefab smoke")
            play_started = False
            try:
                play = client.call("editor.play_mode", {"action": "play"})
                play_started = play["play_mode"]
                assert play_started is True, play
                client.call("terrain.apply", {"asset_guid": identity["asset_guid"], "expected_revision": state["revision"],
                    "operations": [operation("add_height", height=1)]}, expect_error="unsupported_mode")
            finally:
                if play_started:
                    stopped = client.call("editor.play_mode", {"action": "stop"})
                    assert stopped["play_mode"] is False, stopped
            assert describe(client, identity)["content_hash"] == identity["content_hash"]
            checks.append("actual native Play mode refuses Terrain apply and returns to Edit without changing asset content")
            if args.capture:
                capture_scene(client, output)
        receipt["passed"] = True
    except Exception as error:
        receipt["failure"] = f"{type(error).__name__}: {error}"
        raise
    finally:
        if client is not None:
            client.close()
        write_json(output / "result.json", receipt)
    print(json.dumps(receipt, indent=2))


def capture_map_oracle(client, identity, output):
    """Numeric values are specified independently; PNG pixel comparison is performed separately by the root."""
    create_request = {"kind": "terrain", "asset_path": f"project://Terrain/M4MapOracle_{uuid.uuid4().hex[:12]}.alasset",
        "terrain": {"size_x": 128, "size_z": 128, "height_resolution_x": 129, "height_resolution_z": 129, "base_height": 3}}
    created = client.call("asset.create", create_request)
    oracle_guid = created["asset_guid"]
    source = client.call("terrain.describe", {"asset_guid": oracle_guid})
    apply_request = {"asset_guid": oracle_guid, "expected_revision": source["revision"], "save": True, "operations": [
        operation("add_height", height=10, region={"type": "rectangle", "center_x": 96, "center_z": 64, "size_x": 64, "size_z": 128}),
        operation("add_height", height=20, region={"type": "rectangle", "center_x": 64, "center_z": 96, "size_x": 128, "size_z": 64})]}
    applied = client.call("terrain.apply", apply_request)
    assert applied["persistence"] == "saved", applied
    expected_heights = [[3, 13, 13], [23, 33, 33], [23, 33, 33]]
    coordinates = [0, 64, 128]
    query_request = {"asset_guid": oracle_guid, "expected_revision": applied["revision"], "kind": "sample", "coordinate_space": "local",
        "points": [{"x": x, "z": z} for z in coordinates for x in coordinates]}
    queried = client.call("terrain.query", query_request)
    assert queried["partial"] is False and len(queried["samples"]) == 9, queried
    observed_heights = []
    for row in range(3):
        values = []
        for column in range(3):
            sample = queried["samples"][row * 3 + column]
            assert sample["valid"] is True and sample["x"] == coordinates[column] and sample["z"] == coordinates[row], sample
            assert abs(sample["height"] - expected_heights[row][column]) <= 0.00001, (row, column, sample)
            values.append(sample["height"])
        observed_heights.append(values)
    capture_request = {"asset_guid": oracle_guid, "expected_revision": applied["revision"], "kind": "height", "coordinate_space": "local",
        "region": {"min_x": 0, "min_z": 0, "max_x": 128, "max_z": 128}, "resolution_x": 3, "resolution_z": 3}
    captured = client.call("terrain.capture", capture_request, image_name="map-oracle-height-3x3.png")
    metadata = captured["metadata"]
    assert metadata["column_axis"] == "+X" and metadata["row_axis"] == "+Z" and metadata["units"] == "meters", metadata
    assert metadata["resolution"] == [3, 3] and metadata["pixel_origin_local"] == [0, 0] and metadata["pixel_step_m"] == [64, 64], metadata
    assert metadata["region_local"] == {"min_x": 0, "min_z": 0, "max_x": 128, "max_z": 128}, metadata
    assert metadata["data_min"] == 3 and metadata["data_max"] == 33 and metadata["color_min"] == 3 and metadata["color_max"] == 33, metadata
    assert metadata["revision"] == applied["revision"] == queried["revision"] and metadata["content_hash"] == applied["content_hash"], metadata
    expected_grayscale = [[0, 85, 85], [170, 255, 255], [170, 255, 255]]
    numeric = {"source_rule": "flat3m +10m on inclusive X[64,128] +20m on inclusive Z[64,128]", "coordinates_x_m": coordinates,
        "coordinates_z_m": coordinates, "expected_height_rows_m": expected_heights, "observed_height_rows_m": observed_heights,
        "tolerance_m": 0.00001, "passed": True, "independence": "expected CPU values come from edit geometry; never inferred from PNG bytes"}
    expected_pixels = {"image": str(output / "map-oracle-height-3x3.png"), "width": 3, "height": 3, "column_axis": "+X", "row_axis": "+Z",
        "expected_grayscale_rows": expected_grayscale, "expected_rgba_rows": [[[gray, gray, gray, 255] for gray in row] for row in expected_grayscale],
        "color_mapping": "gray=round((height_m-3)/30*255); alpha255; encoded display bytes",
        "pixel_comparison": "pending independent root WindowsBitmap PNG decode; runner establishes numeric/metadata/transport only"}
    write_json(output / "map-oracle-numeric.json", numeric)
    write_json(output / "map-oracle-expected-pixels.json", expected_pixels)
    layers = identity["layer_guids"]
    assert len(layers) >= 2, "saved main-asset identity requires second stable layer GUID"
    weights_request = {"asset_guid": identity["asset_guid"], "kind": "weights", "layer_guid": layers[1], "resolution_x": 128, "resolution_z": 128}
    weights = client.call("terrain.capture", weights_request, image_name="main-terrain-second-layer-weights.png")
    assert weights["metadata"]["layer_guid"] == layers[1] and weights["metadata"]["units"] == "normalized_weight", weights
    assert weights["metadata"]["content_hash"] == identity["content_hash"], weights
    assert any(layer["layer_guid"] == layers[1] for layer in weights["metadata"]["layer_legend"]), weights
    report = {"create_request": create_request, "created": created, "apply_request": apply_request, "applied": applied,
        "query_request": query_request, "queried": queried, "capture_request": capture_request, "captured": captured,
        "numeric_oracle": numeric, "expected_pixels": expected_pixels, "main_weights_request": weights_request, "main_weights_capture": weights}
    write_json(output / "map-oracle-requests-and-results.json", report)
    return report


if __name__ == "__main__":
    main()