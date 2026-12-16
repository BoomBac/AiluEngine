"""Owner-thread, metadata-only view of the current exporter. No persistent identity or export side effects."""
import json
import os
import time

import bpy

from . import material_bake, material_sync, mesh_sync, protocol

kMaxChunkBytes = 1024 * 1024
kMaxTotalBytes = 64 * 1024 * 1024
kMaxObjects = 50000
kMaxRows = 200000
kMaxInstancesScanned = 1000000


def _ConstantMetadata(value):
    if value is None:
        return None
    if isinstance(value, (float, int)):
        return float(value)
    if isinstance(value, str):
        return {"type": "string", "value": _Text(value)}
    try:
        return [float(component) for component in value]
    except (TypeError, ValueError):
        return {"type": "unsupported", "value": _Text(type(value).__name__)}


class MaterialDiagnostic:
    """Bounded optional recorder. Decisions are made exclusively by material_sync's production branches."""
    def __init__(self):
        self.channels = []
        self.first_failure = None
        self.surface = None
        self._events = 0

    def Surface(self, code, source, failure=False):
        self.surface = {"code": code, "node_type": source[0].type if source else "", "node_path":
                        [_Text(group.name) for group in source[1]] + [_Text(source[0].name)] if source else []}
        if failure:
            self.first_failure = self.surface.copy()

    def Channel(self, name, socket, groups):
        channel = {"channel": name, "status": "not_applicable" if socket is None or (name == "Normal" and not socket.is_linked) else "constant",
                   "reasons": [], "nodes": []}
        self.channels.append(channel)

        def Record(code, value, context):
            self._events += 1
            if self._events > 4096 or len(context) > 64:
                raise ValueError("Material diagnostic exceeds bounded graph budget")
            link = value.links[0]
            node = link.from_node
            event = {"code": code, "channel": name, "node_type": node.type, "node_name": _Text(node.name),
                     "socket": _Text(value.name), "output_socket": _Text(link.from_socket.name),
                     "node_path": [_Text(group.name) for group in context] + [_Text(node.name)],
                     "operation": _Text(getattr(node, "operation", getattr(node, "blend_type", "")))}
            if len(node.inputs) > 128:
                raise ValueError("analysis_too_large: node input metadata exceeds 128 sockets")
            event["inputs"] = []
            for index, input_socket in enumerate(node.inputs):
                constant = material_sync._constant_input(input_socket, context)
                source = material_sync._shader_source(input_socket, context, with_socket=True) if input_socket.is_linked else None
                event["inputs"].append({"index": index, "name": _Text(input_socket.name), "linked": input_socket.is_linked,
                    "constant": _ConstantMetadata(constant), "source_node_type": source[0].type if source else ""})
            if node.type in {"MIX", "MIX_RGB"}:
                event.update(data_type=getattr(node, "data_type", "RGBA"),
                             clamp_result=getattr(node, "clamp_result", getattr(node, "use_clamp", False)),
                             blend_type=node.blend_type)
            if node.type == "TEX_IMAGE":
                event["image_name"] = _Text(node.image.name_full) if node.image else ""
                event.update(material_sync.ImageCoordinateMetadata(node, context))
            if node.type == "NORMAL_MAP":
                event.update(space=node.space, uv_map=_Text(node.uv_map), strength_linked=node.inputs["Strength"].is_linked,
                             strength=float(node.inputs["Strength"].default_value))
            target = channel["nodes"] if code == "VISITED_NODE" else channel["reasons"]
            if event not in target:
                target.append(event)
        return Record

    def Result(self, name, constant, image, approximations, failure, fallback):
        channel = self.channels[-1]
        channel["status"] = "bake_trigger" if failure else "approximation" if approximations else "direct_texture" if image else channel["status"]
        if constant is not None:
            channel["constant"] = _ConstantMetadata(constant)
        if image:
            channel["image_name"] = _Text(image[0].name_full)
            channel["image_channel"] = image[1]
        channel["approximations"] = sorted(approximations)
        if failure:
            terminal_codes = {"IMAGE_SOURCE_NOT_FOUND", "UNSUPPORTED_NODE", "MATH_OPERATION", "PROCEDURAL_TEXTURE", "GRAPH_LIMIT_OR_CYCLE"}
            terminal = next((event for event in channel["reasons"] if event["code"] in terminal_codes), None)
            if fallback == "LINKED_EMISSION_STRENGTH" or terminal is None:
                channel["reasons"].insert(0, {"code": fallback, "channel": name})
                terminal = channel["reasons"][0]
            if self.first_failure is None:
                self.first_failure = terminal.copy()
                self.first_failure["decision_stage"] = "linked_strength" if fallback == "LINKED_EMISSION_STRENGTH" else "image_resolution"

    def Finish(self):
        if self.first_failure is None:
            channel = next((value for value in self.channels if value["status"] == "approximation"), None)
            if channel:
                self.first_failure = (channel["reasons"][0] if channel["reasons"] else
                                      {"code": "APPROXIMATION_REQUIRED", "channel": channel["channel"]}).copy()
                self.first_failure["decision_stage"] = "final_aggregate"
        for channel in self.channels:
            for event in channel["reasons"]:
                event["role"] = "decisive" if self.first_failure and all(
                    event.get(key) == self.first_failure.get(key) for key in ("code", "channel", "node_path")) else "additional"


