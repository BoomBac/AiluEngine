"""Reversible scene-local visual recipes using ordinary Automation transactions."""
from dataclasses import dataclass
import copy
import math

from .sdk import _CheckScene, _Guid

kLight = "Ailu.ECS.LightComponent"
kTransform = "Ailu.ECS.TransformComponent"
kCamera = "Ailu.ECS.CCamera"
kRotation = "_local_transform._rotation"
kProjection = "_camera._type"
kIntensity = "_light._intensity"
kLightFields = ("_type", "_light._light_color", "_light._use_color_temperature", kIntensity,
                 "_light._intensity_unit", "_shadow._is_cast_shadow")
kDiagnostics = (
    "Sky and IBL have no writable Automation descriptor; existing environment remains unchanged.",
    "AO and fog are not controlled by this recipe.",
    "Bloom and tone mapping are unchanged; camera exposure and auto-exposure settings are preserved.",
    "Project quality settings are unchanged.",
)
# Lux is converted to radiometric intensity by the existing light owner.
kPresets = {
    "stylized-outdoor": {"color": [1.0, 0.91, 0.76, 1.0], "lux": 3000.0, "tilt": 40.0, "turn": -30.0},
    "cozy-interior": {"color": [1.0, 0.72, 0.46, 1.0], "lux": 1800.0, "tilt": 58.0, "turn": 35.0},
    "2d-unlit": {},
}


def _RotationForLight(tilt, turn):
    # Compose yaw around world Y and tilt around local X, in xyzw order.
    x = math.radians(tilt) / 2
    y = math.radians(turn) / 2
    return [math.cos(y) * math.sin(x), math.sin(y) * math.cos(x),
            -math.sin(y) * math.sin(x), math.cos(y) * math.cos(x)]


def _Properties(scene, guid, requested):
    result = scene.Inspect(guid, components=[{"type": kind, "property_paths": list(paths)}
                                            for kind, paths in requested.items()])
    components = {entry["type"]: entry.get("properties", {}) for entry in result.get("components", [])}
    for kind, paths in requested.items():
        if kind not in components or any(path not in components[kind] for path in paths):
            raise ValueError(f"Entity {guid} lacks readable fields for {kind}")
    return result, {kind: {path: components[kind][path] for path in paths} for kind, paths in requested.items()}


def _LightProperties(scene, guid):
    return _Properties(scene, guid, {kLight: kLightFields, kTransform: (kRotation,)})


@dataclass
class VisualPlan:
    """A reviewed ordinary scene transaction and its affected fields."""
    name: str | None
    scene: object
    transaction: object
    affected_fields: list
    diagnostics: tuple
    preview: object
    _state: dict
    _original: dict
    _applied: bool = False


