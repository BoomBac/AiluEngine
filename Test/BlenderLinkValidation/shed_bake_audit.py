"""Read-only source-graph and evaluated-mesh audit. Never exports, bakes, renders or saves the blend."""
import hashlib
import json
from pathlib import Path
import sys
import time
from collections import Counter

import bpy
import numpy as np


def Digest(data):
    return hashlib.sha256(data).hexdigest()


def FileHash(path):
    value = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            value.update(block)
    return value.hexdigest()


def Value(value):
    if value is None or isinstance(value, (bool, int, float, str)):
        return value
    try:
        return [Value(item) for item in value]
    except TypeError:
        return getattr(value, 'name_full', str(type(value)))


def Key(block):
    return (str(block.library.filepath) + '::' if block.library else '') + block.name_full


def Socket(socket):
    return {'name': socket.name, 'id': socket.identifier, 'default': Value(getattr(socket, 'default_value', None)),
            'linked': socket.is_linked, 'enabled': socket.enabled,
            'links': [{'node': link.from_node.name, 'output': link.from_socket.name, 'output_id': link.from_socket.identifier}
                      for link in socket.links] if not socket.is_output else []}


def Graph(tree):
    nodes = []
    for node in tree.nodes:
        row = {'name': node.name, 'type': node.type, 'mute': node.mute,
               'inputs': [Socket(socket) for socket in node.inputs], 'outputs': [Socket(socket) for socket in node.outputs]}
        for name in ('operation', 'blend_type', 'data_type', 'clamp_result', 'clamp_factor', 'use_clamp', 'mode',
                     'space', 'uv_map', 'attribute_name', 'projection', 'projection_blend', 'interpolation', 'extension',
                     'vector_type', 'from_instancer', 'is_active_output'):
            if hasattr(node, name):
                row[name] = Value(getattr(node, name))
        if node.type == 'GROUP' and node.node_tree:
            row['group_tree'] = Key(node.node_tree)
            row['group_tree_id'] = str(node.node_tree.as_pointer())
        if node.type == 'TEX_IMAGE' and node.image:
            image = node.image
            row['image'] = {'name': Key(image), 'path': bpy.path.abspath(image.filepath, library=image.library),
                            'source': image.source, 'colorspace': image.colorspace_settings.name,
                            'packed': bool(image.packed_file), 'alpha_mode': image.alpha_mode,
                            'tiles': [tile.number for tile in image.tiles] if image.source == 'TILED' else [],
                            'frame_duration': node.image_user.frame_duration, 'frame_offset': node.image_user.frame_offset,
                            'use_auto_refresh': node.image_user.use_auto_refresh}
        if node.type == 'TEX_COORD':
            row['coordinate_object'] = Key(node.object) if node.object else None
        if node.type == 'VALTORGB':
            row['ramp'] = {'interpolation': node.color_ramp.interpolation,
                           'elements': [[element.position, list(element.color)] for element in node.color_ramp.elements]}
        if node.type == 'TEX_GRADIENT':
            row['gradient_type'] = node.gradient_type
        if node.type in {'MAPPING', 'NORMAL_MAP', 'BUMP', 'TEX_NOISE', 'MAP_RANGE'}:
            row['details'] = {name: Value(getattr(node, name)) for name in ('invert', 'noise_dimensions', 'normalize',
                                                                          'interpolation_type', 'clamp') if hasattr(node, name)}
        nodes.append(row)
    return {'id': str(tree.as_pointer()), 'name': Key(tree), 'nodes': nodes}


