"""Read-only evaluated bpy oracle for an unchanged arbitrary scene, including collection/generated instances.

Capture runs after native FullSync assigned identities. It never calls production geometry/material conversion or writes source GUIDs.
"""
import hashlib
import json
import os
from pathlib import Path
import time
import uuid

import bpy
import numpy as np
from mathutils import Matrix

kGuidProperty = 'ailu_live_link_guid'
kSessionProperty = 'ailu_live_link_session_guid'
kMeshTypes = {'MESH', 'CURVE', 'SURFACE', 'FONT', 'META'}
kBasis = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, -1, 0, 0), (0, 0, 0, 1)))


def Guid(value):
    if value is None:
        return ''
    library = getattr(value, 'library', None)
    if library is not None:
        path = os.path.normcase(os.path.normpath(bpy.path.abspath(library.filepath)))
        return str(uuid.uuid5(uuid.NAMESPACE_URL, 'lib:' + path + ':' + value.bl_rna.identifier + ':' + value.name))
    return str(value.get(kGuidProperty, ''))


def SourceKey(value):
    library = getattr(value, 'library', None)
    return (bpy.path.abspath(library.filepath) + ':' if library else '') + value.name_full


def World(matrix):
    return [list(row) for row in (kBasis @ matrix @ kBasis.transposed()).transposed()]


def Material(material):
    if material is None:
        return None
    original = material.original
    return {'source_guid': Guid(original), 'name': original.name_full, 'source_key': SourceKey(original)}


def Spatial(tree, seen=None):
    seen = set() if seen is None else seen
    if tree is None or tree.as_pointer() in seen:
        return False
    seen.add(tree.as_pointer())
    return any(node.type == 'NEW_GEOMETRY' or node.type == 'TEX_COORD' and any(socket.is_linked and socket.name != 'UV' for socket in node.outputs) or
               node.type == 'GROUP' and Spatial(node.node_tree, seen) for node in tree.nodes)


def Geometry(mesh, slots, keep_arrays=False):
    if mesh is None:
        return None
    mesh.calc_loop_triangles()
    if not len(mesh.loop_triangles):
        return None
    source_materials = list(mesh.materials)
    for index, slot in enumerate(slots):
        if slot.link == 'OBJECT' and index < len(source_materials):
            source_materials[index] = slot.material
    table = [Material(material) for material in source_materials]
    slot_triangles = {}
    for triangle in mesh.loop_triangles:
        key = str(triangle.material_index)
        slot_triangles[key] = slot_triangles.get(key, 0) + 1
    coordinates = np.empty(len(mesh.vertices) * 3, dtype=np.float32)
    mesh.vertices.foreach_get('co', coordinates)
    loop_indices = np.empty(len(mesh.loops), dtype=np.int32)
    mesh.loops.foreach_get('vertex_index', loop_indices)
    positions = coordinates.reshape(-1, 3)[loop_indices]
    engine_positions = np.column_stack((positions[:, 0], positions[:, 2], -positions[:, 1])).astype('<f4')
    shape = {'loop_vertices': len(mesh.loops), 'triangles': len(mesh.loop_triangles), 'materials': table,
             'used_slots': sorted(map(int, slot_triangles)), 'slot_triangles': slot_triangles,
             'positions_sha256': hashlib.sha256(engine_positions.tobytes()).hexdigest(),
             'spatial_slots': any(material and material.use_nodes and Spatial(material.node_tree) for material in source_materials),
             'source_uv_layers': [{'name': layer.name, 'active_render': layer.active_render} for layer in mesh.uv_layers]}
    shape['wire_bytes'] = 76 + shape['loop_vertices'] * 48 + shape['triangles'] * 12 + len(shape['used_slots']) * 8
    if keep_arrays:
        if len(mesh.loops) > 1000000:
            raise ValueError('Instance prototype exceeds independent reference array budget')
        shape['blender_loop_positions'] = positions.tolist()
    return shape