class Visuals:
    """Keep the returned JSON-compatible state for switching and restoration."""

    def __init__(self, game):
        self._game = game

    def Names(self):
        return tuple(kPresets)

    def Create(self, scene):
        """Create one inactive, scene-local sun. The returned receipt owns its fields."""
        plan = scene.Plan()
        sun = plan.CreateEntity("Visual Toolkit Sun", "visual_sun")
        plan.AddComponent(sun, kLight)
        for path, value in (("_type", "kDirectional"), ("_light._intensity_unit", "kLux"), (kIntensity, 0.0)):
            plan.SetProperty(sun, kLight, path, value)
        result = plan.Apply()
        return self.Capture(scene, result["entity_guids"]["visual_sun"])

    def Capture(self, scene, light_guid):
        """Explicitly adopt a caller-owned inactive directional light for this session."""
        _CheckScene(self._game, scene.guid, scene.revision)
        guid = _Guid(light_guid)
        info, fields = _LightProperties(scene, guid)
        light = fields[kLight]
        color = light["_light._light_color"]
        if light["_type"] != "kDirectional" or light[kIntensity] != 0:
            raise ValueError("Visual recipes require a caller-owned, zero-intensity directional light")
        if not isinstance(color, dict) or len(color.get("value", [])) != 4 or color["value"][3] != 1:
            raise ValueError("The light color must have alpha 1 for reversible authoring")
        return {"version": 1, "scene_guid": scene.guid, "scene_revision": scene.revision, "preset": None,
                "light_guid": guid, "light_name": info.get("name"), "light_before": copy.deepcopy(fields),
                "light_current": fields, "camera_guid": None, "camera_before": None, "camera_current": None}

    def Preview(self, name, scene, *, state, camera_guid=None):
        if name not in kPresets:
            raise ValueError(f"Unknown visual preset {name!r}")
        if name == "2d-unlit" and camera_guid is None:
            raise ValueError("2d-unlit requires an explicit camera GUID")
        if name != "2d-unlit" and camera_guid is not None:
            raise ValueError("3D recipes use the existing camera without modifying it")
        return self._Build(name, scene, state, camera_guid)

    def PreviewRestore(self, scene, state):
        return self._Build(None, scene, state, None)

    def _CheckReceipt(self, scene, state):
        if not isinstance(state, dict) or state.get("version") != 1:
            raise ValueError("Invalid visual state receipt")
        if state.get("scene_guid") != scene.guid or state.get("scene_revision") != scene.revision:
            raise ValueError("Visual state belongs to a different scene revision; inspect changes before proceeding")
        if state.get("preset") not in (*kPresets, None):
            raise ValueError("Invalid visual preset in receipt")
        guid = _Guid(state["light_guid"])
        info, fields = _LightProperties(scene, guid)
        if info.get("name") != state.get("light_name") or fields != state.get("light_current"):
            raise ValueError("Owned light was manually modified; visual state conflicts")
        if state.get("camera_guid"):
            _, fields = _Properties(scene, _Guid(state["camera_guid"]), {kCamera: (kProjection,)})
            if fields[kCamera][kProjection] != state.get("camera_current"):
                raise ValueError("Camera projection was manually modified; visual state conflicts")
            if state.get("camera_before") not in (0, 1):
                raise ValueError("Invalid original camera projection")

    def _Build(self, name, scene, state, camera_guid):
        _CheckScene(self._game, scene.guid, scene.revision)
        self._CheckReceipt(scene, state)
        current = copy.deepcopy(state)
        if camera_guid is not None:
            camera_guid = _Guid(camera_guid)
        plan = scene.Plan()
        affected = []

        def SetField(guid, kind, path, value):
            plan.SetProperty(guid, kind, path, value)
            affected.append({"entity": guid, "component": kind, "property": path, "value": copy.deepcopy(value)})

        # A camera projection is restored before switching to another target or a 3D recipe.
        old_camera = current.get("camera_guid")
        if old_camera and (name != "2d-unlit" or old_camera != camera_guid):
            if current["camera_current"] != current["camera_before"]:
                SetField(old_camera, kCamera, kProjection, current["camera_before"])
            current.update(camera_guid=None, camera_before=None, camera_current=None)

        if name == "2d-unlit":
            if not current.get("camera_guid"):
                _, fields = _Properties(scene, camera_guid, {kCamera: (kProjection,)})
                projection = fields[kCamera][kProjection]
                if projection not in (0, 1):
                    raise ValueError("Unsupported camera projection")
                current.update(camera_guid=camera_guid, camera_before=projection, camera_current=projection)
            if current["camera_current"] != 0:
                SetField(camera_guid, kCamera, kProjection, 0)
                current["camera_current"] = 0

        if name != current.get("preset"):
            if name in ("stylized-outdoor", "cozy-interior"):
                preset = kPresets[name]
                desired = {
                    "_type": "kDirectional", "_light._light_color": {"type": "color", "space": "srgb", "value": preset["color"]},
                    "_light._use_color_temperature": False, "_light._intensity_unit": "kLux",
                    kIntensity: preset["lux"], "_shadow._is_cast_shadow": True,
                }
                rotation = _RotationForLight(preset["tilt"], preset["turn"])
            else:
                desired = current["light_before"][kLight]
                rotation = current["light_before"][kTransform][kRotation]
            for path, value in desired.items():
                if current["light_current"][kLight][path] != value:
                    SetField(current["light_guid"], kLight, path, value)
            if current["light_current"][kTransform][kRotation] != rotation:
                SetField(current["light_guid"], kTransform, kRotation, rotation)

        current["preset"] = name
        preview = plan.Preview() if affected else {"no_change": True}
        return VisualPlan(name, scene, plan if affected else None, affected, kDiagnostics, preview, current, copy.deepcopy(state))

    def Apply(self, change):
        if not isinstance(change, VisualPlan) or change._applied:
            raise ValueError("Visual plan is invalid or already submitted")
        scene = change.scene
        _CheckScene(self._game, change._state["scene_guid"], change._state["scene_revision"])
        # Recheck the owned fields even for no-change plans.
        self._CheckReceipt(scene, change._original)
        camera_guid = change._state.get("camera_guid")
        if camera_guid and camera_guid != change._original.get("camera_guid"):
            _, fields = _Properties(scene, camera_guid, {kCamera: (kProjection,)})
            if fields[kCamera][kProjection] != change._state["camera_before"]:
                raise ValueError("Camera projection was manually modified after preview")
        change._applied = True
        state = copy.deepcopy(change._state)
        if change.transaction is not None:
            change.transaction.Apply()
            state["scene_revision"] = scene.revision
        _, state["light_current"] = _LightProperties(scene, state["light_guid"])
        return state

    def Restore(self, scene, state):
        """Use PreviewRestore first when reviewing restoration is desired."""
        return self.Apply(self.PreviewRestore(scene, state))
