"""Restricted, read-only counterfactuals. Never imported by production material export routing."""
import math

from . import material_bake, material_sync


kRules = {
    "CONSTANT_FOLDING": ({"MATH_OPERATION"}, True, "None for the restricted finite scalar operations; exporter work remains separate."),
    "IDENTITY_MIX": ({"MIX_OPERATION"}, True, "None for literal MIX endpoints without clamping; other blend modes remain candidates."),
    "EXPLICIT_UV": ({"EXPLICIT_UV_CONNECTION"}, True, "None when the explicit UV matches the existing exported UV/sampler contract."),
    "IDENTITY_MAPPING": ({"EXPLICIT_UV_CONNECTION"}, True, "None for identity POINT/TEXTURE/VECTOR mapping of the matching UV."),
    "TEXTURE_FACTOR": ({"MIX_OPERATION", "MATH_OPERATION"}, False, "Verify target channel/linear RGB/alpha multiplier semantics before exporter work."),
    "UV_TRANSFORM": ({"EXPLICIT_UV_CONNECTION"}, False, "Requires a verified UV transform and sampling contract."),
    "NORMAL_STRENGTH": ({"NORMAL_STRENGTH", "NORMAL_UV_MAP", "NORMAL_SPACE", "BUMP_NODE"}, False,
                        "Requires verified Engine normal/height support; an observed node is not proof of equivalence."),
    "TEXTURE_2D": ({"COLOR_ADJUSTMENT", "MIX_OPERATION", "MATH_OPERATION"}, False,
                   "Requires verified color space/filter/mip/UV semantics and bounded texture processing."),
    "PARTIAL_CHANNEL_BAKE": ({"PROCEDURAL_TEXTURE", "LAYERED_SHADER", "UNSUPPORTED_SURFACE_SHADER", "UNSUPPORTED_NODE"}, False,
                            "Requires a shared UV/atlas and runtime channel-composition contract."),
    "COMBINED_IDENTITY": ({"MATH_OPERATION", "MIX_OPERATION", "EXPLICIT_UV_CONNECTION"}, True,
                          "Explicit combination of the four restricted recognitions; never add individual removal counts."),
}
kExactRules = {"CONSTANT_FOLDING", "IDENTITY_MIX", "EXPLICIT_UV", "IDENTITY_MAPPING"}


def _Inputs(event):
    return {value["index"]: value for value in event.get("inputs", [])}


def _MathConstant(event, channel):
    """Prove a tiny finite scalar subset, without rewriting or serializing a replacement graph."""
    if channel == "Normal":
        return False
    inputs = _Inputs(event)
    if not all(index in inputs and isinstance(inputs[index].get("constant"), (float, int)) for index in (0, 1)):
        return False
    first, second = (inputs[index]["constant"] for index in (0, 1))
    if not all(math.isfinite(value) for value in (first, second)):
        return False
    operation = event.get("operation")
    if operation == "ADD":
        value = first + second
    elif operation == "SUBTRACT":
        value = first - second
    elif operation == "MULTIPLY":
        value = first * second
    elif operation == "DIVIDE" and second != 0:
        value = first / second
    else:
        return False
    # Current metadata does not assert Math use_clamp; only values already in the unit interval are proven.
    return math.isfinite(value) and 0 <= value <= 1


def _IdentityMix(event):
    if event.get("blend_type") != "MIX" or event.get("data_type") != "RGBA" or event.get("clamp_result"):
        return False, False
    inputs = _Inputs(event)
    factor = inputs.get(0, {})
    if factor.get("linked") or factor.get("constant") not in (0.0, 1.0):
        return False, False
    selected = (1 if factor["constant"] == 0 else 2) if event["node_type"] == "MIX_RGB" else (6 if factor["constant"] == 0 else 7)
    value = inputs.get(selected, {}).get("constant")
    constant = isinstance(value, (float, int)) or (isinstance(value, list) and all(isinstance(part, (float, int)) for part in value))
    return True, constant


def _ChannelResolved(channel, info, enabled, remaining=None):
    reasons = channel.get("reasons", [])
    if channel["status"] in {"constant", "direct_texture", "not_checked", "not_applicable"}:
        return True
    if not reasons:
        if remaining is not None:
            remaining.add("UNKNOWN_CHANNEL_REPRESENTATION")
        return False
    constant_replacement = False
    resolved = []
    for event in reasons:
        code = event["code"]
        proven = False
        if code == "MATH_OPERATION" and "CONSTANT_FOLDING" in enabled:
            proven = _MathConstant(event, channel["channel"])
            constant_replacement |= proven
        elif code == "MIX_OPERATION" and "IDENTITY_MIX" in enabled:
            proven, constant = _IdentityMix(event)
            constant_replacement |= proven and constant and channel["channel"] != "Normal"
            if constant and channel["channel"] == "Normal":
                proven = False
        elif code == "EXPLICIT_UV_CONNECTION":
            # Production already accepts these coordinates; no hypothetical optimization is needed.
            proven = material_sync.ImageCoordinatesCompatible(event, info)
        resolved.append(proven)
    for index, event in enumerate(reasons):
        if event["code"] in {"IMAGE_SOURCE_NOT_FOUND", "LINKED_EMISSION_STRENGTH"} and not event.get("node_type") and constant_replacement:
            resolved[index] = True
    if remaining is not None:
        remaining.update(event["code"] for event, proven in zip(reasons, resolved) if not proven)
    return all(resolved)


