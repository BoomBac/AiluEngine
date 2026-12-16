"""Catalog behavior against an in-memory, paginated AssetSystem facade."""
import os
import hashlib
import struct
from pathlib import Path
import unittest
import uuid
from unittest.mock import patch

import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from ailu.catalog import Catalog, kTypes


def Guid(number):
    return str(uuid.UUID(int=number))


class FakeGame:
    def __init__(self, project):
        self._project = project
        self.calls = []
        self.items = {}
        for number, name, bounds in (
            (1, "LowPoly_Outdoor_Tree", {"min": [-1, 0, -1], "max": [1, 5, 1], "unit": "m", "space": "local"}),
            (2, "Wood_Table", {"min": [-1, 0, -1], "max": [1, 1, 1], "unit": "m", "space": "local"}),
            (3, "Wood_Chair", None),
        ):
            guid = Guid(number)
            self.items[guid] = {"asset_guid": guid, "path": "project://Art/" + name + ".alasset", "type": kTypes[0],
                                "revision": 1, "published_revision": 1, "source_hash": "hash-" + str(number),
                                "bounds": bounds, "metadata_status": "ready" if bounds else "unknown",
                                "member_count": None, "root_index": None, "thumbnail": None}

    def Call(self, method, args):
        self.calls.append((method, dict(args)))
        if method == "asset.catalog_metadata":
            return dict(self.items[args["asset_guid"]])
        if method != "asset.query":
            raise AssertionError(method)
        items = sorted((item for item in self.items.values() if item["type"] == args["type"] and
                        item["path"].startswith(args["domain"] + "://") and item["path"] > args.get("after_path", "")),
                       key=lambda item: item["path"])
        page = items[:2]
        return {"items": page, "has_more": len(items) > 2, "next_after_path": page[-1]["path"] if len(items) > 2 else ""}


