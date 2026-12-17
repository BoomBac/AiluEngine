"""Deterministic fixed-step playtest specification, runner and diagnostics."""
import base64
from copy import deepcopy
import hashlib
import json
import math
from pathlib import Path
import re
import time
import uuid

from .sdk import _Guid, _JsonValue, _Uri
from .transport import McpError

kMaxSpecBytes = 4 * 1024 * 1024
kMaxSteps = 36000
kMinFixedDelta = 0.0001
kMaxFixedDelta = 0.1
kMaxWallTimeout = 600.0
kMaxActions = 32
kMaxInputs = 1024
kMaxCheckpoints = 128
kMaxAssertions = 128
kMaxUiInteractions = 16
kMaxEntitiesPerSnapshot = 128
kMaxEventsPerSnapshot = 128
kMaxItemsPerDomain = 128
kMaxElementsPerSnapshot = 1024
kMaxCaptureDim = 4095
kMaxCaptureBytes = 8388608

kValidDomains = ("physics", "animation", "ui")
kValidActionTypes = ("button", "axis1d", "axis2d", "axis3d")
kValidUiActions = ("pointer_click", "focus", "submit", "cancel", "navigate")
kValidDirections = ("previous", "next", "up", "down", "left", "right")
kValidViews = ("game", "scene", "camera")

kNativeSimpleAsserts = {"entity_exists", "position_near", "value_within", "event_occurred", "scene_error_count"}
kNativeUiAsserts = {"ui_widget_visible", "ui_text_equals", "ui_value_near", "ui_focus", "ui_layout_valid", "ui_event_occurred"}
kNativeDomainPrefixes = ("physics_", "animation_")
kSdkAsserts = {
    "entity_position",
    "entity_moved",
    "entity_count",
    "event_count",
    "event_payload",
    "event_sequence",
    "ui_text",
    "ui_value",
    "ui_visible",
    "ui_element_reachable",
    "state_hash_equals",
    "telemetry_unchanged_since",
}

kIdPattern = re.compile(r"[A-Za-z0-9_.-]{1,64}\Z")
kHashPattern = re.compile(r"[0-9a-f]{16}\Z")

kTopFields = {
    "version",
    "id",
    "name",
    "project",
    "scene",
    "seed",
    "fixed_delta",
    "max_steps",
    "wall_timeout",
    "expected_scene_revision",
    "expected_scripts",
    "observe_domains",
    "activate_game_view",
    "capture_on_failure",
    "actions",
    "inputs",
    "checkpoints",
}
kCheckpointFields = {"id", "step", "ui_interactions", "snapshot", "assert", "capture"}
kSnapshotFields = {"entity_names", "entity_guids", "domains", "max_entities", "max_events", "max_items", "max_elements"}


class PlaytestValidationError(ValueError):
    """Raised when a playtest JSON specification violates schema or budget constraints."""


def _CheckDict(value, allowed, label):
    if not isinstance(value, dict):
        raise PlaytestValidationError(f"{label} must be an object")
    unknown = set(value) - allowed
    if unknown:
        raise PlaytestValidationError(f"{label} has unknown fields: {sorted(unknown)}")


def _CheckInt(value, minimum, maximum, label):
    if type(value) is not int or value < minimum or value > maximum:
        raise PlaytestValidationError(f"{label} must be an integer in [{minimum}, {maximum}]")
    return value


def _CheckNumber(value, minimum, maximum, label, *, exclusive_min=False):
    if type(value) not in (int, float) or not math.isfinite(value):
        raise PlaytestValidationError(f"{label} must be a finite number")
    if (value <= minimum if exclusive_min else value < minimum) or value > maximum:
        raise PlaytestValidationError(f"{label} out of allowed range")
    return float(value)


def _CheckBool(value, label):
    if type(value) is not bool:
        raise PlaytestValidationError(f"{label} must be a boolean")
    return value


def _CheckString(value, label, *, pattern=None, max_len=256):
    if not isinstance(value, str) or not value or len(value.encode("utf-8")) > max_len:
        raise PlaytestValidationError(f"{label} must be a nonempty string")
    if pattern is not None and not pattern.fullmatch(value):
        raise PlaytestValidationError(f"{label} format is invalid: {value}")
    return value


def _CheckInputValue(value, expected_type, label):
    _CheckDict(value, {"type", "value"}, label)
    vtype = value.get("type")
    if vtype != expected_type:
        raise PlaytestValidationError(f"{label}.type={vtype!r} does not match action type {expected_type!r}")
    payload = value.get("value")
    if expected_type == "button":
        _CheckBool(payload, f"{label}.value")
    elif expected_type == "axis1d":
        _CheckNumber(payload, -1e6, 1e6, f"{label}.value")
    else:
        dim = 2 if expected_type == "axis2d" else 3
        if not isinstance(payload, list) or len(payload) != dim:
            raise PlaytestValidationError(f"{label}.value must have {dim} numbers")
        for idx, item in enumerate(payload):
            _CheckNumber(item, -1e6, 1e6, f"{label}.value[{idx}]")


def _AssertionType(assertion):
    if not isinstance(assertion, dict):
        raise PlaytestValidationError("Assertion must be an object")
    kind = assertion.get("kind")
    atype = assertion.get("type")
    if kind is not None and atype is not None and kind != atype:
        raise PlaytestValidationError("Assertion 'kind' and 'type' disagree")
    resolved = atype if atype is not None else kind
    if not isinstance(resolved, str) or not resolved:
        raise PlaytestValidationError("Assertion requires 'kind' or 'type'")
    return resolved


def _IsNativeAssertion(atype):
    return atype in kNativeSimpleAsserts or atype in kNativeUiAsserts or atype.startswith(kNativeDomainPrefixes)


def _ValidateAssertion(assertion, checkpoint_ids, label):
    atype = _AssertionType(assertion)
    if _IsNativeAssertion(atype):
        return
    if atype not in kSdkAsserts:
        raise PlaytestValidationError(f"{label}: unsupported assertion kind/type {atype!r}")
    if atype in ("entity_position", "entity_moved", "entity_count"):
        if atype == "entity_count":
            if not any(k in assertion for k in ("name", "name_prefix")):
                raise PlaytestValidationError(f"{label}: entity_count requires 'name' or 'name_prefix'")
        elif "entity" not in assertion and "entity_guid" not in assertion:
            raise PlaytestValidationError(f"{label}: {atype} requires 'entity' or 'entity_guid'")
        if atype == "entity_position":
            expected = assertion.get("expected")
            if not isinstance(expected, list) or len(expected) != 3:
                raise PlaytestValidationError(f"{label}: entity_position requires 3D 'expected'")
            for idx, item in enumerate(expected):
                _CheckNumber(item, -1e9, 1e9, f"{label}.expected[{idx}]")
            _CheckNumber(assertion.get("tolerance", 0.01), 0.0, 1e6, f"{label}.tolerance")
        if atype == "entity_moved":
            if "from_checkpoint" in assertion and assertion["from_checkpoint"] not in checkpoint_ids:
                raise PlaytestValidationError(f"{label}: unknown prior checkpoint {assertion['from_checkpoint']!r}")
            _CheckNumber(assertion.get("min_delta", 0.01), 0.0, 1e9, f"{label}.min_delta", exclusive_min=True)
    elif atype in ("event_count", "event_payload"):
        if not any(k in assertion for k in ("event", "event_type")):
            raise PlaytestValidationError(f"{label}: {atype} requires 'event' or 'event_type'")
        if atype == "event_payload":
            fields = assertion.get("fields")
            if not isinstance(fields, dict) or not fields:
                raise PlaytestValidationError(f"{label}: event_payload requires nonempty 'fields'")
            occ = assertion.get("occurrence", "last")
            if occ not in ("last", "first", "any") and type(occ) is not int:
                raise PlaytestValidationError(f"{label}: invalid occurrence {occ!r}")
    elif atype == "event_sequence":
        events = assertion.get("events")
        if not isinstance(events, list) or not events or len(events) > 64:
            raise PlaytestValidationError(f"{label}: event_sequence requires 1..64 events")
    elif atype in ("ui_text", "ui_value", "ui_visible", "ui_element_reachable"):
        if not assertion.get("widget_asset"):
            raise PlaytestValidationError(f"{label}: {atype} requires 'widget_asset'")
        if atype != "ui_visible" and not any(k in assertion for k in ("element_name", "element_guid")):
            raise PlaytestValidationError(f"{label}: {atype} requires 'element_name' or 'element_guid'")
        if atype == "ui_text" and not isinstance(assertion.get("equals"), str):
            raise PlaytestValidationError(f"{label}: ui_text requires string 'equals'")
        if atype in ("ui_visible", "ui_element_reachable"):
            _CheckBool(assertion.get("expected", True), f"{label}.expected")
    elif atype in ("state_hash_equals", "telemetry_unchanged_since"):
        if "checkpoint" in assertion:
            if assertion["checkpoint"] not in checkpoint_ids:
                raise PlaytestValidationError(f"{label}: unknown prior checkpoint {assertion['checkpoint']!r}")
        elif atype == "telemetry_unchanged_since" or "expected" not in assertion:
            raise PlaytestValidationError(f"{label}: {atype} requires prior 'checkpoint'")


