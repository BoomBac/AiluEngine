"""Game creation helpers over the existing Editor Automation MCP tools."""
import base64
import copy
import json
import math
from pathlib import Path
import re
import time
import threading
import uuid

from .transport import McpError, McpTransport


def _Uri(uri, writable=False):
    if not isinstance(uri, str) or not uri.startswith(("project://", "engine://")):
        raise ValueError("Use a canonical project:// or engine:// URI")
    scheme, path = uri.split("://", 1)
    if writable and scheme != "project":
        raise ValueError("Creation requires a project:// URI")
    if not path or "\\" in path or any(part in ("", ".", "..") for part in path.split("/")) or ":" in path:
        raise ValueError("URI must be contained in its mount")
    return uri


def _Vector(value, size, positive=False):
    if not isinstance(value, (list, tuple)) or len(value) != size:
        raise ValueError(f"Expected {size} numeric values")
    if any(type(x) not in (int, float) or not math.isfinite(x) for x in value):
        raise ValueError("Vector values must be finite numbers")
    if positive and any(x <= 0 for x in value):
        raise ValueError("Scale must be positive")
    return list(value)


def _Guid(value):
    if not isinstance(value, str):
        raise ValueError("Expected a persistent GUID")
    try:
        parsed = uuid.UUID(value)
    except ValueError as error:
        raise ValueError("Expected a persistent GUID") from error
    if not parsed.int or str(parsed) != value.lower():
        raise ValueError("Expected a canonical nonzero GUID")
    return str(parsed)


def _JsonValue(value):
    # Reject NaN and non-JSON objects before anything is sent to the Editor.
    return json.loads(json.dumps(value, allow_nan=False))


