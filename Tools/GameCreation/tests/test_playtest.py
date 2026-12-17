"""Unit and protocol contract tests for M6 deterministic playtest spec, runner and CLI."""
import base64
from copy import deepcopy
import io
import json
from pathlib import Path
import tempfile
import unittest
from unittest import mock

from ailu import __main__ as cli
from ailu.playtest import LoadPlaytestSpec, PlaytestRunner, PlaytestValidationError, SpecHash, ValidatePlaytestSpec
from ailu.transport import McpError

kTinyPng = base64.b64decode(
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+ip1sAAAAASUVORK5CYII="
)

kSceneGuid = "11111111-1111-4111-8111-111111111111"
kHudGuid = "22222222-2222-4222-8222-222222222222"
kButtonGuid = "33333333-3333-4333-8333-333333333333"
kBalanceGuid = "44444444-4444-4444-8444-444444444444"
kPlayerGuid = "55555555-5555-4555-8555-555555555555"


def _ValidSpec():
    return {
        "version": 1,
        "id": "park_smoke",
        "scene": "project://Scenes/Main.almap",
        "seed": 1,
        "fixed_delta": 1.0 / 60.0,
        "max_steps": 120,
        "wall_timeout": 10.0,
        "observe_domains": ["ui"],
        "actions": [{"name": "MoveX", "type": "axis1d"}],
        "inputs": [{"step": 2, "name": "MoveX", "value": {"type": "axis1d", "value": 1.0}, "hold_steps": 4}],
        "checkpoints": [
            {
                "id": "initial",
                "step": 0,
                "assert": [
                    {"kind": "event_payload", "event": "M5Kit", "where": {"phase": "ready"}, "fields": {"balance": 100}},
                    {"kind": "ui_visible", "widget_asset": "project://UI/ParkDashboard.alasset", "expected": True},
                    {"kind": "ui_element_reachable", "widget_asset": "project://UI/ParkDashboard.alasset", "element_name": "BuildButton", "expected": True},
                ],
                "capture": "initial",
            },
            {
                "id": "after_build",
                "step": 8,
                "ui_interactions": [
                    {"widget_asset": "project://UI/ParkDashboard.alasset", "element_name": "BuildButton", "action": "pointer_click"}
                ],
                "assert": [
                    {"kind": "event_occurred", "event": "M5Kit"},
                    {"kind": "event_count", "event": "M5Kit", "where": {"phase": "build"}, "equals": 1},
                    {"kind": "event_payload", "event": "M5Kit", "where": {"phase": "build"}, "fields": {"balance": 75, "count": 1}},
                    {"kind": "event_sequence", "events": [{"event": "M5Kit", "where": {"phase": "ready"}}, {"event": "M5Kit", "where": {"phase": "build"}}]},
                    {"kind": "ui_text", "widget_asset": "project://UI/ParkDashboard.alasset", "element_name": "BalanceText", "equals": "Balance: 75"},
                    {"kind": "entity_moved", "entity": "Player", "from_checkpoint": "initial", "min_delta": 0.5},
                    {"kind": "scene_error_count", "max": 0},
                ],
                "capture": "built",
            },
        ],
    }


class _FakeTransport:
    def __init__(self, owner):
        self._owner = owner
        self.tools = {
            name: {"annotations": {"readOnlyHint": name in ("editor.get_state", "editor.observe", "asset.inspect", "ui.inspect_asset",
                                                             "script.status", "gameplay.status", "gameplay.snapshot", "gameplay.assert",
                                                             "render.capture_view_status", "render.capture_view_read")}}
            for name in (
                "editor.get_state", "editor.observe", "editor.activate_panel", "asset.inspect", "ui.inspect_asset",
                "script.status", "gameplay.start", "gameplay.step", "gameplay.input", "gameplay.status",
                "gameplay.snapshot", "gameplay.assert", "gameplay.capture", "gameplay.stop",
                "render.capture_view_status", "render.capture_view_read", "render.capture_view_cancel", "ui.interact",
            )
        }
        self._trace = None

    def CallRaw(self, method, arguments):
        return self._owner.CallRaw(method, arguments)


