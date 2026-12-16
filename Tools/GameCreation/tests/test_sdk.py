"""SDK contract checks against a small in-memory MCP transport."""
import base64
from pathlib import Path
import unittest
from unittest.mock import patch

from ailu import connect
from ailu import sdk


class FakeTransport:
    def __init__(self, project, runner, **options):
        self.project = Path(project).resolve()
        if self.project.suffix.lower() == ".ailuproject":
            self.project = self.project.parent
        self.state = {"project_path": str(self.project), "editor_mode": "edit",
                      "scene_guid": "11111111-1111-4111-8111-111111111111", "scene_edit_revision": 4}
        reads = ("editor.get_state", "asset.inspect", "scene.query_entities", "scene.inspect_entity",
                 "reflection.get_type_schema", "editor.preview_transaction", "game.recipe.preview",
                 "render.capture_view_status", "render.capture_view_read")
        writes = ("editor.apply_transaction", "scene.save", "asset.create", "game.recipe.apply", "render.capture_view")
        self.tools = {name: {"annotations": {"readOnlyHint": name in reads}} for name in reads + writes}
        self.calls = []
        self.asset_type = "Ailu.Render.Mesh"
        self.closed = False

    def __enter__(self):
        return self

    def Close(self):
        self.closed = True

    def Call(self, method, arguments):
        self.calls.append((method, arguments))
        if method == "editor.get_state":
            return dict(self.state)
        if method == "scene.query_entities":
            return {"scene_guid": self.state["scene_guid"], "items": []}
        if method == "asset.inspect":
            return {"path": arguments["asset_path"], "type": self.asset_type,
                    "asset_guid": "22222222-2222-4222-8222-222222222222"}
        if method == "editor.apply_transaction":
            self.state["scene_edit_revision"] += 1
        if method == "render.capture_view":
            return {"capture_id": 1}
        if method == "render.capture_view_status":
            return {"state": "completed"}
        return {}

    def CallRaw(self, method, arguments):
        self.calls.append((method, arguments))
        return {"content": [{"type": "image", "mimeType": "image/png",
                             "data": base64.b64encode(b"\x89PNG\r\n\x1a\nexample").decode("ascii")}],
                "structuredContent": {"state": "completed"}}