class Game:
    def __init__(self, project, runner, *, allow_write=False, timeout=60, trace_path=None):
        self._transport = McpTransport(project, runner, timeout=timeout, trace_path=trace_path)
        self._allow_write = bool(allow_write)
        self._write_blocked = False
        self._call_lock = threading.RLock()
        self._project = Path(project).resolve()
        if self._project.suffix.lower() == ".ailuproject":
            self._project = self._project.parent
        self._assets = {}
        self._schemas = {}
        self._entered = False
        self._rpc_count = 0

    def __enter__(self):
        self._transport.__enter__()
        try:
            state = self.Call("editor.get_state")
            if Path(state["project_path"]).resolve() != self._project:
                raise ValueError("Editor project does not match the requested project")
        except BaseException:
            self._transport.Close()
            raise
        self._entered = True
        return self

    def __exit__(self, exc_type, exc, traceback):
        self._entered = False
        self._transport.Close()

    def Call(self, method, arguments=None):
        with self._call_lock:
            return self._Call(method, arguments)

    def _Call(self, method, arguments=None):
        tool = self._transport.tools.get(method)
        if tool is None:
            raise ValueError(f"Tool is not available: {method}")
        is_write = not tool.get("annotations", {}).get("readOnlyHint", False)
        if is_write and not self._allow_write:
            raise PermissionError(f"Explicit allow_write=True is required for {method}")
        if is_write and self._write_blocked:
            raise PermissionError("A previous write may be incomplete; inspect and recover the Editor state before reconnecting")
        arguments = _JsonValue(arguments or {})
        self._rpc_count += 1
        try:
            return self._transport.Call(method, arguments)
        except McpError as error:
            details = error.details if isinstance(error.details, dict) else {}
            incomplete = (details.get("state_restored") is False or bool(details.get("rollback_failures")) or
                          bool(details.get("asset_rollback_failures")) or
                          any(isinstance(asset, dict) and asset.get("rollback") in ("incomplete", "check_failures")
                              for asset in (details.get("assets") if isinstance(details.get("assets"), list) else [])))
            if is_write and (incomplete or error.code in ("timeout", "transport_timeout", "transport_error",
                                                          "editor_not_connected", "protocol_error", "session_changed", "session_invalid")):
                self._write_blocked = True
            raise
        except BaseException:
            if is_write:
                self._write_blocked = True  # The request may have reached the Editor.
            raise
        finally:
            if is_write:
                self.Refresh()

    def Capabilities(self, domain=None):
        return {name: copy.deepcopy(tool) for name, tool in self._transport.tools.items()
                if domain is None or name.startswith(domain + ".")}

    def Refresh(self):
        """Discard cached asset identities and type schemas after external changes."""
        self._assets.clear()
        self._schemas.clear()

    def ResolveAsset(self, uri, expected_type):
        uri = _Uri(uri)
        if not expected_type:
            raise ValueError("An exact asset type is required")
        key = (uri, expected_type)
        if key not in self._assets:
            item = self.Call("asset.inspect", {"asset_path": uri})
            if item.get("path") != uri or item.get("type") != expected_type:
                raise ValueError(f"Asset path or type mismatch: {uri}, expected {expected_type}, got {item.get('type')}")
            _Guid(item["asset_guid"])
            self._assets[key] = item
        return copy.deepcopy(self._assets[key])

    def Schema(self, type_name):
        if type_name not in self._schemas:
            self._schemas[type_name] = self.Call("reflection.get_type_schema", {"type_name": type_name})
        return copy.deepcopy(self._schemas[type_name])

    def Scene(self):
        return Scene(self)

    def Assets(self):
        """Derived semantic catalog; AssetSystem remains authoritative."""
        from .catalog import Catalog
        if not hasattr(self, "_catalog"):
            self._catalog = Catalog(self)
        return self._catalog

    def Kit(self):
        """Install the bundled, versioned gameplay scripts through the asset owner."""
        from .kit import GameplayKit
        return GameplayKit(self)

    def AssetPreviews(self):
        """Explicit bounded previews; no automatic full-catalog GPU loading."""
        from .previews import AssetPreviews
        return AssetPreviews(self, self.Assets())

    def UI(self):
        """Compile and edit ordinary WidgetAssets through native authoring owners."""
        from .ui import WidgetBuilder
        return WidgetBuilder(self)

    def Visuals(self):
        """Preview scoped existing light/camera fields; no renderer configuration layer."""
        from .visuals import Visuals
        return Visuals(self)

    def Playtest(self):
        """Run deterministic fixed-step playtest specifications over Editor Automation."""
        from .playtest import PlaytestRunner
        return PlaytestRunner(self)

    def ImportMesh(self, source_uri, destination_uri):
        """Import project-local glTF through AssetEditor into an explicitly new directory."""
        return self.Call("asset.import_mesh", {"source_path": _Uri(source_uri, writable=True),
                                               "destination_dir": _Uri(destination_uri, writable=True)})

    def ScriptCreate(self, uri, source):
        _Uri(uri, writable=True)
        if not uri.endswith((".alasset", ".lua")) or not isinstance(source, str) or not source:
            raise ValueError("A script URI and nonempty source are required")
        return self.Call("asset.create", {"kind": "script", "asset_path": uri, "source": source})

    def ScriptUpdate(self, uri, source, expected_hash, *, expected_asset_guid):
        """Validate and CAS-save through the owner; queued reload is not a first-frame observation."""
        _Uri(uri, writable=True)
        if not isinstance(source, str) or len(source.encode("utf-8")) > 4 * 1024 * 1024:
            raise ValueError("Script source must be a UTF-8 string of at most 4 MiB")
        if not isinstance(expected_hash, str) or not re.fullmatch(r"[0-9a-f]{16}", expected_hash):
            raise ValueError("Use the exact 16-character source hash returned by ScriptStatus or the previous write")
        return self.Call("asset.write_script", {"asset_path": uri, "source": source, "expected_hash": expected_hash,
                                                "expected_asset_guid": _Guid(expected_asset_guid), "validate": True})

    def ScriptValidate(self, uri, source=None):
        """Compile without executing a chunk. This does not prove initialization or live adoption."""
        arguments = {"asset_path": _Uri(uri)}
        if source is not None:
            if not isinstance(source, str) or len(source.encode("utf-8")) > 4 * 1024 * 1024:
                raise ValueError("Script source must be a UTF-8 string of at most 4 MiB")
            arguments["source"] = source
        return self.Call("script.validate", arguments)

    def ScriptStatus(self, uri):
        """Read the owner source/prototype/instance state; use telemetry to prove effective execution."""
        return self.Call("script.status", {"asset_path": _Uri(uri)})

    def RecipePreview(self, recipe):
        _CheckRecipe(recipe)
        return self.Call("game.recipe.preview", {"recipe": recipe})

    def RecipeApply(self, recipe, *, scene_guid, expected_scene_revision):
        _CheckRecipe(recipe)
        _CheckRevision(expected_scene_revision)
        _CheckScene(self, scene_guid, expected_scene_revision)
        return self.Call("game.recipe.apply", {"recipe": recipe, "expected_scene_guid": _Guid(scene_guid),
                                                "expected_scene_revision": expected_scene_revision})

    def Capture(self, *, view="scene", output, camera_guid=None, width=0, height=0, timeout=60):
        if view not in ("scene", "game", "camera") or (view == "camera") != (camera_guid is not None):
            raise ValueError("Camera GUID is required only for camera view")
        if any(type(n) is not int or n != 0 and not 8 <= n <= 4095 for n in (width, height)):
            raise ValueError("Capture dimensions must be 0 or 8..4095")
        if not math.isfinite(timeout) or timeout <= 0:
            raise ValueError("Capture timeout must be positive")
        args = {"view_kind": view, "width": width, "height": height, "format": "png", "include_ui": False}
        if camera_guid is not None:
            args["camera_guid"] = _Guid(camera_guid)
        queued = self.Call("render.capture_view", args)
        capture_id = queued["capture_id"]
        deadline = time.monotonic() + timeout
        try:
            while time.monotonic() < deadline:
                status = self.Call("render.capture_view_status", {"capture_id": capture_id})
                if status["state"] == "completed":
                    break
                if status["state"] in ("failed", "cancelled"):
                    raise RuntimeError(f"Capture failed: {status}")
                time.sleep(min(0.5, max(0, deadline - time.monotonic())))
            else:
                raise TimeoutError(f"Capture {capture_id} did not complete")
        except BaseException:
            try:
                self.Call("render.capture_view_cancel", {"capture_id": capture_id})
            except Exception:
                pass
            raise
        # MCP moves image_base64 into an image content block.
        self._rpc_count += 1
        result = self._transport.CallRaw("render.capture_view_read", {"capture_id": capture_id, "max_bytes": 8388608})
        if result.get("isError"):
            structured = result.get("structuredContent") or {}
            error = structured.get("error") or {}
            raise McpError(error.get("code", "tool_error"), error.get("message", "Capture read failed"),
                           error.get("details"), structured.get("request_id"), result)
        images = [part for part in result.get("content", []) if part.get("type") == "image" and part.get("mimeType") == "image/png"]
        if len(images) != 1:
            raise RuntimeError(f"Capture did not return a PNG: {result.get('structuredContent')}")
        data = base64.b64decode(images[0]["data"], validate=True)
        if not data.startswith(b"\x89PNG\r\n\x1a\n"):
            raise ValueError("Invalid PNG capture")
        path = Path(output)
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as file:
            file.write(data)
        return dict(result.get("structuredContent") or {}, output=str(path.resolve()))

    call = Call
    assets = Assets
    ui = UI
    visuals = Visuals
    playtest = Playtest
    asset_previews = AssetPreviews
    import_mesh = ImportMesh
    capabilities = Capabilities
    scene = Scene
    capture = Capture


