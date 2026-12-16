"""Object-specific native Cycles conversion for graphs outside the direct PBR transport contract."""
import os
import time
import uuid
import copy
from collections import OrderedDict
from contextlib import contextmanager

import bpy
import numpy as np

from . import diagnostics, identity, protocol
from .mesh_sync import IsMeshSource, _temp_dir

_meshes = OrderedDict()
_payloads = OrderedDict()
_payload_proofs = {}
_shared_payload_facts = OrderedDict()
_mesh_proofs = {}
_session_image_proofs = {}
_session_geometry_proofs = {}
_session_payload_proofs = {}
_session_proof_serial = 0
kPayloadCacheLimit = 4096
kChannelRoutingVersion = "single_closure_channel_uv_v2"
_baking = False
_session_scene = None
_session_active = False
_session_device = "CPU"
_session_timings = None
_png_encoder = None
_session_depsgraph = None
_session_evaluated_info = {}
_session_material_analysis = {}
_session_object_analysis = {}
_session_source_materials = set()
_session_source_objects = set()


_sync_mode = "full"
_policy_depth = 0
_cache_mode = "full"
_uv_transform_supported = True


def IsPreview():
    return _sync_mode == "preview"


@contextmanager
def ExportPolicy(mode="full", uv_transforms=None):
    """One main-thread export owns its mode; nested work cannot silently change it."""
    global _sync_mode, _policy_depth, _cache_mode, _uv_transform_supported
    uv_transforms = _uv_transform_supported if uv_transforms is None else bool(uv_transforms)
    if mode not in {"preview", "full"}:
        raise ValueError("Invalid export policy mode")
    if _policy_depth and (mode != _sync_mode or uv_transforms != _uv_transform_supported):
        raise RuntimeError("Cannot switch sync mode inside an active export")
    previous = (_sync_mode, _uv_transform_supported)
    if not _policy_depth and _cache_mode != (mode, uv_transforms):
        invalidate()
        from . import material_sync
        material_sync.invalidate_image_cache()
        _cache_mode = (mode, uv_transforms)
    _sync_mode = mode
    _uv_transform_supported = uv_transforms
    _policy_depth += 1
    try:
        yield
    finally:
        _policy_depth -= 1
        _sync_mode, _uv_transform_supported = previous


def _ClearExportAnalysis():
    _session_material_analysis.clear()
    _session_object_analysis.clear()
    _session_evaluated_info.clear()
    _session_image_proofs.clear()
    _session_geometry_proofs.clear()
    _session_payload_proofs.clear()
    from . import material_sync
    material_sync.ClearExportAnalysis()


def _MaterialAnalysis(material, kind, analyze):
    diagnostics.Count("material_analysis_calls")
    key = material.as_pointer() if material is not None else 0
    cache = _session_material_analysis.setdefault(key, {}) if _session_active and key in _session_source_materials else None
    if cache is not None and kind in cache:
        diagnostics.Count("material_analysis_cache_hits")
        return cache[kind]
    diagnostics.Count("material_analysis_cache_misses")
    result = bool(analyze())
    if cache is not None:
        cache[kind] = result
    return result


def _ObjectAnalysis(obj):
    if _session_active and obj is not None and obj.as_pointer() in _session_source_objects:
        return _session_object_analysis.setdefault(obj.as_pointer(), {})
    return None


@contextmanager
def _Measure(name):
    started = time.perf_counter()
    try:
        with diagnostics.Measure(name):
            yield
    finally:
        if _session_timings is not None:
            _session_timings[name] = _session_timings.get(name, 0.0) + time.perf_counter() - started


@contextmanager
def _MetadataSnapshot(depsgraph, objects, mode, uv_transforms=None):
    """Own temporary route caches only; never starts a device, PNG worker or bake scene."""
    global _session_active, _session_depsgraph, _session_material_analysis, _session_object_analysis, _session_evaluated_info
    global _session_source_materials, _session_source_objects, _sync_mode, _uv_transform_supported
    if _session_active:
        raise RuntimeError("Material export is busy; analysis cannot enter its snapshot")
    previous = (_session_active, _session_depsgraph, _session_material_analysis, _session_object_analysis,
                _session_evaluated_info, _session_source_materials, _session_source_objects, _sync_mode, _uv_transform_supported)
    try:
        _sync_mode = mode
        if uv_transforms is not None:
            _uv_transform_supported = bool(uv_transforms)
        _session_active = True
        _session_depsgraph = depsgraph
        _session_material_analysis = {}
        _session_object_analysis = {}
        _session_evaluated_info = {}
        _session_source_materials = {material.as_pointer() for material in bpy.data.materials}
        _session_source_objects = {obj.as_pointer() for obj in objects}
        yield
    finally:
        (_session_active, _session_depsgraph, _session_material_analysis, _session_object_analysis,
         _session_evaluated_info, _session_source_materials, _session_source_objects, _sync_mode, _uv_transform_supported) = previous


@contextmanager
def ReadOnlyAnalysisSnapshot(depsgraph, objects, uv_transforms=None):
    # Analyze always describes the complete route, even when the last authorized link mode was preview.
    with _MetadataSnapshot(depsgraph, objects, "full", uv_transforms):
        yield


@contextmanager
def ExportSession():
    """Own optional FullSync scratch scene and diagnostics; nested exports retain the outer owner."""
    global _session_active, _session_scene, _session_device, _session_timings, _png_encoder
    global _session_depsgraph, _session_proof_serial
    if _session_active:
        yield
        return
    if IsPreview():
        with _MetadataSnapshot(bpy.context.evaluated_depsgraph_get(), bpy.data.objects, "preview"):
            yield
        return
    _session_active = True
    _session_proof_serial += 1
    _session_timings = {}
    started = time.perf_counter()
    preferences = None
    previous_devices = []
    previous_backend = None
    try:
        _ClearExportAnalysis()
        _session_source_materials.clear()
        _session_source_objects.clear()
        _session_source_materials.update(material.as_pointer() for material in bpy.data.materials)
        _session_source_objects.update(obj.as_pointer() for obj in bpy.data.objects)
        from . import material_sync
        material_sync.BeginExportAnalysis()
        if os.environ.get("AILU_BLENDER_BAKE_REUSE_DEPSGRAPH", "1") == "1":
            with _Measure("source_depsgraph_initial"):
                _session_depsgraph = bpy.context.evaluated_depsgraph_get()
        backend = os.environ.get("AILU_BLENDER_BAKE_DEVICE", "CPU").upper()
        if backend != "CPU":
            if backend not in {"CUDA", "OPTIX"}:
                raise ValueError(f"Unsupported diagnostic bake device: {backend}")
            preferences = bpy.context.preferences.addons["cycles"].preferences
            previous_backend = preferences.compute_device_type
            preferences.refresh_devices()
            previous_devices = [(device, device.use) for device in preferences.devices]
            preferences.compute_device_type = backend
            preferences.refresh_devices()
            found = False
            for device in preferences.devices:
                device.use = device.type == backend and "NVIDIA" in device.name.upper()
                found |= device.use
            if not found:
                raise RuntimeError(f"No NVIDIA {backend} device available for bake experiment")
            _session_device = "GPU"
        if os.environ.get("AILU_BLENDER_BAKE_REUSE_SCENE", "0") == "1":
            _session_scene = _temporary_scene()
        png_mode = os.environ.get("AILU_BLENDER_BAKE_PNG_PROCESS", "AUTO").upper()
        if png_mode != "0":
            from .png_encoder import PngEncoder
            if png_mode == "1" or (png_mode == "AUTO" and PngEncoder.IsAvailable()):
                try:
                    _png_encoder = PngEncoder(_temp_dir())
                except OSError:
                    if png_mode != "AUTO":
                        raise
                    print("[BlenderLiveLink] PNG worker unavailable; using native image saving")
        yield
        FlushMaterials()
    except Exception:
        # Async image failure can leave cached paths unpublished or incomplete; never reuse that snapshot.
        invalidate()
        raise
    finally:
        cleanup_started = time.perf_counter()
        try:
            if _png_encoder:
                _png_encoder.Close()
        finally:
            _png_encoder = None
            try:
                if _session_scene:
                    bpy.data.scenes.remove(_session_scene)
            finally:
                _session_scene = None
                try:
                    if preferences:
                        preferences.compute_device_type = previous_backend
                        for device, enabled in previous_devices:
                            device.use = enabled
                finally:
                    try:
                        phases = " ".join(f"{name}={value * 1000:.2f}ms" for name, value in _session_timings.items())
                        total_ms = (time.perf_counter() - started) * 1000
                        print(f"[BlenderLiveLink] Bake session: total={total_ms:.2f}ms {phases}")
                    finally:
                        _session_timings = None
                        _session_depsgraph = None
                        _session_material_analysis.clear()
                        _session_object_analysis.clear()
                        _session_evaluated_info.clear()
                        _session_source_materials.clear()
                        _session_source_objects.clear()
                        _session_image_proofs.clear()
                        _session_geometry_proofs.clear()
                        _session_payload_proofs.clear()
                        _session_device = "CPU"
                        _session_active = False
                        from . import material_sync
                        material_sync.EndExportAnalysis()
                        diagnostics.Record("session_cleanup", time.perf_counter() - cleanup_started)


