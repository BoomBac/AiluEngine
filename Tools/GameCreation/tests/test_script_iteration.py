"""M2 SDK request contracts; these tests do not claim live Lua execution."""
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ailu import sdk
from ailu.transport import McpError
from test_sdk import FakeTransport

kScriptGuid = "33333333-3333-4333-8333-333333333333"


class ScriptTransport(FakeTransport):
    def __init__(self, project, runner, **options):
        super().__init__(project, runner, **options)
        for name in ("script.validate", "script.status", "asset.write_script"):
            self.tools[name] = {"annotations": {"readOnlyHint": name != "asset.write_script"}}
        self.write_error = None

    def Call(self, method, arguments):
        if method == "asset.write_script":
            self.calls.append((method, arguments))
            if self.write_error:
                raise self.write_error
            return {"content_hash": "fedcba9876543210", "status": "pending", "active_hash": "0123456789abcdef",
                    "saved": True, "compiled": True}
        if method in ("script.validate", "script.status"):
            self.calls.append((method, arguments))
            return {"status": "not_loaded", "source_hash": "0123456789abcdef"}
        return super().Call(method, arguments)


class ScriptSdkTests(unittest.TestCase):
    def setUp(self):
        self.patch = patch.object(sdk, "McpTransport", ScriptTransport)
        self.patch.start()
        self.addCleanup(self.patch.stop)

    def Open(self, allow_write=False):
        return sdk.connect(project=Path.cwd(), runner=["fake"], allow_write=allow_write)

    def test_update_is_one_strict_cas_request_and_does_not_claim_ready(self):
        with self.Open(True) as game:
            before = len(game._transport.calls)
            result = game.ScriptUpdate("project://Scripts/Probe.alasset", "return {}", "0123456789abcdef", expected_asset_guid=kScriptGuid)
            self.assertEqual(len(game._transport.calls), before + 1)
            self.assertEqual(game._transport.calls[-1], ("asset.write_script", {
                "asset_path": "project://Scripts/Probe.alasset", "source": "return {}",
                "expected_hash": "0123456789abcdef", "expected_asset_guid": kScriptGuid, "validate": True}))
            self.assertEqual(result["status"], "pending")
            self.assertEqual(result["active_hash"], "0123456789abcdef")

    def test_default_read_only_allows_validation_and_status(self):
        with self.Open() as game:
            game.ScriptValidate("project://Scripts/Probe.alasset", "return {}")
            game.ScriptStatus("project://Scripts/Probe.alasset")
            with self.assertRaises(PermissionError):
                game.ScriptUpdate("project://Scripts/Probe.alasset", "return {}", "0123456789abcdef", expected_asset_guid=kScriptGuid)
            self.assertNotIn("asset.write_script", [name for name, _ in game._transport.calls])

    def test_invalid_hash_path_and_byte_budget_rejected_before_rpc(self):
        with self.Open(True) as game:
            before = len(game._transport.calls)
            for uri, source, expected_hash in (("engine://Probe.alasset", "return {}", "0123456789abcdef"),
                                               ("project://../Probe.alasset", "return {}", "0123456789abcdef"),
                                               ("project://Probe.alasset", "return {}", "stale"),
                                               ("project://Probe.alasset", "é" * (2 * 1024 * 1024 + 1), "0123456789abcdef")):
                with self.subTest(uri=uri, source_bytes=len(source.encode("utf-8"))):
                    with self.assertRaises(ValueError):
                        game.ScriptUpdate(uri, source, expected_hash, expected_asset_guid=kScriptGuid)
            self.assertEqual(len(game._transport.calls), before)

    def test_incomplete_source_restore_blocks_writes_but_keeps_diagnostics_readable(self):
        with self.Open(True) as game:
            details = {"state_restored": False, "rollback_failures": [{"code": "content_write_failed"}],
                       "asset_guid": kScriptGuid, "asset_path": "project://Scripts/Probe.alasset",
                       "expected_hash": "0123456789abcdef", "current_hash": "fedcba9876543210"}
            game._transport.write_error = McpError("content_write_failed", "Inspect source before retrying", details, 32)
            before = len(game._transport.calls)
            with self.assertRaises(McpError) as caught:
                game.ScriptUpdate("project://Scripts/Probe.alasset", "return {}", "0123456789abcdef", expected_asset_guid=kScriptGuid)
            self.assertEqual(caught.exception.details, details)
            game.ScriptStatus("project://Scripts/Probe.alasset")
            with self.assertRaises(PermissionError):
                game.ScriptUpdate("project://Scripts/Probe.alasset", "return {}", "fedcba9876543210", expected_asset_guid=kScriptGuid)
            self.assertEqual([method for method, _ in game._transport.calls[before:]], ["asset.write_script", "script.status"])

    def test_old_hash_error_details_not_refreshed_or_replayed(self):
        with self.Open(True) as game:
            details = {"expected_hash": "0123456789abcdef", "current_hash": "fedcba9876543210"}
            game._transport.write_error = McpError("asset_conflict", "Source changed", details, 31)
            before = len(game._transport.calls)
            with self.assertRaises(McpError) as caught:
                game.ScriptUpdate("project://Scripts/Probe.alasset", "return {}", "0123456789abcdef", expected_asset_guid=kScriptGuid)
            self.assertEqual(caught.exception.details, details)
            self.assertEqual(caught.exception.request_id, 31)
            self.assertEqual(len(game._transport.calls), before + 1)


if __name__ == "__main__":
    unittest.main()
