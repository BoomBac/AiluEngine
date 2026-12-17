"""A failed write with uncertain recovery must stop further writes in the session."""
from pathlib import Path
import unittest
from unittest.mock import Mock, patch

from ailu import sdk
from ailu.transport import McpError


class WriteRecoveryTests(unittest.TestCase):
    def SetUpGame(self):
        transport = Mock()
        transport.tools = {"scene.read": {"annotations": {"readOnlyHint": True}},
                           "scene.write": {"annotations": {"readOnlyHint": False}}}
        with patch.object(sdk, "McpTransport", return_value=transport):
            game = sdk.Game(Path.cwd(), ["fake"], allow_write=True)
        return game, transport

    def test_partial_rollback_blocks_writes_but_allows_inspection(self):
        for details in ({"state_restored": False}, {"rollback_failures": [{"index": 2}]},
                        {"asset_rollback_failures": [{"path": "project://x"}]},
                        {"assets": [{"rollback": "incomplete"}]}):
            with self.subTest(details=details):
                game, transport = self.SetUpGame()
                transport.Call.side_effect = [McpError("transaction_failed", "failed", details), {"ok": True}]
                game._assets["cached"] = 1
                with self.assertRaises(McpError):
                    game.Call("scene.write")
                self.assertFalse(game._assets)
                self.assertEqual(game.Call("scene.read"), {"ok": True})
                with self.assertRaises(PermissionError):
                    game.Call("scene.write")
                self.assertEqual(transport.Call.call_count, 2)

    def test_restored_failure_allows_new_write(self):
        game, transport = self.SetUpGame()
        transport.Call.side_effect = [McpError("transaction_failed", "failed", {"state_restored": True, "rollback_failures": []}),
                                      {"ok": True}]
        with self.assertRaises(McpError):
            game.Call("scene.write")
        self.assertEqual(game.Call("scene.write"), {"ok": True})

    def test_interrupted_write_blocks_further_writes(self):
        game, transport = self.SetUpGame()
        transport.Call.side_effect = KeyboardInterrupt()
        with self.assertRaises(KeyboardInterrupt):
            game.Call("scene.write")
        with self.assertRaises(PermissionError):
            game.Call("scene.write")
        self.assertEqual(transport.Call.call_count, 1)

    def test_unknown_transport_outcome_blocks_writes(self):
        game, transport = self.SetUpGame()
        transport.Call.side_effect = McpError("transport_timeout", "outcome unknown")
        with self.assertRaises(McpError):
            game.Call("scene.write")
        with self.assertRaises(PermissionError):
            game.Call("scene.write")
        self.assertEqual(transport.Call.call_count, 1)


if __name__ == "__main__":
    unittest.main()