def _ReleaseScene(scene):
    if scene and scene != _session_scene:
        bpy.data.scenes.remove(scene)


def FlushMaterials():
    if _png_encoder:
        _png_encoder.Drain(wait=True)
    from . import bake_cache_proof
    for guid, proof in tuple(_payload_proofs.items()):
        if proof[1] is None and guid in _payloads:
            if _png_encoder:
                _png_encoder.WaitPaths(_payloads[guid])
            _payload_proofs[guid] = (proof[0], bake_cache_proof.Outputs(_payloads[guid]), proof[2])


def _SendMaterial(value, link):
    if _png_encoder:
        _png_encoder.QueueMaterial(value, link)
    else:
        link.send_json(protocol.MATERIAL_UPSERT, value)


def invalidate():
    _ClearExportAnalysis()
    _payloads.clear()
    _payload_proofs.clear()
    _shared_payload_facts.clear()
    _mesh_proofs.clear()
    for mesh in _meshes.values():
        try:
            if mesh.as_pointer():
                bpy.data.meshes.remove(mesh)
        except ReferenceError:
            pass
    _meshes.clear()


def _GeometryProof(obj):
    from . import bake_cache_proof
    key = obj.as_pointer()
    if _session_active and key in _session_geometry_proofs:
        return _session_geometry_proofs[key]
    try:
        with _Measure("bake_cache_geometry_proof"):
            result = bake_cache_proof.Geometry(obj, _session_depsgraph or bpy.context.evaluated_depsgraph_get())
    except (AttributeError, OSError, ReferenceError, RuntimeError, TypeError, ValueError) as error:
        diagnostics.Count("bake_cache_geometry_unproven")
        diagnostics.Record("bake_cache_geometry_unproven", 0, resource=obj.name_full, reason=str(error))
        result = None
    if _session_active:
        _session_geometry_proofs[key] = result
    return result


def _PayloadProof(material, obj, resolution):
    from . import bake_cache_proof
    key = (material.as_pointer(), obj.as_pointer(), resolution)
    if _session_active and key in _session_payload_proofs:
        return _session_payload_proofs[key]
    try:
        with _Measure("bake_cache_input_proof"):
            geometry = _GeometryProof(obj)
            if geometry is None:
                raise ValueError("Evaluated geometry was not proven")
            image_memo = _session_image_proofs if _session_active else {}
            graph = bake_cache_proof.Tree(material.node_tree, image_memo, bpy) if material.use_nodes else ()
            spatial = _uses_spatial_coordinates(material) or bake_cache_proof.UsesObjectContext(material.node_tree)
            result = bake_cache_proof.Digest((bake_cache_proof.kProofVersion, kChannelRoutingVersion, identity.get_session_guid(bpy.context.scene),
                resolution, _cache_mode, material_guid(material, obj), geometry, graph,
                tuple(material.diffuse_color), material.roughness, material.metallic, material.use_backface_culling,
                tuple((name, material.get(name)) for name in ("ailu_export_mode", "ailu_alpha_mode", "ailu_alpha_cutoff")),
                tuple((slot.link, slot.material.as_pointer() if slot.material else 0) for slot in obj.material_slots),
                tuple(tuple(row) for row in obj.matrix_world) if spatial else (), tuple(obj.color), obj.pass_index))
    except (AttributeError, OSError, ReferenceError, RuntimeError, TypeError, ValueError) as error:
        diagnostics.Count("bake_cache_input_unproven")
        diagnostics.Record("bake_cache_input_unproven", 0, resource=material.name_full, reason=str(error))
        result = None
    if _session_active:
        _session_payload_proofs[key] = result
    return result


def _PayloadHit(material, obj, resolution):
    from . import bake_cache_proof
    guid = material_guid(material, obj)
    if guid not in _payloads:
        return False
    expected = _PayloadProof(material, obj, resolution)
    proof = _payload_proofs.get(guid)
    snapshot_only = expected is None and proof is not None and proof[0] is None and _session_active and proof[2] == _session_proof_serial
    input_valid = proof is not None and proof[0] == expected and (expected is not None or snapshot_only)
    if input_valid and _png_encoder:
        # Worker failures abort the snapshot; they must not become a cache miss followed by a retry on a failed worker.
        _png_encoder.WaitPaths(_payloads[guid])
    try:
        if not input_valid:
            raise ValueError("Bake inputs changed or are not proven")
        value = _payloads[guid]
        with _Measure("bake_cache_output_proof"):
            actual = bake_cache_proof.Outputs(value)
        if proof[1] is not None and proof[1] != actual:
            raise ValueError("Bake output changed")
        _payload_proofs[guid] = (expected, actual, proof[2])
        if snapshot_only:
            diagnostics.Count("bake_cache_snapshot_only_hits")
        _payloads.move_to_end(guid)
        return True
    except (OSError, ReferenceError, RuntimeError, TypeError, ValueError):
        diagnostics.Count("bake_cache_validation_misses")
        _payloads.pop(guid, None)
        _payload_proofs.pop(guid, None)
        return False


def _CachePayload(guid, input_proof, value, verified_outputs=None):
    from . import bake_cache_proof
    _payloads[guid] = value
    # Native saves are complete now. Worker files acquire their first proof only after WaitPaths confirms publication.
    output_proof = verified_outputs if verified_outputs is not None else bake_cache_proof.Outputs(value) if _png_encoder is None else None
    _payload_proofs[guid] = (input_proof, output_proof, _session_proof_serial if _session_active else None)
    _payloads.move_to_end(guid)
    while len(_payloads) > kPayloadCacheLimit:
        retired, _ = _payloads.popitem(last=False)
        _payload_proofs.pop(retired, None)
        diagnostics.Count("bake_cache_evictions")