class CatalogTests(unittest.TestCase):
    def setUp(self):
        base = Path(os.environ.get("AILU_CATALOG_TEST_ROOT", "F:/AiluEngine/TestArtifacts/game-creation-toolkit/m3/catalog-tests"))
        self.project = base / uuid.uuid4().hex
        self.project.mkdir(parents=True)
        self.game = FakeGame(self.project)
        self.catalog = Catalog(self.game)

    def test_search_filters_order_and_no_repeat_import(self):
        found = self.catalog.Search("低多边形户外树木", type="mesh", size_min=3, size_max=10)
        self.assertEqual([item["guid"] for item in found], [Guid(1)])
        self.assertIn("tree", found[0]["reasons"])
        count = len(self.game.calls)
        self.assertEqual(self.catalog.Search("室内木桌", type="mesh")[0]["guid"], Guid(2))
        self.assertEqual(self.catalog.Search("座椅", type="mesh")[0]["guid"], Guid(3))
        self.assertEqual(len(self.game.calls), count)
        self.assertEqual(self.catalog.Search("project://Art/Wood_Chair.alasset")[0]["reasons"], ["exact_uri"])
        with self.assertRaises(KeyError):
            self.catalog.Search("project://Art/Missing.alasset")
        self.assertEqual(self.catalog.Search(size_min=100), [])
        self.assertEqual(found[0]["source_license"]["status"], "unknown")
        self.assertIsNone(self.catalog.Get(Guid(3))["bounds"])
        self.assertTrue(any(args.get("after_path") for method, args in self.game.calls if method == "asset.query"))
        self.assertTrue(all(method in ("asset.query", "asset.catalog_metadata") for method, _ in self.game.calls))

    def test_refresh_move_delete_type_and_proof(self):
        self.catalog.Rebuild()
        self.game.items[Guid(1)]["path"] = "project://Moved/Tree.alasset"
        self.game.items[Guid(2)]["type"] = kTypes[1]
        del self.game.items[Guid(3)]
        self.catalog.Refresh()
        self.assertEqual(self.catalog.Get(Guid(1))["uri"], "project://Moved/Tree.alasset")
        self.assertTrue(self.catalog.Get(Guid(2))["stale"])
        self.assertTrue(self.catalog.Get(Guid(3))["stale"])
        self.catalog.Refresh()
        self.assertTrue(self.catalog.Get(Guid(2))["stale"])
        self.game.items[Guid(1)]["source_hash"] = "changed"
        with self.assertRaisesRegex(ValueError, "source_hash"):
            self.catalog.GetCurrent(Guid(1))

    def test_labels_survive_rebuild_and_notice_changes(self):
        self.catalog.Rebuild()
        notice = self.project / "LICENSE.txt"
        notice.write_text("Local CC0 notice", encoding="utf-8")
        self.catalog.SetLabel(Guid(1), source="artist review", date="2026-12-16", expected_revision=0,
                              tags=["forest", "tree"], style="lowpoly", pivot_hint="bottom_center", placement="ground",
                              license={"id": "CC0-1.0", "source": "LICENSE.txt"})
        self.catalog.Rebuild()
        entry = self.catalog.Get(Guid(1))
        self.assertEqual(entry["tags"], ["forest", "tree"])
        self.assertEqual(entry["source_license"]["status"], "local_notice")
        self.assertEqual(entry["label_provenance"]["revision"], 1)
        with self.assertRaisesRegex(ValueError, "revision"):
            self.catalog.SetLabel(Guid(1), source="stale", date="2026-12-16", expected_revision=0)
        notice.write_text("Changed", encoding="utf-8")
        self.assertEqual(self.catalog.Get(Guid(1))["source_license"]["status"], "unknown")
        with self.assertRaises(ValueError):
            self.catalog.SetLabel(Guid(1), source="test", date="2026-12-16", expected_revision=1,
                                  license={"id": "CC0-1.0", "source": "../outside"})

    def test_corrupt_cache_and_readonly_project(self):
        self.catalog.Rebuild()
        self.catalog._Path("asset-catalog-v1.json").write_text("[]", encoding="utf-8")
        fresh = Catalog(self.game)
        self.assertFalse(fresh.Status()["loaded"])
        with patch.object(fresh, "_Write", side_effect=PermissionError):
            fresh.Refresh()
        self.assertEqual(len(fresh.Search(type="mesh")), 3)
        self.assertEqual(fresh.GetCurrent(Guid(1))["guid"], Guid(1))

    def test_prefab_and_bounds_proof_are_rechecked(self):
        item = self.game.items[Guid(1)]
        item.update(type=kTypes[2], member_count=3, root_index=1, bounds_basis="native_mesh_source")
        self.catalog.Rebuild()
        record = self.catalog.GetCurrent(Guid(1))
        self.assertEqual((record["prefab_member_count"], record["prefab_root_index"]), (3, 1))
        self.assertEqual(record["bounds_basis"], "native_mesh_source")
        item["member_count"] = 4
        with self.assertRaisesRegex(ValueError, "prefab_member_count"):
            self.catalog.GetCurrent(Guid(1))

    def test_geometry_proof_is_independent_and_rechecked(self):
        item = self.game.items[Guid(1)]
        item.update(snapshot_source_matches=False, geometry_source_matches=True)
        self.catalog.Rebuild()
        record = self.catalog.GetCurrent(Guid(1))
        self.assertFalse(record["snapshot_source_matches"])
        self.assertTrue(record["geometry_source_matches"])
        item["geometry_source_matches"] = False
        with self.assertRaisesRegex(ValueError, "geometry_source_matches"):
            self.catalog.GetCurrent(Guid(1))

    def test_explicit_measure_updates_search_and_current(self):
        self.catalog.Rebuild()
        self.assertFalse(any(args.get("prepare_mesh") for _, args in self.game.calls))
        self.assertIsNone(self.catalog.Get(Guid(3))["bounds"])
        original_call = self.game.Call

        def Measure(method, arguments):
            if method == "asset.catalog_metadata" and arguments.get("prepare_mesh"):
                item = self.game.items[arguments["asset_guid"]]
                item.update(bounds={"min": [0, 0, 0], "max": [1, 4, 1], "unit": "m", "space": "local"},
                            bounds_basis="native_cpu_prepare", metadata_status="ready")
            return original_call(method, arguments)

        with patch.object(self.game, "Call", side_effect=Measure):
            measured = self.catalog.Measure(Guid(3))
        self.assertEqual(measured["metadata_status"], "ready")
        self.assertEqual([entry["guid"] for entry in self.catalog.Search(size_min=4)], [Guid(1), Guid(3)])
        self.assertEqual(self.catalog.GetCurrent(Guid(3))["bounds"], measured["bounds"])
        self.game.items[Guid(3)]["source_hash"] = "changed"
        with self.assertRaisesRegex(ValueError, "source changed"):
            self.catalog.Measure(Guid(3))

    def test_thumbnail_proof_refresh_and_file_validation(self):
        item = self.game.items[Guid(1)]
        item["snapshot_source_matches"] = False
        self.catalog.Rebuild()
        image = self.project / "preview.png"
        image.write_bytes(b"\x89PNG\r\n\x1a\n" + struct.pack(">I4sII", 13, b"IHDR", 32, 32) + b"fixture")
        digest = hashlib.sha256(image.read_bytes()).hexdigest()
        proof = dict(sha256=digest, source_hash=item["source_hash"], revision=1, published_revision=1, source_match="unknown")
        with self.assertRaisesRegex(ValueError, "proof changed"):
            self.catalog.RecordThumbnail(Guid(1), image, **dict(proof, source_match="matched"))
        with self.assertRaises(ValueError):
            self.catalog.RecordThumbnail(Guid(1), "../outside.png", **proof)
        ref = self.catalog.RecordThumbnail(Guid(1), image, **proof)
        self.assertEqual(ref["source_match"], "unknown")
        self.catalog.Refresh()
        self.assertEqual(self.catalog.Search("project://Art/LowPoly_Outdoor_Tree.alasset")[0]["thumbnail"], ref)
        self.assertEqual(self.catalog.GetThumbnail(Guid(1)), image)
        image.write_bytes(image.read_bytes() + b"changed")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            self.catalog.GetThumbnail(Guid(1))
        item["source_hash"] = "changed"
        with self.assertRaisesRegex(ValueError, "proof changed"):
            self.catalog.GetThumbnail(Guid(1))
        self.catalog.Refresh()
        self.assertIsNone(self.catalog.Get(Guid(1))["thumbnail"])

    def test_invalid_inputs_and_scan_budget(self):
        with self.assertRaises(ValueError):
            Catalog(self.game, max_items=2).Rebuild()
        with self.assertRaises(ValueError):
            self.catalog.Search(size_min=float("nan"))
        with self.assertRaises(ValueError):
            self.catalog.Search(size_min=4, size_max=2)
        with self.assertRaises(ValueError):
            self.catalog.Search(limit=101)
        with self.assertRaises(ValueError):
            self.catalog.Get("project://../outside")


if __name__ == "__main__":
    unittest.main()