def DiagnoseMaterial(material, uv_info=None):
    """No image pixels, GUID assignment, production cache mutation, or exporter operations."""
    recorder = MaterialDiagnostic()
    mode = str(material.get("ailu_export_mode", "AUTO")).upper()
    eligible = material_sync._can_export_direct_uncached(material, recorder, uv_info) if material.use_nodes else True
    if not material.use_nodes:
        recorder.surface = {"code": "NON_NODE_MATERIAL", "node_type": "MATERIAL_PARAMETERS", "node_path": []}
        recorder.channels = [{"channel": name, "status": "constant", "constant": _ConstantMetadata(value), "reasons": [], "nodes": []}
                             for name, value in (("Base Color", material.diffuse_color), ("Roughness", material.roughness), ("Metallic", material.metallic))]
    recorder.Finish()
    own_bake = material_bake._RequiresBake(material, uv_info)
    invisible_helper = bool(recorder.surface and recorder.surface["code"] == "NO_ACTIVE_SURFACE" and material.node_tree and
                            any(node.type == "OUTPUT_MATERIAL" and node.is_active_output for node in material.node_tree.nodes))
    planned_bake = own_bake and not invisible_helper
    override = {"code": "EXPLICIT_" + mode, "role": "override" if mode == "BAKE" else "suppression"} if mode in {"BAKE", "DIRECT"} else None
    if override:
        override["effective"] = bool(material.use_nodes)
        for channel in recorder.channels:
            for event in channel["reasons"]:
                event["role"] = "suppressed" if mode == "DIRECT" else "additional"
    checked = {value["channel"] for value in recorder.channels}
    source = material_sync._principled_source(next((node.inputs["Surface"] for node in material.node_tree.nodes
        if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)) if material.use_nodes else None
    if source:
        recorder.channels.extend({"channel": socket.name, "status": "not_checked", "reasons": [], "nodes": []}
                                 for socket in source[0].inputs if socket.name not in checked)
    return {"export_mode": mode, "route": "bake" if planned_bake else "direct", "direct_eligible": eligible,
            "coordinate_scope": "shared_binding_uv" if uv_info is not None else "source_only; binding UV context is authoritative",
            "policy_requires_bake": own_bake, "surface_eligibility": "invisible_helper" if invisible_helper else "surface_or_fallback",
            "first_failure": (override or recorder.first_failure) if planned_bake else None,
            "direct_eligibility_failure": recorder.first_failure, "override": override,
            "surface": recorder.surface, "channels": recorder.channels,
            "preview": {"route": "direct", "semantics": "current preview bypasses native bake; shader approximation is permitted"}}


def DiagnoseObject(material, obj, source_id):
    reasons = []
    route = material_bake._RequiresBakeForObject(material, obj, reasons)
    return {"route": "bake" if route else "direct", "reasons": reasons,
            "identity_kind": material_bake.BakeIdentityKind(obj), "identity": material_bake.BakeIdentityValue(obj, source_id),
            "identity_scope": "analysis_session_equivalence; production GUID collision repair not simulated",
            "spatial_scan_scope": "conservative_all_nodes"}


def _Text(value, limit=1024):
    value = str(value or "")
    if len(value.encode("utf-8")) > limit:
        raise ValueError("Analysis metadata string exceeds its byte limit")
    return value


def _Pointer(value):
    return value.as_pointer() if value is not None else 0


def _MeshSnapshot(evaluated, depsgraph, mesh=None):
    owned = mesh is None
    if owned:
        mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=depsgraph)
    try:
        if mesh is None:
            raise RuntimeError("Object has no readable evaluated mesh")
        if len(mesh.materials) > kMaxRows:
            raise ValueError("analysis_too_large: evaluated material table exceeds analysis row limit")
        materials = [value.original if value else None for value in mesh.materials]
        for index, slot in enumerate(evaluated.material_slots):
            if index < len(materials) and slot.link == "OBJECT":
                materials[index] = slot.material.original if slot.material else None
        return {"materials": tuple(materials), "has_source_uv": any(layer.active_render for layer in mesh.uv_layers),
                "independent_atlas": material_bake.UsesIndependentAtlas(materials),
                "mesh_name": _Text(mesh.name_full), "has_faces": bool(mesh.polygons),
                "active_uv": _Text(mesh.uv_layers.active.name) if mesh.uv_layers.active else "",
                "render_uv": _Text(next((layer.name for layer in mesh.uv_layers if layer.active_render), ""))}
    finally:
        if owned:
            evaluated.to_mesh_clear()


