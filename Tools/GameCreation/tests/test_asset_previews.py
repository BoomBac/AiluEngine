"""Preview protocol, content proof, and local artifact boundaries; no live renderer claims."""
import base64
import copy
import hashlib
import json
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from ailu.previews import AssetPreviews
from ailu.catalog import Catalog

kProject = "11111111-1111-4111-8111-111111111111"
kAsset = "22222222-2222-4222-8222-222222222222"
kRequest = "33333333-3333-4333-8333-333333333333"


def Png():
    def Chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + Chunk(b"IHDR", struct.pack(">IIBBBBB", 128, 128, 8, 2, 0, 0, 0))
            + Chunk(b"IDAT", zlib.compress((b"\0" + b"\x50\x80\xa0" * 128) * 128)) + Chunk(b"IEND", b""))


class FakeCatalog:
    _ThumbnailProof = staticmethod(Catalog._ThumbnailProof)

    def __init__(self):
        self._records = {kAsset: dict(guid=kAsset, uri="project://Art/Tree.alasset", type="Ailu.Render.Mesh", revision=0,
                                     source_hash="source-a", published_revision=0)}
        self.current = dict(self._records[kAsset], published_revision=1)

    def GetCurrent(self, asset):
        return copy.deepcopy(self._records[kAsset])

    def RecordThumbnail(self, asset, path, **proof):
        reference = dict(proof, path=str(path), scope="published_snapshot")
        self._records[asset]["thumbnail"] = reference
        return reference

    def _Metadata(self, asset):
        return copy.deepcopy(self.current)


class FakeGame:
    def __init__(self, project):
        self._project = project
        self._transport = self
        self.calls = []
        self.status = "completed"
        self.digest = hashlib.sha256(Png()).hexdigest()

    def Call(self, method, arguments):
        self.calls.append((method, arguments))
        return dict(request_id=kRequest, status=self.status, snapshot_revision=1, source_match="unknown")

    def CallRaw(self, method, arguments):
        self.calls.append((method, arguments))
        return dict(content=[dict(type="image", mimeType="image/png", data=base64.b64encode(Png()).decode())],
                    structuredContent=dict(sha256=self.digest, byte_count=len(Png())))


class PreviewTests(unittest.TestCase):
    def setUp(self):
        root = Path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3/unit-fixtures")
        root.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=root)
        self.addCleanup(self.temp.cleanup)
        self.project = Path(self.temp.name)
        self.game = FakeGame(self.project)
        self.catalog = FakeCatalog()
        self.previews = AssetPreviews(self.game, self.catalog)

    def test_cold_publication_preserves_unknown_source_match(self):
        result = self.previews.Capture(kAsset, project_guid=kProject, resolution=128)
        self.assertEqual(result["source_match"], "unknown")
        self.assertEqual(result["snapshot_revision"], 1)
        self.assertEqual(self.catalog._records[kAsset]["published_revision"], 1)
        self.assertEqual([method for method, _ in self.game.calls], ["asset.preview", "asset.preview_read"])
        self.assertFalse(list(self.project.iterdir()))

    def test_repeated_capture_preserves_thumbnail_for_the_same_proof(self):
        output = self.project / ".ailu/game-creation/previews/repeated"
        sheet = self.previews.ContactSheet([kAsset], project_guid=kProject, output=output, resolution=128)
        expected = sheet["items"][0]["record"]["thumbnail"]
        again = self.previews.Capture(kAsset, project_guid=kProject, resolution=128)
        self.assertEqual(again["record"]["thumbnail"], expected)
        self.assertEqual(self.catalog._records[kAsset]["thumbnail"], expected)

    def test_source_change_rejected_before_read(self):
        self.catalog.current["source_hash"] = "external-edit"
        with self.assertRaisesRegex(ValueError, "source changed"):
            self.previews.Capture(kAsset, project_guid=kProject, resolution=128)
        self.assertEqual([method for method, _ in self.game.calls], ["asset.preview"])

    def test_integrity_failure_does_not_create_artifact(self):
        self.game.digest = "0" * 64
        with self.assertRaisesRegex(ValueError, "integrity"):
            self.previews.Capture(kAsset, project_guid=kProject, resolution=128)
        self.assertFalse(list(self.project.iterdir()))

    def test_timeout_requests_native_cancel(self):
        self.game.status = "pending"
        with patch("ailu.previews.time.monotonic", side_effect=[0, 1]):
            with self.assertRaises(TimeoutError):
                self.previews.Capture(kAsset, project_guid=kProject, resolution=128, timeout=0.5)
        self.assertEqual(self.game.calls[-1][0], "asset.preview_cancel")

    def test_contact_sheet_is_bounded_contained_and_exclusive(self):
        with self.assertRaises(ValueError):
            self.previews.ContactSheet([kAsset], project_guid=kProject, output=self.project / "Assets/overwritten")
        with self.assertRaises(ValueError):
            self.previews.ContactSheet([kAsset] * 9, project_guid=kProject, output=self.project / ".ailu/game-creation/previews/run")
        output = self.project / ".ailu/game-creation/previews/run"
        result = self.previews.ContactSheet([kAsset], project_guid=kProject, output=output, resolution=128)
        self.assertEqual(result["count"], 1)
        self.assertIn("source match: unknown", (output / "index.html").read_text(encoding="utf-8"))
        self.assertEqual(json.loads((output / "manifest.json").read_text())["status"], "completed")
        with self.assertRaises(ValueError):
            self.previews.ContactSheet([kAsset], project_guid=kProject, output=output)


if __name__ == "__main__":
    unittest.main()