def Remaining(diagnostic, info, enabled):
    remaining = set()
    if diagnostic["policy_requires_bake"] and diagnostic["export_mode"] == "BAKE":
        remaining.add("EXPLICIT_BAKE")
    surface = diagnostic.get("surface") or {}
    if surface.get("code") in {"LAYERED_SHADER", "UNSUPPORTED_SURFACE_SHADER"}:
        remaining.add(surface["code"])
    for channel in diagnostic["channels"]:
        _ChannelResolved(channel, info, enabled, remaining)
    return remaining


def RequiresBake(diagnostic, info, enabled):
    """Only relax proven blockers; every unknown stays on the existing bake route."""
    if not diagnostic["policy_requires_bake"]:
        return False
    if diagnostic["export_mode"] == "BAKE":
        return True
    surface = diagnostic.get("surface") or {}
    if surface.get("code") in {"LAYERED_SHADER", "UNSUPPORTED_SURFACE_SHADER"}:
        return True
    return not all(_ChannelResolved(channel, info, enabled) for channel in diagnostic["channels"])


def _Codes(material):
    diagnostic = material["diagnostic"]
    codes = {reason["code"] for channel in diagnostic["channels"] for reason in channel.get("reasons", [])}
    if diagnostic.get("first_failure"):
        codes.add(diagnostic["first_failure"]["code"])
    return codes


def _IdentityMappingPattern(event):
    defaults = {"Location": [0, 0, 0], "Rotation": [0, 0, 0], "Scale": [1, 1, 1]}
    return bool(event.get("mapping")) and all(not event["mapping"]["inputs"][name]["linked"] and
               event["mapping"]["inputs"][name]["constant"] == value for name, value in defaults.items())


def _Matches(code, material):
    channels = material["diagnostic"]["channels"]
    events = [event for channel in channels for event in channel.get("reasons", [])]
    if code == "COMBINED_IDENTITY":
        return any(_Matches(rule, material) for rule in kExactRules)
    if code == "CONSTANT_FOLDING":
        return any(event["code"] == "MATH_OPERATION" and all(isinstance(_Inputs(event).get(index, {}).get("constant"), (int, float))
                   for index in (0, 1)) for event in events)
    if code == "IDENTITY_MIX":
        return any(event["code"] == "MIX_OPERATION" and event.get("blend_type") == "MIX" and event.get("data_type") == "RGBA"
                   and not _Inputs(event).get(0, {}).get("linked") and _Inputs(event).get(0, {}).get("constant") in (0, 1) for event in events)
    if code == "EXPLICIT_UV":
        return any(event["code"] == "EXPLICIT_UV_CONNECTION" and (event.get("vector_source", {}).get("node_type") == "UVMAP" or
                   (event.get("vector_source", {}).get("node_type") == "TEX_COORD" and event["vector_source"].get("socket") == "UV"))
                   for event in events)
    if code == "IDENTITY_MAPPING":
        return any(_IdentityMappingPattern(event) for event in events)
    if code == "UV_TRANSFORM":
        return any(event.get("mapping") and not _IdentityMappingPattern(event) for event in events)
    if code == "TEXTURE_FACTOR":
        for event in events:
            inputs = _Inputs(event)
            if event["code"] == "MATH_OPERATION" and event.get("operation") == "MULTIPLY":
                if any(value.get("source_node_type") == "TEX_IMAGE" for value in inputs.values()) and any(
                        isinstance(value.get("constant"), (int, float)) for value in inputs.values()):
                    return True
            if event["code"] == "MIX_OPERATION" and event.get("blend_type") == "MULTIPLY":
                offset = 1 if event["node_type"] == "MIX_RGB" else 6
                if inputs.get(offset, {}).get("source_node_type") == "TEX_IMAGE" and inputs.get(offset + 1, {}).get("constant") is not None:
                    return True
        return False
    if code == "NORMAL_STRENGTH":
        return "NORMAL_STRENGTH" in _Codes(material)
    if code == "TEXTURE_2D":
        return any(any(node.get("node_type") == "TEX_IMAGE" for node in channel.get("nodes", [])) and
                   any(event["code"] in kRules[code][0] for event in channel.get("reasons", [])) for channel in channels)
    return bool(_Codes(material) & kRules[code][0])