def _ValidateCapture(capture, used_labels, label):
    if isinstance(capture, str):
        cap = {"label": _CheckString(capture, f"{label}.capture", pattern=kIdPattern), "view": "game", "width": 0, "height": 0}
    elif isinstance(capture, dict):
        _CheckDict(capture, {"label", "view", "camera_guid", "width", "height", "include_ui", "widget_assets"}, f"{label}.capture")
        cap_label = _CheckString(capture.get("label"), f"{label}.capture.label", pattern=kIdPattern)
        view = capture.get("view", "game")
        if view not in kValidViews:
            raise PlaytestValidationError(f"{label}.capture.view must be one of {kValidViews}")
        if (view == "camera") != ("camera_guid" in capture):
            raise PlaytestValidationError(f"{label}.capture camera_guid is required iff view=='camera'")
        if "camera_guid" in capture:
            _Guid(capture["camera_guid"])
        width = _CheckInt(capture.get("width", 0), 0, kMaxCaptureDim, f"{label}.capture.width")
        height = _CheckInt(capture.get("height", 0), 0, kMaxCaptureDim, f"{label}.capture.height")
        if (width != 0 and width < 8) or (height != 0 and height < 8):
            raise PlaytestValidationError(f"{label}.capture dimensions must be 0 or 8..{kMaxCaptureDim}")
        cap = {"label": cap_label, "view": view, "width": width, "height": height}
        if "camera_guid" in capture:
            cap["camera_guid"] = capture["camera_guid"]
        if "include_ui" in capture:
            cap["include_ui"] = _CheckBool(capture["include_ui"], f"{label}.capture.include_ui")
        if "widget_assets" in capture:
            assets = capture["widget_assets"]
            if not isinstance(assets, list) or not assets or len(assets) > 128:
                raise PlaytestValidationError(f"{label}.capture.widget_assets must have 1..128 entries")
            cap["widget_assets"] = [_Uri(u) if isinstance(u, str) and u.startswith(("project://", "engine://")) else _Guid(u) for u in assets]
    else:
        raise PlaytestValidationError(f"{label}.capture must be a string label or object")
    if cap["label"] in used_labels:
        raise PlaytestValidationError(f"Duplicate capture label: {cap['label']!r}")
    used_labels.add(cap["label"])
    return cap


def SpecHash(spec):
    """Return canonical SHA-256 hex digest of a normalized playtest spec."""
    canonical = json.dumps(spec, sort_keys=True, separators=(",", ":"), ensure_ascii=False, allow_nan=False)
    return hashlib.sha256(canonical.encode("utf-8")).hexdigest()


def LoadPlaytestSpec(source):
    """Load a playtest specification from a file path or dict and validate it."""
    if isinstance(source, (str, Path)):
        path = Path(source)
        if not path.is_file():
            raise PlaytestValidationError(f"Playtest spec file does not exist: {path}")
        if path.stat().st_size > kMaxSpecBytes:
            raise PlaytestValidationError(f"Playtest spec exceeds {kMaxSpecBytes} bytes")
        raw = json.loads(path.read_text(encoding="utf-8-sig"))
    elif isinstance(source, dict):
        raw = deepcopy(source)
    else:
        raise PlaytestValidationError("Playtest spec must be a JSON file path or dict")
    return ValidatePlaytestSpec(raw)


