"""CLI output and explicit authoring identity contract."""
import contextlib
import io
import json
from pathlib import Path
import sys
import unittest
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ailu.__main__ import Main
from ailu.transport import McpError


class CliTests(unittest.TestCase):
    def RunCli(self, extra, game=None):
        game = game or MagicMock()
        game.__enter__.return_value = game
        output = io.StringIO()
        with patch("ailu.__main__.connect", return_value=game) as connector, contextlib.redirect_stdout(output):
            code = Main(["--project", "F:/task", "--runner", '["dotnet","F:/mcp.dll"]', *extra])
        return code, json.loads(output.getvalue()), connector, game

    def test_inspect_defaults_read_only(self):
        game = MagicMock()
        game.Call.return_value = {"scene_edit_revision": 17}
        code, result, connector, _ = self.RunCli(["inspect"], game)
        self.assertEqual(code, 0)
        self.assertTrue(result["ok"])
        self.assertFalse(connector.call_args.kwargs["allow_write"])
        game.Call.assert_called_once_with("editor.get_state")

    def test_native_failure_retains_details(self):
        game = MagicMock()
        game.Call.side_effect = McpError("scene_revision_conflict", "stale", {"expected": 2, "actual": 3}, 42)
        code, result, _, _ = self.RunCli(["inspect"], game)
        self.assertEqual(code, 1)
        self.assertEqual(result["error"]["code"], "scene_revision_conflict")
        self.assertEqual(result["error"]["details"]["actual"], 3)
        self.assertEqual(result["error"]["request_id"], 42)

    def test_recipe_apply_requires_reviewed_identity(self):
        with patch.object(Path, "stat") as stat, patch.object(Path, "read_text", return_value='{"id":"fixture"}'):
            stat.return_value.st_size = 16
            code, result, _, game = self.RunCli(["--allow-write", "apply", "recipe.json"])
        self.assertEqual(code, 2)
        self.assertIn("--scene-guid", result["error"]["message"])
        game.RecipeApply.assert_not_called()

    def test_recipe_preview_is_read_only(self):
        game = MagicMock()
        game.RecipePreview.return_value = {"conflicts": []}
        with patch.object(Path, "stat") as stat, patch.object(Path, "read_text", return_value='{"id":"fixture"}'):
            stat.return_value.st_size = 16
            code, result, connector, _ = self.RunCli(["apply", "recipe.json", "--preview"], game)
        self.assertEqual(code, 0)
        game.RecipePreview.assert_called_once_with({"id": "fixture"})
        game.RecipeApply.assert_not_called()
        self.assertFalse(connector.call_args.kwargs["allow_write"])

    def test_explicit_identity_forwarded_without_refresh(self):
        game = MagicMock()
        game.RecipeApply.return_value = {"scene_guid": "observed"}
        with patch.object(Path, "stat") as stat, patch.object(Path, "read_text", return_value='{"id":"fixture"}'):
            stat.return_value.st_size = 16
            code, _, _, _ = self.RunCli(["--allow-write", "apply", "recipe.json", "--scene-guid", "observed",
                                       "--expected-scene-revision", "17"], game)
        self.assertEqual(code, 0)
        game.RecipeApply.assert_called_once_with({"id": "fixture"}, scene_guid="observed", expected_scene_revision=17)
        game.Scene.assert_not_called()


    def test_script_update_forwards_reviewed_hash_once(self):
        game = MagicMock()
        game.ScriptUpdate.return_value = {"status": "pending", "saved": True, "compiled": True}
        with patch.object(Path, "stat") as stat, patch.object(Path, "read_bytes", return_value=b"return {}"):
            stat.return_value.st_size = 9
            code, result, _, _ = self.RunCli(["--allow-write", "script-update", "project://Scripts/Probe.alasset",
                                             "--source", "Probe.lua", "--expected-hash", "0123456789abcdef",
                                             "--expected-guid", "33333333-3333-4333-8333-333333333333"], game)
        self.assertEqual(code, 0)
        self.assertEqual(result["result"]["status"], "pending")
        game.ScriptUpdate.assert_called_once_with("project://Scripts/Probe.alasset", "return {}", "0123456789abcdef",
                                                 expected_asset_guid="33333333-3333-4333-8333-333333333333")
        game.ScriptStatus.assert_not_called()

    def test_script_validation_failure_has_nonzero_exit_and_diagnostics(self):
        game = MagicMock()
        game.ScriptValidate.return_value = {"valid": False, "line": 3, "message": "unexpected symbol"}
        code, result, connector, _ = self.RunCli(["script-validate", "project://Scripts/Probe.alasset"], game)
        self.assertEqual(code, 1)
        self.assertFalse(result["ok"])
        self.assertEqual(result["result"]["line"], 3)
        self.assertFalse(connector.call_args.kwargs["allow_write"])

    def test_script_status_does_not_promote_failed_to_ready(self):
        game = MagicMock()
        game.ScriptStatus.return_value = {"status": "restart_required", "source_hash": "0123456789abcdef", "active_hash": ""}
        code, result, _, _ = self.RunCli(["script-status", "project://Scripts/Probe.alasset"], game)
        self.assertEqual(code, 0)
        self.assertEqual(result["result"]["status"], "restart_required")
        self.assertEqual(result["result"]["active_hash"], "")

    def test_script_file_keeps_raw_crlf_and_no_final_newline(self):
        game = MagicMock()
        game.ScriptUpdate.return_value = {"status": "pending", "saved": True}
        source = b"local script = {}\r\nreturn script"
        with patch.object(Path, "stat") as stat, patch.object(Path, "read_bytes", return_value=source):
            stat.return_value.st_size = len(source)
            code, _, _, _ = self.RunCli(["--allow-write", "script-update", "project://Scripts/Probe.alasset",
                                        "--source", "Probe.lua", "--expected-hash", "0123456789abcdef",
                                        "--expected-guid", "33333333-3333-4333-8333-333333333333"], game)
        self.assertEqual(code, 0)
        self.assertEqual(game.ScriptUpdate.call_args.args[1].encode("utf-8"), source)

    def test_assets_search_forwards_filters_as_readonly(self):
        game = MagicMock()
        game.Assets().Search.return_value = [{"guid": "tree", "metadata_status": "unknown"}]
        code, result, connector, _ = self.RunCli(["assets-search", "户外树木", "--type", "mesh", "--tag", "outdoor",
                                                "--size-min", "3", "--size-max", "10", "--limit", "4"], game)
        self.assertEqual(code, 0)
        self.assertFalse(connector.call_args.kwargs["allow_write"])
        game.Assets().Search.assert_called_once_with("户外树木", type="mesh", tags=["outdoor"], style=None,
                                                     size_min=3.0, size_max=10.0, limit=4)
        self.assertEqual(result["result"][0]["metadata_status"], "unknown")

    def test_assets_rebuild_refresh_status_use_existing_catalog(self):
        for command, method in (("assets-rebuild", "Rebuild"), ("assets-refresh", "Refresh"), ("assets-status", "Status")):
            with self.subTest(command=command):
                game = MagicMock()
                getattr(game.Assets(), method).return_value = {"count": 3}
                code, result, _, _ = self.RunCli([command], game)
                self.assertEqual(code, 0)
                self.assertEqual(result["result"], {"count": 3})
                getattr(game.Assets(), method).assert_called_once_with()

if __name__ == "__main__":
    unittest.main()