def _CheckRevision(revision):
    if type(revision) is not int or revision < 0:
        raise ValueError("A nonnegative scene edit revision is required")


def _CheckScene(game, guid, revision):
    state = game.Call("editor.get_state")
    if state.get("editor_mode") != "edit" or state.get("scene_guid") != _Guid(guid) or state.get("scene_edit_revision") != revision:
        raise ValueError("Active scene identity, edit mode or revision changed; build a new plan")


def _CheckRecipe(recipe):
    if not isinstance(recipe, dict) or not re.fullmatch(r"[A-Za-z0-9_.-]{1,64}", recipe.get("id", "")):
        raise ValueError("Recipe requires a bounded identifier")
    assets = recipe.get("assets", [])
    scripts = recipe.get("scripts", [])
    entities = recipe.get("entities", [])
    if not all(isinstance(items, list) for items in (assets, scripts, entities)):
        raise ValueError("Recipe assets, scripts and entities must be arrays")
    if len(assets) + len(scripts) > 64 or len(entities) + int("camera" in recipe) > 256:
        raise ValueError("Recipe exceeds 64 assets or 256 entities; use explicit independent transactions")
    for asset in assets + scripts:
        _Uri(asset["path"], writable=True)
        if "source_path" in asset:
            _Uri(asset["source_path"], writable=True)
    for ref in recipe.get("asset_refs", []):
        if "path" in ref:
            _Uri(ref["path"])
    _JsonValue(recipe)


def connect(*, project, runner, allow_write=False, timeout=60, trace_path=None):
    return Game(project, runner, allow_write=allow_write, timeout=timeout, trace_path=trace_path)