def ValidatePlaytestSpec(spec):
    """Validate and normalize a playtest spec dict without calling the Editor."""
    _CheckDict(spec, kTopFields, "spec")
    spec = _JsonValue(spec)
    if _CheckInt(spec.get("version"), 1, 1, "version") != 1:
        raise PlaytestValidationError("Unsupported playtest spec version")
    scene_uri = _Uri(spec.get("scene"))
    seed = _CheckInt(spec.get("seed", 0), 0, (1 << 63) - 1, "seed")
    fixed_delta = _CheckNumber(spec.get("fixed_delta", 1.0 / 60.0), kMinFixedDelta, kMaxFixedDelta, "fixed_delta")
    max_steps = _CheckInt(spec.get("max_steps", 600), 1, kMaxSteps, "max_steps")
    wall_timeout = _CheckNumber(spec.get("wall_timeout", 60.0), 0.0, kMaxWallTimeout, "wall_timeout", exclusive_min=True)

    normalized = {
        "version": 1,
        "scene": scene_uri,
        "seed": seed,
        "fixed_delta": fixed_delta,
        "max_steps": max_steps,
        "wall_timeout": wall_timeout,
        "activate_game_view": _CheckBool(spec.get("activate_game_view", False), "activate_game_view"),
        "capture_on_failure": _CheckBool(spec.get("capture_on_failure", True), "capture_on_failure"),
    }
    if "id" in spec:
        normalized["id"] = _CheckString(spec["id"], "id", pattern=kIdPattern)
    if "name" in spec:
        normalized["name"] = _CheckString(spec["name"], "name", max_len=256)
    if "project" in spec:
        normalized["project"] = _CheckString(spec["project"], "project", max_len=512)
    if "expected_scene_revision" in spec:
        normalized["expected_scene_revision"] = _CheckInt(spec["expected_scene_revision"], 0, (1 << 63) - 1, "expected_scene_revision")

    scripts = spec.get("expected_scripts", [])
    if not isinstance(scripts, list) or len(scripts) > 32:
        raise PlaytestValidationError("expected_scripts must be an array of at most 32 items")
    norm_scripts = []
    for idx, entry in enumerate(scripts):
        _CheckDict(entry, {"uri", "expected_hash"}, f"expected_scripts[{idx}]")
        norm_scripts.append({
            "uri": _Uri(entry.get("uri")),
            "expected_hash": _CheckString(entry.get("expected_hash"), f"expected_scripts[{idx}].expected_hash", pattern=kHashPattern),
        })
    normalized["expected_scripts"] = norm_scripts

    domains = spec.get("observe_domains", [])
    if not isinstance(domains, list) or len(set(domains)) != len(domains) or any(d not in kValidDomains for d in domains):
        raise PlaytestValidationError(f"observe_domains must contain unique values from {kValidDomains}")
    normalized["observe_domains"] = list(domains)

    actions = spec.get("actions", [])
    if not isinstance(actions, list) or len(actions) > kMaxActions:
        raise PlaytestValidationError(f"actions must be an array of at most {kMaxActions} items")
    action_types = {}
    norm_actions = []
    for idx, action in enumerate(actions):
        _CheckDict(action, {"name", "type"}, f"actions[{idx}]")
        name = _CheckString(action.get("name"), f"actions[{idx}].name", max_len=128)
        atype = action.get("type")
        if atype not in kValidActionTypes:
            raise PlaytestValidationError(f"actions[{idx}].type must be one of {kValidActionTypes}")
        if name in action_types:
            raise PlaytestValidationError(f"Duplicate action name: {name!r}")
        action_types[name] = atype
        norm_actions.append({"name": name, "type": atype})
    normalized["actions"] = norm_actions

    inputs = spec.get("inputs", [])
    if not isinstance(inputs, list) or len(inputs) > kMaxInputs:
        raise PlaytestValidationError(f"inputs must be an array of at most {kMaxInputs} items")
    norm_inputs = []
    for idx, item in enumerate(inputs):
        _CheckDict(item, {"step", "name", "action", "value", "hold_steps"}, f"inputs[{idx}]")
        if "name" in item and "action" in item and item["name"] != item["action"]:
            raise PlaytestValidationError(f"inputs[{idx}] 'name' and 'action' disagree")
        action_name = item.get("name", item.get("action"))
        if not isinstance(action_name, str) or action_name not in action_types:
            raise PlaytestValidationError(f"inputs[{idx}] references undeclared action {action_name!r}")
        step = _CheckInt(item.get("step"), 1, max_steps, f"inputs[{idx}].step")
        hold_steps = _CheckInt(item.get("hold_steps", 1), 1, max_steps, f"inputs[{idx}].hold_steps")
        if step + hold_steps - 1 > max_steps:
            raise PlaytestValidationError(f"inputs[{idx}] exceeds max_steps ({max_steps})")
        _CheckInputValue(item.get("value"), action_types[action_name], f"inputs[{idx}].value")
        norm_inputs.append({"step": step, "action": action_name, "value": deepcopy(item["value"]), "hold_steps": hold_steps})
    norm_inputs.sort(key=lambda entry: entry["step"])
    normalized["inputs"] = norm_inputs

    checkpoints = spec.get("checkpoints")
    if not isinstance(checkpoints, list) or not checkpoints or len(checkpoints) > kMaxCheckpoints:
        raise PlaytestValidationError(f"checkpoints must contain 1..{kMaxCheckpoints} items")
    prev_step = -1
    seen_ids = set()
    used_capture_labels = set()
    norm_checkpoints = []
    for idx, cp in enumerate(checkpoints):
        _CheckDict(cp, kCheckpointFields, f"checkpoints[{idx}]")
        step = _CheckInt(cp.get("step"), 0, max_steps, f"checkpoints[{idx}].step")
        if step < prev_step:
            raise PlaytestValidationError(f"checkpoints[{idx}].step={step} must be sorted non-decreasing (prev={prev_step})")
        prev_step = step
        cp_id = cp.get("id", f"step_{step}")
        cp_id = _CheckString(cp_id, f"checkpoints[{idx}].id", pattern=kIdPattern)
        if cp_id in seen_ids:
            raise PlaytestValidationError(f"Duplicate checkpoint id: {cp_id!r}")

        ui_interactions = cp.get("ui_interactions", [])
        if not isinstance(ui_interactions, list) or len(ui_interactions) > kMaxUiInteractions:
            raise PlaytestValidationError(f"checkpoints[{idx}].ui_interactions must have at most {kMaxUiInteractions} items")
        norm_ui = []
        for u_idx, ui_item in enumerate(ui_interactions):
            u_label = f"checkpoints[{idx}].ui_interactions[{u_idx}]"
            _CheckDict(ui_item, {"widget_asset", "element_name", "element_guid", "role", "action", "direction"}, u_label)
            widget_ref = ui_item.get("widget_asset")
            if not isinstance(widget_ref, str) or not widget_ref:
                raise PlaytestValidationError(f"{u_label}.widget_asset is required")
            if widget_ref.startswith(("project://", "engine://")):
                _Uri(widget_ref)
            else:
                _Guid(widget_ref)
            if not any(k in ui_item for k in ("element_name", "element_guid")):
                raise PlaytestValidationError(f"{u_label} requires element_name or element_guid")
            if "element_guid" in ui_item:
                _Guid(ui_item["element_guid"])
            if "element_name" in ui_item:
                _CheckString(ui_item["element_name"], f"{u_label}.element_name", max_len=256)
            action_kind = ui_item.get("action", "pointer_click")
            if action_kind not in kValidUiActions:
                raise PlaytestValidationError(f"{u_label}.action must be one of {kValidUiActions}")
            if action_kind == "navigate" and ui_item.get("direction") not in kValidDirections:
                raise PlaytestValidationError(f"{u_label}.direction must be one of {kValidDirections}")
            if action_kind != "navigate" and "direction" in ui_item:
                raise PlaytestValidationError(f"{u_label}.direction applies only to navigate")
            norm_ui.append(deepcopy(ui_item))

        snap_cfg = cp.get("snapshot", {})
        _CheckDict(snap_cfg, kSnapshotFields, f"checkpoints[{idx}].snapshot")
        norm_snap = {}
        if "entity_names" in snap_cfg:
            names = snap_cfg["entity_names"]
            if not isinstance(names, list) or len(names) > kMaxEntitiesPerSnapshot or any(not isinstance(n, str) or not n for n in names):
                raise PlaytestValidationError(f"checkpoints[{idx}].snapshot.entity_names invalid")
            norm_snap["entity_names"] = list(names)
        if "entity_guids" in snap_cfg:
            guids = snap_cfg["entity_guids"]
            if not isinstance(guids, list) or len(guids) > kMaxEntitiesPerSnapshot:
                raise PlaytestValidationError(f"checkpoints[{idx}].snapshot.entity_guids invalid")
            norm_snap["entity_guids"] = [_Guid(g) for g in guids]
        if "domains" in snap_cfg:
            doms = snap_cfg["domains"]
            if not isinstance(doms, list) or len(set(doms)) != len(doms) or any(d not in kValidDomains for d in doms):
                raise PlaytestValidationError(f"checkpoints[{idx}].snapshot.domains invalid")
            norm_snap["domains"] = list(doms)
        norm_snap["max_entities"] = _CheckInt(snap_cfg.get("max_entities", 64), 1, kMaxEntitiesPerSnapshot, f"checkpoints[{idx}].snapshot.max_entities")
        norm_snap["max_events"] = _CheckInt(snap_cfg.get("max_events", kMaxEventsPerSnapshot), 1, kMaxEventsPerSnapshot, f"checkpoints[{idx}].snapshot.max_events")
        norm_snap["max_items"] = _CheckInt(snap_cfg.get("max_items", 64), 1, kMaxItemsPerDomain, f"checkpoints[{idx}].snapshot.max_items")
        norm_snap["max_elements"] = _CheckInt(snap_cfg.get("max_elements", 256), 1, kMaxElementsPerSnapshot, f"checkpoints[{idx}].snapshot.max_elements")

        assertions = cp.get("assert", [])
        if not isinstance(assertions, list) or len(assertions) > kMaxAssertions:
            raise PlaytestValidationError(f"checkpoints[{idx}].assert must have at most {kMaxAssertions} items")
        for a_idx, assertion in enumerate(assertions):
            _ValidateAssertion(assertion, seen_ids, f"checkpoints[{idx}].assert[{a_idx}]")

        norm_cp = {"id": cp_id, "step": step, "ui_interactions": norm_ui, "snapshot": norm_snap, "assert": deepcopy(assertions)}
        if "capture" in cp:
            norm_cp["capture"] = _ValidateCapture(cp["capture"], used_capture_labels, f"checkpoints[{idx}]")
        seen_ids.add(cp_id)
        norm_checkpoints.append(norm_cp)
    normalized["checkpoints"] = norm_checkpoints
    return normalized


