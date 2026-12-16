"""Exercise kit installation against a bounded fake of the asset owner."""
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import uuid

from ailu import kit
from ailu.transport import McpError


class FakeGame:
    def __init__(self, project):
        self._project = project
        self._allow_write = True
        self._write_blocked = False
        self.assets = {}
        self.writes = []
        self.fail = None

    def Call(self, method, arguments=None):
        if method == "editor.get_state":
            return {"editor_mode": "edit", "project_path": str(self._project)}
        if method == "asset.inspect":
            uri = arguments["asset_path"]
            if uri not in self.assets:
                raise McpError("asset_not_found", "not found")
            return dict(self.assets[uri])
        raise AssertionError(method)

    def ScriptCreate(self, uri, source):
        if self.fail == uri:
            raise RuntimeError("owner rejected")
        assert uri not in self.assets
        guid = str(uuid.uuid4())
        data = source.encode("utf-8")
        path = self._project / "Assets" / (uri.removeprefix("project://").removesuffix(".alasset") + ".lua")
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        self.assets[uri] = {"path": uri, "type": "Ailu.ScriptAsset", "asset_guid": guid, "revision": 1}
        self.writes.append(uri)
        return {"asset_path": uri, "asset_guid": guid, "content_hash": kit._OwnerHash(data)}

    def ScriptStatus(self, uri):
        name = uri.removeprefix("project://").removesuffix(".alasset")
        data = (self._project / "Assets" / (name + ".lua")).read_bytes()
        return {"asset_guid": self.assets[uri]["asset_guid"], "source_path": f"project://{name}.lua",
                "source_hash": kit._OwnerHash(data)}


class KitTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        root = Path(self.temp.name)
        self.project = root / "project"
        self.project.mkdir()
        (self.project / "test.ailuproject").write_text('{"_asset_directory":"Assets"}', encoding="utf-8")
        self.bundle = root / "bundle"
        (self.bundle / "gameplay").mkdir(parents=True)
        self.data = {"id": "gameplay", "version": "1.0.0", "license": "test",
                     "source_uri": "repo://test", "modules": {}}
        for name, deps in (("economy", []), ("placement", ["economy"]), ("camera", [])):
            source = f"return {{name = '{name}'}}\n".encode()
            (self.bundle / "gameplay" / (name + ".lua")).write_bytes(source)
            self.data["modules"][name] = {"source": f"gameplay/{name}.lua", "dependencies": deps,
                                          "sha256": hashlib.sha256(source).hexdigest(), "api": ["new"]}
        self.SaveBundle()
        self.patch = patch.object(kit, "kBundle", self.bundle)
        self.patch.start()
        self.addCleanup(self.patch.stop)
        self.game = FakeGame(self.project)
        self.kit = kit.GameplayKit(self.game)

    def SaveBundle(self):
        (self.bundle / "kit.json").write_text(json.dumps(self.data), encoding="utf-8")

    def test_dependency_order_and_reuse(self):
        result = self.kit.Install(["placement", "camera", "economy"])
        self.assertEqual(result["created"], ["economy", "placement", "camera"])
        self.assertEqual(result["modules"]["placement"]["dependencies"], ["economy"])
        again = self.kit.Install(["placement"])
        self.assertEqual(again["created"], [])
        self.assertEqual(again["reused"], ["economy", "placement"])
        self.assertEqual(len(self.game.writes), 3)

    def test_modified_source_rejects_before_any_new_write(self):
        self.kit.Install(["economy"])
        path = self.project / "Assets/Scripts/gameplay/economy.lua"
        path.write_text("user edit\n", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "source was changed"):
            self.kit.Install(["camera", "placement"])
        self.assertEqual(len(self.game.writes), 1)
        self.assertEqual(path.read_text(encoding="utf-8"), "user edit\n")

    def test_identity_and_revision_conflicts(self):
        self.kit.Install(["camera"])
        uri = "project://Scripts/gameplay/camera.alasset"
        self.game.assets[uri]["revision"] += 1
        with self.assertRaisesRegex(ValueError, "identity or revision"):
            self.kit.Install(["camera"])
        self.game.assets[uri]["revision"] -= 1
        self.game.assets[uri]["asset_guid"] = str(uuid.uuid4())
        with self.assertRaisesRegex(ValueError, "identity or revision"):
            self.kit.Install(["camera"])

    def test_untracked_asset_and_file_are_never_overwritten(self):
        path = self.project / "Assets/Scripts/gameplay/camera.lua"
        path.parent.mkdir(parents=True)
        path.write_text("user file", encoding="utf-8")
        with self.assertRaisesRegex(ValueError, "Untracked file"):
            self.kit.Install(["placement", "camera"])
        self.assertEqual(self.game.writes, [])
        self.assertEqual(path.read_text(encoding="utf-8"), "user file")

    def test_invalid_dependencies_and_bundle_hash(self):
        self.data["modules"]["economy"]["dependencies"] = ["placement"]
        self.SaveBundle()
        with self.assertRaisesRegex(ValueError, "cycle"):
            self.kit.Install(["placement"])
        self.data["modules"]["economy"]["dependencies"] = ["missing"]
        self.SaveBundle()
        with self.assertRaisesRegex(ValueError, "Invalid dependency"):
            self.kit.Install(["placement"])
        self.data["modules"]["economy"]["dependencies"] = []
        self.data["modules"]["economy"]["sha256"] = "0" * 64
        self.SaveBundle()
        with self.assertRaisesRegex(ValueError, "hash mismatch"):
            self.kit.Install(["placement"])
        self.assertEqual(self.game.writes, [])

    def test_partial_failure_retains_receipt_and_manifest(self):
        self.game.fail = "project://Scripts/gameplay/placement.alasset"
        with self.assertRaises(kit.KitInstallError) as caught:
            self.kit.Install(["placement"])
        self.assertEqual(caught.exception.receipts[0]["module"], "economy")
        manifest = json.loads((self.project / kit.kManifest).read_text(encoding="utf-8"))
        self.assertEqual(list(manifest["modules"]), ["economy"])
        self.game.fail = None
        self.assertEqual(self.kit.Install(["placement"])["reused"], ["economy"])

    def test_permission_required(self):
        self.game._allow_write = False
        with self.assertRaises(PermissionError):
            self.kit.Install(["camera"])
        self.assertFalse((self.project / ".ailu").exists())


class SamplePermissionTests(unittest.TestCase):
    def test_palette_rejects_readonly_and_uncertain_write_before_touching_files(self):
        import importlib.util
        from types import SimpleNamespace
        path = Path(__file__).resolve().parents[1] / "examples/gameplay_kit/author.py"
        spec = importlib.util.spec_from_file_location("kit_sample_permission_test", path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        for allow_write, blocked in ((False, False), (True, True)):
            game = SimpleNamespace(_allow_write=allow_write, _write_blocked=blocked)
            with self.assertRaises(PermissionError):
                module.Palette(game)


if __name__ == "__main__":
    unittest.main()