class SdkTests(unittest.TestCase):
    def setUp(self):
        self.patch = patch.object(sdk, "McpTransport", FakeTransport)
        self.patch.start()
        self.addCleanup(self.patch.stop)

    def Open(self, allow_write=False):
        return connect(project=Path.cwd(), runner=["fake"], allow_write=allow_write)

    def test_read_only_by_default(self):
        with self.Open() as game:
            game.Scene().Query()
            with self.assertRaises(PermissionError):
                game.Scene().Save()
            with self.assertRaises(PermissionError):
                game.Capture(output="unused.png")
            self.assertNotIn("scene.save", [name for name, _ in game._transport.calls])
        self.assertTrue(game._transport.closed)

    def test_asset_type_and_refresh(self):
        with self.Open() as game:
            uri = "project://Art/Table.alasset"
            game.ResolveAsset(uri, "Ailu.Render.Mesh")
            game.ResolveAsset(uri, "Ailu.Render.Mesh")
            self.assertEqual(sum(name == "asset.inspect" for name, _ in game._transport.calls), 1)
            game.Refresh()
            game._transport.asset_type = "Ailu.Render.Material"
            with self.assertRaises(ValueError):
                game.ResolveAsset(uri, "Ailu.Render.Mesh")
            with self.assertRaises(ValueError):
                game.ResolveAsset("project://../outside", "Ailu.Render.Mesh")

    def test_plan_local_validation(self):
        with self.Open() as game:
            plan = game.Scene().Plan()
            before = len(game._transport.calls)
            first = plan.CreateEntity("First", "first")
            second = plan.CreateEntity("Second", "second")
            plan.SetParent(second, first)
            with self.assertRaises(ValueError):
                plan.SetParent(first, second)
            with self.assertRaises(ValueError):
                plan.CreateEntity("Duplicate", "first")
            with self.assertRaises(ValueError):
                plan.Spawn("Bad", position=(float("nan"), 0, 0))
            with self.assertRaises(ValueError):
                plan.SetProperty("$missing", "Ailu.ECS.TransformComponent", "_name", 1)
            for index in range(254):
                plan.CreateEntity(str(index))
            with self.assertRaises(ValueError):
                plan.CreateEntity("Too many")
            self.assertEqual(len(game._transport.calls), before)

    def test_preview_apply_and_stale_revision(self):
        with self.Open(allow_write=True) as game:
            scene = game.Scene()
            plan = scene.Plan()
            entity = plan.Spawn("Table", position=(1, 2, 3))
            plan.Preview()
            result = plan.Apply()
            self.assertIn(entity[1:], result["entity_guids"])
            requests = dict(game._transport.calls)
            self.assertEqual(requests["editor.apply_transaction"]["expected_scene_guid"], scene.guid)
            self.assertEqual(requests["editor.apply_transaction"]["expected_scene_revision"], 4)
            self.assertEqual(scene.revision, 5)
            with self.assertRaises(ValueError):
                plan.Apply()
            scene.Save()
            stale = scene.Plan()
            stale.CreateEntity("Other")
            game._transport.state["scene_edit_revision"] += 1
            before = sum(name == "editor.apply_transaction" for name, _ in game._transport.calls)
            with self.assertRaises(ValueError):
                stale.Apply()
            self.assertEqual(sum(name == "editor.apply_transaction" for name, _ in game._transport.calls), before)

    def test_capture_reads_png_content(self):
        from unittest.mock import mock_open
        opened = mock_open()
        with self.Open(allow_write=True) as game, patch.object(Path, "mkdir"), patch.object(Path, "open", opened):
            game.Capture(output="capture.png")
            self.assertTrue(opened().write.call_args.args[0].startswith(b"\x89PNG"))
            with patch.object(Path, "open", side_effect=FileExistsError):
                with self.assertRaises(FileExistsError):
                    game.Capture(output="capture.png")


    def test_success_without_revision_change_cannot_replay(self):
        with self.Open(allow_write=True) as game:
            plan = game.Scene().Plan()
            plan.CreateEntity("NoChangeFixture")
            original_call = game._transport.Call

            def NoChange(method, arguments):
                if method == "editor.apply_transaction":
                    return {"no_change": True}
                return original_call(method, arguments)

            with patch.object(game._transport, "Call", side_effect=NoChange) as calls:
                plan.Apply()
                before = calls.call_count
                with self.assertRaisesRegex(ValueError, "already been submitted"):
                    plan.Apply()
                self.assertEqual(calls.call_count, before)

    def test_spawn_material_order_and_type_guard(self):
        with self.Open(allow_write=True) as game:
            plan = game.Scene().Plan()
            original_call = game._transport.Call

            def Assets(method, arguments):
                if method == "asset.inspect":
                    item = original_call(method, arguments)
                    item["type"] = "Ailu.Render.Material" if "Material" in arguments["asset_path"] else "Ailu.Render.Mesh"
                    return item
                return original_call(method, arguments)

            with patch.object(game._transport, "Call", side_effect=Assets):
                plan.Spawn("Default", mesh="project://Mesh.alasset")
                default = [op["arguments"]["property_path"] for op in plan._operations if op["operation"] == "scene.set_property"]
                self.assertIn("_mesh_guid", default)
                self.assertNotIn("_material_guids", default)
                start = len(plan._operations)
                plan.Spawn("Explicit", mesh="project://Mesh.alasset", materials=["project://Material.alasset"])
                explicit = [op["arguments"]["property_path"] for op in plan._operations[start:]
                            if op["operation"] == "scene.set_property"]
                self.assertLess(explicit.index("_material_guids"), explicit.index("_mesh_guid"))
                start = len(plan._operations)
                with self.assertRaises(ValueError):
                    plan.Spawn("Wrong", mesh="project://Material.alasset")
                self.assertEqual(len(plan._operations), start)
                self.assertNotIn("editor.apply_transaction", [name for name, _ in game._transport.calls])


    def test_prefab_members_share_entity_budget(self):
        import uuid
        members = [str(uuid.UUID(int=index + 1)) for index in range(255)]
        with self.Open(allow_write=True) as game:
            game._transport.asset_type = "Ailu.PrefabAssetDocument"
            plan = game.Scene().Plan()
            plan.InstantiatePrefab("project://Prefab.alasset", members, 1)
            plan.CreateEntity("Last")
            before = len(game._transport.calls)
            with self.assertRaisesRegex(ValueError, "256 entities"):
                plan.CreateEntity("Too many")
            with self.assertRaisesRegex(ValueError, "256 entities"):
                plan.InstantiatePrefab("project://Prefab.alasset", [str(uuid.uuid4())], 1)
            self.assertEqual(len(game._transport.calls), before)

    def test_prefab_rejects_duplicate_and_invalid_guids_before_lookup(self):
        import uuid
        member = str(uuid.uuid4())
        with self.Open(allow_write=True) as game:
            game._transport.asset_type = "Ailu.PrefabAssetDocument"
            plan = game.Scene().Plan()
            plan.InstantiatePrefab("project://First.alasset", [member], 1)
            before = len(game._transport.calls)
            with self.assertRaises(ValueError):
                plan.InstantiatePrefab("project://Second.alasset", [member], 1)
            with self.assertRaises(ValueError):
                plan.InstantiatePrefab("project://Second.alasset", [str(uuid.uuid4()), "bad"], 1)
            with self.assertRaises(ValueError):
                plan.InstantiatePrefab("project://Second.alasset", [str(uuid.uuid4())] * 257, 1)
            self.assertEqual(len(game._transport.calls), before)

if __name__ == "__main__":
    unittest.main()