def _RequiredDomains(spec):
    domains = list(spec["observe_domains"])
    needs_ui = "ui" in domains
    for cp in spec["checkpoints"]:
        if cp["ui_interactions"]:
            needs_ui = True
        if cp.get("capture", {}).get("include_ui") or cp.get("capture", {}).get("widget_assets"):
            needs_ui = True
        for a in cp["assert"]:
            atype = _AssertionType(a)
            if atype.startswith("ui_"):
                needs_ui = True
            elif atype.startswith("physics_") and "physics" not in domains:
                domains.append("physics")
            elif atype.startswith("animation_") and "animation" not in domains:
                domains.append("animation")
        for d in cp["snapshot"].get("domains", []):
            if d not in domains:
                domains.append(d)
    if needs_ui and "ui" not in domains:
        domains.append("ui")
    return domains


def _FilterEvents(events, event_type, where=None):
    matched = []
    for event in events:
        if event.get("type") != event_type:
            continue
        if where is not None:
            payload_obj = _ParsePayloadObject(event)
            if payload_obj is None:
                continue
            if any(payload_obj.get(k) != v for k, v in where.items()):
                continue
        matched.append(event)
    return matched


def _ParsePayloadObject(event):
    raw = event.get("payload", "")
    if not isinstance(raw, str) or not raw:
        return None
    try:
        parsed = json.loads(raw)
    except (json.JSONDecodeError, TypeError):
        return None
    return parsed if isinstance(parsed, dict) else None


def _CompareField(actual, rule):
    if isinstance(rule, dict) and set(rule).issubset({"equals", "min", "max", "near", "tolerance", "contains"}):
        if "equals" in rule and actual != rule["equals"]:
            return False
        if "min" in rule and (type(actual) not in (int, float) or actual < rule["min"]):
            return False
        if "max" in rule and (type(actual) not in (int, float) or actual > rule["max"]):
            return False
        if "near" in rule:
            tol = rule.get("tolerance", 1e-4)
            if type(actual) not in (int, float) or abs(actual - rule["near"]) > tol:
                return False
        if "contains" in rule and (not isinstance(actual, str) or rule["contains"] not in actual):
            return False
        return True
    return actual == rule