class _FakeGame:
    def __init__(self):
        self._allow_write = True
        self._write_blocked = False
        self._rpc_count = 0
        self._transport = _FakeTransport(self)
        self.calls = []
        self.editor_mode = "edit"
        self.scene_guid = kSceneGuid
        self.scene_revision = 7
        self.active = False
        self.run_id = ""
        self.run_instance = ""
        self.foreign_instance = None
        self.step_index = 0
        self.balance = 100
        self.build_count = 0
        self.clicked = False
        self.player_x = -2.0
        self.events = [{"type": "M5Kit", "step": 0, "payload": json.dumps({"phase": "ready", "balance": 100, "count": 0})}]
        self.events_truncated = False
        self.logs = []
        self.inject_error_log = False
        self.script_status = {"asset_guid": "66666666-6666-4666-8666-666666666666", "source_hash": "0123456789abcdef", "status": "ready"}
        self.capture_seq = 1
        self.captures = {}
        self.capture_never_completes = False
        self.fail_capture_read = False
        self.inputs = []
        self.assert_should_fail = False

    def ScriptStatus(self, uri):
        return deepcopy(self.script_status)

    def Call(self, method, arguments=None):
        arguments = deepcopy(arguments or {})
        self._rpc_count += 1
        self.calls.append((method, arguments))
        if method == "editor.get_state":
            return {"editor_mode": self.editor_mode, "scene_guid": self.scene_guid, "scene_edit_revision": self.scene_revision}
        if method == "asset.inspect":
            return {"asset_guid": self.scene_guid, "path": arguments["asset_path"], "type": "Ailu.SceneAssetDocument"}
        if method == "ui.inspect_asset":
            return {"asset_guid": kHudGuid, "path": arguments["asset_path"], "revision": 1}
        if method == "editor.observe":
            since = arguments.get("since_log_id", -1)
            filtered = [item for item in self.logs if item["id"] > since]
            return {"entities": [{"name": "Player", "guid": kPlayerGuid}], "logs": filtered}
        if method == "editor.activate_panel":
            return {"activated": True}
        if method == "gameplay.status":
            inst = self.foreign_instance or self.run_instance
            return {
                "active": self.active,
                "play_mode": self.active,
                "state": "running" if self.active else "completed",
                "run_id": self.run_id,
                "run_instance": inst,
                "steps_completed": self.step_index,
                "scene_guid": self.scene_guid,
                "scene_revision": self.scene_revision,
            }
        if method == "gameplay.start":
            if self.active:
                raise McpError("gameplay_busy", "Already active")
            self.active = True
            self.editor_mode = "play"
            self.run_id = arguments["run_id"]
            self.run_instance = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa"
            self.step_index = 0
            return self.Call("gameplay.status")
        if method == "gameplay.input":
            self.inputs.append(arguments)
            return {"action": arguments["action"], "step": arguments["step"], "hold_steps": arguments["hold_steps"]}
        if method == "gameplay.step":
            target = self.step_index + arguments["steps"]
            for inp in self.inputs:
                if inp["action"] == "MoveX" and inp["step"] <= target:
                    self.player_x = -0.5
            self.step_index = target
            return self.Call("gameplay.status")
        if method == "ui.interact":
            self.clicked = True
            self.balance -= 25
            self.build_count += 1
            if self.inject_error_log:
                self.logs.append({"id": 9, "level": "error", "message": "Wrong build fee", "file": "park.lua", "line": 74})
            self.events.append({
                "type": "M5Kit",
                "step": self.step_index,
                "payload": json.dumps({"phase": "build", "balance": self.balance, "count": self.build_count}),
            })
            return {"applied": True, "clicked": True, "receipt_id": "1"}
        if method == "gameplay.snapshot":
            return {
                "status": self.Call("gameplay.status"),
                "state_hash": 12345 + self.step_index,
                "entities": [{"entity_guid": kPlayerGuid, "name": "Player", "position": [self.player_x, 0.6, 0.0]}],
                "events": deepcopy(self.events),
                "events_truncated": self.events_truncated,
                "domains": {
                    "ui": {
                        "available": True,
                        "truncated": False,
                        "widgets": [{
                            "asset_guid": kHudGuid,
                            "handle": {"index": 0, "generation": 1},
                            "visible": True,
                            "layout": {
                                "layout_ready": True,
                                "layout_revision": "4",
                                "frame_index": "10",
                                "elements": [
                                    {"name": "BuildButton", "guid": kButtonGuid, "hit_probe": {"known": True, "reachable_at_point": True}},
                                    {"name": "BalanceText", "guid": kBalanceGuid, "text": f"Balance: {self.balance}"},
                                ],
                            },
                        }],
                    }
                },
            }
        if method == "gameplay.assert":
            supported = {"entity_exists", "position_near", "value_within", "event_occurred", "scene_error_count",
                         "ui_widget_visible", "ui_text_equals", "ui_value_near", "ui_focus", "ui_layout_valid", "ui_event_occurred"}
            for idx, item in enumerate(arguments["assertions"]):
                if item.get("type") not in supported:
                    return {"passed": False, "total": len(arguments["assertions"]),
                            "failures": [{"index": idx, "type": item.get("type"), "message": "unsupported assertion type"}]}
            if self.assert_should_fail:
                return {"passed": False, "total": len(arguments["assertions"]), "failures": [{"index": 0, "type": "scene_error_count", "message": "errors=1"}]}
            return {"passed": True, "total": len(arguments["assertions"]), "failures": []}
        if method == "gameplay.capture":
            cid = self.capture_seq
            self.capture_seq += 1
            self.captures[cid] = {"step": self.step_index, "run_id": self.run_id, "run_instance": self.run_instance,
                                    "cancelled": False, "widget_handles": arguments.get("widget_handles")}
            return {"capture_id": cid, "state": "waiting_render"}
        if method == "render.capture_view_status":
            cid = arguments["capture_id"]
            if self.capture_never_completes:
                return {"capture_id": cid, "state": "waiting_render"}
            return {"capture_id": cid, "state": "completed"}
        if method == "render.capture_view_cancel":
            cid = arguments["capture_id"]
            if cid in self.captures:
                self.captures[cid]["cancelled"] = True
            return {"capture_id": cid, "state": "cancelled"}
        if method == "gameplay.stop":
            self.active = False
            self.editor_mode = "edit"
            return self.Call("gameplay.status")
        raise AssertionError(f"Unexpected tool call: {method}")

    def CallRaw(self, method, arguments):
        assert method == "render.capture_view_read"
        if self.fail_capture_read:
            return {"isError": True, "structuredContent": {"error": {"code": "capture_not_ready", "message": "unavailable"}}}
        cap = self.captures[arguments["capture_id"]]
        return {
            "isError": False,
            "content": [{"type": "image", "mimeType": "image/png", "data": base64.b64encode(kTinyPng).decode("ascii")}],
            "structuredContent": {
                "capture_id": arguments["capture_id"],
                "run_id": cap["run_id"],
                "run_instance": cap["run_instance"],
                "gameplay_step": cap["step"],
                "frame_index": 42,
                "scene_guid": self.scene_guid,
                "scene_revision": self.scene_revision,
                "width": 1,
                "height": 1,
                "view_kind": "game",
                "ui_metadata": {"available": bool(cap["widget_handles"])},
            },
        }