class Scene:
    def __init__(self, game):
        self._game = game
        self._guid = None
        self._revision = None
        self.Refresh()

    def Refresh(self):
        state = self._game.Call("editor.get_state")
        if state.get("editor_mode") != "edit":
            raise ValueError("Scene authoring requires Edit mode")
        guid = _Guid(state.get("scene_guid"))
        if self._guid is not None and self._guid != guid:
            raise ValueError("The active Scene changed; create a new Scene handle")
        _CheckRevision(state.get("scene_edit_revision"))
        self._guid, self._revision = guid, state["scene_edit_revision"]
        return state

    @property
    def guid(self):
        return self._guid

    @property
    def revision(self):
        return self._revision

    def Query(self, **filters):
        result = self._game.Call("scene.query_entities", filters)
        if result.get("scene_guid") != self._guid:
            raise ValueError("The active Scene changed")
        return result

    def Inspect(self, entity_guid, **options):
        result = self._game.Call("scene.inspect_entity", dict(options, entity_guid=_Guid(entity_guid)))
        if result.get("scene_guid") != self._guid:
            raise ValueError("The active Scene changed")
        return result

    def Plan(self):
        # Require an explicit refresh after external edits.
        _CheckScene(self._game, self._guid, self._revision)
        return Plan(self, self._guid, self._revision)

    def Layout(self, catalog=None):
        """Build an ordinary transaction with explicit ground geometry checks."""
        from .placement import Placement
        return Placement(self, catalog if catalog is not None else self._game.Assets())

    def Save(self):
        _CheckScene(self._game, self._guid, self._revision)
        return self._game.Call("scene.save", {"expected_scene_guid": self._guid,
                                              "expected_scene_revision": self._revision})

    query = Query
    inspect = Inspect
    layout = Layout
    plan = Plan
    save = Save
    refresh = Refresh


