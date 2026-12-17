"""Placement checks use the real M1 Plan and a deterministic read-only ground fixture."""
import copy
import math
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from ailu.placement import Placement, _RotatedBounds
from ailu.sdk import Scene


kScene = "11111111-1111-4111-8111-111111111111"
kMesh = "22222222-2222-4222-8222-222222222222"
kGround = "33333333-3333-4333-8333-333333333333"
kPrefab = "44444444-4444-4444-8444-444444444444"


class FakeCatalog:
    def __init__(self):
        self.records = {
            kMesh: {"guid": kMesh, "uri": "project://Art/Box.alasset", "type": "Ailu.Render.Mesh",
                    "revision": 0, "published_revision": 3, "source_hash": "a", "snapshot_source_matches": True, "geometry_source_matches": True,
                    "metadata_status": "ready", "stale": False,
                    "bounds": {"min": [-1, -2, -0.5], "max": [2, 1, 0.5], "unit": "m", "space": "local"}},
            kPrefab: {"guid": kPrefab, "uri": "project://Art/Group.alasset", "type": "Ailu.PrefabAssetDocument",
                      "revision": 0, "published_revision": 7, "source_hash": "b", "metadata_status": "ready", "stale": False,
                      "prefab_member_count": 2, "prefab_root_index": 1,
                      "bounds": {"min": [-1, 0, -1], "max": [1, 2, 1], "unit": "m", "space": "local"}}
        }

    def GetCurrent(self, identifier):
        for record in self.records.values():
            if identifier in (record["guid"], record["uri"]):
                return copy.deepcopy(record)
        raise ValueError("Unknown asset")


class FakeGame:
    def __init__(self, catalog):
        self.catalog = catalog
        self.revision = 4
        self.height = 0
        self.hit = True
        self.normal = [0, 1, 0]
        self.precision = "triangle"
        self.calls = []

    def Call(self, method, args=None):
        self.calls.append((method, copy.deepcopy(args)))
        if method == "editor.get_state":
            return {"editor_mode": "edit", "scene_guid": kScene, "scene_edit_revision": self.revision}
        if method == "scene.raycast":
            if args["expected_scene_revision"] != self.revision:
                raise ValueError("Scene revision conflict")
            x, _, z = args["origin"]
            return {"scene_guid": kScene, "scene_edit_revision": self.revision, "hit": self.hit,
                    "entity_guid": args["ground_entity_guid"], "precision": self.precision,
                    "point": [x, self.height, z], "normal": self.normal}
        if method == "editor.preview_transaction":
            return {"operations": args["operations"]}
        if method == "editor.apply_transaction":
            self.revision += 1
            return {"applied": True}
        raise AssertionError(method)

    def ResolveAsset(self, uri, expected_type):
        record = self.catalog.GetCurrent(uri)
        if record["type"] != expected_type:
            raise ValueError("Wrong type")
        return {"asset_guid": record["guid"]}