class PlaytestSpecTests(unittest.TestCase):
    def test_valid_spec_and_hash_stability(self):
        s1 = ValidatePlaytestSpec(_ValidSpec())
        s2 = ValidatePlaytestSpec(_ValidSpec())
        self.assertEqual(SpecHash(s1), SpecHash(s2))

    def test_rejects_unsorted_and_duplicate_checkpoints(self):
        bad_order = _ValidSpec()
        bad_order["checkpoints"][0]["step"] = 10
        with self.assertRaises(PlaytestValidationError):
            ValidatePlaytestSpec(bad_order)
        dup_id = _ValidSpec()
        dup_id["checkpoints"][1]["id"] = "initial"
        with self.assertRaises(PlaytestValidationError):
            ValidatePlaytestSpec(dup_id)

    def test_rejects_undeclared_or_oob_inputs_and_duplicate_capture(self):
        bad_action = _ValidSpec()
        bad_action["inputs"][0]["name"] = "Unknown"
        with self.assertRaises(PlaytestValidationError):
            ValidatePlaytestSpec(bad_action)
        oob = _ValidSpec()
        oob["inputs"][0]["step"] = 120
        oob["inputs"][0]["hold_steps"] = 2
        with self.assertRaises(PlaytestValidationError):
            ValidatePlaytestSpec(oob)
        dup_cap = _ValidSpec()
        dup_cap["checkpoints"][1]["capture"] = "initial"
        with self.assertRaises(PlaytestValidationError):
            ValidatePlaytestSpec(dup_cap)

    def test_rejects_unknown_fields_and_bad_budget(self):
        bad_top = _ValidSpec()
        bad_top["eval_hook"] = "forbidden"
        with self.assertRaises(PlaytestValidationError):
            ValidatePlaytestSpec(bad_top)
        bad_steps = _ValidSpec()
        bad_steps["max_steps"] = 40000
        with self.assertRaises(PlaytestValidationError):
            ValidatePlaytestSpec(bad_steps)