def Build(materials, bindings, identities, source_materials, source_objects, object_info, check_added=lambda value: None,
          check_current=lambda: None):
    """Re-evaluate all bindings and atlas propagation, then count surviving logical identity classes."""
    material_map = {value["id"]: value for value in materials}
    pointer_map = {value.as_pointer(): key for key, value in source_materials.items()}
    before = {value["id"] for value in identities}
    output = []
    refs = {value["id"]: [] for value in materials}
    for binding in bindings:
        refs[binding["material_id"]].append(binding)
    for material in materials:
        material["opportunity_details"] = []
        for mode in ("full", "preview"):
            material["modes"][mode]["opportunities"] = []
    for code, (reason_codes, exact, engine_changes) in kRules.items():
        check_current()
        enabled = kExactRules if code == "COMBINED_IDENTITY" else {code}
        affected = {material["id"] for material in materials if _Matches(code, material)}
        surviving = set()
        predicate_cache = {}
        remaining_by_material = {}
        remaining_cache = {}

        def Predicate(material, object_id):
            if material is None:
                return False
            material_id = pointer_map.get(material.as_pointer())
            if material_id is None:
                return material_bake.requires_bake(material, source_objects[object_id])
            key = (object_id, material_id)
            if key not in predicate_cache:
                predicate_cache[key] = RequiresBake(material_map[material_id]["diagnostic"], object_info[object_id], enabled)
            return predicate_cache[key]

        if exact:
            for index, binding in enumerate(bindings):
                if index % 256 == 0:
                    check_current()
                if binding["full"]["route"] != "bake":
                    continue
                object_id = binding["object_id"]
                obj = source_objects[object_id]
                material = source_materials[binding["material_id"]]
                still_baked = material_bake._RequiresBakeForObject(material, obj,
                    material_requires_bake=lambda value: Predicate(value, object_id))
                if still_baked:
                    surviving.add(binding["full"]["identity_id"])
                else:
                    affected.add(binding["material_id"])
                remaining_key = (object_id, binding["material_id"])
                if remaining_key not in remaining_cache:
                    remaining_cache[remaining_key] = Remaining(material_map[binding["material_id"]]["diagnostic"], object_info[object_id], enabled)
                remaining = set(remaining_cache[remaining_key])
                if still_baked and not Predicate(material, object_id):
                    remaining.add("OBJECT_ATLAS_REMAINS")
                remaining_by_material.setdefault(binding["material_id"], set()).update(remaining)
        affected_identities = {binding["full"]["identity_id"] for binding in bindings
                               if binding["material_id"] in affected and binding["full"]["identity_id"]}
        for mode in ("full", "preview"):
            for material_id in affected:
                material = material_map[material_id]
                material["modes"][mode]["opportunities"].append(code)
                remaining = set(remaining_by_material.get(material_id, _Codes(material)))
                if exact and material["modes"]["full"]["route"] == "direct":
                    remaining.clear()
                if any(value["full"]["route"] == "unknown" for value in refs[material_id]):
                    remaining.add("UNKNOWN_BINDING_ROUTE")
                detail = {"code": code, "mode": mode,
                    "conditions": ["Restricted proof only; production export is unchanged.", engine_changes],
                    "remaining_blockers": sorted(remaining) if mode == "full" else [],
                    "classification": "proven_lower_bound" if exact else "candidate"}
                material["opportunity_details"].append(detail)
                check_added({"opportunity_details": detail, "mode_opportunity_code": code})
            output.append({"code": code, "mode": mode, "classification": "proven_lower_bound" if exact else "candidate",
                "affected_material_count": len(affected), "affected_identity_count": len(affected_identities) if mode == "full" else 0,
                "provable_removed_identity_count": (len(before - surviving) if mode == "full" else 0) if exact else None,
                "remaining_bake_count": (len(surviving) if mode == "full" else 0) if exact else None,
                "unknown_scope": ["Unrecognized operations/branches, UV mismatch, clamp/color/sampler changes stay unresolved.",
                                  "Production GUID repair/cache/execution and World are not simulated."],
                "representative_evidence": [material_map[key]["name"] + ": " + ", ".join(sorted(_Codes(material_map[key])))
                                            for key in sorted(affected)[:4]],
                "required_engine_changes": engine_changes,
                "limitations": "Single scenarios overlap; do not add counts. Preview already bypasses native material bake. "
                               "Affected materials are matching patterns plus resolved atlas dependents; affected IDs are current required classes. "
                               "Identity partition retains original modifier/spatial/slot/scale dependencies. "
                               "Proof is relative to the existing direct transport contract, not universal shader equivalence."})
    return output