class Plan:
    def __init__(self, scene, guid, revision):
        self._scene = scene
        self._guid = guid
        self._revision = revision
        self._operations = []
        self._ids = {}
        self._reserved_guids = set()
        self._parents = {}
        self._components = {}
        self._applied = False

    def _Add(self, operation, arguments, temporary_id=None):
        if self._applied:
            raise ValueError("This plan has already been submitted")
        if len(self._operations) >= 8192:
            raise ValueError("Plan exceeds 8192 operations; use explicit independent transactions")
        entry = {"operation": operation, "arguments": _JsonValue(arguments)}
        if temporary_id is not None:
            entry["temporary_id"] = temporary_id
        self._operations.append(entry)

    def _Ref(self, value):
        if isinstance(value, str) and value.startswith("$"):
            if value[1:] not in self._ids:
                raise ValueError(f"Unknown local entity reference {value}")
            return value
        return _Guid(value)

    def CreateEntity(self, name, local_id=None):
        if not isinstance(name, str) or not name or len(name.encode("utf-8")) > 256:
            raise ValueError("Entity name must be 1..256 UTF-8 bytes")
        if len(self._reserved_guids) >= 256:
            raise ValueError("Plan exceeds 256 entities; use explicit independent transactions")
        local_id = local_id or f"entity_{len(self._ids)}"
        if not isinstance(local_id, str) or not re.fullmatch(r"[A-Za-z0-9_.-]{1,64}", local_id) or local_id in self._ids:
            raise ValueError("Local entity ID must be unique and contain 1..64 identifier characters")
        guid = str(uuid.uuid4())
        if guid in self._reserved_guids:
            raise ValueError("Generated entity GUID is already reserved")
        self._Add("scene.create_entity", {"name": name, "requested_guid": guid}, local_id)
        self._ids[local_id] = guid
        self._reserved_guids.add(guid)
        self._components["$" + local_id] = set()
        return "$" + local_id

    def AddComponent(self, entity, component_type):
        entity = self._Ref(entity)
        if not isinstance(component_type, str) or not component_type:
            raise ValueError("Component type is required")
        known = self._components.get(entity)
        if known is not None and component_type in known:
            raise ValueError(f"Duplicate component {component_type} on {entity}")
        self._Add("scene.add_component", {"entity_guid": entity, "component_type": component_type})
        if known is not None:
            known.add(component_type)
        return self

    def SetProperty(self, entity, component_type, property_path, value):
        entity = self._Ref(entity)
        if not component_type or not property_path:
            raise ValueError("Component type and property path are required")
        target = {"scene_guid": self._guid, "entity_guid": entity, "component_type": component_type}
        self._Add("scene.set_property", {"target": target, "property_path": property_path, "value": value})
        return self

    def SetParent(self, child, parent=None):
        child = self._Ref(child)
        parent = self._Ref(parent) if parent is not None else None
        cursor = parent
        while cursor is not None:
            if cursor == child:
                raise ValueError("Parent chain contains a cycle")
            cursor = self._parents.get(cursor)
        args = {"entity_guid": child}
        if parent is not None:
            args["new_parent_guid"] = parent
        self._Add("scene.reparent_entity", args)
        self._parents[child] = parent
        return self

    def Spawn(self, name, *, mesh=None, materials=None, position=(0, 0, 0), rotation=(0, 0, 0, 1),
              scale=(1, 1, 1), parent=None, local_id=None):
        position = _Vector(position, 3)
        rotation = _Vector(rotation, 4)
        scale = _Vector(scale, 3, positive=True)
        if not math.isclose(sum(x * x for x in rotation), 1, abs_tol=1e-4):
            raise ValueError("Rotation must be a unit xyzw quaternion")
        mesh_guid = self._scene._game.ResolveAsset(mesh, "Ailu.Render.Mesh")["asset_guid"] if mesh is not None else None
        material_guids = None
        if materials is not None:
            if mesh_guid is None or not isinstance(materials, (list, tuple)):
                raise ValueError("Materials require a mesh and a list of material URIs")
            material_guids = [self._scene._game.ResolveAsset(uri, "Ailu.Render.Material")["asset_guid"] for uri in materials]
        if parent is not None:
            self._Ref(parent)
        # Transform values are local to the parent. Reparent before writing them because the owner preserves world space.
        entity = self.CreateEntity(name, local_id)
        if parent is not None:
            self.SetParent(entity, parent)
        for path, value in (("_local_transform._position", position), ("_local_transform._rotation", rotation),
                            ("_local_transform._scale", scale)):
            self.SetProperty(entity, "Ailu.ECS.TransformComponent", path, value)
        if mesh_guid is not None:
            self.AddComponent(entity, "Ailu.ECS.StaticMeshComponent")
            if material_guids:
                self.SetProperty(entity, "Ailu.ECS.StaticMeshComponent", "_material_guids", material_guids)
            self.SetProperty(entity, "Ailu.ECS.StaticMeshComponent", "_mesh_guid", mesh_guid)
            if material_guids == []:
                self.SetProperty(entity, "Ailu.ECS.StaticMeshComponent", "_material_guids", [])
        return entity

    def InstantiatePrefab(self, prefab_uri, requested_guids, expected_prefab_revision):
        if not isinstance(requested_guids, (list, tuple)) or not requested_guids:
            raise ValueError("Prefab instantiation requires a nonempty list of member GUIDs")
        if len(requested_guids) > 256 - len(self._reserved_guids):
            raise ValueError("Plan exceeds 256 entities; use explicit independent transactions")
        guids = [_Guid(guid) for guid in requested_guids]
        if (len(set(guids)) != len(guids) or self._reserved_guids.intersection(guids) or
                type(expected_prefab_revision) is not int or expected_prefab_revision <= 0):
            raise ValueError("Prefab instantiation requires unique member GUIDs and a source revision")
        prefab = self._scene._game.ResolveAsset(prefab_uri, "Ailu.PrefabAssetDocument")
        self._Add("scene.instantiate_prefab", {"prefab_guid": prefab["asset_guid"], "requested_guids": guids,
                                               "expected_prefab_revision": expected_prefab_revision})
        self._reserved_guids.update(guids)
        return guids[0]

    def _Arguments(self):
        if not self._operations:
            raise ValueError("A transaction requires at least one operation")
        return {"operations": copy.deepcopy(self._operations), "expected_scene_guid": self._guid,
                "expected_scene_revision": self._revision}

    def Preview(self):
        _CheckScene(self._scene._game, self._guid, self._revision)
        return self._scene._game.Call("editor.preview_transaction", self._Arguments())

    def Apply(self):
        if self._applied:
            raise ValueError("This plan has already been submitted")
        _CheckScene(self._scene._game, self._guid, self._revision)
        arguments = self._Arguments()
        # Even a timeout can have committed. A submitted plan must never be replayed.
        self._applied = True
        result = self._scene._game.Call("editor.apply_transaction", arguments)
        state = self._scene._game.Call("editor.get_state")
        if state.get("scene_guid") != self._guid or state.get("editor_mode") != "edit" or \
                state.get("scene_edit_revision") not in (self._revision, self._revision + 1):
            raise RuntimeError("Scene changed after transaction; inspect it before saving")
        self._scene._revision = state["scene_edit_revision"]
        return {"result": result, "entity_guids": dict(self._ids), "scene_guid": self._guid,
                "scene_revision": self._scene.revision}

    create_entity = CreateEntity
    add_component = AddComponent
    set_property = SetProperty
    set_parent = SetParent
    spawn = Spawn
    instantiate_prefab = InstantiatePrefab
    preview = Preview
    apply = Apply