class PlaytestRunnerTests(unittest.TestCase):
    def test_full_pass_captures_and_cleanup(self):
        game = _FakeGame()
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "run_pass"
            report = PlaytestRunner(game).Run(_ValidSpec(), out)
            self.assertTrue(report["passed"])
            self.assertEqual(report["status"], "PASS")
            self.assertGreater(report["rpc_calls"], 0)
            self.assertEqual(report["last_passed_checkpoint"], "after_build")
            self.assertEqual(len(report["captures"]), 2)
            self.assertTrue(all(Path(c["path"]).is_file() for c in report["captures"]))
            self.assertEqual(report["input_sources"], {"harness_action_override_count": 1, "ui_interact_count": 1, "native_player_input_count": 0})
            self.assertFalse(report["cleanup"]["active_run_residual"])
            self.assertTrue(report["cleanup"]["edit_revision_preserved"])
            self.assertTrue((out / "report.json").is_file())
            self.assertTrue((out / "summary.txt").is_file())
            self.assertTrue((out / "spec.snapshot.json").is_file())

    def test_failure_diagnostics_preserves_oracle_and_cleans_up(self):
        game = _FakeGame()
        game.inject_error_log = True
        spec = _ValidSpec()
        # Force balance assertion mismatch at after_build (expected 75, actual 75 -> make expected 50 in test copy).
        spec["checkpoints"][1]["assert"][2]["fields"]["balance"] = 50
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "run_fail"
            report = PlaytestRunner(game).Run(spec, out)
            self.assertFalse(report["passed"])
            self.assertEqual(report["last_passed_checkpoint"], "initial")
            self.assertEqual(report["first_failure"]["checkpoint_id"], "after_build")
            self.assertEqual(report["first_failure"]["assertion_type"], "event_payload")
            self.assertEqual(report["first_failure"]["first_error_log"]["id"], 9)
            self.assertTrue(report["first_failure"]["failure_capture"]["available"])
            self.assertFalse(report["cleanup"]["active_run_residual"])
            self.assertTrue(report["cleanup"]["edit_revision_preserved"])

    def test_ownership_change_aborts_without_stopping_foreign_run(self):
        game = _FakeGame()
        orig_call = game.Call
        def Hijacked(method, args=None):
            res = orig_call(method, args)
            if method == "gameplay.step":
                game.foreign_instance = "99999999-9999-4999-8999-999999999999"
            return res
        game.Call = Hijacked
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "run_hijack"
            report = PlaytestRunner(game).Run(_ValidSpec(), out)
            self.assertFalse(report["passed"])
            self.assertFalse(report["cleanup"]["owner_intact"])
            self.assertNotIn("gameplay.stop", [m for m, _ in game.calls])

    def test_truncated_events_cannot_prove_event_count(self):
        game = _FakeGame()
        game.events_truncated = True
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "run_trunc"
            report = PlaytestRunner(game).Run(_ValidSpec(), out)
            self.assertFalse(report["passed"])
            self.assertEqual(report["first_failure"]["assertion_type"], "event_count")
            self.assertTrue(report["truncation"]["events_truncated"])

    def test_refuses_active_foreign_run_and_non_edit_mode(self):
        game = _FakeGame()
        game.active = True
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(RuntimeError):
                PlaytestRunner(game).Run(_ValidSpec(), Path(tmp) / "busy")
        game.active = False
        game.editor_mode = "play"
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaises(RuntimeError):
                PlaytestRunner(game).Run(_ValidSpec(), Path(tmp) / "play")

    def test_timeout_cancels_pending_capture_and_stops_owned_run(self):
        game = _FakeGame()
        game.capture_never_completes = True
        spec = _ValidSpec()
        spec["wall_timeout"] = 0.2
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "run_timeout"
            report = PlaytestRunner(game).Run(spec, out)
            self.assertFalse(report["passed"])
            self.assertIn("render.capture_view_cancel", [m for m, _ in game.calls])
            self.assertIn("gameplay.stop", [m for m, _ in game.calls])
            self.assertFalse(report["cleanup"]["active_run_residual"])


class PlaytestCliTests(unittest.TestCase):
    def test_cli_playtest_validate(self):
        with tempfile.TemporaryDirectory() as tmp:
            spec_path = Path(tmp) / "spec.json"
            spec_path.write_text(json.dumps(_ValidSpec()), encoding="utf-8")
            stdout = io.StringIO()
            with mock.patch("sys.stdout", stdout):
                rc = cli.Main(["playtest-validate", str(spec_path)])
            self.assertEqual(rc, 0)
            payload = json.loads(stdout.getvalue())
            self.assertTrue(payload["ok"])
            self.assertEqual(payload["result"]["spec_hash"], SpecHash(LoadPlaytestSpec(spec_path)))

            bad = _ValidSpec()
            bad["version"] = 99
            spec_path.write_text(json.dumps(bad), encoding="utf-8")
            stdout = io.StringIO()
            with mock.patch("sys.stdout", stdout):
                rc_bad = cli.Main(["playtest-validate", str(spec_path)])
            self.assertEqual(rc_bad, 2)


if __name__ == "__main__":
    unittest.main()
