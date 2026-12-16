"""Widget builder contracts using a small native-schema/Automation double."""
from copy import deepcopy
import unittest

from ailu.ui import WidgetBuilder, WidgetConflict, WidgetError
from ailu.transport import McpError


def Schema():
    controls = []
    for kind in ("Canvas", "HorizontalBox", "VerticalBox", "Border", "Text", "Image", "Button", "ProgressBar"):
        slot_kind = "CanvasSlot" if kind == "Canvas" else "LinearSlot" if kind in (
            "HorizontalBox", "VerticalBox", "Border", "Button") else "UISlot"
        slot = {"_type_name": "Ailu::UI::" + slot_kind, "_size": [100, 100], "_margin": [0, 0, 0, 0]}
        if slot_kind == "CanvasSlot":
            slot["_position"] = [0, 0]
        if slot_kind == "LinearSlot":
            slot.update(_size_policy_h="kFill", _size_policy_v="kAuto")
        node = {"_type_name": "Ailu::UI::" + kind, "_name": "", "_guid": "", "_children": [],
                "_slot_obj": {"_type_name": "Ailu::UI::UISlot"}, "_padding": [0, 0, 0, 0],
                "_style_override": {"_override_mask": 0}}
        if kind == "Text":
            node.update(_text="", _horizontal_align="kLeft")
        if kind == "Image":
            node["_texture_guid"] = ""
        if kind == "ProgressBar":
            node["_value"] = 1
        controls.append({"type": "Ailu::UI::" + kind, "defaults": node, "child_slot": slot,
                         "max_children": 1 if kind == "Border" else 0 if kind in ("Text", "Image", "ProgressBar") else 16384})
    return {"controls": controls, "max_depth": 128, "max_elements": 16384,
            "max_document_bytes": 16777216, "max_design_axis": 16383}


class Automation:
    def __init__(self):
        self.calls = []
        self.asset = None
        self.bad_texture = False
        self.validation_failure = None
        self.schema_generation = 0

    def ResolveAsset(self, uri, expected_type):
        if self.bad_texture == "missing":
            raise McpError("asset_not_found", "Texture does not exist")
        if self.bad_texture or expected_type != "Ailu.Render.Texture2D":
            raise ValueError("Asset type mismatch")
        return {"asset_guid": "22222222-2222-4222-8222-222222222222"}

    def Call(self, method, args=None):
        self.calls.append((method, deepcopy(args)))
        if method == "ui.describe":
            self.schema_generation += 1
            schema = Schema()
            for control in schema["controls"]:
                control["defaults"]["_slot_obj"]["_name"] = f"object_{self.schema_generation}"
                control["child_slot"]["_name"] = f"object_{self.schema_generation + 100}"
            return schema
        if method == "asset.create":
            if self.asset is not None:
                if self.asset["widget"] != args["widget"]:
                    raise ValueError("widget_content_conflict")
                return {"asset_guid": self.asset["asset_guid"], "reused": True}
            self.asset = {"asset_guid": "11111111-1111-4111-8111-111111111111", "revision": 1, "dirty": False,
                          "widget": deepcopy(args["widget"])}
            return {"asset_guid": self.asset["asset_guid"], "reused": False}
        if method == "ui.inspect_asset":
            return deepcopy(self.asset)
        if method == "ui.validate":
            if self.validation_failure == "error":
                raise McpError("ui_validation_failed", "Invalid", {"diagnostics": [
                    {"code": "WIDGET_SLOT_TYPE_MISMATCH", "target": "_root._children[0]", "message": "Wrong slot",
                     "expected": "CanvasSlot", "actual": "LinearSlot"}]})
            if self.validation_failure:
                return {"valid": False, "diagnostics": [
                    {"code": "WIDGET_SLOT_TYPE_MISMATCH", "target": "_root._children[0]", "message": "Wrong slot",
                     "expected": "CanvasSlot", "actual": "LinearSlot"}]}
            return {"valid": True}
        if method == "ui.patch":
            assert args["expected_revision"] == self.asset["revision"]
            root = self.asset["widget"]["_root"]
            def find(guid, node):
                if node["_guid"] == guid:
                    return node
                return next((value for child in node.get("_children", []) if (value := find(guid, child))), None)
            for op in args["operations"]:
                if op["op"] == "add":
                    find(op["parent_guid"], root)["_children"].insert(op["index"], deepcopy(op["node"]))
                else:
                    find(op["guid"], root)[op["property"]] = op["value"]
            self.asset["revision"] += 1
            self.asset["dirty"] = True
            return {"committed": True, "revision": self.asset["revision"], "saved": False}
        if method == "asset.save":
            assert args["expected_revision"] == self.asset["revision"]
            self.asset["dirty"] = False
            return {"saved": True}
        raise AssertionError(method)