def _Sources(context, depsgraph):
    """Snapshot generated component metadata while its depsgraph iterator wrapper is valid."""
    prototypes = {}
    direct_objects = mesh_sync.DirectMeshObjects(context, depsgraph, max_objects=kMaxObjects, max_instances=kMaxInstancesScanned)
    for count, instance in enumerate(depsgraph.object_instances, 1):
        if count > kMaxInstancesScanned:
            raise ValueError("Instance scan exceeds bounded analysis budget")
        if not instance.is_instance or instance.object.type != "MESH":
            continue
        evaluated = instance.object
        source = evaluated.original
        parent = instance.parent.original if instance.parent else None
        generated = parent == source
        # Production sync_instances uses one generated prototype per source (the first component).
        key = (_Pointer(source), generated)
        record = prototypes.get(key)
        if record is None:
            if len(prototypes) >= kMaxObjects:
                raise ValueError("Prototype count exceeds analysis object limit")
            record = {"source": source, "generated": generated, "instance_count": 0,
                      "direct": False, "info": _MeshSnapshot(evaluated, depsgraph, evaluated.data) if generated else None}
            prototypes[key] = record
        record["instance_count"] += 1
    records, ordinary = [], {}
    for obj in sorted(direct_objects, key=lambda value: (value.name_full, value.library.filepath if value.library else "")):
        if len(records) >= kMaxObjects:
            raise ValueError("Mesh count exceeds analysis object limit")
        record = {"source": obj, "generated": False, "direct": True, "instance_count": 0, "info": None}
        records.append(record)
        ordinary[_Pointer(obj)] = record
    for record in prototypes.values():
        source = ordinary.get(_Pointer(record["source"])) if not record["generated"] else None
        if source is not None:
            source["instance_count"] += record["instance_count"]
        else:
            records.append(record)
    if len(records) > kMaxObjects:
        raise ValueError("Meshes and prototypes exceed analysis object limit")
    return records


