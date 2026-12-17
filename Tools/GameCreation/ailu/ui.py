"""Declarative authoring of ordinary WidgetAssets through Editor Automation."""
from copy import deepcopy
from dataclasses import dataclass
import json
import math
import re
import uuid

from .sdk import _Uri, _Guid
from .transport import McpError


@dataclass(frozen=True, kw_only=True)
class Node:
    _id: str
    _size: tuple | None = None
    _position: tuple | None = None
    _margin: tuple | float | None = None


@dataclass(frozen=True, kw_only=True)
class Text(Node):
    _text: str
    _role: str = "body"
    _font_size: float | None = None


@dataclass(frozen=True, kw_only=True)
class Image(Node):
    _texture_uri: str


@dataclass(frozen=True, kw_only=True)
class Button(Node):
    _text: str
    _role: str = "body"
    _font_size: float | None = None


@dataclass(frozen=True, kw_only=True)
class ProgressBar(Node):
    _value: float


@dataclass(frozen=True, kw_only=True)
class Container(Node):
    _children: tuple
    _padding: tuple | float = 0
    _spacing: float = 0


@dataclass(frozen=True, kw_only=True)
class Canvas(Container):
    pass


@dataclass(frozen=True, kw_only=True)
class Border(Container):
    pass


@dataclass(frozen=True, kw_only=True)
class Row(Container):
    pass


@dataclass(frozen=True, kw_only=True)
class Column(Container):
    pass


class WidgetError(ValueError):
    """A local authoring error with a source node and a tree path."""
    def __init__(self, code, node_id, path, message, *, expected=None, actual=None):
        super().__init__(f"{code} at {path} ({node_id}): {message}")
        self._code = code
        self._node_id = node_id
        self._path = path
        self._expected = expected
        self._actual = actual
        self._diagnostics = []

    @property
    def code(self):
        return self._code

    @property
    def node_id(self):
        return self._node_id

    @property
    def path(self):
        return self._path

    @property
    def expected(self):
        return self._expected

    @property
    def actual(self):
        return self._actual

    @property
    def diagnostics(self):
        return self._diagnostics


class WidgetConflict(ValueError):
    """The requested edit no longer matches the inspected Widget."""


kTypes = {Text: "Text", Image: "Image", Button: "Button", ProgressBar: "ProgressBar",
          Canvas: "Canvas", Border: "Border", Row: "HorizontalBox", Column: "VerticalBox"}
kRoles = {"body": "kBody", "emphasis": "kEmphasis", "monospace": "kMonospace"}
kId = re.compile(r"[A-Za-z][A-Za-z0-9_.-]{0,95}\Z")


def _Number(value, minimum=0, maximum=16383):
    return type(value) in (int, float) and minimum <= value <= maximum and math.isfinite(value)


def _Vector(value, count, minimum=0, maximum=16383):
    if not isinstance(value, (tuple, list)) or len(value) != count or not all(_Number(x, minimum, maximum) for x in value):
        raise ValueError(f"Expected {count} finite numbers in [{minimum}, {maximum}]")
    return list(value)


def _Padding(value):
    if _Number(value):
        return [value] * 4
    return _Vector(value, 4)


def _ValidText(value):
    if not isinstance(value, str) or "\0" in value:
        return False
    try:
        return len(value.encode("utf-8")) <= 4096
    except UnicodeEncodeError:
        return False

def _Identity(uri, node_id):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, f"ailu-widget:{uri}#{node_id}"))


def _Find(root):
    """Index authored nodes by name, rejecting ambiguous names."""
    result = {}
    stack = [root]
    while stack:
        node = stack.pop()
        name = node.get("_name")
        if name in result:
            raise WidgetConflict(f"Ambiguous authored node name: {name}")
        result[name] = node
        stack.extend(node.get("_children", []))
    return result