class WidgetTests(unittest.TestCase):
    def setUp(self):
        self.game = Automation()
        self.ui = WidgetBuilder(self.game)
        self.uri = "project://UI/Hud.alasset"

    def Hud(self):
        return self.ui.canvas(id="Root", children=[
            self.ui.column(id="Panel", size=(320, 240), position=(24, 24), padding=12, spacing=8, children=[
                self.ui.text("Balance", id="BalanceText", role="emphasis", font_size=20, size=(280, 32)),
                self.ui.progress(id="Capacity", value=0.5, size=(280, 20)),
                self.ui.button("Build", id="BuildButton", size=(280, 40))])])

    def test_stable_ids_slots_and_native_theme(self):
        a = self.ui.compile(self.Hud(), namespace=self.uri)
        b = self.ui.compile(self.Hud(), namespace=self.uri)
        self.assertEqual(a, b)
        panel = a["_root"]["_children"][0]
        self.assertEqual(panel["_slot_obj"]["_type_name"], "Ailu::UI::CanvasSlot")
        self.assertEqual(panel["_slot_obj"]["_position"], [24, 24])
        label, bar, button = panel["_children"]
        self.assertEqual(label["_slot_obj"]["_type_name"], "Ailu::UI::LinearSlot")
        self.assertEqual(bar["_slot_obj"]["_margin"], [0, 8, 0, 0])
        self.assertEqual(label["_style_override"]["_font_role"], "kEmphasis")
        self.assertEqual(button["_children"][0]["_text"], "Build")
        self.assertNotEqual(button["_guid"], button["_children"][0]["_guid"])
        other = self.ui.compile(self.Hud(), namespace="project://UI/Other.alasset")
        self.assertNotEqual(a["_root"]["_guid"], other["_root"]["_guid"])

    def test_independent_schema_discovery_keeps_slot_names_stable(self):
        first = self.ui.compile(self.Hud(), namespace=self.uri)
        second = WidgetBuilder(self.game).compile(self.Hud(), namespace=self.uri)
        self.assertEqual(self.game.schema_generation, 2)
        self.assertEqual(first, second)
        self.assertEqual(first["_root"]["_slot_obj"]["_name"], "Root.slot")
        self.assertEqual(first["_root"]["_children"][0]["_slot_obj"]["_name"], "Panel.slot")
    def test_precise_errors(self):
        cases = [
            (self.ui.column(id="root", children=[self.ui.text("a", id="same"), self.ui.text("b", id="same")]), "UI_ID_DUPLICATE"),
            (self.ui.column(id="root", children=[self.ui.text("a", id="label", position=(1, 2))]), "UI_SLOT_POSITION"),
            (self.ui.column(id="root", children=[self.ui.progress(id="bar", value=2)]), "UI_PROGRESS_RANGE"),
            (self.ui.border(id="root", child=self.ui.text("a", id="bad id")), "UI_ID_INVALID"),
            (self.ui.row(id="root", children=[self.ui.text("x", id="x", size=(0, 4))]), "UI_SLOT_VALUE"),
        ]
        for node, code in cases:
            with self.subTest(code=code), self.assertRaises(WidgetError) as failure:
                self.ui.compile(node)
            self.assertEqual(failure.exception.code, code)
            self.assertTrue(failure.exception.path.startswith("$"))

    def test_typed_image(self):
        image = self.ui.canvas(id="root", children=[self.ui.image("project://Textures/Icon.alasset", id="Icon", size=(32, 32))])
        body = self.ui.compile(image)
        self.assertEqual(body["_root"]["_children"][0]["_texture_guid"], "22222222-2222-4222-8222-222222222222")
        self.game.bad_texture = True
        with self.assertRaises(WidgetError) as failure:
            self.ui.compile(image)
        self.assertEqual(failure.exception.code, "UI_IMAGE_REFERENCE")
        self.assertEqual(failure.exception.node_id, "Icon")

    def test_missing_texture_preserves_native_cause_without_write(self):
        self.game.bad_texture = "missing"
        root = self.ui.canvas(id="Root", children=[
            self.ui.image("project://Textures/Missing.alasset", id="MissingIcon", size=(32, 32))])
        with self.assertRaises(WidgetError) as failure:
            self.ui.create(self.uri, root)
        error = failure.exception
        self.assertEqual(error.code, "UI_IMAGE_REFERENCE")
        self.assertEqual(error.node_id, "MissingIcon")
        self.assertEqual(error.path, "$.children[0]")
        self.assertEqual(error.actual, "project://Textures/Missing.alasset")
        self.assertIsInstance(error.__cause__, McpError)
        self.assertEqual(error.__cause__.code, "asset_not_found")
        self.assertIsNone(self.game.asset)
        self.assertNotIn("asset.create", [call[0] for call in self.game.calls])
    def test_create_validate_reuse_and_conflict(self):
        self.ui.create(self.uri, self.Hud())
        self.assertEqual([call[0] for call in self.game.calls], ["ui.describe", "ui.validate", "asset.create"])
        self.assertTrue(self.ui.create(self.uri, self.Hud())["reused"])
        with self.assertRaisesRegex(ValueError, "widget_content_conflict"):
            self.ui.create(self.uri, self.ui.canvas(id="Other"))

    def test_add_preserves_manual_edits_and_checks_revision(self):
        self.ui.create(self.uri, self.Hud())
        panel = self.game.asset["widget"]["_root"]["_children"][0]
        panel["_children"][0]["_text"] = "Manually edited"
        panel["_children"][0]["_slot_obj"]["_size"] = [250, 38]
        self.game.asset["revision"] = 2
        child = self.ui.button("Pause", id="PauseButton", size=(280, 40))
        with self.assertRaises(WidgetConflict):
            self.ui.add_child(self.uri, "Panel", child, expected_revision=1)
        self.assertNotIn("ui.patch", [call[0] for call in self.game.calls])
        self.ui.add_child(self.uri, "Panel", child, expected_revision=2)
        panel = self.game.asset["widget"]["_root"]["_children"][0]
        self.assertEqual(panel["_children"][0]["_text"], "Manually edited")
        self.assertEqual(panel["_children"][0]["_slot_obj"]["_size"], [250, 38])
        self.assertEqual(panel["_children"][-1]["_name"], "PauseButton")
        with self.assertRaises(WidgetConflict):
            self.ui.add_child(self.uri, "Panel", self.ui.text("x", id="Other"), expected_revision=3)
        self.ui.save(self.uri, expected_revision=3)
        self.assertFalse(self.game.asset["dirty"])

    def test_set_text_and_duplicate_add(self):
        self.ui.create(self.uri, self.Hud())
        with self.assertRaises(WidgetConflict):
            self.ui.add_child(self.uri, "Panel", self.ui.text("x", id="BalanceText"), expected_revision=1)
        self.ui.set_text(self.uri, "BalanceText", "42", expected_revision=1)
        self.assertEqual(self.game.asset["widget"]["_root"]["_children"][0]["_children"][0]["_text"], "42")

    def test_native_validation_blocks_writes_and_maps_source(self):
        for mode in ("result", "error"):
            with self.subTest(mode=mode):
                self.game.validation_failure = mode
                with self.assertRaises(WidgetError) as failure:
                    self.ui.create(self.uri, self.Hud())
                self.assertEqual(failure.exception.code, "WIDGET_SLOT_TYPE_MISMATCH")
                self.assertEqual(failure.exception.node_id, "Panel")
                self.assertEqual(failure.exception.path, "$.children[0]")
                self.assertEqual(failure.exception.expected, "CanvasSlot")
                self.assertEqual(failure.exception.actual, "LinearSlot")
                self.assertIsNone(self.game.asset)
                self.assertNotIn("asset.create", [call[0] for call in self.game.calls])
        self.game.validation_failure = None
        self.ui.create(self.uri, self.Hud())
        self.game.validation_failure = "result"
        with self.assertRaises(WidgetError):
            self.ui.add_child(self.uri, "Panel", self.ui.button("Help", id="Help"), expected_revision=1)
        with self.assertRaises(WidgetError):
            self.ui.set_text(self.uri, "BalanceText", "123", expected_revision=1)
        self.assertNotIn("ui.patch", [call[0] for call in self.game.calls])
    def test_presets(self):
        dashboard = self.ui.dashboard(id="Dashboard", children=[self.ui.text("Balance", id="Balance")])
        menu = self.ui.pause_menu(id="Pause", title="Paused", actions=[("ResumeButton", "Resume")])
        self.assertEqual(self.ui.compile(dashboard)["_root"]["_type_name"], "Ailu::UI::Border")
        self.assertEqual(self.ui.compile(menu)["_root"]["_children"][0]["_children"][1]["_name"], "ResumeButton")


if __name__ == "__main__":
    unittest.main()