def Reachable(material):
    """Connected upstream surface graph, preserving group-instance context; no semantic branch folding."""
    records, visited = [], set()
    output = next((node for node in material.node_tree.nodes if node.type == 'OUTPUT_MATERIAL' and node.is_active_output), None)
    if output is None:
        return records

    def Input(socket, groups):
        if socket and socket.is_linked:
            Output(socket.links[0].from_socket, groups)

    def Output(socket, groups):
        key = (socket.as_pointer(), tuple(node.as_pointer() for node in groups))
        if key in visited:
            return
        if len(visited) >= 8192:
            raise ValueError('Audit connected-graph bound exceeded')
        visited.add(key)
        node = socket.node
        if node.type == 'REROUTE':
            Input(node.inputs[0], groups)
            return
        if node.type == 'GROUP' and node.node_tree:
            group_output = next((value for value in node.node_tree.nodes if value.type == 'GROUP_OUTPUT' and value.is_active_output), None)
            if group_output:
                Input(next((value for value in group_output.inputs if value.identifier == socket.identifier), None), groups + (node,))
            return
        if node.type == 'GROUP_INPUT' and groups:
            Input(next((value for value in groups[-1].inputs if value.identifier == socket.identifier), None), groups[:-1])
            return
        records.append({'tree': Key(node.id_data), 'tree_id': str(node.id_data.as_pointer()), 'node': node.name, 'type': node.type, 'output': socket.name,
                        'groups': [value.name for value in groups], 'mute': node.mute})
        # This intentionally over-approximates constant Mix branches. Full serialized graph supports later exact folding.
        for value in node.inputs:
            if value.enabled:
                Input(value, groups)

    Input(output.inputs.get('Surface'), ())
    return records


def Material(material, direct):
    row = {'name': Key(material), 'mode': str(material.get('ailu_export_mode', 'AUTO')).upper(),
           'resolution': int(material.get('ailu_bake_resolution', 2048)), 'use_nodes': material.use_nodes,
           'direct_classifier': bool(direct._can_export_direct(material)) if material.use_nodes else True,
           'channels': {}, 'reachable': [], 'reasons': []}
    if not material.use_nodes:
        return row
    row['tree_id'] = str(material.node_tree.as_pointer())
    row['reachable'] = Reachable(material)
    output = next((node for node in material.node_tree.nodes if node.type == 'OUTPUT_MATERIAL' and node.is_active_output), None)
    if not output or not output.inputs['Surface'].is_linked:
        row['reasons'].append('no_active_surface')
        return row
    surface = output.inputs['Surface']
    active = direct._shader_source(surface)
    primary = direct._principled_source(surface)
    row['active_shader'] = active[0].type if active else None
    row['primary_shader'] = primary[0].type if primary else None
    if not primary:
        row['reasons'].append('no_supported_primary_closure')
        return row
    if active and active[0].type in {'MIX_SHADER', 'ADD_SHADER'} and direct._opacity_source(surface) is None:
        row['reasons'].append('layered_opaque_closure')
    shader, groups = primary
    for name in ('Base Color', 'Color', 'Roughness', 'Metallic', 'Emission Color', 'Emission Strength', 'Strength', 'Alpha', 'Normal'):
        socket = shader.inputs.get(name)
        if socket is None:
            continue
        constant = direct._constant_input(socket, groups)
        approximations = set()
        source = direct._image_source(socket, normal_map=name == 'Normal', groups=groups, approximations=approximations)
        channel = {'linked': socket.is_linked, 'constant': Value(constant), 'approximations': sorted(approximations),
                   'image': Key(source[0]) if source else None, 'image_channel': source[1] if source else None,
                   'immediate': [{'node': link.from_node.name, 'type': link.from_node.type, 'output': link.from_socket.name}
                                 for link in socket.links]}
        row['channels'][name] = channel
        if socket.is_linked and constant is None and (source is None or name in {'Emission Strength', 'Strength'}):
            row['reasons'].append(name + ':unsupported_expression')
        row['reasons'].extend(name + ':' + item for item in sorted(approximations))
    opacity = direct._opacity_source(surface)
    row['opacity_mix'] = bool(opacity)
    if opacity:
        socket, opacity_groups, invert = opacity
        approx = set()
        source = direct._image_source(socket, groups=opacity_groups, approximations=approx)
        row['opacity'] = {'constant': Value(direct._constant_input(socket, opacity_groups)),
                          'image': Key(source[0]) if source else None, 'invert': invert, 'approximations': sorted(approx)}
    row['primary_inputs'] = [Socket(socket) for socket in shader.inputs]
    runtime = direct.ObjectBoxBumpSource(material)
    row['runtime_object_box'] = bool(runtime)
    row['runtime_object_box_color'] = bool(runtime and direct.ObjectBoxBumpProvidesColor(material, runtime[1]))
    return row