class PlaytestRunner:
    """Execute deterministic playtest specifications over existing Editor Automation."""

    def __init__(self, game):
        self._game = game

    def Validate(self, spec_or_path):
        """Validate a spec locally and return normalized spec + canonical spec_hash."""
        spec = LoadPlaytestSpec(spec_or_path)
        return {"valid": True, "spec_hash": SpecHash(spec), "spec": spec}

    def Run(self, spec_or_path, artifacts_dir, *, allow_existing_dir=False):
        """Execute a playtest spec against the connected Edit-mode project and write structured artifacts."""
        if not self._game._allow_write or self._game._write_blocked:
            raise PermissionError("Playtest requires allow_write=True on a clean writable connection")
        spec = LoadPlaytestSpec(spec_or_path)
        spec_hash = SpecHash(spec)

        out_dir = Path(artifacts_dir)
        if (out_dir / "report.json").exists():
            raise FileExistsError(f"Refusing to overwrite existing playtest report in {out_dir}")
        if out_dir.exists() and not allow_existing_dir and any(out_dir.iterdir()):
            raise FileExistsError(f"Playtest artifacts directory must be empty or new: {out_dir}")
        out_dir.mkdir(parents=True, exist_ok=True)
        captures_dir = out_dir / "captures"
        captures_dir.mkdir(parents=True, exist_ok=True)

        report_spec_path = out_dir / "spec.snapshot.json"
        report_spec_path.write_text(json.dumps(spec, ensure_ascii=False, indent=2), encoding="utf-8")

        rpc_start = self._RpcCount()
        wall_start = time.monotonic()

        pre_state = self._game.Call("editor.get_state")
        if pre_state.get("editor_mode") != "edit":
            raise RuntimeError(f"Playtest must start in Edit mode, got {pre_state.get('editor_mode')!r}")
        scene_guid = _Guid(pre_state.get("scene_guid"))
        scene_rev = pre_state.get("scene_edit_revision")
        scene_asset = self._game.Call("asset.inspect", {"asset_path": spec["scene"]})
        if scene_asset.get("asset_guid") != scene_guid:
            raise ValueError(f"Active scene GUID {scene_guid} does not match {spec['scene']} ({scene_asset.get('asset_guid')})")
        if "expected_scene_revision" in spec and scene_rev != spec["expected_scene_revision"]:
            raise ValueError(f"Scene revision {scene_rev} does not match expected {spec['expected_scene_revision']}")

        pre_status = self._game.Call("gameplay.status")
        if pre_status.get("active"):
            raise RuntimeError("Another gameplay run is already active; refusing to take over or stop it")

        script_precheck = {}
        for entry in spec["expected_scripts"]:
            st = self._game.ScriptStatus(entry["uri"])
            script_precheck[entry["uri"]] = st
            if st.get("source_hash") != entry["expected_hash"]:
                raise ValueError(f"Script {entry['uri']} source_hash={st.get('source_hash')} != expected {entry['expected_hash']}")
            if st.get("status") == "failed" or st.get("compile_error"):
                raise RuntimeError(f"Script {entry['uri']} is in failed state before playtest: {st.get('compile_error')}")

        pre_obs = self._game.Call("editor.observe", {"max_entities": 128, "max_logs": 50})
        baseline_log_id = max((int(item.get("id", 0)) for item in pre_obs.get("logs", [])), default=0)
        name_to_guid = {item["name"]: item["guid"] for item in pre_obs.get("entities", []) if item.get("name") and item.get("guid")}

        observe_domains = _RequiredDomains(spec)
        widget_guid_cache = {}

        def ResolveWidgetGuid(widget_ref):
            if widget_ref in widget_guid_cache:
                return widget_guid_cache[widget_ref]
            if widget_ref.startswith(("project://", "engine://")):
                info = self._game.Call("ui.inspect_asset", {"asset_path": widget_ref})
                guid = _Guid(info["asset_guid"])
            else:
                guid = _Guid(widget_ref)
            widget_guid_cache[widget_ref] = guid
            return guid

        run_id = f"playtest_{uuid.uuid4().hex[:12]}"
        start_args = {
            "scene_guid": scene_guid,
            "seed": spec["seed"],
            "fixed_delta_time": spec["fixed_delta"],
            "max_steps": spec["max_steps"],
            "run_id": run_id,
        }
        if observe_domains:
            start_args["observe_domains"] = observe_domains
        if spec["actions"]:
            start_args["input_actions"] = spec["actions"]

        run_instance = None
        started_by_us = False
        owner_intact = True
        pending_capture_id = None
        passed = False
        first_failure = None
        last_passed_checkpoint = None
        checkpoint_records = []
        checkpoint_by_id = {}
        captures = []
        input_history = []
        steps_completed = 0
        runtime_scene_revision = scene_rev
        truncation = {"events_truncated": False, "domains_truncated": False}
        first_failure_elapsed = None
        deadline = wall_start + spec["wall_timeout"]

        def CheckOwner(status):
            nonlocal owner_intact
            if status.get("run_id") != run_id or status.get("run_instance") != run_instance:
                owner_intact = False
                raise RuntimeError(
                    f"Session ownership changed (expected {run_id}/{run_instance}, "
                    f"got {status.get('run_id')}/{status.get('run_instance')}); stopping without touching foreign run"
                )

        def RemainingTime(label):
            rem = deadline - time.monotonic()
            if rem <= 0:
                raise TimeoutError(f"Playtest wall_timeout ({spec['wall_timeout']}s) exceeded during {label}")
            return rem

        def PollCapture(cap_args, label, expected_step):
            nonlocal pending_capture_id
            queued = self._game.Call("gameplay.capture", cap_args)
            capture_id = queued["capture_id"]
            pending_capture_id = capture_id
            try:
                while RemainingTime(f"capture {label}"):
                    cap_status = self._game.Call("render.capture_view_status", {"capture_id": capture_id})
                    st_state = cap_status.get("state")
                    if st_state == "completed":
                        break
                    if st_state in ("failed", "cancelled"):
                        raise RuntimeError(f"Capture {label} ended with state {st_state}: {cap_status.get('error_message')}")
                    time.sleep(min(0.1, RemainingTime(f"capture {label}")))
                raw = self._game._transport.CallRaw("render.capture_view_read", {"capture_id": capture_id, "max_bytes": kMaxCaptureBytes})
                if hasattr(self._game, "_rpc_count"):
                    self._game._rpc_count += 1
                if raw.get("isError"):
                    structured = raw.get("structuredContent") or {}
                    err = structured.get("error") or {}
                    raise McpError(err.get("code", "capture_read_failed"), err.get("message", "Capture read failed"), err.get("details"))
                images = [p for p in raw.get("content", []) if p.get("type") == "image" and p.get("mimeType") == "image/png"]
                if len(images) != 1:
                    raise RuntimeError(f"Capture {label} did not return a PNG image")
                png_bytes = base64.b64decode(images[0]["data"], validate=True)
                if not png_bytes.startswith(b"\x89PNG\r\n\x1a\n"):
                    raise ValueError(f"Capture {label} produced invalid PNG header")
                meta = dict(raw.get("structuredContent") or {})
                if meta.get("run_instance") != run_instance or meta.get("gameplay_step") != expected_step:
                    raise RuntimeError(
                        f"Capture {label} identity mismatch: run_instance={meta.get('run_instance')}, "
                        f"step={meta.get('gameplay_step')} != expected {expected_step}"
                    )
                out_png = captures_dir / f"{label}.png"
                with out_png.open("xb") as f:
                    f.write(png_bytes)
                pending_capture_id = None
                return {
                    "available": True,
                    "label": label,
                    "path": str(out_png.resolve()),
                    "sha256": hashlib.sha256(png_bytes).hexdigest(),
                    "bytes": len(png_bytes),
                    "capture_id": capture_id,
                    "run_id": meta.get("run_id"),
                    "run_instance": meta.get("run_instance"),
                    "step": meta.get("gameplay_step"),
                    "frame_index": meta.get("frame_index"),
                    "scene_guid": meta.get("scene_guid"),
                    "scene_revision": meta.get("scene_revision"),
                    "width": meta.get("width"),
                    "height": meta.get("height"),
                    "view_kind": meta.get("view_kind"),
                    "ui_metadata": meta.get("ui_metadata"),
                }
            except BaseException:
                if pending_capture_id is not None:
                    try:
                        self._game.Call("render.capture_view_cancel", {"capture_id": pending_capture_id})
                    except Exception:
                        pass
                    pending_capture_id = None
                raise

        def WaitUiReady(widget_guid, require_visible=True, require_element=None, action_kind=None):
            last_diag = None
            while RemainingTime(f"ui ready {widget_guid}"):
                snap = self._game.Call("gameplay.snapshot", {"domains": ["ui"], "max_items": 32, "max_elements": kMaxElementsPerSnapshot, "max_events": 1})
                CheckOwner(snap["status"])
                ui_dom = snap.get("domains", {}).get("ui", {})
                if ui_dom.get("truncated"):
                    truncation["domains_truncated"] = True
                widgets = [w for w in ui_dom.get("widgets", []) if w.get("asset_guid") == widget_guid]
                if ui_dom.get("available") and len(widgets) == 1:
                    w = widgets[0]
                    layout = w.get("layout", {})
                    if (not require_visible or w.get("visible")) and layout.get("layout_ready"):
                        if require_element is None:
                            return w
                        matches = [e for e in layout.get("elements", []) if e.get("guid") == require_element or e.get("name") == require_element]
                        if len(matches) == 1:
                            elem = matches[0]
                            if action_kind != "pointer_click" or (elem.get("hit_probe", {}).get("known") and elem.get("hit_probe", {}).get("reachable_at_point")):
                                return w, elem
                            last_diag = {"reason": "element_not_reachable", "element": elem}
                        else:
                            last_diag = {"reason": "element_not_found_or_ambiguous", "count": len(matches)}
                    else:
                        last_diag = {"reason": "widget_not_ready", "visible": w.get("visible"), "layout_ready": layout.get("layout_ready")}
                else:
                    last_diag = {"reason": "widget_missing_or_ambiguous", "count": len(widgets)}
                time.sleep(min(0.05, RemainingTime(f"ui ready {widget_guid}")))
            raise TimeoutError(f"UI did not become ready for {widget_guid}: {last_diag}")

        def TryCaptureForCheckpoint(cap_cfg, step_num):
            args = {"view_kind": cap_cfg["view"], "width": cap_cfg["width"], "height": cap_cfg["height"]}
            if cap_cfg["view"] == "camera":
                args["camera_guid"] = cap_cfg["camera_guid"]
            want_ui = cap_cfg.get("include_ui")
            if cap_cfg["view"] == "game" and (want_ui is True or cap_cfg.get("widget_assets") or (want_ui is None and "ui" in observe_domains)):
                handles = []
                if cap_cfg.get("widget_assets"):
                    for ref in cap_cfg["widget_assets"]:
                        w_guid = ResolveWidgetGuid(ref)
                        w = WaitUiReady(w_guid, require_visible=False)
                        handles.append(w["handle"])
                else:
                    snap = self._game.Call("gameplay.snapshot", {"domains": ["ui"], "max_items": 32, "max_elements": kMaxElementsPerSnapshot, "max_events": 1})
                    CheckOwner(snap["status"])
                    for w in snap.get("domains", {}).get("ui", {}).get("widgets", []):
                        if w.get("visible") and w.get("layout", {}).get("layout_ready"):
                            handles.append(w["handle"])
                if handles:
                    args["widget_handles"] = handles[:128]
            return PollCapture(args, cap_cfg["label"], step_num)

        try:
            start = self._game.Call("gameplay.start", start_args)
            run_instance = _Guid(start.get("run_instance"))
            started_by_us = True
            runtime_scene_revision = start.get("scene_revision", scene_rev)

            needs_gv = spec["activate_game_view"] or any(
                cp["ui_interactions"] or cp.get("capture", {}).get("include_ui") for cp in spec["checkpoints"]
            )
            if needs_gv and "editor.activate_panel" in self._game._transport.tools:
                self._game.Call("editor.activate_panel", {"type_name": "Ailu::Editor::GameView"})

            for inp in spec["inputs"]:
                RemainingTime("queue input")
                queued = self._game.Call("gameplay.input", inp)
                input_history.append({
                    "source": "harness_action_override",
                    "action": queued["action"],
                    "step": queued["step"],
                    "hold_steps": queued["hold_steps"],
                    "value": inp["value"],
                })

            for cp in spec["checkpoints"]:
                cp_id = cp["id"]
                target_step = cp["step"]
                if steps_completed < target_step:
                    self._game.Call("gameplay.step", {"steps": target_step - steps_completed})
                    while True:
                        RemainingTime(f"step to {target_step} ({cp_id})")
                        st = self._game.Call("gameplay.status")
                        CheckOwner(st)
                        steps_completed = st["steps_completed"]
                        runtime_scene_revision = st.get("scene_revision", runtime_scene_revision)
                        if not st.get("active") or st.get("error_code"):
                            first_failure = {
                                "checkpoint_id": cp_id,
                                "step": steps_completed,
                                "phase": "simulation_step",
                                "assertion_type": "run_active",
                                "expected": {"active": True, "target_step": target_step},
                                "actual": {"active": st.get("active"), "state": st.get("state"), "steps_completed": steps_completed,
                                           "error_code": st.get("error_code"), "error_message": st.get("error_message")},
                                "message": st.get("error_message") or f"Run ended unexpectedly with state {st.get('state')}",
                            }
                            break
                        if steps_completed > target_step:
                            first_failure = {
                                "checkpoint_id": cp_id,
                                "step": steps_completed,
                                "phase": "simulation_step",
                                "assertion_type": "step_exact",
                                "expected": target_step,
                                "actual": steps_completed,
                                "message": f"Step overshot target {target_step} -> {steps_completed}",
                            }
                            break
                        if steps_completed == target_step:
                            break
                        time.sleep(min(0.02, RemainingTime(f"step to {target_step} ({cp_id})")))
                if first_failure is not None:
                    break

                # Execute UI interactions queued at this checkpoint.
                for u_idx, ui_item in enumerate(cp["ui_interactions"]):
                    w_guid = ResolveWidgetGuid(ui_item["widget_asset"])
                    elem_key = ui_item.get("element_guid", ui_item.get("element_name"))
                    action_kind = ui_item.get("action", "pointer_click")
                    w, elem = WaitUiReady(w_guid, require_visible=True, require_element=elem_key, action_kind=action_kind)
                    interact_args = {
                        "widget_handle": w["handle"],
                        "element_guid": elem["guid"],
                        "action": action_kind,
                        "expected_layout_revision": w["layout"]["layout_revision"],
                        "run_id": run_id,
                        "run_instance": run_instance,
                    }
                    if "direction" in ui_item:
                        interact_args["direction"] = ui_item["direction"]
                    receipt = self._game.Call("ui.interact", interact_args)
                    input_history.append({
                        "source": "ui_interact",
                        "step": steps_completed,
                        "checkpoint_id": cp_id,
                        "widget_asset": w_guid,
                        "element": elem.get("name") or elem.get("guid"),
                        "action": action_kind,
                        "receipt": receipt,
                    })
                    if not receipt.get("applied") or (action_kind == "pointer_click" and not receipt.get("clicked")):
                        first_failure = {
                            "checkpoint_id": cp_id,
                            "step": steps_completed,
                            "phase": "ui_interaction",
                            "assertion_index": u_idx,
                            "assertion_type": "ui_interact",
                            "expected": {"applied": True, "clicked": action_kind == "pointer_click"},
                            "actual": receipt,
                            "message": f"UI interaction {action_kind} on {elem_key} failed: {receipt.get('reason')}",
                        }
                        break
                if first_failure is not None:
                    break

                snap_cfg = cp["snapshot"]
                snap_args = {"max_entities": snap_cfg["max_entities"], "max_events": snap_cfg["max_events"]}
                snap_domains = snap_cfg.get("domains", observe_domains)
                if snap_domains:
                    snap_args["domains"] = snap_domains
                    snap_args["max_items"] = snap_cfg["max_items"]
                    if "ui" in snap_domains:
                        snap_args["max_elements"] = snap_cfg["max_elements"]
                explicit_guids = list(snap_cfg.get("entity_guids", []))
                for name in snap_cfg.get("entity_names", []):
                    if name in name_to_guid and name_to_guid[name] not in explicit_guids:
                        explicit_guids.append(name_to_guid[name])
                if explicit_guids and not snap_cfg.get("entity_names"):
                    snap_args["entity_guids"] = explicit_guids

                # Wait briefly for UI layout if ui domain is observed and visible widgets exist without layout_ready yet.
                snapshot = self._game.Call("gameplay.snapshot", snap_args)
                CheckOwner(snapshot["status"])
                runtime_scene_revision = snapshot["status"].get("scene_revision", runtime_scene_revision)
                if snapshot.get("events_truncated"):
                    truncation["events_truncated"] = True
                for dom_val in snapshot.get("domains", {}).values():
                    if isinstance(dom_val, dict) and dom_val.get("truncated"):
                        truncation["domains_truncated"] = True

                # Ensure UI layout is settled if checkpoint checks UI or captures UI.
                if "ui" in snap_domains:
                    ui_widgets = snapshot.get("domains", {}).get("ui", {}).get("widgets", [])
                    if any(w.get("visible") and not w.get("layout", {}).get("layout_ready") for w in ui_widgets):
                        for w in ui_widgets:
                            if w.get("visible") and not w.get("layout", {}).get("layout_ready"):
                                WaitUiReady(w["asset_guid"], require_visible=True)
                        snapshot = self._game.Call("gameplay.snapshot", snap_args)
                        CheckOwner(snapshot["status"])

                cp_summary = {
                    "id": cp_id,
                    "step": steps_completed,
                    "state_hash": snapshot.get("state_hash"),
                    "entity_count": len(snapshot.get("entities", [])),
                    "event_count": len(snapshot.get("events", [])),
                    "events_truncated": bool(snapshot.get("events_truncated")),
                    "last_event": snapshot["events"][-1] if snapshot.get("events") else None,
                    "entities": snapshot.get("entities", []),
                    "events": snapshot.get("events", []),
                    "domains": snapshot.get("domains", {}),
                }
                checkpoint_by_id[cp_id] = cp_summary

                # Evaluate assertions.
                cp_failure = self._EvaluateAssertions(
                    cp["assert"], cp_id, steps_completed, snapshot, checkpoint_by_id,
                    name_to_guid, ResolveWidgetGuid, run_id, run_instance, scene_guid, runtime_scene_revision
                )
                if cp_failure is not None:
                    first_failure = cp_failure
                    first_failure_elapsed = time.monotonic() - wall_start
                    if spec["capture_on_failure"]:
                        try:
                            cap = TryCaptureForCheckpoint({"label": f"failure_{cp_id}", "view": "game", "width": 0, "height": 0}, steps_completed)
                            captures.append(cap)
                            first_failure["failure_capture"] = cap
                        except Exception as cap_error:
                            first_failure["failure_capture"] = {"available": False, "reason": str(cap_error)}
                    checkpoint_records.append({k: v for k, v in cp_summary.items() if k != "entities" and k != "events"} | {"passed": False})
                    break

                cp_capture = None
                if "capture" in cp:
                    cp_capture = TryCaptureForCheckpoint(cp["capture"], steps_completed)
                    captures.append(cp_capture)

                last_passed_checkpoint = cp_id
                rec = {k: v for k, v in cp_summary.items() if k not in ("entities", "events")}
                rec["passed"] = True
                if cp_capture is not None:
                    rec["capture"] = cp_capture
                checkpoint_records.append(rec)
            else:
                passed = True
        except BaseException as exc:
            if first_failure is None:
                first_failure = {
                    "checkpoint_id": last_passed_checkpoint or "startup",
                    "step": steps_completed,
                    "phase": "runner_exception",
                    "assertion_type": type(exc).__name__,
                    "message": str(exc),
                }
        finally:
            if pending_capture_id is not None:
                try:
                    self._game.Call("render.capture_view_cancel", {"capture_id": pending_capture_id})
                except Exception:
                    pass
            if started_by_us and owner_intact:
                try:
                    st = self._game.Call("gameplay.status")
                    if st.get("active") and st.get("run_id") == run_id and st.get("run_instance") == run_instance:
                        self._game.Call("gameplay.stop", {"cancel": not passed})
                except Exception as stop_exc:
                    if first_failure is None:
                        first_failure = {"phase": "cleanup", "assertion_type": type(stop_exc).__name__, "message": str(stop_exc)}
                        passed = False

        elapsed = time.monotonic() - wall_start
        post_status = self._game.Call("gameplay.status")
        post_state = self._game.Call("editor.get_state")
        post_obs = self._game.Call("editor.observe", {"max_entities": 1, "max_logs": 50, "since_log_id": baseline_log_id})
        run_logs = post_obs.get("logs", [])
        error_logs = [entry for entry in run_logs if entry.get("level") == "error"]
        first_error_log = error_logs[0] if error_logs else None
        if first_failure is not None and first_error_log is not None:
            first_failure.setdefault("first_error_log", first_error_log)

        cleanup = {
            "owner_intact": owner_intact,
            "active_run_residual": bool(post_status.get("active")),
            "play_mode_residual": bool(post_status.get("play_mode")),
            "edit_mode_restored": post_state.get("editor_mode") == "edit",
            "edit_revision_preserved": (
                post_state.get("scene_guid") == scene_guid and post_state.get("scene_edit_revision") == scene_rev
            ),
            "pre_scene_revision": scene_rev,
            "post_scene_revision": post_state.get("scene_edit_revision"),
        }
        if not all((cleanup["owner_intact"], not cleanup["active_run_residual"], not cleanup["play_mode_residual"],
                    cleanup["edit_mode_restored"], cleanup["edit_revision_preserved"])):
            passed = False
            if first_failure is None:
                first_failure = {"phase": "post_run_cleanup", "assertion_type": "clean_restore", "expected": True, "actual": cleanup,
                                 "message": "Playtest left residual run state or mutated source scene revision"}

        rpc_calls = (self._RpcCount() - rpc_start) if rpc_start is not None else None
        report = {
            "version": 1,
            "passed": passed,
            "status": "PASS" if passed else "FAIL",
            "spec_hash": spec_hash,
            "spec_snapshot": str(report_spec_path.resolve()),
            "scene": spec["scene"],
            "scene_guid": scene_guid,
            "seed": spec["seed"],
            "fixed_delta": spec["fixed_delta"],
            "run_id": run_id,
            "run_instance": run_instance,
            "steps_completed": steps_completed,
            "elapsed_seconds": elapsed,
            "steps_per_second": (steps_completed / elapsed) if elapsed > 0 else 0.0,
            "rpc_calls": rpc_calls,
            "first_failure_diagnosis_seconds": first_failure_elapsed,
            "last_passed_checkpoint": last_passed_checkpoint,
            "first_failure": first_failure,
            "checkpoints": checkpoint_records,
            "captures": captures,
            "input_sources": {
                "harness_action_override_count": sum(1 for item in input_history if item["source"] == "harness_action_override"),
                "ui_interact_count": sum(1 for item in input_history if item["source"] == "ui_interact"),
                "native_player_input_count": 0,
            },
            "input_history": input_history[:256],
            "input_history_truncated": len(input_history) > 256,
            "logs": run_logs,
            "first_error_log": first_error_log,
            "truncation": truncation,
            "script_precheck": script_precheck,
            "cleanup": cleanup,
            "visual_review": "NOT_RUN",
        }
        (out_dir / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        (out_dir / "summary.txt").write_text(self._FormatSummary(report), encoding="utf-8")
        return report

    def _RpcCount(self):
        if hasattr(self._game, "_rpc_count"):
            return self._game._rpc_count
        trace = getattr(self._game._transport, "_trace", None)
        if trace is None:
            return None
        path = getattr(trace, "name", None)
        if not path or not Path(path).is_file():
            return None
        with Path(path).open("r", encoding="utf-8") as f:
            return sum(1 for _ in f)

    def _EvaluateAssertions(self, assertions, cp_id, step, snapshot, checkpoint_by_id,
                            name_to_guid, resolve_widget_guid, run_id, run_instance, scene_guid, scene_revision):
        if not assertions:
            return None
        native_batch = []
        native_indices = []
        sdk_items = []
        for idx, raw in enumerate(assertions):
            atype = _AssertionType(raw)
            if _IsNativeAssertion(atype):
                item = deepcopy(raw)
                item.pop("kind", None)
                item["type"] = atype
                if atype == "event_occurred" and "event" in item and "event_type" not in item:
                    item["event_type"] = item.pop("event")
                if atype in ("entity_exists", "position_near") and "entity" in item and "entity_guid" not in item:
                    ent_name = item.pop("entity")
                    item["entity_guid"] = name_to_guid.get(ent_name) or self._EntityGuidFromSnapshot(snapshot, ent_name) or ""
                if atype.startswith(("physics_", "animation_", "ui_")):
                    item.setdefault("run_id", run_id)
                    item.setdefault("run_instance", run_instance)
                    item.setdefault("scene_guid", scene_guid)
                    item.setdefault("step_index", step)
                    item.setdefault("scene_revision", scene_revision)
                if atype.startswith("ui_") and "widget_asset" in item:
                    w_guid = resolve_widget_guid(item.pop("widget_asset"))
                    widget = next((w for w in snapshot.get("domains", {}).get("ui", {}).get("widgets", []) if w.get("asset_guid") == w_guid), None)
                    if widget is None:
                        return {
                            "checkpoint_id": cp_id,
                            "step": step,
                            "phase": "assertion",
                            "assertion_index": idx,
                            "assertion_type": atype,
                            "expected": w_guid,
                            "actual": None,
                            "message": f"Widget {w_guid} not present in UI snapshot",
                        }
                    item["widget_handle"] = widget["handle"]
                    if "element_name" in item:
                        elem_name = item.pop("element_name")
                        elem = next((e for e in widget.get("layout", {}).get("elements", []) if e.get("name") == elem_name), None)
                        if elem is None:
                            return {
                                "checkpoint_id": cp_id,
                                "step": step,
                                "phase": "assertion",
                                "assertion_index": idx,
                                "assertion_type": atype,
                                "expected": elem_name,
                                "actual": None,
                                "message": f"UI element {elem_name!r} not found in widget {w_guid}",
                            }
                        item["element_guid"] = elem["guid"]
                    if atype == "ui_layout_valid":
                        item.setdefault("layout_revision", widget["layout"]["layout_revision"])
                        item.setdefault("frame_index", widget["layout"]["frame_index"])
                native_batch.append(item)
                native_indices.append((idx, atype, raw))
            else:
                sdk_items.append((idx, atype, raw))

        if native_batch:
            res = self._game.Call("gameplay.assert", {"assertions": native_batch})
            if not res.get("passed"):
                fail = res["failures"][0]
                orig_idx, orig_type, orig_raw = native_indices[fail["index"]]
                return {
                    "checkpoint_id": cp_id,
                    "step": step,
                    "phase": "native_assertion",
                    "assertion_index": orig_idx,
                    "assertion_type": orig_type,
                    "code": fail.get("code"),
                    "expected": orig_raw,
                    "actual": fail.get("details"),
                    "message": fail.get("message", "Native gameplay.assert failed"),
                }

        for idx, atype, raw in sdk_items:
            failure = self._EvalSdkAssertion(idx, atype, raw, cp_id, step, snapshot, checkpoint_by_id, resolve_widget_guid)
            if failure is not None:
                return failure
        return None

    @staticmethod
    def _EntityGuidFromSnapshot(snapshot, name):
        for ent in snapshot.get("entities", []):
            if ent.get("name") == name:
                return ent.get("entity_guid")
        return None

    @staticmethod
    def _FindEntity(snapshot, assertion):
        guid = assertion.get("entity_guid")
        name = assertion.get("entity")
        for ent in snapshot.get("entities", []):
            if guid and ent.get("entity_guid") == guid:
                return ent
            if name and ent.get("name") == name:
                return ent
        return None

    def _EvalSdkAssertion(self, idx, atype, raw, cp_id, step, snapshot, checkpoint_by_id, resolve_widget_guid):
        def fail(expected, actual, message, **extra):
            out = {
                "checkpoint_id": cp_id,
                "step": step,
                "phase": "sdk_assertion",
                "assertion_index": idx,
                "assertion_type": atype,
                "expected": expected,
                "actual": actual,
                "message": message,
            }
            out.update(extra)
            return out

        events = snapshot.get("events", [])
        entities = snapshot.get("entities", [])
        if atype == "entity_position":
            ent = self._FindEntity(snapshot, raw)
            if ent is None:
                return fail(raw.get("entity") or raw.get("entity_guid"), None, "Entity not found in bounded snapshot")
            actual = ent["position"]
            expected = raw["expected"]
            tol = raw.get("tolerance", 0.01)
            dist = math.dist(actual, expected)
            if dist > tol:
                return fail(expected, actual, f"Entity {ent.get('name')} distance {dist:.4f} > tolerance {tol}", entity_guid=ent.get("entity_guid"))
        elif atype == "entity_moved":
            ent = self._FindEntity(snapshot, raw)
            if ent is None:
                return fail(raw.get("entity") or raw.get("entity_guid"), None, "Entity not found in bounded snapshot")
            prior_cp = checkpoint_by_id[raw["from_checkpoint"]]
            prior_ent = self._FindEntity(prior_cp, raw)
            if prior_ent is None:
                return fail(raw.get("entity") or raw.get("entity_guid"), None, f"Entity missing in checkpoint {raw['from_checkpoint']}")
            delta = math.dist(ent["position"], prior_ent["position"])
            min_delta = raw.get("min_delta", 0.01)
            if delta < min_delta:
                return fail({"min_delta": min_delta, "from": prior_ent["position"]}, {"delta": delta, "to": ent["position"]},
                            f"Entity {ent.get('name')} moved {delta:.4f}m < {min_delta}m", entity_guid=ent.get("entity_guid"))
        elif atype == "entity_count":
            if "name" in raw:
                count = sum(1 for e in entities if e.get("name") == raw["name"])
            else:
                count = sum(1 for e in entities if e.get("name", "").startswith(raw["name_prefix"]))
            if not _CompareField(count, {k: raw[k] for k in ("equals", "min", "max") if k in raw}):
                return fail({k: raw[k] for k in ("equals", "min", "max") if k in raw}, count, f"Entity count {count} mismatch")
        elif atype == "event_count":
            if snapshot.get("events_truncated"):
                return fail({"events_truncated": False}, {"events_truncated": True}, "Cannot prove event_count when event queue is truncated")
            etype = raw.get("event_type", raw.get("event"))
            matched = _FilterEvents(events, etype, raw.get("where"))
            count = len(matched)
            rule = {k: raw[k] for k in ("equals", "min", "max") if k in raw}
            if not _CompareField(count, rule):
                return fail(rule, count, f"Event {etype!r} count={count} did not satisfy {rule}", event_type=etype)
        elif atype == "event_payload":
            etype = raw.get("event_type", raw.get("event"))
            matched = _FilterEvents(events, etype, raw.get("where"))
            if not matched:
                return fail({"event_type": etype, "where": raw.get("where")}, [], f"No {etype!r} event observed", event_type=etype)
            occ = raw.get("occurrence", "last")
            candidates = matched if occ == "any" else ([matched[0]] if occ == "first" else ([matched[-1]] if occ == "last" else [matched[occ]]))
            fields = raw["fields"]
            for cand in candidates:
                payload = _ParsePayloadObject(cand)
                if payload is not None and all(k in payload and _CompareField(payload[k], v) for k, v in fields.items()):
                    break
            else:
                actual_payload = _ParsePayloadObject(candidates[-1]) if candidates else None
                return fail(fields, actual_payload or candidates[-1].get("payload"),
                            f"Event {etype!r} payload did not match {fields}", event_type=etype)
        elif atype == "event_sequence":
            cursor = -1
            for item in raw["events"]:
                etype = item if isinstance(item, str) else item["event"]
                where = None if isinstance(item, str) else item.get("where")
                found_idx = None
                for pos in range(cursor + 1, len(events)):
                    if events[pos].get("type") == etype:
                        if where is None or ((p := _ParsePayloadObject(events[pos])) is not None and all(p.get(k) == v for k, v in where.items())):
                            found_idx = pos
                            break
                if found_idx is None:
                    return fail(raw["events"], [e.get("type") for e in events], f"Event sequence missing {etype!r} after index {cursor}")
                cursor = found_idx
        elif atype in ("ui_text", "ui_value", "ui_visible", "ui_element_reachable"):
            w_guid = resolve_widget_guid(raw["widget_asset"])
            ui_dom = snapshot.get("domains", {}).get("ui", {})
            widget = next((w for w in ui_dom.get("widgets", []) if w.get("asset_guid") == w_guid), None)
            if widget is None:
                return fail(w_guid, None, f"Widget {w_guid} not found in UI snapshot")
            if atype == "ui_visible":
                if bool(widget.get("visible")) != bool(raw.get("expected", True)):
                    return fail(bool(raw.get("expected", True)), bool(widget.get("visible")), f"Widget {w_guid} visibility mismatch")
                return None
            elem_name = raw.get("element_name")
            elem_guid = raw.get("element_guid")
            elem = next((e for e in widget.get("layout", {}).get("elements", [])
                         if (elem_guid and e.get("guid") == elem_guid) or (elem_name and e.get("name") == elem_name)), None)
            if elem is None:
                return fail(elem_name or elem_guid, None, f"UI element {elem_name or elem_guid} not found")
            if atype == "ui_text":
                if elem.get("text") != raw["equals"]:
                    return fail(raw["equals"], elem.get("text"), f"UI text {elem_name or elem_guid} mismatch")
            elif atype == "ui_value":
                rule = {k: raw[k] for k in ("equals", "min", "max", "near", "tolerance") if k in raw}
                if not _CompareField(elem.get("value"), rule):
                    return fail(rule, elem.get("value"), f"UI value {elem_name or elem_guid} mismatch")
            elif atype == "ui_element_reachable":
                reachable = bool(elem.get("hit_probe", {}).get("reachable_at_point"))
                expected = bool(raw.get("expected", True))
                if reachable != expected:
                    return fail(expected, reachable, f"UI element {elem_name or elem_guid} reachability mismatch")
        elif atype == "state_hash_equals":
            expected = checkpoint_by_id[raw["checkpoint"]]["state_hash"] if "checkpoint" in raw else raw["expected"]
            if snapshot.get("state_hash") != expected:
                return fail(expected, snapshot.get("state_hash"), "Snapshot state_hash mismatch")
        elif atype == "telemetry_unchanged_since":
            prior = checkpoint_by_id[raw["checkpoint"]]
            if len(events) != prior["event_count"] or (events[-1] if events else None) != prior["last_event"]:
                return fail({"event_count": prior["event_count"], "last_event": prior["last_event"]},
                            {"event_count": len(events), "last_event": events[-1] if events else None},
                            f"Telemetry changed since checkpoint {raw['checkpoint']}")
        return None

    @staticmethod
    def _FormatSummary(report):
        lines = [
            f"Playtest {report['status']} | scene={report['scene']} | steps={report['steps_completed']} | "
            f"elapsed={report['elapsed_seconds']:.2f}s | sps={report['steps_per_second']:.1f} | rpc={report['rpc_calls']}",
            f"spec_hash={report['spec_hash']} | run_id={report['run_id']} | run_instance={report['run_instance']}",
            f"last_passed_checkpoint={report['last_passed_checkpoint']} | captures={len(report['captures'])} | "
            f"errors={len([l for l in report['logs'] if l.get('level') == 'error'])}",
            f"cleanup={report['cleanup']}",
        ]
        if report["first_failure"] is not None:
            f = report["first_failure"]
            lines.append(f"FIRST_FAILURE checkpoint={f.get('checkpoint_id')} step={f.get('step')} "
                         f"type={f.get('assertion_type')}: {f.get('message')}")
            if "expected" in f or "actual" in f:
                lines.append(f"  expected={f.get('expected')} actual={f.get('actual')}")
            if f.get("first_error_log"):
                lines.append(f"  first_error_log={f['first_error_log']}")
        return "\n".join(lines) + "\n"

    validate = Validate
    run = Run
