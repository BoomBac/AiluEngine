"""Native production route/payload/mesh regression for matching UV and identity Mapping; never executes bake."""
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import sys
import traceback
from types import SimpleNamespace
from unittest import mock
import uuid

import bpy

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'Tools/Blender'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from ailu_live_link import analysis, dirty_tracker, identity, material_bake as bake, material_sync as sync, mesh_sync, protocol
import shed_bake_audit as audit


def Hash(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def State():
    return {
        'ids': {name: [(value.name_full, repr(dict(value.items()))) for value in getattr(bpy.data, name)]
                for name in ('objects', 'meshes', 'materials', 'images', 'scenes', 'node_groups')},
        'graphs': {value.name_full: audit.Graph(value.node_tree) for value in bpy.data.materials if value.use_nodes},
        'groups': {value.name_full: audit.Graph(value) for value in bpy.data.node_groups},
        'uv': {value.name_full: {'active': value.uv_layers.active_index, 'layers': [(layer.name, layer.active_render,
                [tuple(item.uv) for item in layer.data]) for layer in value.uv_layers]} for value in bpy.data.meshes},
        'mode': bpy.context.mode, 'scene': bpy.context.scene.name_full,
        'selection': [value.name_full for value in bpy.context.selected_objects],
        'active': bpy.context.view_layer.objects.active.name_full if bpy.context.view_layer.objects.active else None,
        'export_policy': bake._sync_mode,
    }


def Run(output, result):
    if bpy.data.filepath:
        raise RuntimeError('Run this fixture with --background --factory-startup; never open a user blend')
    png = output / 'source.png'
    image = bpy.data.images.new('Identity UV source', 4, 4)
    image.pixels[:] = [.2, .4, .7, 1.0] * 16
    image.filepath_raw, image.file_format = str(png), 'PNG'
    image.save()
    image.source = 'FILE'
    image_hash = Hash(png)
    cases = []

    def Check(name, passed):
        result['checks'].append({'name': name, 'passed': bool(passed)})
        if not passed:
            raise AssertionError(name)

    def Scene(name):
        scene = bpy.data.scenes.new(name)
        scene.world = None
        return scene

    def Object(scene, name, material, mismatch=False):
        mesh = bpy.data.meshes.new(name + ' mesh')
        mesh.from_pydata([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [(0, 1, 2)])
        first = mesh.uv_layers.new(name='UVMap')
        for value, uv in zip(first.data, ((.125, .25), (.875, .375), (.25, .875))):
            value.uv = uv
        first.active_render = True
        if mismatch:
            other = mesh.uv_layers.new(name='OtherUV')
            for value, uv in zip(other.data, ((.3, .4), (.4, .5), (.7, .8))):
                value.uv = uv
            other.active_render = True
            mesh.uv_layers.active_index = 0
        mesh.materials.append(material)
        obj = bpy.data.objects.new(name, mesh)
        scene.collection.objects.link(obj)
        return obj

    def Material(name, pattern='texcoord', mapping_type=None, rejection=None):
        material = bpy.data.materials.new(name)
        material.use_nodes = True
        tree = material.node_tree
        shader = tree.nodes.get('Principled BSDF')
        texture = tree.nodes.new('ShaderNodeTexImage')
        texture.image = image
        tree.links.new(texture.outputs['Color'], shader.inputs['Base Color'])
        coordinates = tree.nodes.new('ShaderNodeUVMap' if pattern == 'uvmap' else 'ShaderNodeTexCoord')
        if pattern == 'uvmap':
            coordinates.uv_map = 'WrongUV' if rejection == 'uvmap_mismatch' else 'UVMap'
            source = coordinates.outputs['UV']
        else:
            source = coordinates.outputs['UV']
        if rejection == 'instancer':
            coordinates.from_instancer = True
        if rejection == 'object_override':
            other = bpy.data.objects.new(name + ' coordinate object', None)
            bpy.context.scene.collection.objects.link(other)
            coordinates.object = other
        if pattern == 'reroute':
            reroute = tree.nodes.new('NodeReroute')
            tree.links.new(source, reroute.inputs[0])
            source = reroute.outputs[0]
        if mapping_type:
            mapping = tree.nodes.new('ShaderNodeMapping')
            mapping.vector_type = mapping_type
            tree.links.new(source, mapping.inputs['Vector'])
            if rejection == 'scale':
                mapping.inputs['Scale'].default_value = (2, 1, 1)
            elif rejection == 'rotation':
                mapping.inputs['Rotation'].default_value = (0, 0, .5)
            elif rejection == 'translation':
                mapping.inputs['Location'].default_value = (.25, 0, 0)
            elif rejection == 'linked_mapping':
                combine = tree.nodes.new('ShaderNodeCombineXYZ')
                for socket in combine.inputs:
                    socket.default_value = 1
                tree.links.new(combine.outputs[0], mapping.inputs['Scale'])
            source = mapping.outputs['Vector']
            if pattern == 'reroute':
                reroute = tree.nodes.new('NodeReroute')
                tree.links.new(source, reroute.inputs[0])
                source = reroute.outputs[0]
        if pattern != 'implicit':
            tree.links.new(source, texture.inputs['Vector'])
        if rejection == 'sampler':
            texture.extension = 'CLIP'
        elif rejection == 'interpolation':
            texture.interpolation = 'Closest'
        elif rejection == 'projection':
            texture.projection = 'BOX'
        elif rejection == 'missing_image':
            missing = bpy.data.images.new(name + ' absent image', 4, 4)
            missing.source, missing.filepath = 'FILE', str(output / 'does-not-exist.png')
            texture.image = missing
        elif rejection == 'udim':
            tiled = bpy.data.images.new(name + ' tiled image', 4, 4, tiled=True)
            tiled.filepath = str(output / 'tile.<UDIM>.png')
            shutil.copyfile(png, output / 'tile.1001.png')
            texture.image = tiled
        elif rejection == 'other_channel':
            noise = tree.nodes.new('ShaderNodeTexNoise')
            tree.links.new(noise.outputs['Fac'], shader.inputs['Roughness'])
        elif rejection == 'explicit_bake':
            material['ailu_export_mode'] = 'BAKE'
        if pattern in {'coordinate_group', 'mapping_group'}:
            group_tree = bpy.data.node_groups.new(name + ' coordinate graph', 'ShaderNodeTree')
            group_tree.interface.new_socket(name='Result', in_out='OUTPUT', socket_type='NodeSocketVector')
            group_output = group_tree.nodes.new('NodeGroupOutput')
            if pattern == 'coordinate_group':
                inner = group_tree.nodes.new('ShaderNodeTexCoord')
                group_tree.links.new(inner.outputs['UV'], group_output.inputs['Result'])
            else:
                group_tree.interface.new_socket(name='UV', in_out='INPUT', socket_type='NodeSocketVector')
                group_input = group_tree.nodes.new('NodeGroupInput')
                inner = group_tree.nodes.new('ShaderNodeMapping')
                inner.vector_type = 'POINT'
                group_tree.links.new(group_input.outputs['UV'], inner.inputs['Vector'])
                group_tree.links.new(inner.outputs['Vector'], group_output.inputs['Result'])
            group = tree.nodes.new('ShaderNodeGroup')
            group.node_tree = group_tree
            if pattern == 'mapping_group':
                tree.links.new(coordinates.outputs['UV'], group.inputs['UV'])
            tree.links.new(group.outputs['Result'], texture.inputs['Vector'])
        return material

    for name, pattern, mapping_type in (
            ('implicit_control', 'implicit', None), ('matching_texcoord', 'texcoord', None), ('matching_uvmap', 'uvmap', None),
            ('point_mapping', 'texcoord', 'POINT'), ('texture_mapping', 'texcoord', 'TEXTURE'), ('vector_mapping', 'texcoord', 'VECTOR'),
            ('rerouted_mapping', 'reroute', 'POINT'), ('coordinate_group', 'coordinate_group', None), ('mapping_group', 'mapping_group', None)):
        scene = Scene(name)
        material = Material(name, pattern, mapping_type)
        obj = Object(scene, name, material)
        cases.append({'name': name, 'scene': scene, 'material': material, 'object': obj, 'expected_bake': False})
    for rejection, pattern, mapping_type in (
            ('render_mismatch', 'texcoord', None), ('uvmap_mismatch', 'uvmap', None), ('instancer', 'texcoord', None),
            ('object_override', 'texcoord', None), ('scale', 'texcoord', 'POINT'), ('rotation', 'texcoord', 'POINT'),
            ('translation', 'texcoord', 'POINT'), ('linked_mapping', 'texcoord', 'POINT'), ('sampler', 'texcoord', None),
            ('interpolation', 'texcoord', None), ('projection', 'texcoord', None), ('udim', 'texcoord', None),
            ('missing_image', 'texcoord', None), ('other_channel', 'texcoord', None), ('explicit_bake', 'texcoord', None)):
        scene = Scene('reject_' + rejection)
        material = Material('reject_' + rejection, pattern, mapping_type, rejection)
        obj = Object(scene, 'reject_' + rejection, material, mismatch=rejection == 'render_mismatch')
        cases.append({'name': 'reject_' + rejection, 'scene': scene, 'material': material, 'object': obj, 'expected_bake': True})
    cache_scene = Scene('context_cache_orders')
    cache_material = Material('Shared context material', 'texcoord', 'POINT')
    matching = Object(cache_scene, 'Matching UV context', cache_material)
    mismatching = Object(cache_scene, 'Mismatched UV context', cache_material, mismatch=True)
    atlas_scene = Scene('independent_atlas_guard')
    atlas_material = Material('Mapping beside spatial material', 'texcoord', 'POINT')
    spatial_material = Material('Other spatial material', 'implicit')
    spatial_tree = spatial_material.node_tree
    spatial_coordinates = spatial_tree.nodes.new('ShaderNodeTexCoord')
    spatial_noise = spatial_tree.nodes.new('ShaderNodeTexNoise')
    spatial_tree.links.new(spatial_coordinates.outputs['Object'], spatial_noise.inputs['Vector'])
    spatial_tree.links.new(spatial_noise.outputs['Fac'], spatial_tree.nodes.get('Principled BSDF').inputs['Roughness'])
    atlas_object = Object(atlas_scene, 'Mapping and spatial slots', atlas_material)
    atlas_object.data.materials.append(spatial_material)
    cases.append({'name': 'independent_atlas_guard', 'scene': atlas_scene, 'material': atlas_material,
                  'object': atlas_object, 'expected_bake': True})
    # Actual export is permitted to read existing identities; the fixture initializes them before the read-only baseline.
    for collection in (bpy.data.objects, bpy.data.meshes, bpy.data.materials, bpy.data.images, bpy.data.scenes):
        for block in collection:
            block[identity.OBJECT_GUID_KEY] = str(uuid.uuid5(uuid.NAMESPACE_URL, 'identity-uv-fixture:' + block.bl_rna.identifier + ':' + block.name_full))
    result['fixture_cases'] = len(cases)
    result['source_image_sha256_before'] = image_hash
    guards = {}

    def Reject(name):
        def Block(*values, **options):
            guards[name] = guards.get(name, 0) + 1
            raise AssertionError('Unexpected bake/atlas/write entry: ' + name)
        return Block

    class MaterialWire:
        sync_mode = 'full'

        def __init__(self):
            self.values = []

        def send_json(self, kind, value):
            if kind != protocol.MATERIAL_UPSERT:
                raise AssertionError('Unexpected scene packet in direct material export')
            self.values.append(json.loads(json.dumps(value)))

    def Analyze():
        chunks = []

        class Link:
            connected, connection_epoch = True, 1

            def send_json(self, kind, value):
                if kind not in {41, 42, 43, 44}:
                    raise AssertionError('Read-only Analyze attempted scene export')
                chunks.append((kind, value))

        with mock.patch.object(identity, 'get_guid', Reject('analysis_get_guid')):
            with mock.patch.object(identity, 'get_session_guid', Reject('analysis_get_session_guid')):
                with mock.patch.object(sync, '_image_path', Reject('analysis_image_path')):
                    analysis.Analyze(bpy.context, Link(), 'identity-uv-fixture')
        Check('Analyze completed metadata-only', chunks[-1][0] == 43 and chunks[-1][1]['status'] == 'completed')
        return [binding for kind, value in chunks if kind == 42 for binding in value.get('details', []) if binding['kind'] == 'binding']

    original_scene, original_mode = bpy.context.window.scene, bake._sync_mode
    canonical_payload = None
    source_states_unchanged = True
    try:
        with ExitStack() as stack:
            for module, name in ((bake, 'export'), (bake, '_export_materials'), (bake, 'prepared_mesh'), (bake, '_temporary_scene'),
                                 (bake, '_save_pixels'), (sync, '_pack_base_alpha')):
                stack.enter_context(mock.patch.object(module, name, Reject(module.__name__ + '.' + name)))
            stack.enter_context(mock.patch.dict(os.environ, {'AILU_BLENDER_BAKE_PNG_PROCESS': '0', 'AILU_BLENDER_BAKE_REUSE_SCENE': '0',
                                                            'AILU_BLENDER_BAKE_DEVICE': 'CPU'}))
            for case in cases:
                bpy.context.window.scene = case['scene']
                bpy.context.view_layer.update()
                before = State()
                receipt = {'name': case['name'], 'expected_bake': case['expected_bake']}
                with bake.ExportSession():
                    actual = bake.requires_bake_for_object(case['material'], case['object'])
                    Check(case['name'] + ': production object route', actual == case['expected_bake'])
                    Check(case['name'] + ': production mesh atlas route', bake.object_needs_bake(case['object']) == case['expected_bake'])
                    receipt['actual_bake'] = actual
                    if not actual:
                        wire = MaterialWire()
                        sync.export_material(case['material'], wire, case['object'])
                        Check(case['name'] + ': one real material payload', len(wire.values) == 1)
                        payload = wire.values[0]
                        Check(case['name'] + ': original source texture and material identity',
                              Path(payload['base_color_path']).resolve() == png and payload['material_guid'] == case['material'][identity.OBJECT_GUID_KEY])
                        normalized = {key: value for key, value in payload.items() if key not in {'material_guid', 'name'}}
                        if canonical_payload is None:
                            canonical_payload = normalized
                        Check(case['name'] + ': payload equals implicit-UV production control', normalized == canonical_payload)
                        binary = mesh_sync.encode_mesh(case['object'], bpy.context.evaluated_depsgraph_get())
                        guid, revision, vertices, submeshes = struct.unpack_from('<36sQII', binary)
                        Check(case['name'] + ': real mesh payload has original identity and topology',
                              guid.decode() == case['object'][identity.OBJECT_GUID_KEY] and vertices == 3 and submeshes == 1)
                        actual_uv = struct.unpack_from('<' + 'f' * (vertices * 2), binary, 76 + vertices * 40)
                        expected_uv = (.125, .75, .875, .625, .25, .125)
                        Check(case['name'] + ': original active UV exported with existing V flip', actual_uv == expected_uv)
                        receipt.update(material_payload=payload, encoded_mesh_sha256=hashlib.sha256(binary).hexdigest(), encoded_uv=actual_uv)
                bindings = Analyze()
                selected_bindings = [binding for binding in bindings if binding['object_name'] == case['object'].name_full and binding['slot'] == 0]
                Check(case['name'] + ': Analyze route matches production binding', len(selected_bindings) == 1 and
                      selected_bindings[0]['full']['route'] == ('bake' if case['expected_bake'] else 'direct'))
                unchanged = before == State()
                source_states_unchanged &= unchanged
                Check(case['name'] + ': GUID/node/UV/data/selection preserved', unchanged)
                result['cases'].append(receipt)
            bpy.context.window.scene = cache_scene
            bpy.context.view_layer.update()
            before = State()
            for order in ((matching, mismatching), (mismatching, matching)):
                with bake.ExportSession():
                    Check('bare source route stays conservative before UV context ' + order[0].name_full, bake.requires_bake(cache_material))
                    observations = [(obj.name_full, bake.requires_bake_for_object(cache_material, obj)) for obj in order]
                    Check('shared material context cache order ' + order[0].name_full,
                          all(value == (name == mismatching.name_full) for name, value in observations))
                    Check('matching object mesh route stays direct in shared cache', not bake.object_needs_bake(matching))
                    Check('mismatched object mesh route stays bake in shared cache', bake.object_needs_bake(mismatching))
                    Check('bare source route stays conservative after UV context ' + order[0].name_full, bake.requires_bake(cache_material))
            bindings = Analyze()
            Check('shared material Analyze preserves mixed per-object routes',
                  {value['object_name']: value['full']['route'] for value in bindings} ==
                  {matching.name_full: 'direct', mismatching.name_full: 'bake'})
            source_states_unchanged &= before == State()
            Check('shared context fixture source preserved', before == State())
            # Exercise actual dirty-handler collection for a UV route transition in both directions.
            # The dispatcher receives synthetic depsgraph geometry notifications; only a direct delta is actually encoded.
            target_mesh = matching.data
            second_uv = target_mesh.uv_layers.new(name='EventOtherUV')
            target_mesh.uv_layers['UVMap'].active_render = True
            target_mesh.uv_layers.active_index = 0
            bpy.context.view_layer.update()
            event_before = State()
            event_calls = []

            class DeltaWire(MaterialWire):
                connected = True

            delta_wire = DeltaWire()

            def CollectObject(context, obj, link, sent_materials, update_geometry, update_materials, update_data):
                entry = {'object': obj.name_full, 'update_geometry': update_geometry, 'update_materials': update_materials,
                         'actual_bake_route': bake.requires_bake_for_object(cache_material, obj)}
                if obj == matching and update_materials and not entry['actual_bake_route']:
                    before_packets = len(link.values)
                    sync.export_material(cache_material, link, obj)
                    entry['published_direct_materials'] = len(link.values) - before_packets
                    entry['encoded_mesh_sha256'] = hashlib.sha256(mesh_sync.encode_mesh(obj, context.evaluated_depsgraph_get())).hexdigest()
                event_calls.append(entry)

            with ExitStack() as tracker_stack:
                for name, empty in (('_dirty', {}), ('_known_guids', set()), ('_observed_transforms', {}), ('_observed_materials', {}),
                                    ('_material_change_logged', set())):
                    tracker_stack.enter_context(mock.patch.object(dirty_tracker, name, empty))
                for name in ('_last_render_settings', '_last_scene_settings', '_last_world_settings'):
                    tracker_stack.enter_context(mock.patch.object(dirty_tracker, name, None))
                tracker_stack.enter_context(mock.patch.object(dirty_tracker, '_quiet_seconds', 0.0))
                tracker_stack.enter_context(mock.patch.object(dirty_tracker, '_material_quiet_seconds', 0.0))
                tracker_stack.enter_context(mock.patch.object(dirty_tracker, 'sync_object', CollectObject))
                tracker_stack.enter_context(mock.patch.object(dirty_tracker, 'sync_instances', lambda *values, **options: None))
                dirty_tracker.mark_synced(cache_scene)
                for render_name, expected_bake in (('EventOtherUV', True), ('UVMap', False)):
                    target_mesh.uv_layers[render_name].active_render = True
                    bpy.context.view_layer.update()
                    graph = SimpleNamespace(updates=[SimpleNamespace(id=target_mesh, is_updated_geometry=True,
                                            is_updated_transform=False, is_updated_shading=False)])
                    dirty_tracker._depsgraph_update(cache_scene, graph)
                    pending = dirty_tracker._dirty.get(matching[identity.OBJECT_GUID_KEY])
                    Check(render_name + ': geometry event queues actual material and mesh flags', pending is not None and pending[2] and pending[3])
                    Check(render_name + ': route follows new source UV context', bake.requires_bake_for_object(cache_material, matching) == expected_bake)
                    dirty_tracker.flush(bpy.context, delta_wire)
                    Check(render_name + ': actual dirty dispatcher forwards both flags', event_calls[-1]['object'] == matching.name_full and
                          event_calls[-1]['update_geometry'] and event_calls[-1]['update_materials'] and
                          event_calls[-1]['actual_bake_route'] == expected_bake)
                Check('bake-to-direct dirty transition publishes a real direct material payload',
                      len(delta_wire.values) == 1 and event_calls[-1].get('published_direct_materials') == 1)
                result['geometry_route_transitions'] = list(event_calls)
                material_wire = DeltaWire()
                tree = cache_material.node_tree
                coordinates = next(node for node in tree.nodes if node.type == 'TEX_COORD')
                mapping = next(node for node in tree.nodes if node.type == 'MAPPING')
                material_events = []
                for action, expected_bake in (('object_coordinates', True), ('matching_uv_restored', False),
                                              ('explicit_bake', True), ('auto_restored', False)):
                    if action in {'object_coordinates', 'matching_uv_restored'}:
                        tree.links.new(coordinates.outputs['Object' if action == 'object_coordinates' else 'UV'], mapping.inputs['Vector'])
                    elif action == 'explicit_bake':
                        cache_material['ailu_export_mode'] = 'BAKE'
                    else:
                        del cache_material['ailu_export_mode']
                    bpy.context.view_layer.update()
                    graph = SimpleNamespace(updates=[SimpleNamespace(id=cache_material, is_updated_geometry=False,
                                            is_updated_transform=False, is_updated_shading=True)])
                    dirty_tracker._depsgraph_update(cache_scene, graph)
                    previous = len(event_calls)
                    dirty_tracker.flush(bpy.context, material_wire)
                    current = event_calls[previous:]
                    selected = next(value for value in current if value['object'] == matching.name_full)
                    Check(action + ': material-only layout transition republishes geometry and material', len(current) == 2 and
                          all(value['update_geometry'] and value['update_materials'] for value in current))
                    Check(action + ': material-only transition uses the new route', selected['actual_bake_route'] == expected_bake)
                    material_events.append({'action': action, 'dispatch': current})
                Check('material UV/BAKE transitions back to direct publish real payloads', len(material_wire.values) == 2)
                result['material_route_transitions'] = material_events
            event_unchanged = event_before == State()
            source_states_unchanged &= event_unchanged
            Check('dirty geometry transition restores original source render UV without other edits', event_unchanged)
    finally:
        bpy.context.window.scene = original_scene
        bake._sync_mode = original_mode
        result['restoration'] = {'source_states_unchanged': source_states_unchanged, 'source_image_unchanged': Hash(png) == image_hash,
                                 'bake_entry_counts': guards, 'all_bake_guards_zero': not any(guards.values()),
                                 'original_scene_restored': bpy.context.scene == original_scene, 'original_policy_restored': bake._sync_mode == original_mode}
    Check('no real bake/atlas/PNG compose or Analyze GUID-writing entry', not any(guards.values()))
    Check('source image bytes unchanged', Hash(png) == image_hash)
    result['status'] = 'PASS'


def Main():
    output = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
    if not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('Use a task-specific F: artifact directory')
    output.mkdir(parents=True, exist_ok=True)
    result = {'status': 'INCOMPLETE', 'checks': [], 'cases': [],
              'evidence': 'Native production route, actual direct material/mesh payloads, metadata-only Analyze; no bake or GPU image-equivalence claim'}
    try:
        # Preserve the original identity-only peer contract; runtime scale/offset has its own negotiated-feature suite.
        with bake.ExportPolicy('full', False):
            Run(output, result)
    except Exception as error:
        result.update(status='FAIL', error=repr(error), traceback=traceback.format_exc())
    finally:
        provenance = {'blender': bpy.app.version_string, 'pid': os.getpid(), 'source_blend': bpy.data.filepath,
                      'test_sha256': Hash(__file__), 'addon_sha256': {path.name: Hash(path)
                          for path in sorted((ROOT / 'Tools/Blender/ailu_live_link').glob('*.py'))}}
        (output / 'summary.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
        (output / 'provenance.json').write_text(json.dumps(provenance, indent=2), encoding='utf-8')
        (output / 'restoration.json').write_text(json.dumps(result.get('restoration', {'status': 'UNAVAILABLE', 'reason': 'fixture setup did not complete'}), indent=2),
                                                encoding='utf-8')
    print(json.dumps({'status': result['status'], 'cases': len(result['cases']), 'checks': len(result['checks']), 'error': result.get('error')}))
    if result['status'] != 'PASS':
        raise RuntimeError(result.get('error', 'Identity UV production regression failed'))


if __name__ == '__main__':
    Main()