def MeshHash(mesh):
    values = {}
    def Array(name, collection, property_name, width, dtype):
        data = np.empty(len(collection) * width, dtype=dtype)
        collection.foreach_get(property_name, data)
        values[name] = Digest(data.tobytes())
    Array('positions', mesh.vertices, 'co', 3, np.float32)
    Array('loop_vertices', mesh.loops, 'vertex_index', 1, np.int32)
    Array('polygon_materials', mesh.polygons, 'material_index', 1, np.int32)
    Array('polygon_loop_start', mesh.polygons, 'loop_start', 1, np.int32)
    Array('polygon_loop_total', mesh.polygons, 'loop_total', 1, np.int32)
    normal_error = None
    try:
        Array('corner_normals', mesh.corner_normals, 'vector', 3, np.float32)
    except Exception as error:
        normal_error = str(error)
    layers = []
    polygon_materials = np.empty(len(mesh.polygons), dtype=np.int32)
    polygon_loop_totals = np.empty(len(mesh.polygons), dtype=np.int32)
    mesh.polygons.foreach_get('material_index', polygon_materials)
    mesh.polygons.foreach_get('loop_total', polygon_loop_totals)
    loop_materials = np.repeat(polygon_materials, polygon_loop_totals)
    for layer in mesh.uv_layers:
        key = 'uv:' + layer.name
        Array(key, layer.data, 'uv', 2, np.float32)
        data = np.empty(len(layer.data) * 2, dtype=np.float32)
        layer.data.foreach_get('uv', data)
        data = data.reshape(-1, 2)
        by_slot = {}
        for slot in np.unique(loop_materials):
            selected = data[loop_materials == slot]
            by_slot[str(int(slot))] = {'min': selected.min(axis=0).tolist(), 'max': selected.max(axis=0).tolist()}
        layers.append({'name': layer.name, 'active_render': layer.active_render, 'sha256': values[key], 'ranges_by_slot': by_slot})
    return {'sha256': Digest(json.dumps(values, sort_keys=True).encode()), 'parts': values, 'uvs': layers,
            'normal_error': normal_error, 'vertices': len(mesh.vertices), 'loops': len(mesh.loops), 'polygons': len(mesh.polygons)}