class PlacementTests(unittest.TestCase):
    def SetUpLayout(self):
        catalog = FakeCatalog()
        game = FakeGame(catalog)
        return Placement(Scene(game), catalog), game, catalog

    def Place(self, layout, xz=(0, 0), **kwargs):
        return layout.PlaceOnGround(kMesh, xz, kGround, name="Box", ray_start_y=10, max_distance=20, **kwargs)

    def test_rotated_scaled_pivot_and_same_plan_apply(self):
        layout, game, _ = self.SetUpLayout()
        rotation = [0, math.sqrt(0.5), 0, math.sqrt(0.5)]
        placement = self.Place(layout, rotation=rotation, scale=(2, 3, 4))
        self.assertEqual(placement["position"], [0, 6, 0])
        for actual, expected in zip(placement["footprint"], [-2, -4, 2, 2]):
            self.assertAlmostEqual(actual, expected)
        with self.assertRaises(ValueError):
            layout.Apply()
        preview = layout.Preview()
        result = layout.Apply()
        self.assertTrue(result["result"]["applied"])
        calls = dict(game.calls)
        self.assertEqual(calls["editor.preview_transaction"], calls["editor.apply_transaction"])
        self.assertEqual(preview["layout"]["accepted"], 1)
        with self.assertRaises(ValueError):
            layout.Apply()

    def test_unknown_ground_and_spacing_are_reported(self):
        layout, game, _ = self.SetUpLayout()
        game.hit = False
        self.assertIsNone(self.Place(layout))
        game.hit = True
        self.Place(layout)
        self.assertIsNone(self.Place(layout, (1, 0)))
        self.assertIsNone(self.Place(layout, (4, 0), min_spacing=2))
        game.normal = [1, 0, 0]
        self.assertIsNone(self.Place(layout, (10, 0)))
        self.assertEqual(layout.Report()["rejected"], {"no_ground": 1, "spacing": 2, "slope": 1})
        game.precision = "bounds"
        with self.assertRaises(ValueError):
            self.Place(layout, (20, 0))

    def test_seeded_scatter_region_and_density(self):
        def Scatter():
            layout, _, _ = self.SetUpLayout()
            report = layout.Scatter(kMesh, [(0, 0), (40, 40)], None, kGround, name="Tree", seed=9,
                                    density=0.005, ray_start_y=10, max_distance=20, min_spacing=1, max_attempts=40)
            self.assertTrue(report["complete"])
            self.assertEqual(report["requested"], 8)
            for item in report["placements"]:
                x0, z0, x1, z1 = item["footprint"]
                self.assertTrue(0 <= x0 <= x1 <= 40 and 0 <= z0 <= z1 <= 40)
            return [item["position"] for item in report["placements"]]
        self.assertEqual(Scatter(), Scatter())

    def test_path_uses_distance_across_segments(self):
        layout, _, _ = self.SetUpLayout()
        report = layout.PlaceAlongPath(kMesh, [(0, 0), (3, 0), (3, 7)], 3, kGround, name="Post",
                                       ray_start_y=10, max_distance=20)
        self.assertEqual([p["position"] for p in report["placements"]], [[0, 2, 0], [3, 2, 2], [3, 2, 7]])

    def test_changed_asset_ground_or_scene_rejects_apply(self):
        for change in ("asset", "ground", "scene"):
            with self.subTest(change=change):
                layout, game, catalog = self.SetUpLayout()
                self.Place(layout)
                layout.Preview()
                if change == "asset":
                    catalog.records[kMesh]["revision"] += 1
                elif change == "ground":
                    game.height = 1
                else:
                    game.revision += 1
                with self.assertRaises(ValueError):
                    layout.Apply()
                self.assertNotIn("editor.apply_transaction", [method for method, _ in game.calls])

    def test_stale_scene_rejected_before_ground_queries(self):
        for operation in ("Preview", "Apply"):
            with self.subTest(operation=operation):
                layout, game, _ = self.SetUpLayout()
                self.Place(layout)
                if operation == "Apply":
                    layout.Preview()
                game.revision += 1
                before = len(game.calls)
                with self.assertRaises(ValueError):
                    getattr(layout, operation)()
                self.assertEqual([name for name, _ in game.calls[before:]], ["editor.get_state"])

    def test_prefab_root_index_and_limits(self):
        layout, _, catalog = self.SetUpLayout()
        entry = layout.PlaceOnGround(kPrefab, (0, 0), kGround, name="Group", ray_start_y=10, max_distance=20)
        operations = layout.Preview()["transaction"]["operations"]
        self.assertEqual(entry["entity"], operations[0]["arguments"]["requested_guids"][1])
        self.assertEqual(operations[0]["arguments"]["expected_prefab_revision"], 7)
        self.assertEqual(operations[1]["arguments"]["target"]["entity_guid"], entry["entity"])
        catalog.records[kPrefab]["prefab_root_index"] = None
        with self.assertRaises(ValueError):
            layout.PlaceOnGround(kPrefab, (10, 0), kGround, name="Group", ray_start_y=10, max_distance=20)
        with self.assertRaises(ValueError):
            layout.Scatter(kMesh, [(0, 0), (10, 10)], 257, kGround, name="X", seed=1,
                           ray_start_y=10, max_distance=20, min_spacing=0)

    def test_unproven_mesh_snapshot_is_rejected(self):
        layout, game, catalog = self.SetUpLayout()
        catalog.records[kMesh]["snapshot_source_matches"] = False
        for proof in (False, None):
            catalog.records[kMesh]["geometry_source_matches"] = proof
            with self.assertRaises(ValueError):
                self.Place(layout)
        del catalog.records[kMesh]["geometry_source_matches"]
        with self.assertRaises(ValueError):
            self.Place(layout)
        self.assertFalse(layout.Report()["placements"])
        self.assertNotIn("scene.raycast", [method for method, _ in game.calls])

    def test_geometry_proof_allows_without_full_snapshot_proof(self):
        layout, _, catalog = self.SetUpLayout()
        catalog.records[kMesh]["snapshot_source_matches"] = False
        self.assertIsNotNone(self.Place(layout))
        layout.Preview()

    def test_invalid_bounds_scale_and_rotation_reject(self):
        layout, _, catalog = self.SetUpLayout()
        with self.assertRaises(ValueError):
            self.Place(layout, scale=(-1, 1, 1))
        with self.assertRaises(ValueError):
            self.Place(layout, rotation=(0, 0, 0, 2))
        catalog.records[kMesh]["bounds"]["space"] = "world"
        with self.assertRaises(ValueError):
            self.Place(layout)


if __name__ == "__main__":
    unittest.main()