class WidgetBuilder:
    def __init__(self, game):
        self._game = game
        self._schema = None

    @staticmethod
    def text(text, *, id, role="body", font_size=None, **slot):
        return Text(_id=id, _text=text, _role=role, _font_size=font_size, **WidgetBuilder._SlotArgs(slot))

    @staticmethod
    def image(texture_uri, *, id, **slot):
        return Image(_id=id, _texture_uri=texture_uri, **WidgetBuilder._SlotArgs(slot))

    @staticmethod
    def button(text, *, id, role="body", font_size=None, **slot):
        return Button(_id=id, _text=text, _role=role, _font_size=font_size, **WidgetBuilder._SlotArgs(slot))

    @staticmethod
    def progress(*, id, value=0, **slot):
        return ProgressBar(_id=id, _value=value, **WidgetBuilder._SlotArgs(slot))

    @staticmethod
    def canvas(*, id, children=(), padding=0, **slot):
        return Canvas(_id=id, _children=tuple(children), _padding=padding, **WidgetBuilder._SlotArgs(slot))

    @staticmethod
    def row(*, id, children=(), padding=0, spacing=0, **slot):
        return Row(_id=id, _children=tuple(children), _padding=padding, _spacing=spacing, **WidgetBuilder._SlotArgs(slot))

    @staticmethod
    def column(*, id, children=(), padding=0, spacing=0, **slot):
        return Column(_id=id, _children=tuple(children), _padding=padding, _spacing=spacing, **WidgetBuilder._SlotArgs(slot))

    @staticmethod
    def border(*, id, child=None, padding=0, **slot):
        return Border(_id=id, _children=() if child is None else (child,), _padding=padding, **WidgetBuilder._SlotArgs(slot))

    @staticmethod
    def _SlotArgs(slot):
        unknown = set(slot) - {"size", "position", "margin"}
        if unknown:
            raise TypeError(f"Unknown slot options: {sorted(unknown)}")
        return {"_" + key: tuple(value) if isinstance(value, list) else value for key, value in slot.items()}

    def _Controls(self):
        if self._schema is None:
            schema = self._game.Call("ui.describe")
            self._schema = {item["type"].split("::")[-1]: item for item in schema["controls"]}
            self._limits = schema
        return self._schema

    def compile(self, root, *, design_size=(1280, 720), namespace="preview"):
        """Return a native Widget body. Use the asset URI as namespace for persistent IDs."""
        controls = self._Controls()
        if not isinstance(namespace, str) or not namespace or len(namespace) > 1024:
            raise ValueError("A nonempty widget namespace is required")
        size = _Vector(design_size, 2, 1, min(16383, self._limits.get("max_design_axis", 16383)))
        seen = set()
        count = 0
        limit_depth = min(128, self._limits.get("max_depth", 128))
        limit_count = min(16384, self._limits.get("max_elements", 16384))

        def fail(node, path, code, message, **details):
            raise WidgetError(code, getattr(node, "_id", "?"), path, message, **details)

        def visit(node, path, depth, parent_kind=None, margin=None):
            nonlocal count
            if type(node) not in kTypes:
                fail(node, path, "UI_NODE_TYPE", "Expected a typed widget node")
            if not isinstance(node._id, str) or not kId.fullmatch(node._id):
                fail(node, path, "UI_ID_INVALID", "Use a stable identifier starting with a letter")
            if node._id in seen:
                fail(node, path, "UI_ID_DUPLICATE", "Node IDs must be unique in the widget")
            seen.add(node._id)
            count += 1
            if depth > limit_depth or count > limit_count:
                fail(node, path, "UI_TREE_LIMIT", "Widget exceeds the native tree limit")
            kind = kTypes[type(node)]
            if kind not in controls:
                fail(node, path, "UI_CONTROL_UNSUPPORTED", f"Native schema does not provide {kind}")
            control = controls[kind]
            body = deepcopy(control["defaults"])
            body["_guid"] = _Identity(namespace, node._id)
            body["_name"] = node._id
            body["_children"] = []
            # Native slot factories assign transient object names. Persist a stable name
            # so repeated native creation compares the same authored document.
            body["_slot_obj"]["_name"] = node._id + ".slot"
            if parent_kind is not None:
                parent = controls[parent_kind]
                slot = deepcopy(parent["child_slot"])
                slot["_name"] = node._id + ".slot"
                expected = slot.get("_type_name")
                actual = expected.split("::")[-1] if isinstance(expected, str) else None
                if actual not in ("CanvasSlot", "LinearSlot", "UISlot"):
                    fail(node, path, "UI_SLOT_TYPE", "Unsupported native child slot", actual=expected)
                if node._position is not None and actual != "CanvasSlot":
                    fail(node, path, "UI_SLOT_POSITION", "Position requires a CanvasSlot",
                         expected="CanvasSlot", actual=actual)
                try:
                    if node._size is not None:
                        slot["_size"] = _Vector(node._size, 2, 1)
                        if actual == "LinearSlot":
                            slot["_size_policy_h"] = "kFixed"
                            slot["_size_policy_v"] = "kFixed"
                    elif actual == "LinearSlot" and parent_kind == "HorizontalBox":
                        slot["_size_policy_h"] = "kAuto"
                        slot["_size_policy_v"] = "kFill"
                    if node._position is not None:
                        slot["_position"] = _Vector(node._position, 2, -16383)
                    margins = _Padding(node._margin) if node._margin is not None else [0] * 4
                    if margin:
                        margins[margin[0]] += margin[1]
                    if node._margin is not None or margin:
                        slot["_margin"] = margins
                except ValueError as error:
                    fail(node, path, "UI_SLOT_VALUE", str(error))
                body["_slot_obj"] = slot
                body.pop("_has_value", None)
            elif any(value is not None for value in (node._size, node._position, node._margin)):
                fail(node, path, "UI_ROOT_SLOT", "Root dimensions come from design_size")
            if isinstance(node, (Text, Button)):
                if not _ValidText(node._text):
                    fail(node, path, "UI_TEXT_INVALID", "Text must be a NUL-free UTF-8 string of at most 4096 bytes")
                if not isinstance(node._role, str) or node._role not in kRoles:
                    fail(node, path, "UI_FONT_ROLE", "Expected body, emphasis or monospace")
                if node._font_size is not None and not _Number(node._font_size, 0.01, 512):
                    fail(node, path, "UI_FONT_SIZE", "Font size must be finite and positive")
                override = body.get("_style_override")
                if not isinstance(override, dict):
                    fail(node, path, "UI_STYLE_SCHEMA", "Native style override is unavailable")
                if isinstance(node, Text):
                    body["_text"] = node._text
                    if node._role != "body":
                        override["_override_mask"] |= 1 << 9
                        override["_font_role"] = kRoles[node._role]
                    if node._font_size is not None:
                        override["_override_mask"] |= 1 << 8
                        override["_font_size"] = node._font_size
                else:
                    if node._role != "body":
                        override["_override_mask"] |= 1 << 8
                        override["_font_role"] = kRoles[node._role]
                    if node._font_size is not None:
                        override["_override_mask"] |= 1 << 7
                        override["_font_size"] = node._font_size
                    label = Text(_id=node._id + ".label", _text=node._text)
                    body["_children"] = [visit(label, path + ".label", depth + 1, kind)]
                    if "_horizontal_align" in body["_children"][0]:
                        body["_children"][0]["_horizontal_align"] = "kCenter"
            elif isinstance(node, Image):
                try:
                    uri = _Uri(node._texture_uri)
                    asset = self._game.ResolveAsset(uri, "Ailu.Render.Texture2D")
                    body["_texture_guid"] = _Guid(asset["asset_guid"])
                except (ValueError, KeyError, McpError) as error:
                    raise WidgetError("UI_IMAGE_REFERENCE", node._id, path, str(error),
                                      expected="Texture2D", actual=node._texture_uri) from error
            elif isinstance(node, ProgressBar):
                if not _Number(node._value, 0, 1):
                    fail(node, path, "UI_PROGRESS_RANGE", "Progress must be finite and within 0..1")
                body["_value"] = node._value
            elif isinstance(node, Container):
                if not _Number(node._spacing):
                    fail(node, path, "UI_SPACING", "Spacing must be a finite nonnegative number")
                try:
                    padding = _Padding(node._padding)
                except ValueError as error:
                    fail(node, path, "UI_PADDING", str(error))
                if isinstance(node, Border):
                    # Border restores its own padding from its border thickness on deserialize.
                    # The content slot supplies the requested inset instead.
                    pass
                else:
                    body["_padding"] = padding
                max_children = control["max_children"]
                if len(node._children) > max_children:
                    fail(node, path, "UI_CHILD_LIMIT", f"{kind} accepts at most {max_children} children",
                         expected=max_children, actual=len(node._children))
                for index, child in enumerate(node._children):
                    child_margin = None
                    if index and node._spacing:
                        if isinstance(node, (Row, Column)):
                            child_margin = (0 if isinstance(node, Row) else 1, node._spacing)
                        else:
                            fail(node, path, "UI_SPACING", "Spacing requires a row or column")
                    compiled = visit(child, f"{path}.children[{index}]", depth + 1, kind, child_margin)
                    if isinstance(node, Border) and any(padding):
                        existing = compiled["_slot_obj"].get("_margin", [0] * 4)
                        compiled["_slot_obj"]["_margin"] = [a + b for a, b in zip(existing, padding)]
                    body["_children"].append(compiled)
            return body

        body = {"_design_size": size, "_root": visit(root, "$", 0)}
        max_bytes = min(16 * 1024 * 1024, self._limits.get("max_document_bytes", 16 * 1024 * 1024))
        if len(json.dumps(body, ensure_ascii=False, allow_nan=False).encode("utf-8")) > max_bytes:
            raise WidgetError("UI_DOCUMENT_LIMIT", root._id, "$", "Widget exceeds the native document limit")
        return body

    def _Validate(self, arguments, root):
        """Require an affirmative native result and attach source identity to diagnostics."""
        try:
            result = self._game.Call("ui.validate", arguments)
        except McpError as error:
            if error.code != "ui_validation_failed":
                raise
            details = error.details if isinstance(error.details, dict) else {}
            self._ValidationFailure(details.get("diagnostics", []), root, str(error), cause=error)
        if not isinstance(result, dict) or result.get("valid") is not True:
            diagnostics = result.get("diagnostics", []) if isinstance(result, dict) else []
            self._ValidationFailure(diagnostics, root, "Native Widget validation did not succeed")

    @staticmethod
    def _ValidationFailure(diagnostics, root, message, cause=None):
        diagnostic = diagnostics[0] if diagnostics and isinstance(diagnostics[0], dict) else {}
        target = diagnostic.get("target", "")
        node = root
        path = "$"
        for match in re.finditer(r"_children\[(\d+)\]", target):
            index = int(match.group(1))
            children = node.get("_children", [])
            if index >= len(children):
                break
            node = children[index]
            path += f".children[{index}]"
        error = WidgetError(diagnostic.get("code", "UI_NATIVE_VALIDATION"), node.get("_name", "?"), path,
                            diagnostic.get("message", message), expected=diagnostic.get("expected"),
                            actual=diagnostic.get("actual"))
        error._diagnostics = diagnostics
        if cause is not None:
            raise error from cause
        raise error
    def create(self, uri, root, *, design_size=(1280, 720)):
        uri = _Uri(uri, writable=True)
        if not uri.endswith(".alasset"):
            raise ValueError("Widget path must end in .alasset")
        body = self.compile(root, design_size=design_size, namespace=uri)
        self._Validate({"widget": body}, body["_root"])
        return self._game.Call("asset.create", {"kind": "widget", "asset_path": uri, "widget": body})

    def inspect(self, uri):
        return self._game.Call("ui.inspect_asset", {"asset_path": _Uri(uri)})

    def _Current(self, uri, expected_revision):
        if type(expected_revision) is not int or expected_revision < 0:
            raise ValueError("An explicit nonnegative expected_revision is required")
        current = self.inspect(uri)
        if current["revision"] != expected_revision or current.get("dirty"):
            raise WidgetConflict("Widget revision changed or has unsaved editor changes; inspect and save first")
        return current

    def add_child(self, uri, parent_id, child, *, expected_revision, index=None):
        """Insert one new subtree without replacing other authored fields or children."""
        uri = _Uri(uri, writable=True)
        current = self._Current(uri, expected_revision)
        nodes = _Find(current["widget"]["_root"])
        if parent_id not in nodes:
            raise WidgetConflict(f"Parent node not found: {parent_id}")
        parent = nodes[parent_id]
        kind = parent["_type_name"].split("::")[-1]
        controls = self._Controls()
        if kind not in ("Canvas", "HorizontalBox", "VerticalBox", "Border") or kind not in controls:
            raise WidgetError("UI_SLOT_TYPE", parent_id, "$", "Parent cannot accept a child", actual=kind)
        children = parent.get("_children", [])
        if len(children) >= controls[kind]["max_children"]:
            raise WidgetError("UI_CHILD_LIMIT", parent_id, "$", "Parent has no available child slot")
        if index is None:
            index = len(children)
        if type(index) is not int or not 0 <= index <= len(children):
            raise ValueError("Child index is outside the parent")
        # Compile beneath a temporary parent of the actual native type to obtain its exact slot.
        factory = {"Canvas": self.canvas, "HorizontalBox": self.row, "VerticalBox": self.column, "Border": self.border}[kind]
        temporary_id = "Temporary" + uuid.uuid4().hex
        if isinstance(child, Node) and child._id == temporary_id:
            temporary_id = "TemporaryParentRoot"
        if kind == "Border":
            temporary = factory(id=temporary_id, child=child)
        else:
            temporary = factory(id=temporary_id, children=[child])
        compiled = self.compile(temporary, namespace=uri)["_root"]["_children"][0]
        new_nodes = _Find(compiled)
        if set(new_nodes) & set(nodes):
            raise WidgetConflict("New subtree contains an existing node name")
        existing_guids = {node["_guid"] for node in nodes.values()}
        if any(node["_guid"] in existing_guids for node in new_nodes.values()):
            raise WidgetConflict("New subtree contains an existing element GUID")
        operations = [{"op": "add", "parent_guid": parent["_guid"], "index": index, "node": compiled}]
        args = {"asset_guid": _Guid(current["asset_guid"]), "expected_revision": expected_revision, "operations": operations}
        candidate = deepcopy(current["widget"]["_root"])
        _Find(candidate)[parent_id].setdefault("_children", []).insert(index, deepcopy(compiled))
        self._Validate(args, candidate)
        return self._game.Call("ui.patch", args)

    def set_text(self, uri, node_id, text, *, expected_revision):
        if not _ValidText(text):
            raise ValueError("Text must be a NUL-free UTF-8 string of at most 4096 bytes")
        uri = _Uri(uri, writable=True)
        current = self._Current(uri, expected_revision)
        nodes = _Find(current["widget"]["_root"])
        node = nodes.get(node_id)
        if node is None or not node["_type_name"].endswith("::Text"):
            raise WidgetError("UI_NODE_TYPE", node_id, "$", "Select an existing Text node")
        if node.get("_text") == text:
            return {"committed": False, "no_change": True, "revision": expected_revision}
        args = {"asset_guid": _Guid(current["asset_guid"]), "expected_revision": expected_revision,
                "operations": [{"op": "set_property", "guid": node["_guid"], "property": "_text", "value": text}]}
        candidate = deepcopy(current["widget"]["_root"])
        _Find(candidate)[node_id]["_text"] = text
        self._Validate(args, candidate)
        return self._game.Call("ui.patch", args)

    def save(self, uri, *, expected_revision):
        current = self.inspect(uri)
        if type(expected_revision) is not int or current["revision"] != expected_revision:
            raise WidgetConflict("Widget revision changed; inspect before saving")
        return self._game.Call("asset.save", {"asset_guid": _Guid(current["asset_guid"]), "expected_revision": expected_revision})

    @staticmethod
    def dashboard(*, id, children, **slot):
        """A padded vertical panel with native theme surfaces and spacing."""
        return WidgetBuilder.border(id=id, padding=16, child=WidgetBuilder.column(id=id + ".stack", spacing=8, children=children), **slot)

    @staticmethod
    def pause_menu(*, id, title, actions, **slot):
        """A native bordered menu with an emphasized title and vertically stacked buttons."""
        children = [WidgetBuilder.text(title, id=id + ".title", role="emphasis", font_size=24, size=(280, 40))]
        children.extend(WidgetBuilder.button(label, id=action_id, font_size=20, size=(280, 40)) for action_id, label in actions)
        return WidgetBuilder.border(id=id, padding=16, child=WidgetBuilder.column(id=id + ".stack", spacing=8, children=children), **slot)