def _SourceImages(material, source_id=None):
    if not material.use_nodes or not material.node_tree:
        return []
    visited, images = set(), {}

    def Input(socket, groups, usage):
        if socket is not None and socket.is_linked:
            Output(socket.links[0].from_socket, groups, usage)

    def Output(socket, groups, usage):
        key = (_Pointer(socket), tuple(_Pointer(group) for group in groups), usage)
        if key in visited:
            return
        if len(visited) >= 4096:
            raise ValueError("Source material graph exceeds bounded analysis budget")
        visited.add(key)
        node = socket.node
        if node.type == "GROUP" and node.node_tree:
            output = next((item for item in node.node_tree.nodes if item.type == "GROUP_OUTPUT" and item.is_active_output), None)
            target = next((item for item in output.inputs if item.identifier == socket.identifier), None) if output else None
            Input(target, groups + (node,), usage)
            return
        if node.type == "GROUP_INPUT" and groups:
            target = next((item for item in groups[-1].inputs if item.identifier == socket.identifier), None)
            Input(target, groups[:-1], usage)
            return
        image = getattr(node, "image", None) if node.type == "TEX_IMAGE" else None
        if image is not None:
            entry = images.setdefault(_Pointer(image), {"image": image, "usages": set()})
            entry["usages"].add(usage)
        for value in node.inputs:
            if value.enabled:
                Input(value, groups, value.name if node.type.startswith("BSDF_") else usage)

    output = next((node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    if output:
        for name in ("Surface", "Volume", "Displacement"):
            Input(output.inputs.get(name), (), name)
    result = []
    for entry in images.values():
        image = entry["image"]
        metadata = {"id": source_id(image)} if source_id else {}
        usage = _Text(", ".join(sorted(entry["usages"])), 512)
        source = getattr(image, "source", "")
        packed = bool(getattr(image, "packed_file", None))
        if packed or source == "GENERATED":
            result.append({**metadata, "name": _Text(image.name_full), "path": "", "usage": usage + (" (packed source)" if packed else " (generated source)"),
                           "kind": "source"})
            continue
        path = _Text(bpy.path.abspath(image.filepath, library=image.library), 4096) if image.filepath else ""
        tiles = list(image.tiles) if source == "TILED" else []
        if len(tiles) > 256:
            raise ValueError("UDIM tile metadata exceeds analysis budget")
        if tiles and "<UDIM>" in path:
            for tile in tiles:
                actual = path.replace("<UDIM>", str(tile.number))
                result.append({**metadata, "name": _Text(image.name_full + " [" + str(tile.number) + "]"), "path": _Text(actual, 4096),
                               "usage": usage, "kind": "source", "exists": os.path.isfile(actual)})
        else:
            item = {**metadata, "name": _Text(image.name_full), "path": path, "usage": usage, "kind": "source"}
            if path:
                item["exists"] = os.path.isfile(path)
            result.append(item)
    return result


def _MaterialReason(material):
    diagnostic = DiagnoseMaterial(material)
    reason = diagnostic["override"] or diagnostic["first_failure"] or diagnostic["surface"]
    return _Text((reason["code"] + (": " + reason["channel"] if reason.get("channel") else "")) if reason else
                 "Current AUTO direct route; this is not full shader-equivalence certification", 4096)


def _PlannedOutputs(material):
    resolution = material_bake._resolution(material)
    names = ["color/alpha"]
    output = next((node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    surface = output.inputs.get("Surface") if output else None
    if surface:
        diffuse = material_sync.is_diffuse_only(surface)
        if material_bake._constant_scalars(surface, diffuse) is None:
            names.append("roughness/metallic")
        if not material_bake._has_zero_emission(surface):
            names.append("emission")
        if material_bake._surface_requires_normal_bake(surface) and material_sync.ObjectBoxBumpSource(material) is None:
            names.append("normal")
    return [{"name": "Planned " + name + " output (" + str(resolution) + "px; may collapse to constants)",
             "path": "", "usage": "current bake plan", "kind": "planned"} for name in names]


def BuildSnapshot(context, check_current=lambda: None, uv_transforms=None):
    """The sole Analyze producer, shared by control transport and the explicit report runner."""
    started = time.perf_counter()
    graph = context.evaluated_depsgraph_get()
    records = _Sources(context, graph)
    from .object_sync import kStaticMergeInstanceThreshold
    static_merge = sum(record["instance_count"] for record in records) >= kStaticMergeInstanceThreshold
    ids, materials, bindings, identities, objects = {}, {}, [], {}, []
    identity_bases, object_identity_bases = {}, {}
    source_materials, source_objects, object_info = {}, {}, {}
    diagnostics_by_context = {}
    row_count = total_bytes = 0
    unknown_slots = 0
    excluded_empty_prototypes = 0

    def Id(kind, value):
        key = (kind, _Pointer(value))
        if key not in ids:
            ids[key] = kind + "_" + str(len(ids) + 1)
        return ids[key]

    def CheckRecord(value, charge=True):
        nonlocal total_bytes
        size = len(json.dumps(value, separators=(",", ":"), allow_nan=False).encode("utf-8"))
        if size > 256 * 1024:
            raise ValueError("analysis_too_large: one detailed record exceeds 256 KiB")
        total_bytes += size if charge else 0
        if total_bytes > kMaxTotalBytes - 32768:
            raise ValueError("analysis_too_large: snapshot exceeds 64 MiB")

    def ContextDiagnostic(material, info):
        key = (_Pointer(material), material_sync.ExportUvKey(info))
        if key not in diagnostics_by_context:
            diagnostic = DiagnoseMaterial(material, info)
            CheckRecord(diagnostic)
            diagnostics_by_context[key] = diagnostic
        return diagnostics_by_context[key]

    with material_bake.ReadOnlyAnalysisSnapshot(graph, [record["source"] for record in records], uv_transforms):
        for record_index, record in enumerate(records):
            check_current()
            source = record["source"]
            info = record["info"] or _MeshSnapshot(source.evaluated_get(graph), graph)
            if not record["direct"] and not info["has_faces"] and (not record["generated"] or static_merge):
                # sync_instances skips non-generated prototypes before material export when no geometry exists.
                # Static merging also drops generated empty payloads before collecting prototype materials.
                excluded_empty_prototypes += 1
                continue
            if not record["generated"]:
                material_bake._session_evaluated_info[_Pointer(source)] = info
            object_id = Id("object", source) + ("_component" if record["generated"] else "")
            source_objects[object_id], object_info[object_id] = source, info
            item = {"id": object_id, "name": _Text(source.name_full + (" [Generated prototype]" if record["generated"] else "")),
                    "mesh_name": info["mesh_name"], "instance_count": record["instance_count"], "materials": [],
                    "source_uv": info["has_source_uv"], "has_faces": info["has_faces"], "direct_object": record["direct"],
                    "source_kind": "generated_prototype" if record["generated"] else "object" if record["direct"] else "external_prototype"}
            row_count += 1
            for slot, material in enumerate(info["materials"]):
                if material is None:
                    unknown_slots += 1
                    value = {"slot": slot, "id": "", "name": "<empty evaluated slot>", "bake_status": "unknown",
                             "reason": "Sparse evaluated material slot is empty", "textures": []}
                else:
                    material_id = Id("material", material)
                    if material_id not in materials:
                        source_materials[material_id] = material
                        diagnostic = ContextDiagnostic(material, None)
                        materials[material_id] = {"kind": "material", "id": material_id, "name": _Text(material.name_full),
                            "library": _Text(material.library.filepath, 4096) if material.library else "", "diagnostic": diagnostic,
                            "bake_resolution": material_bake._resolution(material),
                            "source_textures": _SourceImages(material, lambda value: Id("image", value)), "modes": {},
                            "_bindings": [], "_contexts": set()}
                    entry = materials[material_id]
                    context_info = None if record["generated"] else info
                    entry["_contexts"].add(material_sync.ExportUvKey(context_info))
                    diagnostic = ContextDiagnostic(material, context_info)
                    reasons = []
                    if diagnostic["surface_eligibility"] == "invisible_helper":
                        route = "direct"
                        reasons = [{"code": "NO_ACTIVE_SURFACE", "role": "surface_omission"}]
                    elif record["generated"]:
                        # sync_instances exports generated component materials with obj=None, bypassing native bake.
                        route = "direct"
                        reasons = [{"code": "GENERATED_OBJECTLESS_APPROXIMATION", "role": "approximation"}]
                    else:
                        planned = material_bake._RequiresBakeForObject(material, source, reasons)
                        route = "bake" if planned else "direct"
                        if planned and not info["has_faces"]:
                            route = "unknown"
                            reasons.append({"code": "NO_EVALUATED_FACES", "role": "execution_ineligible"})
                    identity_id = ""
                    identity_kind = "not_applicable"
                    if route == "bake":
                        source_pointer = _Pointer(source)
                        if source_pointer not in object_identity_bases:
                            base = material_bake.BakeIdentityValue(source, lambda value: Id("source", value))
                            base_size = len(base.encode("utf-8"))
                            if base_size > kMaxChunkBytes or total_bytes + base_size > kMaxTotalBytes - 32768:
                                raise ValueError("analysis_too_large: identity metadata exceeds bounded budget")
                            if base not in identity_bases:
                                identity_bases[base] = len(identity_bases) + 1
                                total_bytes += base_size
                            object_identity_bases[source_pointer] = (identity_bases[base], material_bake.BakeIdentityKind(source))
                        base_id, identity_kind = object_identity_bases[source_pointer]
                        key = (base_id, material_id)
                        if key not in identities:
                            identities[key] = {"kind": "identity", "id": "identity_" + str(len(identities) + 1),
                                "material_id": material_id, "mode": "full", "resolution": material_bake._resolution(material),
                                "identity_kind": identity_kind, "ref_count": 0}
                        identity_record = identities[key]
                        identity_record["ref_count"] += 1
                        identity_id = identity_record["id"]
                        identity_kind = identity_record["identity_kind"]
                    binding = {"kind": "binding", "id": "binding_" + str(len(bindings) + 1), "material_id": material_id,
                        "object_id": object_id, "object_name": item["name"], "slot": slot, "instance_count": record["instance_count"],
                        "direct_object": record["direct"], "scene_row_id": row_count + 1,
                        "full": {"route": route, "identity_id": identity_id, "identity_kind": identity_kind, "reasons": reasons,
                            "own_requires_bake": diagnostic["policy_requires_bake"],
                            "first_failure": {key: value for key, value in (diagnostic["first_failure"] or {}).items()
                                              if key in {"code", "channel", "node_path", "node_type"}},
                            "graph_reasons": sorted({event["code"] for channel in diagnostic["channels"] for event in channel["reasons"]}),
                            "uv_context": {key: info[key] for key in ("active_uv", "render_uv", "independent_atlas")}},
                        "preview": {"route": "approximation", "identity_id": "", "reasons": []}}
                    planned_channels = material_sync.PlanChannels(material, context_info, native_fallback=route == "bake")
                    binding["full"]["shared_bake_output_eligible"] = route == "bake" and not record["generated"] and material_bake.SharedBakeEligibility(source)
                    binding["full"]["channel_routes"] = {}
                    for channel in ("color", "normal", "roughness", "metallic", "emission"):
                        channel_route = planned_channels.get(channel)
                        label = "native_candidate" if route == "bake" else "legacy_direct"
                        channel_value = {"route": label}
                        if channel_route:
                            recipe = channel_route.get("recipe")
                            channel_value["route"] = ("processed_texture" if recipe and recipe.get("processed") else channel_route["kind"])
                            if recipe:
                                channel_value.update(source_image=Id("image", recipe["image"]),
                                    source_uv_transform=list(recipe.get("uv_transform", (1., 1., 0., 0.))))
                        binding["full"]["channel_routes"][channel] = channel_value
                    bindings.append(binding)
                    entry["_bindings"].append(binding)
                    first = diagnostic["override"] or diagnostic["first_failure"]
                    reason = first["code"] if first else "Current direct route; shader equivalence is not certified"
                    if reasons:
                        reason = reasons[0]["code"] + "; " + reason
                    textures = entry["source_textures"] + (_PlannedOutputs(material) if route == "bake" else [])
                    value = {"slot": slot, "id": material_id, "name": entry["name"], "bake_status": route,
                             "reason": _Text(reason, 4096), "textures": textures}
                    CheckRecord(binding)
                row_count += 1 + len(value["textures"])
                if row_count > kMaxRows or len(bindings) + len(identities) + len(materials) + 1 > kMaxRows:
                    raise ValueError("analysis_too_large: tree or detail record count exceeds 200000")
                item["materials"].append(value)
            CheckRecord(item)
            objects.append(item)

        for entry in materials.values():
            refs = entry.pop("_bindings")
            contexts = entry.pop("_contexts")
            if len(contexts) == 1:
                entry["diagnostic"] = diagnostics_by_context[(_Pointer(source_materials[entry["id"]]), next(iter(contexts)))]
            for mode in ("full", "preview"):
                routes = {binding[mode]["route"] for binding in refs}
                codes = {reason["code"] for binding in refs for reason in binding[mode]["reasons"]}
                graph_codes = {reason["code"] for channel in entry["diagnostic"]["channels"] for reason in channel["reasons"]}
                if mode == "preview" or entry["diagnostic"]["export_mode"] != "DIRECT":
                    codes.update(graph_codes if mode == "preview" else
                                 {code for binding in refs for code in binding["full"]["graph_reasons"]})
                if mode == "full":
                    codes.update(binding["full"]["first_failure"]["code"] for binding in refs
                                 if binding["full"]["route"] == "bake" and binding["full"]["first_failure"])
                entry["modes"][mode] = {"route": next(iter(routes)) if len(routes) == 1 else "mixed",
                    "object_ref_count": len({binding["object_id"] for binding in refs}), "slot_ref_count": len(refs),
                    "expanded_object_ref_count": sum((1 if binding["direct_object"] else 0) + binding["instance_count"]
                                                     for binding in {binding["object_id"]: binding for binding in refs}.values()),
                    "bake_identity_count": len({binding[mode]["identity_id"] for binding in refs if binding[mode]["identity_id"]}),
                    "reasons": sorted(codes), "allowed_approximation_reasons": sorted(graph_codes) if mode == "preview" else []}
            CheckRecord(entry)
        from . import analysis_opportunities, analysis_timing
        opportunities = analysis_opportunities.Build(list(materials.values()), bindings, list(identities.values()),
                                                     source_materials, source_objects, object_info, check_added=CheckRecord, check_current=check_current)
        timing = analysis_timing.MatchTiming({}, None, "full", {}, {})
        for entry in materials.values():
            CheckRecord(entry, charge=False)

    for value in identities.values():
        CheckRecord(value)
    identity_by_id = {value["id"]: value for value in identities.values()}
    modes = {}
    for mode in ("full", "preview"):
        baked = [binding for binding in bindings if binding[mode]["route"] == "bake"]
        groups = {name: {} for name in ("decision", "potential_blockers", "identity", "suppressed", "allowed_approximation")}

        def Aggregate(group, codes, binding):
            for code in codes:
                sets = groups[group].setdefault(code, [set(), set(), set()])
                for target, value in zip(sets, (binding["material_id"], binding["id"], binding[mode]["identity_id"])):
                    if value:
                        target.add(value)

        for binding in bindings:
            diagnostic = materials[binding["material_id"]]["diagnostic"]
            graph_codes = (set(binding["full"]["graph_reasons"]) if mode == "full" else
                           {reason["code"] for channel in diagnostic["channels"] for reason in channel["reasons"]})
            if mode == "preview":
                Aggregate("allowed_approximation", graph_codes, binding)
                continue
            Aggregate("suppressed" if diagnostic["export_mode"] == "DIRECT" else "potential_blockers", graph_codes, binding)
            if binding[mode]["route"] == "bake":
                codes = {reason["code"] for reason in binding[mode]["reasons"]}
                if binding["full"]["first_failure"]:
                    codes.add(binding["full"]["first_failure"]["code"])
                Aggregate("decision", codes, binding)
                identity_record = identity_by_id[binding[mode]["identity_id"]]
                Aggregate("identity", {identity_record["identity_kind"]}, binding)

        def Histogram(values):
            return [{"code": code, "material_count": len(sets[0]), "binding_count": len(sets[1]), "identity_count": len(sets[2])}
                    for code, sets in sorted(values.items(), key=lambda pair: (-len(pair[1][2]), -len(pair[1][0]), pair[0]))]
        baked_sources = len({binding["material_id"] for binding in baked})
        identity_count = len({binding[mode]["identity_id"] for binding in baked})
        modes[mode] = {"source_material_count": len(materials), "unused_material_count": len(bpy.data.materials) - len(materials),
            "source_texture_count": len({texture["id"] for entry in materials.values() for texture in entry["source_textures"]}),
            "route_counts": {route: sum(entry["modes"][mode]["route"] == route for entry in materials.values())
                             for route in ("direct", "bake", "mixed", "approximation", "unknown", "not_exported")},
            "object_count": len(objects), "instance_count": sum(value["instance_count"] for value in objects),
            "slot_ref_count": len(bindings), "empty_slot_count": unknown_slots, "bake_binding_count": len(baked),
            "bake_required_source_material_count": baked_sources, "unique_bake_identity_count": identity_count,
            "unknown_binding_count": sum(binding[mode]["route"] == "unknown" for binding in bindings),
            "identity_amplification_ratio": identity_count / baked_sources if baked_sources else None,
            "reason_histogram": Histogram(groups["decision"]), "reason_groups": {name: Histogram(values) for name, values in groups.items()},
            "actual_executed_bakes": None, "actual_bake_seconds": None}
    summary = {"kind": "summary", "header": {"schema_version": 1, "scene_name": _Text(context.scene.name_full),
        "source_path": _Text(bpy.data.filepath, 4096), "available_modes": ["full", "preview"],
        "duration_ms": (time.perf_counter() - started) * 1000,
        "coverage": {"enumeration": "production DirectMeshObjects and depsgraph prototype equivalence",
            "binding_unit": "source/prototype material slot; instances counted separately; static merging does not add material identities",
            "identity": "analysis-session equivalence; production GUID collision repair not simulated",
            "generated": "first generated component per source, matching sync_instances object-less route",
            "world": "excluded; Preview may still bake World", "cache_execution": "not evaluated",
            "excluded_empty_prototypes": excluded_empty_prototypes, "static_merge": static_merge,
            "all_material_slots": True, "complete": True},
        "warnings": ["Required identities are a plan, not executed bakes, Cycles passes, cache misses or elapsed time.",
                     "Reason histogram uses actual decisions and object promotions; overlapping categories cannot be added."]}, "modes": modes,
        "opportunities": opportunities, "timing": timing}
    CheckRecord(summary)
    return {"summary": summary, "objects": objects, "materials": list(materials.values()),
            "bindings": bindings, "identities": list(identities.values())}


def Analyze(context, link, request_id):
    """Publish one complete snapshot through the existing bounded manual-control messages."""
    epoch, scene = link.connection_epoch, _Pointer(context.scene)
    total_bytes = 0
    last_progress = time.monotonic()

    def CheckCurrent():
        if not link.connected or link.connection_epoch != epoch or _Pointer(context.scene) != scene:
            raise ConnectionError("Analysis connection or scene changed")

    def Send(kind, value, final=False):
        nonlocal total_bytes
        CheckCurrent()
        size = len(json.dumps(value, separators=(",", ":"), allow_nan=False).encode("utf-8"))
        if size > kMaxChunkBytes or total_bytes + size + (0 if final else 32768) > kMaxTotalBytes:
            raise ValueError("analysis_too_large: metadata byte limit exceeded")
        link.send_json(kind, value)
        total_bytes += size

    def CheckAndProgress():
        nonlocal last_progress
        CheckCurrent()
        if time.monotonic() - last_progress >= 5:
            Send(protocol.CONTROL_RESULT, {"request_id": request_id, "action": "analyze", "status": "started",
                                           "message": "Reading bounded material metadata"})
            last_progress = time.monotonic()

    began = False
    try:
        Send(protocol.ANALYSIS_BEGIN, {"request_id": request_id, "scene_name": _Text(context.scene.name_full),
            "source_path": _Text(bpy.data.filepath, 4096), "analyzer_schema": 1})
        began = True
        snapshot = BuildSnapshot(context, CheckAndProgress, getattr(link, "uv_transforms_supported", material_bake._uv_transform_supported))
        index = 0
        for field, values in (("objects", snapshot["objects"]), ("details", [snapshot["summary"]] + snapshot["materials"] +
                               snapshot["bindings"] + snapshot["identities"])):
            chunk, size = [], 512
            for value in values:
                item_size = len(json.dumps(value, separators=(",", ":"), allow_nan=False).encode("utf-8")) + 1
                if item_size + 512 > kMaxChunkBytes:
                    raise ValueError("analysis_too_large: record exceeds message budget")
                if chunk and size + item_size > kMaxChunkBytes:
                    Send(protocol.ANALYSIS_CHUNK, {"request_id": request_id, "index": index, "objects": chunk if field == "objects" else [],
                                                  "details": chunk if field == "details" else []})
                    index += 1
                    chunk, size = [], 512
                chunk.append(value)
                size += item_size
            if chunk:
                Send(protocol.ANALYSIS_CHUNK, {"request_id": request_id, "index": index, "objects": chunk if field == "objects" else [],
                                              "details": chunk if field == "details" else []})
                index += 1
        Send(protocol.ANALYSIS_END, {"request_id": request_id, "status": "completed"}, final=True)
        return True
    except Exception as error:
        if began and link.connected and link.connection_epoch == epoch:
            message = str(error).encode("utf-8")[:4096].decode("utf-8", errors="ignore")
            Send(protocol.ANALYSIS_END, {"request_id": request_id, "status": "failed", "message": message}, final=True)
        raise