def Capture(output_path, *, source_path=None, source_sha256=None, allow_missing_guids=False):
    """Capture(output_path, source_path=..., source_sha256=...) after each successful FullSync, outside measured generation/drain."""
    started = time.perf_counter()
    scene, view_layer = bpy.context.scene, bpy.context.view_layer
    counts = tuple(len(collection) for collection in (bpy.data.objects, bpy.data.meshes, bpy.data.materials, bpy.data.images, bpy.data.scenes))
    session = str(scene.get(kSessionProperty, ''))
    graph = bpy.context.evaluated_depsgraph_get()
    unsupported, objects, instances, prototypes, source_geometry = [], [], [], {}, {}
    missing = set()
    def Identity(value):
        guid = Guid(value)
        if not guid:
            missing.add(SourceKey(value))
        return guid
    # One evaluated iterator pass snapshots plain values; no DepsgraphObjectInstance/RNA wrapper survives iteration.
    converted_sources = set()
    instance_cache = {}
    for instance in graph.object_instances:
        if not instance.is_instance or instance.object.type != 'MESH':
            continue
        evaluated = instance.object
        original = evaluated.original
        parent = instance.parent.original if instance.parent else None
        generated = parent is original
        if generated and original.type != 'MESH':
            converted_sources.add(original.as_pointer())
        source_guid, parent_guid = Identity(original), Identity(parent) if parent else ''
        source_key = SourceKey(original)
        overrides = tuple((slot.link, Guid(slot.material), slot.material.name_full if slot.material else '') for slot in evaluated.material_slots)
        key = (evaluated.data.as_pointer(), overrides)
        if key not in instance_cache:
            instance_cache[key] = Geometry(evaluated.data, evaluated.material_slots, keep_arrays=True)
        shape = instance_cache[key]
        if shape is None:
            continue
        prototype = str(uuid.uuid5(uuid.NAMESPACE_URL, source_guid + ':instance-geometry')) if generated and source_guid else source_guid
        prototype_key = prototype or source_key
        if prototype_key in prototypes and prototypes[prototype_key]['geometry'] != shape:
            unsupported.append({'source': source_key, 'reason': 'One source prototype exposes different evaluated component geometry'})
        else:
            prototypes[prototype_key] = {'guid': prototype, 'source_guid': source_guid, 'source_key': source_key,
                'name': original.name_full, 'generated_component': generated, 'geometry': shape,
                'object_identity_bake': bool(original.modifiers) or shape['spatial_slots'],
                'data_guid': Guid(original.data), 'data_name': original.data.name_full,
                'scale_tuple': str(tuple(original.matrix_world.to_scale()))}
        persistent = tuple(instance.persistent_id)
        guid = str(uuid.uuid5(uuid.NAMESPACE_URL, session + ':' + parent_guid + ':' + source_guid + ':' + str(persistent))) if session and source_guid else ''
        instances.append({'guid': guid, 'prototype_key': prototype_key, 'name': original.name_full + ' [Instance]',
            'source_guid': source_guid, 'parent_source_guid': parent_guid, 'persistent_id': persistent,
            'world_matrix': World(instance.matrix_world.copy()), 'visible': bool(instance.show_self and original.visible_camera),
            'show_self': bool(instance.show_self), 'camera_ray_visible': bool(original.visible_camera),
            'render_hide': bool(original.hide_render), 'parent_render_hide': bool(parent.hide_render) if parent else False})
    scene_objects = set(scene.objects)
    for obj in scene.objects:
        guid = Identity(obj)
        parent = obj.parent if obj.parent in scene_objects else None
        evaluated = obj.evaluated_get(graph)
        shape = None
        if obj.type in kMeshTypes and obj.as_pointer() not in converted_sources:
            mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
            try:
                shape = Geometry(mesh, evaluated.material_slots)
            finally:
                evaluated.to_mesh_clear()
        if shape:
            source_geometry[guid or SourceKey(obj)] = shape
        row = {'guid': guid, 'name': obj.name_full, 'source_key': SourceKey(obj), 'source_type': obj.type,
            'parent_guid': Identity(parent) if parent else '', 'world_matrix': World(evaluated.matrix_world.copy()),
            'visible': bool(obj.visible_get() and (obj.type != 'MESH' or obj.visible_camera)), 'geometry': shape,
            'viewport_visible': bool(obj.visible_get()), 'camera_ray_visible': bool(obj.visible_camera), 'render_hide': bool(obj.hide_render)}
        if shape:
            row.update(object_identity_bake=bool(obj.modifiers) or shape['spatial_slots'], data_guid=Guid(obj.data),
                       data_name=obj.data.name_full, scale_tuple=str(tuple(obj.matrix_world.to_scale())))
        objects.append(row)
    instance_vertices = sum(prototypes[row['prototype_key']]['geometry']['loop_vertices'] for row in instances)
    instance_triangles = sum(prototypes[row['prototype_key']]['geometry']['triangles'] for row in instances)
    after = tuple(len(collection) for collection in (bpy.data.objects, bpy.data.meshes, bpy.data.materials, bpy.data.images, bpy.data.scenes))
    if counts != after or bpy.context.scene != scene or bpy.context.view_layer != view_layer:
        raise RuntimeError('Read-only source oracle changed source datablocks/context')
    if missing and not allow_missing_guids:
        unsupported.append({'reason': 'Producer has not assigned identities for required source objects', 'sources': sorted(missing)})
    report = {'schema_version': 1, 'status': 'INCONCLUSIVE' if unsupported or not session else 'CAPTURED',
        'session_guid': session, 'source_path': str(source_path or bpy.data.filepath), 'source_sha256': source_sha256,
        'blender_version': bpy.app.version_string, 'objects': objects, 'instances': instances, 'prototypes': prototypes,
        'unsupported': unsupported, 'missing_source_guids': sorted(missing), 'source_restored': True,
        'geometry_estimate': {'direct_meshes': len(source_geometry), 'direct_wire_bytes': sum(row['wire_bytes'] for row in source_geometry.values()),
            'instance_count': len(instances), 'instance_prototypes': len(prototypes), 'instance_loop_vertices': instance_vertices,
            'instance_triangles': instance_triangles, 'merged_vertex_index_bytes': instance_vertices * 48 + instance_triangles * 12,
            'max_chunk_raw_upper_bound': 76 + 200000 * 48 + 400000 * 12 + 32 * 8},
        'capture_seconds': time.perf_counter() - started,
        'limits': ['Values are independent bpy evaluated data. GUIDs are read-only producer/source association.',
                   'UV layer identity is recorded; native baked atlas pixels are a separate visual acceptance boundary.',
                   'Visibility follows the documented view-layer plus mesh camera-ray contract; offline-render hide_render flags are recorded separately.']}
    output = Path(output_path)
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open('w', encoding='utf-8') as target:
        json.dump(report, target, indent=2, allow_nan=False)
    digest = hashlib.sha256()
    with output.open('rb') as source:
        for block in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(block)
    return {'status': report['status'], 'path': str(output), 'sha256': digest.hexdigest(), 'capture_seconds': time.perf_counter() - started,
            'source_objects': len(objects), 'instances': len(instances), 'prototypes': len(prototypes),
            'geometry_estimate': report['geometry_estimate'], 'unsupported_count': len(unsupported)}