def Main():
    args = sys.argv[sys.argv.index('--') + 1:]
    output, repo = Path(args[0]), Path(args[1])
    if output.exists() or not output.resolve().is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('Audit requires a fresh F: evidence JSON')
    sys.path.insert(0, str(repo / 'Tools/Blender'))
    from ailu_live_link import material_sync, material_bake, mesh_sync
    source = Path(bpy.data.filepath)
    started = time.perf_counter()
    result = {'status': 'INCOMPLETE', 'blender_version': bpy.app.version_string, 'source': str(source),
              'source_sha256': FileHash(source), 'materials': [], 'objects': [], 'graphs': [],
              'limits': ['No bake, image pixels, export, socket, renderer, document save or persistent GUID generation.',
                         'Current classifier output is measured, not a proof of full Engine/Cycles equivalence.',
                         'Reachability is conservative connected upstream graph; constant/muted branches are not folded.',
                         'Evaluated mesh equality excludes transforms, arbitrary attributes and generated coordinates; reuse candidates need graph dependency proof.',
                         'Full scene inventory is not the stopped historical prefix; object traversal order was a Python set.']}
    try:
        for material in sorted(bpy.data.materials, key=Key):
            row = Material(material, material_sync)
            row['requires_bake'] = bool(material_bake.requires_bake(material))
            row['spatial_any_tree'] = bool(material_bake._uses_spatial_coordinates(material))
            row['any_image_tree'] = bool(material.node_tree and material_bake._TreeHasImage(material.node_tree, set()))
            result['materials'].append(row)
        rows = {row['name']: row for row in result['materials']}
        seen = set()
        def Tree(tree):
            if not tree or tree.as_pointer() in seen:
                return
            seen.add(tree.as_pointer())
            result['graphs'].append(Graph(tree))
            for node in tree.nodes:
                if node.type == 'GROUP':
                    Tree(node.node_tree)
        for material in bpy.data.materials:
            Tree(material.node_tree)
        graph = bpy.context.evaluated_depsgraph_get()
        direct_objects = mesh_sync.DirectMeshObjects(bpy.context, graph)
        instances = Counter()
        for item in graph.object_instances:
            if item.is_instance:
                instances[Key(item.object.original)] += 1
        for index, obj in enumerate(sorted(bpy.context.scene.objects, key=Key)):
            if not mesh_sync.IsMeshSource(obj):
                continue
            evaluated = obj.evaluated_get(graph)
            mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
            try:
                if mesh is None:
                    continue
                slots = [material.original if material else None for material in mesh.materials]
                for slot_index, slot in enumerate(evaluated.material_slots):
                    if slot_index < len(slots) and slot.link == 'OBJECT':
                        slots[slot_index] = slot.material.original if slot.material else None
                names = [Key(material) if material else None for material in slots]
                flags = [rows[name] for name in names if name]
                slot_counts = Counter(polygon.material_index for polygon in mesh.polygons)
                has_uv = any(layer.active_render for layer in mesh.uv_layers)
                object_bakes = any(row['requires_bake'] for row in flags)
                explicit = any(row['mode'] == 'BAKE' for row in flags)
                spatial = any(row['spatial_any_tree'] for row in flags)
                routes = []
                for slot_index, name in enumerate(names):
                    if not name:
                        continue
                    row = rows[name]
                    own = row['requires_bake']
                    atlas_promoted = (not own and row['mode'] != 'DIRECT' and object_bakes and (explicit or not has_uv) and row['any_image_tree'])
                    routes.append({'slot': slot_index, 'material': name, 'bake': bool(own or atlas_promoted),
                                   'reason': 'own_graph' if own else 'atlas_promoted' if atlas_promoted else 'direct'})
                row = {'name': Key(obj), 'type': obj.type, 'direct_mesh_object': obj in direct_objects,
                       'data': Key(obj.data) if obj.data else None, 'scale': list(obj.matrix_world.to_scale()),
                       'matrix_world': [list(value) for value in obj.matrix_world],
                       'modifiers': [{'name': mod.name, 'type': mod.type, 'viewport': mod.show_viewport, 'render': mod.show_render}
                                     for mod in obj.modifiers], 'slots': names, 'routes': routes,
                       'spatial_any_slot': spatial, 'explicit_atlas': explicit, 'has_source_uv': has_uv,
                       'identity_branch': 'object' if obj.modifiers or spatial else 'mesh_slots_scale',
                       'instance_count': instances[Key(obj)], 'mesh': MeshHash(mesh)}
                row['used_slot_polygon_counts'] = dict(slot_counts)
                row['unused_slots'] = [index for index in range(len(slots)) if index not in slot_counts]
                row['data_texspace'] = {name: Value(getattr(obj.data, name)) for name in
                                        ('texspace_location', 'texspace_size', 'use_auto_texspace') if hasattr(obj.data, name)}
                row['bound_box'] = [list(value) for value in obj.bound_box]
                row['identity_structural_key'] = Key(obj) if row['identity_branch'] == 'object' else json.dumps([row['data'], names, row['scale']])
                result['objects'].append(row)
            finally:
                evaluated.to_mesh_clear()
            if index % 50 == 0:
                print('AUDIT_PROGRESS', index, obj.name_full, flush=True)
        result['source_unchanged'] = FileHash(source) == result['source_sha256']
        result['status'] = 'PASS' if result['source_unchanged'] else 'FAIL'
    except Exception as error:
        result.update(status='FAIL', error=repr(error))
        raise
    finally:
        result['elapsed_seconds'] = time.perf_counter() - started
        output.write_text(json.dumps(result, indent=2, allow_nan=False), encoding='utf-8')
        print('AUDIT_RESULT', result['status'], result['elapsed_seconds'], str(output), flush=True)


if __name__ == '__main__':
    Main()