def SharedBakeEligibility(obj):
    """Metadata eligibility only. A hit also requires evaluated geometry and complete graph/image/output proofs."""
    from . import bake_dependencies
    if obj is None or not IsMeshSource(obj):
        return False
    info = EvaluatedMeshInfo(obj)
    if not info["has_source_uv"] or info["independent_atlas"] or info["active_uv"] != info["render_uv"]:
        return False
    matrix = np.asarray([tuple(row) for row in obj.matrix_world], dtype=np.float64)
    if not np.isfinite(matrix).all() or not np.array_equal(matrix[3], (0., 0., 0., 1.)):
        return False
    linear = matrix[:3, :3]
    lengths = np.linalg.norm(linear, axis=0)
    if np.min(lengths) <= 1e-8 or np.linalg.det(linear) <= 0.0:
        return False
    basis = linear / lengths
    if np.max(np.abs(basis.T @ basis - np.eye(3))) > 1e-6:
        return False
    for material in info["materials"]:
        if not material:
            continue
        if not bake_dependencies.UsesOnlyUv(material):
            return False
        output = (next((node for node in material.node_tree.nodes if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
                  if material.use_nodes else None)
        if output and _surface_requires_normal_bake(output.inputs["Surface"]):
            return False
    return True


def _SharedBakeProof(material, obj, resolution):
    from . import bake_cache_proof
    key = ("shared_uv", material.as_pointer(), obj.as_pointer(), resolution)
    if _session_active and key in _session_payload_proofs:
        return _session_payload_proofs[key]
    result = None
    try:
        if SharedBakeEligibility(obj):
            geometry = _GeometryProof(obj)
            if geometry is not None:
                graph = bake_cache_proof.Tree(material.node_tree, _session_image_proofs if _session_active else {}, bpy) if material.use_nodes else ()
                result = bake_cache_proof.Digest(("shared_uv_outputs_v1", kChannelRoutingVersion, _cache_mode, resolution,
                    identity.get_guid(material), obj.data.as_pointer(), geometry, graph, tuple(obj.matrix_world.to_scale()),
                    tuple((slot.link, slot.material.as_pointer() if slot.material else 0) for slot in obj.material_slots),
                    tuple(material.diffuse_color), material.roughness, material.metallic, material.use_backface_culling,
                    tuple((name, material.get(name)) for name in ("ailu_export_mode", "ailu_alpha_mode", "ailu_alpha_cutoff"))))
    except (AttributeError, OSError, ReferenceError, RuntimeError, TypeError, ValueError):
        result = None
    if _session_active:
        _session_payload_proofs[key] = result
    return result


def _ReuseSharedBake(material, obj, resolution, link=None):
    from . import bake_cache_proof
    proof = _SharedBakeProof(material, obj, resolution)
    fact = _shared_payload_facts.get(proof) if proof else None
    if fact is None:
        return False
    source_guid, source_input = fact
    source = _payloads.get(source_guid)
    source_proof = _payload_proofs.get(source_guid)
    if source is None or source_proof is None or source_proof[0] != source_input:
        _shared_payload_facts.pop(proof, None)
        diagnostics.Count("bake_shared_output_validation_misses")
        return False
    # Worker failures and transport failures abort the snapshot; they are never ordinary cache misses.
    if _png_encoder:
        _png_encoder.WaitPaths(source)
    try:
        actual = bake_cache_proof.Outputs(source)
        if ((source_proof[1] is None and _png_encoder is None) or (source_proof[1] is not None and source_proof[1] != actual)):
            raise ValueError("Shared payload output is not proven")
    except (OSError, ReferenceError, TypeError, ValueError):
        _shared_payload_facts.pop(proof, None)
        diagnostics.Count("bake_shared_output_validation_misses")
        return False
    guid = material_guid(material, obj)
    own_input = _PayloadProof(material, obj, resolution)
    if own_input is None:
        return False
    value = copy.deepcopy(source)
    value.update(material_guid=guid, name=material.name_full + "@" + obj.name_full)
    _CachePayload(guid, own_input, value, verified_outputs=actual)
    _shared_payload_facts.move_to_end(proof)
    diagnostics.Count("bake_shared_output_hits")
    if link is not None:
        _SendMaterial(value, link)
    return True


@diagnostics.Timed("material_analysis")
def requires_bake(material, obj=None):
    if not material or IsPreview():
        return False
    from .material_sync import ExportUvKey
    info = EvaluatedMeshInfo(obj) if obj is not None else None
    kind = ("requires_bake", ExportUvKey(info)) if info is not None else "requires_bake"
    return _MaterialAnalysis(material, kind, lambda: _RequiresBake(material, info))


def _RequiresBake(material, uv_info=None):
    if not material or not material.use_nodes:
        return False
    mode = str(material.get("ailu_export_mode", "AUTO")).upper()
    if mode == "BAKE":
        return True
    from .material_sync import _can_export_direct
    if mode == "DIRECT" or _can_export_direct(material, uv_info):
        return False
    output = next((node for node in material.node_tree.nodes
                   if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
    if not output or not output.inputs["Surface"].is_linked:
        return False
    return True


def material_guid(material, obj):
    if IsPreview():
        return str(uuid.uuid5(uuid.NAMESPACE_URL, "ailu-live-link:preview:" + identity.get_guid(material)))
    cache = _ObjectAnalysis(obj)
    if cache is not None and material.as_pointer() not in _session_source_materials:
        cache = None
    if cache is not None:
        # GUID repair is allowed before the first send; never reuse an object-specific identity across a repair.
        token = obj.get(identity.OBJECT_GUID_KEY)
        if cache.get("guid_token") != token:
            cache.pop("bake_identity", None)
            cache.pop("material_guids", None)
            cache["guid_token"] = token
        guids = cache.setdefault("material_guids", {})
        key = material.as_pointer()
        if key in guids:
            diagnostics.Count("material_guid_cache_hits")
            return guids[key]
    else:
        guids = None
    if obj is not None and requires_bake_for_object(material, obj):
        result = str(uuid.uuid5(uuid.NAMESPACE_URL, _bake_identity(obj) + ":" + identity.get_guid(material)))
    else:
        result = identity.get_guid(material)
    if guids is not None:
        guids[key] = result
    diagnostics.Count("material_guid_cache_misses")
    return result


@diagnostics.Timed("evaluated_mesh")
def EvaluatedMeshInfo(obj, depsgraph=None):
    """Own no mesh: snapshot the actual converted mesh's sparse table, then release Object.to_mesh storage."""
    if not IsMeshSource(obj):
        return {"materials": tuple(slot.material for slot in obj.material_slots), "has_source_uv": False,
                "active_uv": "", "render_uv": "", "independent_atlas": True}
    key = obj.as_pointer()
    if _session_active and key in _session_evaluated_info:
        diagnostics.Count("evaluated_mesh_cache_hits")
        return _session_evaluated_info[key]
    diagnostics.Count("evaluated_mesh_cache_misses")
    graph = depsgraph if depsgraph is not None and depsgraph is not _session_depsgraph else bpy.context.evaluated_depsgraph_get()
    evaluated = obj.evaluated_get(graph)
    mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
    try:
        materials = [material.original if material else None for material in mesh.materials] if mesh else []
        for index, slot in enumerate(evaluated.material_slots):
            if index < len(materials) and slot.link == "OBJECT":
                materials[index] = slot.material.original if slot.material else None
        info = {"materials": tuple(materials), "has_source_uv": bool(mesh and any(layer.active_render for layer in mesh.uv_layers)),
                "active_uv": mesh.uv_layers.active.name if mesh and mesh.uv_layers.active else "",
                "render_uv": next((layer.name for layer in mesh.uv_layers if layer.active_render), "") if mesh else "",
                "independent_atlas": UsesIndependentAtlas(materials)}
    finally:
        evaluated.to_mesh_clear()
    if _session_active:
        _session_evaluated_info[key] = info
    return info


def EvaluatedMaterials(obj, depsgraph=None):
    return EvaluatedMeshInfo(obj, depsgraph)["materials"]


def object_needs_bake(obj):
    if IsPreview():
        return False
    cache = _ObjectAnalysis(obj)
    if cache is not None and "needs_bake" in cache:
        diagnostics.Count("object_analysis_cache_hits")
        return cache["needs_bake"]
    result = IsMeshSource(obj) and any(requires_bake(material, obj) for material in EvaluatedMaterials(obj))
    if cache is not None:
        cache["needs_bake"] = result
    diagnostics.Count("object_analysis_cache_misses")
    return result


def requires_bake_for_object(material, obj):
    if IsPreview():
        return False
    cache = _ObjectAnalysis(obj)
    if cache is not None and material.as_pointer() not in _session_source_materials:
        cache = None
    routes = cache.setdefault("material_routes", {}) if cache is not None else None
    key = material.as_pointer()
    if routes is not None and key in routes:
        diagnostics.Count("material_route_cache_hits")
        return routes[key]
    result = _RequiresBakeForObject(material, obj)
    if routes is not None:
        routes[key] = result
    diagnostics.Count("material_route_cache_misses")
    return result


def _RequiresBakeForObject(material, obj, recorder=None, material_requires_bake=None):
    # Only the read-only opportunity planner supplies a hypothetical material predicate.
    # Normal export continues to use the same production caches and short-circuit order.
    requires = material_requires_bake if material_requires_bake is not None else lambda value: requires_bake(value, obj)
    if requires(material):
        if recorder is not None:
            recorder.append({"code": "MATERIAL_REQUIRES_BAKE"})
        return True
    if str(material.get("ailu_export_mode", "AUTO")).upper() == "DIRECT":
        if recorder is not None:
            recorder.append({"code": "EXPLICIT_DIRECT", "role": "suppression"})
        return False
    if obj is None:
        return False
    needs_bake = (object_needs_bake(obj) if material_requires_bake is None else
                  IsMeshSource(obj) and any(requires(value) for value in EvaluatedMaterials(obj)))
    if not needs_bake:
        return False
    info = EvaluatedMeshInfo(obj)
    cache = _ObjectAnalysis(obj)
    if cache is not None and "has_explicit_atlas" in cache:
        has_explicit_atlas = cache["has_explicit_atlas"]
    else:
        has_explicit_atlas = any(material and str(material.get("ailu_export_mode", "AUTO")).upper() == "BAKE" for material in info["materials"])
        if cache is not None:
            cache["has_explicit_atlas"] = has_explicit_atlas
    has_source_uv = info["has_source_uv"]
    if not has_explicit_atlas and has_source_uv:
        return False
    result = _MaterialAnalysis(material, "has_image", lambda: material.use_nodes and _TreeHasImage(material.node_tree, set()))
    if result and recorder is not None:
        recorder.append({"code": "FORCED_ATLAS_BY_OTHER_MATERIAL" if has_explicit_atlas else "MISSING_SOURCE_UV",
                         "scan_scope": "conservative_all_nodes", "has_source_uv": has_source_uv,
                         "trigger_slots": [index for index, value in enumerate(info["materials"]) if value and requires(value)]})
    return result


def _TreeHasImage(tree, visited):
    if not tree or tree.as_pointer() in visited:
        return False
    visited.add(tree.as_pointer())
    return any(node.type == "TEX_IMAGE" or (node.type == "GROUP" and _TreeHasImage(node.node_tree, visited)) for node in tree.nodes)


def _tree_uses_spatial_coordinates(tree, visited=None):
    visited = set() if visited is None else visited
    if not tree or tree.as_pointer() in visited:
        return False
    visited.add(tree.as_pointer())
    for node in tree.nodes:
        if node.type == "NEW_GEOMETRY":
            return True
        if node.type == "TEX_COORD" and any(
                socket.is_linked and socket.name != "UV" for socket in node.outputs):
            return True
        if node.type == "GROUP" and _tree_uses_spatial_coordinates(node.node_tree, visited):
            return True
    return False


def _uses_spatial_coordinates(material):
    return _MaterialAnalysis(material, "spatial", lambda: material and material.use_nodes and _tree_uses_spatial_coordinates(material.node_tree))


def UsesIndependentAtlas(materials):
    return any(material and (str(material.get("ailu_export_mode", "AUTO")).upper() == "BAKE" or _uses_spatial_coordinates(material))
               for material in materials)


def invalidate_object(obj):
    """Invalidate only object-specific baked payloads affected by a transform."""
    _ClearExportAnalysis()
    spatial_materials = [material for material in EvaluatedMaterials(obj) if material and _uses_spatial_coordinates(material)]
    should_resync = False
    for material in EvaluatedMaterials(obj):
        if material and requires_bake_for_object(material, obj):
            guid = material_guid(material, obj)
            if material in spatial_materials:
                _payloads.pop(guid, None)
                _payload_proofs.pop(guid, None)
                should_resync = True
            elif guid not in _payloads:
                should_resync = True
    return should_resync


def invalidate_material(material, obj):
    """Drop only the baked output affected by a material input change."""
    _ClearExportAnalysis()
    if material and requires_bake_for_object(material, obj):
        guid = material_guid(material, obj)
        _payloads.pop(guid, None)
        _payload_proofs.pop(guid, None)


def invalidate_materials(obj, previous_signature, current_signature):
    """Drop baked outputs only for materials whose inputs changed on this object."""
    materials = (
        slot.material for index, slot in enumerate(obj.material_slots)
        if index < len(previous_signature) and index < len(current_signature)
        and previous_signature[index] is not None and current_signature[index] is not None
        and previous_signature[index][0] == current_signature[index][0]
        and previous_signature[index] != current_signature[index]
    )
    for material in materials:
        invalidate_material(material, obj)


@diagnostics.Timed("bake_identity")
def _bake_identity(obj):
    cache = _ObjectAnalysis(obj)
    if cache is not None:
        token = obj.get(identity.OBJECT_GUID_KEY)
        if cache.get("guid_token") != token:
            cache.pop("bake_identity", None)
            cache.pop("material_guids", None)
            cache["guid_token"] = token
        if "bake_identity" in cache:
            diagnostics.Count("bake_identity_cache_hits")
            return cache["bake_identity"]
    # Unmodified UV-only mesh instances share both their atlas and channel textures. Coordinate-sensitive or
    # evaluated geometry keeps an object-specific identity; never reuse a world-space bake across instances.
    result = BakeIdentityValue(obj, identity.get_guid)
    if cache is not None:
        cache["bake_identity"] = result
        cache["guid_token"] = obj.get(identity.OBJECT_GUID_KEY)
    diagnostics.Count("bake_identity_cache_misses")
    return result


def BakeIdentityKind(obj):
    """The production equivalence rule; spatial detection deliberately includes dead nodes."""
    if obj.modifiers:
        return "MODIFIER_IDENTITY"
    if any(_uses_spatial_coordinates(material) for material in EvaluatedMaterials(obj)):
        return "SPATIAL_IDENTITY"
    return "MESH_SLOT_SCALE_IDENTITY"


def BakeIdentityValue(obj, source_id):
    """Build the same key with either production GUIDs or caller-owned read-only snapshot IDs."""
    if BakeIdentityKind(obj) != "MESH_SLOT_SCALE_IDENTITY":
        return source_id(obj)
    slots = ":".join(source_id(material) if material else "" for material in EvaluatedMaterials(obj))
    return source_id(obj.data) + ":" + obj.data.name_full + ":" + slots + ":" + str(tuple(obj.matrix_world.to_scale()))


def _temporary_scene():
    if _session_scene is not None:
        return _session_scene
    scene = bpy.data.scenes.new("AiluLiveLinkBake")
    scene.render.engine = "CYCLES"
    scene.cycles.device = _session_device
    scene.cycles.samples = 1
    scene.render.bake.margin = 4
    scene.render.bake.use_clear = True
    return scene


@contextmanager
def _override(scene, obj, window_required=False):
    layer = scene.view_layers[0]
    layer.objects.active = obj
    obj.select_set(True, view_layer=layer)
    window = bpy.context.window
    switch_window = window and (window_required
                               or os.environ.get("AILU_BLENDER_BAKE_CONTEXT_OVERRIDE_ONLY", "1") != "1")
    previous_scene = window.scene if window else None
    previous_layer = window.view_layer if window else None
    try:
        with _Measure("context_enter"):
            if switch_window:
                window.scene = scene
        with bpy.context.temp_override(scene=scene, view_layer=layer, object=obj, active_object=obj,
                                       selected_objects=[obj], selected_editable_objects=[obj]):
            yield
    finally:
        with _Measure("context_restore"):
            if switch_window:
                window.scene = previous_scene
                window.view_layer = previous_layer


def prepared_mesh(obj, depsgraph):
    """Cache the exact evaluated mesh/UV atlas used both by the bake and by mesh transport."""
    global _baking
    if IsPreview():
        raise RuntimeError("Preview must not prepare a bake UV atlas")
    key = _bake_identity(obj)
    geometry = _GeometryProof(obj)
    proof = (geometry, UsesIndependentAtlas(EvaluatedMaterials(obj))) if geometry is not None else None
    if key in _meshes:
        mesh = _meshes[key]
        try:
            is_alive = mesh.as_pointer() != 0
        except ReferenceError:
            is_alive = False
        if is_alive and proof is not None and _mesh_proofs.get(key) == proof:
            diagnostics.Count("atlas_cache_hits")
            _meshes.move_to_end(key)
            return mesh
        del _meshes[key]
        _mesh_proofs.pop(key, None)
        if is_alive:
            bpy.data.meshes.remove(mesh)
    diagnostics.Count("atlas_cache_misses")
    with _Measure("atlas_evaluation"):
        depsgraph = bpy.context.evaluated_depsgraph_get()
        mesh = bpy.data.meshes.new_from_object(obj.evaluated_get(depsgraph), preserve_all_data_layers=True,
                                              depsgraph=depsgraph)
    scene = _temporary_scene()
    temporary = bpy.data.objects.new("AiluBakeAtlas", mesh)
    scene.collection.objects.link(temporary)
    previous_baking = _baking
    _baking = True
    try:
        source_uv = next((layer.name for layer in mesh.uv_layers if layer.active_render), "")
        atlas = mesh.uv_layers.new(name="AiluLiveLinkAtlas")
        mesh.uv_layers.active = atlas
        mesh["ailu_source_uv"] = source_uv
        mesh["ailu_atlas_uv"] = atlas.name
        if source_uv:
            mesh.uv_layers[source_uv].active_render = True
        # Keep the source render UV available to texture nodes with an unconnected Vector input.
        exact_atlas = UsesIndependentAtlas(EvaluatedMaterials(obj))
        if source_uv and not exact_atlas:
            # UV-driven AUTO graphs retain existing UVs; spatial graphs require independent atlas islands.
            uv_values = np.empty(len(mesh.loops) * 2, dtype=np.float32)
            mesh.uv_layers[source_uv].data.foreach_get("uv", uv_values)
            atlas.data.foreach_set("uv", uv_values)
        elif mesh.polygons:
            with _override(scene, temporary, window_required=True):
                bpy.ops.object.mode_set(mode="EDIT")
                try:
                    bpy.ops.mesh.select_all(action="SELECT")
                    with _Measure("atlas_projection"):
                        bpy.ops.uv.smart_project(island_margin=0.01)
                finally:
                    bpy.ops.object.mode_set(mode="OBJECT")
        _meshes[key] = mesh
        _mesh_proofs[key] = proof
        while len(_meshes) > 4:
            retired_key, retired = _meshes.popitem(last=False)
            _mesh_proofs.pop(retired_key, None)
            bpy.data.meshes.remove(retired)
        return mesh
    except Exception:
        bpy.data.objects.remove(temporary, do_unlink=True)
        temporary = None
        bpy.data.meshes.remove(mesh)
        raise
    finally:
        if temporary:
            bpy.data.objects.remove(temporary, do_unlink=True)
        _ReleaseScene(scene)
        _baking = previous_baking


class ChannelGraph:
    """Flatten actual group-instance connections into a native Blender channel graph."""

    def __init__(self, material, source_uv):
        self._tree = material.node_tree
        self._source_uv = source_uv
        self._nodes = {}
        self._resolving = set()

    def constant(self, value):
        if isinstance(value, (int, float)):
            node = self._tree.nodes.new("ShaderNodeValue")
            node.outputs[0].default_value = value
        else:
            node = self._tree.nodes.new("ShaderNodeRGB")
            node.outputs[0].default_value = tuple(value[:3]) + (1.0,)
        return node.outputs[0]

    def input(self, socket, groups=(), default=0.0):
        if socket is None:
            return self.constant(default)
        if not socket.is_linked:
            return self.constant(socket.default_value)
        return self.output(socket.links[0].from_socket, groups)

    def output(self, socket, groups):
        node = socket.node
        if node.type == "REROUTE":
            return self.input(node.inputs[0], groups)
        if node.type == "GROUP":
            output = next(value for value in node.node_tree.nodes
                          if value.type == "GROUP_OUTPUT" and value.is_active_output)
            target = next(value for value in output.inputs if value.identifier == socket.identifier)
            return self.input(target, groups + (node,))
        if node.type == "GROUP_INPUT":
            target = next(value for value in groups[-1].inputs if value.identifier == socket.identifier)
            return self.input(target, groups[:-1])
        if node.type == "LIGHT_PATH":
            # A static texture cannot reproduce ray- or view-dependent effects. Use the visible camera branch.
            return self.constant(1.0 if socket.name == "Is Camera Ray" else 0.0)
        key = (node.as_pointer(), tuple(group.as_pointer() for group in groups))
        if key in self._resolving:
            raise ValueError("Cyclic material graph")
        if key not in self._nodes:
            self._resolving.add(key)
            copied = self._tree.nodes.new(node.bl_idname)
            self._nodes[key] = copied
            for prop in node.bl_rna.properties:
                # bl_* / registration setters mutate the shared node type, not this node instance.
                if (prop.is_readonly or prop.is_registered or prop.is_registered_optional
                        or prop.identifier.startswith("bl_")
                        or prop.identifier in {"name", "location", "parent", "select"}):
                    continue
                try:
                    setattr(copied, prop.identifier, getattr(node, prop.identifier))
                except (AttributeError, TypeError, ValueError):
                    pass
            if node.type == "VALTORGB":
                source = node.color_ramp
                target = copied.color_ramp
                target.interpolation = source.interpolation
                target.color_mode = source.color_mode
                target.hue_interpolation = source.hue_interpolation
                while len(target.elements) > 1:
                    target.elements.remove(target.elements[-1])
                target.elements[0].position = source.elements[0].position
                target.elements[0].color = source.elements[0].color
                for element in list(source.elements)[1:]:
                    target.elements.new(element.position).color = element.color
            if node.type in {"CURVE_RGB", "CURVE_VEC", "CURVE_FLOAT"}:
                copied.mapping.initialize()
                for source_curve, target_curve in zip(node.mapping.curves, copied.mapping.curves):
                    target_curve.points[0].location = source_curve.points[0].location
                    target_curve.points[-1].location = source_curve.points[-1].location
                    for point in list(source_curve.points)[1:-1]:
                        target_curve.points.new(*point.location).handle_type = point.handle_type
                copied.mapping.update()
            for index, source_input in enumerate(list(node.inputs)):
                if index >= len(copied.inputs):
                    break
                destination = copied.inputs[index]
                if source_input.is_linked:
                    self._tree.links.new(self.input(source_input, groups), destination)
                elif hasattr(source_input, "default_value"):
                    destination.default_value = source_input.default_value
            if node.type == "TEX_IMAGE" and not node.inputs["Vector"].is_linked and self._source_uv:
                uv = self._tree.nodes.new("ShaderNodeUVMap")
                uv.uv_map = self._source_uv
                self._tree.links.new(uv.outputs[0], copied.inputs["Vector"])
            if node.type == "TEX_COORD" and self._source_uv:
                # Unnamed UV coordinates refer to the original render UV, not the new bake atlas.
                uv = self._tree.nodes.new("ShaderNodeUVMap")
                uv.uv_map = self._source_uv
                copied_outputs = {value.name: value for value in copied.outputs}
                self._nodes[(key, "UV")] = uv.outputs[0]
            self._resolving.remove(key)
        if node.type == "TEX_COORD" and socket.name == "UV" and self._source_uv:
            return self._nodes[(key, "UV")]
        return self._nodes[key].outputs[list(node.outputs).index(socket)]

    def mix(self, first, second, factor, add=False):
        node = self._tree.nodes.new("ShaderNodeMixRGB")
        node.blend_type = "ADD" if add else "MIX"
        node.inputs[0].default_value = 1.0
        if not add:
            self._tree.links.new(factor, node.inputs[0])
        self._tree.links.new(first, node.inputs[1])
        self._tree.links.new(second, node.inputs[2])
        return node.outputs[0]

    def math(self, operation, first, second):
        node = self._tree.nodes.new("ShaderNodeMath")
        node.operation = operation
        self._tree.links.new(first, node.inputs[0])
        self._tree.links.new(second, node.inputs[1])
        return node.outputs[0]

    def _weighted_lobe_channel(self, socket, channel, lobe, groups=(), depth=0):
        from .material_sync import _shader_source
        if depth > 64:
            raise ValueError("Shader graph exceeds traversal limit")
        source = _shader_source(socket, groups)
        if source is None:
            return self.constant(0.0), self.constant(0.0)
        node, groups = source
        if node.type in {"MIX_SHADER", "ADD_SHADER"}:
            added = node.type == "ADD_SHADER"
            inputs = list(node.inputs) if added else list(node.inputs)[1:]
            first, first_weight = self._weighted_lobe_channel(inputs[0], channel, lobe, groups, depth + 1)
            second, second_weight = self._weighted_lobe_channel(inputs[1], channel, lobe, groups, depth + 1)
            factor = self.constant(0.5) if added else self.input(node.inputs[0], groups)
            return self.mix(first, second, factor, add=added), self.mix(first_weight, second_weight, factor, add=added)
        if node.type != lobe:
            return self.constant(0.0), self.constant(0.0)
        name = "Color" if channel == "color" else "Roughness"
        return self.input(node.inputs.get(name), groups), self.constant(1.0)

    def shader_channel(self, socket, channel, groups=(), depth=0):
        from .material_sync import _shader_source, _principled_source, is_diffuse_glossy
        if depth > 64:
            raise ValueError("Shader graph exceeds traversal limit")
        source = _shader_source(socket, groups)
        if source is None:
            return self.constant(0.0 if channel in {"alpha", "emission", "metallic"} else 0.5)
        source_groups = groups
        node, groups = source
        if node.type in {"MIX_SHADER", "ADD_SHADER"}:
            if channel in {"color", "roughness", "metallic"} and is_diffuse_glossy(socket, source_groups):
                if channel == "metallic":
                    return self.constant(0.0)
                # Diffuse roughness is not GGX width, and white Glossy pigment is not diffuse albedo.
                # Accumulate only the relevant lobes before normalizing, including nested/texture weights.
                lobe = "BSDF_DIFFUSE" if channel == "color" else "BSDF_GLOSSY"
                total, weight = self._weighted_lobe_channel(socket, channel, lobe, source_groups, depth)
                divide = self._tree.nodes.new("ShaderNodeMixRGB")
                divide.blend_type = "DIVIDE"
                divide.inputs[0].default_value = 1.0
                self._tree.links.new(total, divide.inputs[1])
                self._tree.links.new(weight, divide.inputs[2])
                present = self.math("GREATER_THAN", weight, self.constant(0.0))
                fallback = self.constant(1.0 if channel == "roughness" else (0.0, 0.0, 0.0))
                return self.mix(fallback, divide.outputs[0], present)
            inputs = list(node.inputs)[1:] if node.type == "MIX_SHADER" else list(node.inputs)
            # Transport is exported from the primary dielectric closure. An added Glossy lobe must not
            # turn its glass into a half-metal or tint the transmitted background with reflection pigment.
            if node.type == "ADD_SHADER" and channel in {"color", "roughness", "metallic"}:
                primary = _principled_source(inputs[0], groups) or _principled_source(inputs[1], groups)
                if primary and primary[0].type in {"BSDF_GLASS", "BSDF_REFRACTION"}:
                    dielectric, dielectric_groups = primary
                    if channel == "metallic":
                        return self.constant(0.0)
                    socket_name = "Color" if channel == "color" else "Roughness"
                    return self.input(dielectric.inputs.get(socket_name), dielectric_groups)
            first = self.shader_channel(inputs[0], channel, groups, depth + 1)
            second = self.shader_channel(inputs[1], channel, groups, depth + 1)
            added = node.type == "ADD_SHADER"
            factor = self.constant(0.5) if added else self.input(node.inputs[0], groups)
            if channel == "alpha" or (added and channel == "emission"):
                return self.mix(first, second, factor, add=added)
            # Transparent lobes contribute coverage, not white pigment. Normalize the remaining surface weights
            # so foliage edges do not mix the Transparent BSDF's white into their albedo.
            first_alpha = self.shader_channel(inputs[0], "alpha", groups, depth + 1)
            second_alpha = self.shader_channel(inputs[1], "alpha", groups, depth + 1)
            first_weight = self.math("MULTIPLY", first_alpha, self.math("SUBTRACT", self.constant(1.0), factor))
            second_weight = self.math("MULTIPLY", second_alpha, factor)
            normalized = self.math("DIVIDE", second_weight, self.math("ADD", first_weight, second_weight))
            return self.mix(first, second, normalized)
        if channel == "alpha":
            return (self.constant(0.0) if node.type == "BSDF_TRANSPARENT"
                    else self.input(node.inputs.get("Alpha"), groups, 1.0))
        if channel == "roughness":
            return self.input(node.inputs.get("Roughness"), groups, 0.5)
        if channel == "metallic":
            return self.input(node.inputs.get("Metallic"), groups, 1.0 if node.type == "BSDF_GLOSSY" else 0.0)
        if channel == "color":
            if node.type == "EMISSION":
                return self.constant((0.0, 0.0, 0.0))
            return self.input(node.inputs.get("Base Color", node.inputs.get("Color")), groups, (0.8, 0.8, 0.8))
        if channel == "emission":
            color = node.inputs.get("Emission Color", node.inputs.get("Emission"))
            strength = node.inputs.get("Emission Strength")
            if node.type == "EMISSION":
                color, strength = node.inputs.get("Color"), node.inputs.get("Strength")
            multiply = self._tree.nodes.new("ShaderNodeMixRGB")
            multiply.blend_type = "MULTIPLY"
            multiply.inputs[0].default_value = 1.0
            self._tree.links.new(self.input(color, groups, (0.0, 0.0, 0.0)), multiply.inputs[1])
            self._tree.links.new(self.input(strength, groups, 0.0), multiply.inputs[2])
            return multiply.outputs[0]
        raise ValueError(channel)


def _save_pixels(name, pixels, color=False):
    started = time.perf_counter()
    if not np.isfinite(pixels).all():
        raise ValueError(f"Non-finite baked pixels: {name}")
    if color:
        rgb = np.maximum(pixels[:, :, :3], 0.0)
        pixels[:, :, :3] = np.where(rgb <= 0.0031308, rgb * 12.92, 1.055 * rgb ** (1.0 / 2.4) - 0.055)
    if _png_encoder:
        return _png_encoder.SendPixels(os.path.join(_temp_dir(), name + ".png"), pixels)
    image = bpy.data.images.new(name, width=pixels.shape[1], height=pixels.shape[0], alpha=True)
    try:
        image.colorspace_settings.name = "Non-Color"
        image.alpha_mode = "STRAIGHT"
        image.pixels.foreach_set(pixels.astype(np.float32).ravel())
        image.filepath_raw = os.path.join(_temp_dir(), name + ".png")
        image.file_format = "PNG"
        prepared = time.perf_counter()
        with diagnostics.Measure("png_native_encode", name, pixels.nbytes):
            image.save()
        print(f"[BlenderLiveLink] PNG save: prepare={(prepared - started) * 1000:.2f}ms "
              f"encode_write={(time.perf_counter() - prepared) * 1000:.2f}ms")
        return image.filepath_raw
    finally:
        bpy.data.images.remove(image)


def opacity_mode(material, alpha, covered=None):
    covered = np.ones(alpha.shape, dtype=bool) if covered is None else covered
    visible = covered & (alpha > 0.02)
    fractional = visible & (alpha < 0.98)
    mode = material.get("ailu_alpha_mode", "AUTO")
    blend = mode == "BLEND" or (mode == "AUTO" and np.count_nonzero(fractional)
                                > 0.1 * max(1, np.count_nonzero(visible)))
    clip = bool(np.any(alpha[covered] < 0.98)) and not blend
    if mode == "CLIP":
        blend, clip = False, True
    if mode == "OPAQUE":
        blend, clip = False, False
    return blend, clip


def _resolution(material, resolution=None):
    value = int(material.get("ailu_bake_resolution", 2048)) if resolution is None else resolution
    return max(16, min(value, 4096))


def export(material, obj, link, resolution=None):
    if IsPreview():
        raise RuntimeError("Preview must not enter native material baking")
    if bpy.context.mode != "OBJECT":
        raise RuntimeError("Live Link graph baking requires Object Mode; source edit mode was preserved")
    guid = material_guid(material, obj)
    resolution = _resolution(material, resolution)
    if _PayloadHit(material, obj, resolution):
        diagnostics.Count("bake_cache_hits")
        _SendMaterial(_payloads[guid], link)
        return
    diagnostics.Count("bake_cache_misses")
    if _ReuseSharedBake(material, obj, resolution, link):
        return
    _export_materials([material], obj, link, resolution)


def prepare_object_materials(obj, sent_materials):
    """Populate payloads in bounded batches; callers retain their existing material packet order."""
    if IsPreview() or not object_needs_bake(obj):
        return
    groups = {}
    scheduled_guids = set()
    for material in EvaluatedMaterials(obj):
        if not material or not requires_bake_for_object(material, obj):
            continue
        guid = material_guid(material, obj)
        cached = guid in _payloads and _PayloadHit(material, obj, _resolution(material))
        if not cached and guid not in sent_materials:
            cached = _ReuseSharedBake(material, obj, _resolution(material))
        if guid in sent_materials or cached or guid in scheduled_guids:
            if guid in scheduled_guids:
                diagnostics.Count("material_schedule_duplicate_skips")
            diagnostics.Count("bake_cache_hits" if cached else "bake_already_sent")
            continue
        if material.use_nodes:
            output = next((node for node in material.node_tree.nodes
                           if node.type == "OUTPUT_MATERIAL" and node.is_active_output), None)
            if not output or not output.inputs["Surface"].is_linked:
                continue
        scheduled_guids.add(guid)
        groups.setdefault(_resolution(material), []).append(material)
    for resolution, materials in groups.items():
        # Five pass arrays plus unpacked scalars: retain at most four materials / 128 MiB of pixel arrays.
        limit = max(1, min(4, (128 * 1024 * 1024) // (resolution * resolution * 128)))
        for start in range(0, len(materials), limit):
            _export_materials(materials[start:start + limit], obj, None, resolution)


def _has_zero_emission(surface, depth=0):
    """Prove zero emission only; unknown graphs retain their native bake and padding behavior."""
    from .material_sync import _shader_source
    if depth >= 32:
        return False
    source = _shader_source(surface)
    if source is None:
        return False
    node, groups = source
    if node.type in {"MIX_SHADER", "ADD_SHADER"}:
        # Zero remains zero for both existing emission mixing rules, even with a spatial factor.
        if groups:
            return False
        inputs = list(node.inputs)[1:] if node.type == "MIX_SHADER" else list(node.inputs)
        return all(_has_zero_emission(value, depth + 1) for value in inputs)
    if node.type not in {"BSDF_PRINCIPLED", "BSDF_DIFFUSE", "BSDF_GLOSSY", "BSDF_GLASS",
                         "BSDF_REFRACTION", "BSDF_TRANSPARENT", "EMISSION"}:
        return False

    def default(name, fallback):
        socket = node.inputs.get(name)
        return None if socket and socket.is_linked else (socket.default_value if socket else fallback)

    color_name = "Color" if node.type == "EMISSION" else "Emission Color"
    if node.type != "EMISSION" and node.inputs.get(color_name) is None:
        color_name = "Emission"
    strength_name = "Strength" if node.type == "EMISSION" else "Emission Strength"
    color = default(color_name, (0.0, 0.0, 0.0))
    strength = default(strength_name, 0.0)
    return (color is not None and strength is not None and np.isfinite(strength)
            and all(np.isfinite(value) and float(value) * float(strength) == 0.0 for value in color[:3]))


def _constant_scalars(surface, diffuse_only, routes=None):
    """Match ChannelGraph's primitive closure defaults; layered/linked channels keep native baking."""
    from .material_sync import _shader_source
    source = _shader_source(surface)
    if source is None:
        return None
    node, _ = source
    if node.type not in {"BSDF_PRINCIPLED", "BSDF_DIFFUSE", "BSDF_GLOSSY", "BSDF_GLASS",
                         "BSDF_REFRACTION", "BSDF_TRANSPARENT", "EMISSION"}:
        return None
    values = []
    for name, fallback in (("Alpha", 1.0), ("Roughness", 0.5),
                           ("Metallic", 1.0 if node.type == "BSDF_GLOSSY" else 0.0)):
        if routes and name.lower() in routes:
            values.append(1.0)
        elif name == "Alpha" and node.type == "BSDF_TRANSPARENT":
            values.append(0.0)
        elif diffuse_only and name != "Alpha":
            values.append(1.0 if name == "Roughness" else 0.0)
        else:
            socket = node.inputs.get(name)
            if socket and socket.is_linked:
                return None
            values.append(float(socket.default_value) if socket else fallback)
    # Native shader rounding around opacity thresholds can change classification even with tiny pixel deltas.
    if any(abs(values[0] - threshold) < 1e-6 for threshold in (0.02, 0.98)):
        return None
    return tuple(values) if all(np.isfinite(value) and 0.0 <= value <= 1.0 for value in values) else None


def _channel_material(surface, source_uv, channel, diffuse_only, generated_materials, routes=None):
    converted = bpy.data.materials.new("AiluBakeChannel")
    generated_materials.append(converted)
    converted.use_nodes = True
    tree = converted.node_tree
    tree.nodes.clear()
    graph = ChannelGraph(converted, source_uv)
    output = tree.nodes.new("ShaderNodeOutputMaterial")
    if channel == "normal":
        tree.links.new(graph.output(surface.links[0].from_socket, ()), output.inputs["Surface"])
    else:
        emission = tree.nodes.new("ShaderNodeEmission")
        if channel == "scalars":
            combine = tree.nodes.new("ShaderNodeCombineColor")
            combine.mode = "RGB"
            for index, scalar in enumerate(("alpha", "roughness", "metallic")):
                if routes and scalar in routes:
                    combine.inputs[index].default_value = 1.0
                    continue
                if diffuse_only and scalar != "alpha":
                    combine.inputs[index].default_value = 1.0 if scalar == "roughness" else 0.0
                    continue
                # The previous emission bake consumed red, including graphs returning RGB sockets.
                separate = tree.nodes.new("ShaderNodeSeparateColor")
                separate.mode = "RGB"
                tree.links.new(graph.shader_channel(surface, scalar), separate.inputs[0])
                tree.links.new(separate.outputs[0], combine.inputs[index])
            source = combine.outputs[0]
        else:
            source = (graph.constant(1.0) if channel == "coverage"
                      else graph.shader_channel(surface, channel))
        tree.links.new(source, emission.inputs["Color"])
        tree.links.new(emission.outputs[0], output.inputs["Surface"])
    return converted


def _surface_requires_normal_bake(surface):
    from .material_sync import _shader_source
    visited = set()

    def has_normal_input(socket, groups=()):
        source = _shader_source(socket, groups)
        if source is None:
            return bool(socket and socket.is_linked)
        node, groups = source
        key = (node.as_pointer(), tuple(group.as_pointer() for group in groups))
        if key in visited or len(visited) >= 64:
            return True
        visited.add(key)
        try:
            if node.type in {"MIX_SHADER", "ADD_SHADER"}:
                shader_inputs = list(node.inputs)[1:] if node.type == "MIX_SHADER" else list(node.inputs)
                return any(has_normal_input(value, groups) for value in shader_inputs[:2])
            normal = node.inputs.get("Normal")
            if normal is not None:
                return normal.is_linked
            return node.type not in {"BSDF_DIFFUSE", "BSDF_GLOSSY", "BSDF_GLASS", "BSDF_REFRACTION",
                                     "BSDF_TRANSPARENT", "BSDF_PRINCIPLED", "EMISSION"}
        finally:
            visited.remove(key)

    return has_normal_input(surface)


def _uniform_channel(pixels, component_count, color=False):
    if pixels is None or pixels.size == 0:
        return None
    values = pixels[:, :, :component_count].copy()
    if not np.isfinite(values).all():
        return None
    if color:
        rgb = np.maximum(values[:, :, :3], 0.0)
        values[:, :, :3] = np.where(rgb <= 0.0031308, rgb * 12.92,
                                    1.055 * np.power(rgb, 1.0 / 2.4) - 0.055)
    quantized = np.floor(np.clip(values, 0.0, 1.0) * 255.0 + 0.5).astype(np.uint8)
    sample = quantized[0, 0]
    if not np.all(quantized == sample):
        return None
    result = sample.astype(np.float32) / 255.0
    if color:
        result[:3] = np.where(result[:3] <= 0.04045, result[:3] / 12.92,
                              np.power((result[:3] + 0.055) / 1.055, 2.4))
    return result


def _publish_material(material, guid, obj, surface, diffuse_only, channels, link, resolution,
                      normal_required=True, export_id="", input_proof=None, routes=None, shared_proof=None):
    from .material_sync import ObjectBoxBumpSource, ObjectBoxBumpProvidesColor, _image_path, transmission_parameters
    routes = routes or {}
    packed = channels.pop("scalars")
    for index, scalar in enumerate(("alpha", "roughness", "metallic")):
        if diffuse_only and scalar != "alpha":
            continue
        pixels = np.ones_like(packed)
        pixels[:, :, :3] = packed[:, :, index:index + 1]
        channels[scalar] = pixels
    alpha = np.clip(channels["alpha"][:, :, 0], 0.0, 1.0)
    covered = channels["coverage"][:, :, 0] > 0.5
    continuous, alpha_test = opacity_mode(material, alpha, covered)
    channels["color"][:, :, 3] = alpha
    base_scale = max(1.0, float(np.max(channels["color"][:, :, :3])))
    emission_scale = max(1.0, float(np.max(channels["emission"][:, :, :3])))
    channels["color"][:, :, :3] /= base_scale
    channels["emission"][:, :, :3] /= emission_scale
    base_color_constant = _uniform_channel(channels["color"], 4, color=True)
    emission_constant = _uniform_channel(channels["emission"], 3, color=True)
    roughness_constant = _uniform_channel(channels.get("roughness"), 1)
    metallic_constant = _uniform_channel(channels.get("metallic"), 1)
    image_prefix = f"{guid}_{export_id}" if export_id else guid
    value = {
        "material_guid": guid, "name": material.name_full + "@" + obj.name_full,
        "base_color": [base_scale] * 3 + [1.0], "roughness": 1.0, "metallic": 1.0,
        "emission": (emission_constant.tolist() if emission_constant is not None else [1.0] * 3),
        "emission_strength": emission_scale,
        "emission_texture_factor": True,
        "base_color_path": ("" if "color" in routes or base_color_constant is not None else
                            _save_pixels(image_prefix + "_base", channels["color"], color=True)),
        # PNG quantization cannot encode 0.5 exactly: byte 128 decodes to a tiny positive tangent X/Y offset.
        "normal_path": (_save_pixels(image_prefix + "_normal", channels["normal"]) if normal_required else ""),
        "emission_path": ("" if "emission" in routes or emission_constant is not None else
                          _save_pixels(image_prefix + "_emission", channels["emission"], color=True)),
        "roughness_path": ("" if "roughness" in routes or diffuse_only or roughness_constant is not None else
                           _save_pixels(image_prefix + "_roughness", channels["roughness"])),
        "metallic_path": ("" if "metallic" in routes or diffuse_only or metallic_constant is not None else
                          _save_pixels(image_prefix + "_metallic", channels["metallic"])),
        "alpha_test": alpha_test, "alpha_blend": continuous,
        "alpha_cutoff": float(np.clip(material.get("ailu_alpha_cutoff", 0.5), 0.0, 1.0)),
        "double_sided": not material.use_backface_culling,
    }
    if base_color_constant is not None:
        value["base_color"] = [float(component) * base_scale for component in base_color_constant[:3]] + [
            float(base_color_constant[3])]
    if roughness_constant is not None:
        value["roughness"] = float(roughness_constant[0])
    if metallic_constant is not None:
        value["metallic"] = float(metallic_constant[0])
    if diffuse_only:
        value.update(roughness=1.0, metallic=0.0, roughness_path="", metallic_path="")
    from .material_sync import ExportChannelValues
    for channel, route in routes.items():
        value.update(ExportChannelValues(channel, route))
    runtime_bump = ObjectBoxBumpSource(material)
    if runtime_bump is not None:
        bump, texture = runtime_bump
        path = _image_path(texture.image)
        if not path:
            raise RuntimeError(f"Native height image unavailable: {texture.image.name_full}")
        value.update(normal_path=path, normal_mode="OBJECT_BOX_HEIGHT",
                     normal_height_provides_color=ObjectBoxBumpProvidesColor(material, texture),
                     normal_height_srgb=texture.image.colorspace_settings.name == "sRGB",
                     normal_strength=float(bump.inputs["Strength"].default_value) * (-1.0 if bump.invert else 1.0),
                     normal_distance=float(bump.inputs["Distance"].default_value),
                     normal_box_blend=float(texture.projection_blend))
    value.update(transmission_parameters(surface))
    if value["transmission"] > 0.0:
        print(f"[BlenderLiveLink] Dielectric closure preserved: material={material.name_full!r}; "
              "layered reflection is approximated by the primary dielectric")
    _CachePayload(guid, input_proof, value)
    if shared_proof is not None and input_proof is not None:
        _shared_payload_facts[shared_proof] = (guid, input_proof)
        _shared_payload_facts.move_to_end(shared_proof)
        while len(_shared_payload_facts) > kPayloadCacheLimit:
            _shared_payload_facts.popitem(last=False)
    if link is not None:
        _SendMaterial(value, link)
    print(f"[BlenderLiveLink] Baked graph: material={material.name_full!r}, object={obj.name_full!r}, "
          f"resolution={resolution}, camera-ray approximation, alpha_blend={continuous}")


@diagnostics.Timed("bake_batch")
def _export_materials(materials, obj, link, resolution):
    global _baking
    from .material_sync import is_diffuse_only
    if bpy.context.mode != "OBJECT":
        raise RuntimeError("Live Link graph baking requires Object Mode; source edit mode was preserved")
    input_proofs = {material_guid(material, obj): _PayloadProof(material, obj, resolution) for material in materials}
    shared_proofs = {material_guid(material, obj): _SharedBakeProof(material, obj, resolution) for material in materials}
    previous_baking = _baking
    _baking = True
    scene = temporary = mesh = None
    generated_materials = []
    images = []
    entries = {}
    constant_scalars = {}
    bake_passes = 0
    constant_channels = 0
    export_id = uuid.uuid4().hex
    timings = {"prepare": 0.0, "graphs": 0.0, "bake": 0.0, "pixels_cleanup": 0.0, "save_publish": 0.0}
    started = time.perf_counter()
    diagnostics.Count("bake_batches")
    diagnostics.Count(f"bake_resolution_{resolution}_batches")
    try:
        with _Measure("depsgraph_acquire"):
            depsgraph = _session_depsgraph or bpy.context.evaluated_depsgraph_get()
        atlas_mesh = prepared_mesh(obj, depsgraph)
        if not atlas_mesh.polygons:
            print(f"[BlenderLiveLink] Skipping surface bake: object={obj.name_full!r} has no evaluated faces")
            return
        source_uv = atlas_mesh.get("ailu_source_uv", "")
        mesh = atlas_mesh.copy()
        scene = _temporary_scene()
        temporary = bpy.data.objects.new("AiluBakeObject", mesh)
        temporary.matrix_world = obj.matrix_world
        scene.collection.objects.link(temporary)
        for material in materials:
            guid = material_guid(material, obj)
            diagnostics.Unique("bake_material_ids", guid)
            diagnostics.Count("bake_material_builds")
            if not material.use_nodes:
                material = material.copy()
                generated_materials.append(material)
                material.use_nodes = True
                principled = next(node for node in material.node_tree.nodes if node.type == "BSDF_PRINCIPLED")
                principled.inputs["Base Color"].default_value = material.diffuse_color
                principled.inputs["Roughness"].default_value = material.roughness
                principled.inputs["Metallic"].default_value = material.metallic
                principled.inputs["Alpha"].default_value = material.diffuse_color[3]
            output = next(node for node in material.node_tree.nodes
                          if node.type == "OUTPUT_MATERIAL" and node.is_active_output)
            surface = output.inputs["Surface"]
            entries[guid] = (material, surface, is_diffuse_only(surface), {})
        from .material_sync import ObjectBoxBumpSource, PlanChannels
        channel_routes = {guid: PlanChannels(material, EvaluatedMeshInfo(obj), native_fallback=True) for guid, (material, _, _, _) in entries.items()}
        for guid, (_, _, _, channels) in entries.items():
            if "color" in channel_routes[guid]:
                channels["color"] = np.ones((resolution, resolution, 4), dtype=np.float32)
            if "emission" in channel_routes[guid]:
                channels["emission"] = np.zeros((resolution, resolution, 4), dtype=np.float32)
        normal_required = {guid: _surface_requires_normal_bake(surface) and ObjectBoxBumpSource(material) is None
                           and "normal" not in channel_routes[guid]
                           for guid, (material, surface, _, _) in entries.items()}
        slot_guids = [material_guid(material, obj) if material else "" for material in EvaluatedMaterials(obj, depsgraph)]
        material_indices = np.empty(len(mesh.polygons), dtype=np.int32)
        mesh.polygons.foreach_get("material_index", material_indices)
        timings["prepare"] = time.perf_counter() - started
        with _override(scene, temporary):
            for channel in ("color", "scalars", "emission", "normal", "coverage"):
                if channel == "normal" and not any(normal_required.values()):
                    constant_channels += len(entries)
                    continue
                if channel == "scalars":
                    values = {guid: _constant_scalars(surface, diffuse_only, channel_routes[guid])
                              for guid, (_, surface, diffuse_only, _) in entries.items()}
                    if all(value is not None for value in values.values()):
                        # Defer reconstruction until the existing final coverage pass; preserve pass order.
                        constant_scalars = values
                        constant_channels += len(values)
                        continue
                if channel == "emission" and all(_has_zero_emission(entry[1]) for entry in entries.values()):
                    for _, _, _, channels in entries.values():
                        # Both EMIT targets carry the same raster coverage in alpha; retain original pass order.
                        pixels = np.zeros_like(channels["color"])
                        pixels[:, :, 3] = channels["color"][:, :, 3]
                        channels[channel] = pixels
                    constant_channels += len(entries)
                    continue
                phase_start = time.perf_counter()
                material_start = len(generated_materials)
                image_start = len(images)
                targets = {}
                converted_by_guid = {}
                for guid, (_, surface, diffuse_only, _) in entries.items():
                    if channel in channel_routes[guid] or (channel == "normal" and not normal_required[guid]):
                        diagnostics.Count("native_channel_targets_avoided")
                        continue
                    converted = _channel_material(surface, source_uv, channel, diffuse_only, generated_materials, channel_routes[guid])
                    target = bpy.data.images.new("AiluBakeTarget", width=resolution, height=resolution,
                                                 alpha=True, float_buffer=True)
                    images.append(target)
                    target.colorspace_settings.name = "Non-Color"
                    node = converted.node_tree.nodes.new("ShaderNodeTexImage")
                    node.image = target
                    converted.node_tree.nodes.active = node
                    targets[guid] = target
                    converted_by_guid[guid] = converted
                if not targets:
                    diagnostics.Count("native_channel_passes_avoided")
                    continue
                mesh.materials.clear()
                dummy = None
                shared_dummy = os.environ.get("AILU_BLENDER_BAKE_SHARED_DUMMY", "1") == "1"
                for index in range(max(1, len(slot_guids))):
                    guid = slot_guids[index] if index < len(slot_guids) else ""
                    if guid in converted_by_guid:
                        mesh.materials.append(converted_by_guid[guid])
                    else:
                        # Only discarded faces share a target. Real output targets remain independent even for overlapping UVs.
                        if dummy is None or not shared_dummy:
                            dummy = next(iter(converted_by_guid.values())).copy()
                            generated_materials.append(dummy)
                            target = bpy.data.images.new("AiluOtherTarget", width=resolution, height=resolution,
                                                         alpha=True, float_buffer=True)
                            images.append(target)
                            dummy.node_tree.nodes.active.image = target
                            diagnostics.Count("dummy_targets_created")
                            diagnostics.Count("dummy_target_pixels", resolution * resolution)
                        mesh.materials.append(dummy)
                mesh.polygons.foreach_set("material_index", material_indices)
                elapsed = time.perf_counter() - phase_start
                timings["graphs"] += elapsed
                diagnostics.Record("bake_graph_prepare", elapsed, resource=obj.name_full, reason=channel)
                diagnostics.Count("bake_target_images", len(targets))
                diagnostics.Count("bake_dummy_images", len(images) - image_start - len(targets))
                diagnostics.Count("bake_pixels", (len(images) - image_start) * resolution * resolution)
                diagnostics.Count("bake_output_pixels", len(targets) * resolution * resolution)
                phase_start = time.perf_counter()
                with diagnostics.Measure("cycles_bake", f"{obj.name_full}:{channel}", checkpoint=True):
                    bpy.ops.object.bake(type="NORMAL" if channel == "normal" else "EMIT",
                                        uv_layer=atlas_mesh["ailu_atlas_uv"], normal_space="TANGENT")
                bake_passes += 1
                diagnostics.Count("bake_passes")
                timings["bake"] += time.perf_counter() - phase_start
                phase_start = time.perf_counter()
                for guid, target in targets.items():
                    if channel == "normal" and not normal_required[guid]:
                        continue
                    pixels = np.empty(resolution * resolution * 4, dtype=np.float32)
                    target.pixels.foreach_get(pixels)
                    entries[guid][3][channel] = pixels.reshape(resolution, resolution, 4)
                    diagnostics.Count("bake_readback_bytes", pixels.nbytes)
                readback_elapsed = time.perf_counter() - phase_start
                diagnostics.Record("bake_readback", readback_elapsed, resource=obj.name_full, reason=channel)
                phase_start = time.perf_counter()
                mesh.materials.clear()
                for generated in generated_materials[material_start:]:
                    bpy.data.materials.remove(generated)
                del generated_materials[material_start:]
                for image in images[image_start:]:
                    bpy.data.images.remove(image)
                del images[image_start:]
                diagnostics.Record("bake_channel_cleanup", time.perf_counter() - phase_start)
                timings["pixels_cleanup"] += readback_elapsed + time.perf_counter() - phase_start
        phase_start = time.perf_counter()
        for guid, (material, surface, diffuse_only, channels) in entries.items():
            if guid in constant_scalars:
                packed = channels["coverage"].copy()
                packed[:, :, :3] *= np.asarray(constant_scalars[guid], dtype=np.float32)
                channels["scalars"] = packed
            _publish_material(material, guid, obj, surface, diffuse_only, channels, link, resolution,
                              normal_required[guid], export_id, input_proofs[guid], channel_routes[guid], shared_proofs[guid])
            channels.clear()
        timings["save_publish"] = time.perf_counter() - phase_start
        phases = " ".join(f"{name}={value * 1000:.2f}ms" for name, value in timings.items())
        print(f"[BlenderLiveLink] Bake batch: object={obj.name_full!r} materials={len(entries)} "
              f"resolution={resolution} passes={bake_passes} constant_channels={constant_channels} {phases}")
    finally:
        cleanup_start = time.perf_counter()
        if temporary:
            bpy.data.objects.remove(temporary, do_unlink=True)
        if mesh:
            bpy.data.meshes.remove(mesh)
        for generated in generated_materials:
            bpy.data.materials.remove(generated)
        for image in images:
            bpy.data.images.remove(image)
        _ReleaseScene(scene)
        diagnostics.Record("bake_cleanup", time.perf_counter() - cleanup_start)
        if _session_timings is not None:
            _session_timings["batch_cleanup"] = (_session_timings.get("batch_cleanup", 0.0)
                                                   + time.perf_counter() - cleanup_start)
        _baking = previous_baking
