"""Exercise the native development manifest producer and strict file reader without a GPU."""
import argparse
import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path


class ManifestTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(dir=s_artifact_root)
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.scene = self.root / "Project/Scenes/中文.almap"
        self.scene.parent.mkdir(parents=True)
        self.document = dict(_header=dict(_guid="2cf23566-579d-44aa-889d-2c28ec3eb52d", _asset_type="Ailu::SceneManagement::Scene"))
        self.scene.write_text(json.dumps(self.document), encoding="utf-8")
        support = self.root / "Engine/Shaders/sample.hlsl"
        support.parent.mkdir(parents=True)
        support.write_bytes(b"hello")

    def RunManifest(self, startup="project://Scenes/中文.almap"):
        result = subprocess.run([s_tool, "document-manifest", str(self.root), startup], capture_output=True, text=True, encoding="utf-8",
                                timeout=30, creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0)
        return result.returncode, json.loads(result.stdout)

    def test_manifest_hash_and_repeat(self):
        self.assertEqual(self.RunManifest()[0], 0)
        path = self.root / "Manifest.json"
        original = path.read_bytes()
        manifest = json.loads(original)
        self.assertEqual(manifest["startupSceneGuid"], self.document["_header"]["_guid"])
        self.assertEqual(manifest["assets"][0]["logicalPath"], "project://Scenes/中文.almap")
        self.assertEqual(manifest["assets"][0]["format"], "document-v1")
        self.assertEqual(manifest["runtimeSupportFiles"][0]["hash"], "fnv1a64:a430d84680aabd0b")
        self.assertEqual(self.RunManifest()[0], 0)
        self.assertEqual(original, path.read_bytes())

    def test_missing_startup(self):
        self.assertNotEqual(self.RunManifest("project://Scenes/missing.almap")[0], 0)
        self.assertFalse((self.root / "Manifest.json").exists())

    def test_duplicate_guid(self):
        (self.scene.parent / "duplicate.almap").write_bytes(self.scene.read_bytes())
        self.assertNotEqual(self.RunManifest()[0], 0)

    def test_empty_guid(self):
        self.document["_header"]["_guid"] = "00000000-0000-0000-0000-000000000000"
        self.scene.write_text(json.dumps(self.document), encoding="utf-8")
        self.assertNotEqual(self.RunManifest()[0], 0)

    def test_malformed_document(self):
        self.scene.write_text("{", encoding="utf-8")
        self.assertNotEqual(self.RunManifest()[0], 0)

    def test_startup_type(self):
        self.document["_header"]["_asset_type"] = "Ailu::Render::Mesh"
        self.scene.write_text(json.dumps(self.document), encoding="utf-8")
        self.assertNotEqual(self.RunManifest()[0], 0)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--artifact-root", required=True)
    parser.add_argument("--tool", required=True)
    options, remaining = parser.parse_known_args()
    s_artifact_root = Path(options.artifact_root).resolve()
    if not s_artifact_root.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use F-drive artifacts")
    s_artifact_root.mkdir(parents=True, exist_ok=False)
    s_tool = str(Path(options.tool).resolve(strict=True))
    unittest.main(argv=[__file__] + remaining)
