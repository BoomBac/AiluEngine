"""Owned factory-process actor for real Preview/Full Sync acceptance; host owns Engine assertions and sequencing."""
import functools
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import tempfile
import time
import traceback

import bpy


def Main():
    args = sys.argv[sys.argv.index('--') + 1:]
    output, repo, port = Path(args[0]).resolve(), Path(args[1]).resolve(), int(args[2])
    if not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('Fixture output must be under F:/AiluEngine/TestArtifacts')
    if bpy.data.filepath:
        raise RuntimeError('Run with factory startup only; this actor never opens or saves a user blend')
    output.mkdir(parents=True, exist_ok=True)
    temporary_root = output / 'temp'
    temporary_root.mkdir(exist_ok=True)
    original_environment = {key: os.environ.get(key) for key in ('TEMP', 'TMP')}
    original_tempdir = tempfile.tempdir
    for key in original_environment:
        os.environ[key] = str(temporary_root)
    tempfile.tempdir = str(temporary_root)
    sys.path.insert(0, str(repo / 'Tools/Blender'))
    from ailu_live_link import addon, connection, material_bake, material_sync, object_sync, protocol, world_sync

    started = time.monotonic()
    link = connection.connection
    guard_names = ('export_materials', 'prepared_mesh', 'scalar_texture', 'base_alpha')
    report = {'status': 'INCOMPLETE', 'fullsync_calls': 0, 'full_sync_calls': 0,
              'bake_calls': {'preview': 0, 'full': 0}, 'bake_events': [], 'bake_resolutions': [],
              'world_calls': {'preview': 0, 'full': 0}, 'world_seconds': {'preview': 0.0, 'full': 0.0},
              'guard_counts': {mode: {name: 0 for name in guard_names} for mode in ('preview', 'full')},
              'guard_violations': [], 'control_failures': [], 'fullsyncs': [], 'packets': [], 'sent_types': {},
              'material_packets': [], 'meshes': [], 'world_packets': [],
              'complex_material_guids': {'preview': [], 'full': []}, 'direct_material_guids': {'preview': [], 'full': []},
              'ack_token': None, 'commands': [], 'cleanup_errors': [],
              'limits': ['8x8 is the explicit source image size, never a bake-resolution override.',
                         'bake_calls counts actual _export_materials batch entries, not Cycles pass count.',
                         'Packets are accepted sender enqueue observations, not Engine apply or GPU completion evidence.',
                         'Host owns Analyze/Preview/edits/Analyze/clear_world/Full/Preview/Full and complete Engine End assertions.']}
    originals = []
    real_send = link.send
    real_full_sync = object_sync.full_sync
    ordinary = complex_object = complex_material = mix = shader = None
    active_fullsync = None
    registered = False

    def Write(name, value):
        target = output / name
        temporary = target.with_suffix(target.suffix + '.writing')
        temporary.write_text(json.dumps(value, indent=2), encoding='utf-8')
        for _ in range(100):
            try:
                temporary.replace(target)
                return
            except PermissionError:
                time.sleep(.005)
        raise RuntimeError('Could not atomically publish fixture evidence: ' + name)

    def Mode():
        mode = getattr(link, 'sync_mode', 'full')
        if mode not in ('preview', 'full'):
            raise AssertionError('Unexpected production sync mode: ' + repr(mode))
        return mode

    def Guard(module, attribute, label):
        original = getattr(module, attribute)
        originals.append((module, attribute, original))

        @functools.wraps(original)
        def Wrapped(*values, **options):
            mode = Mode()
            report['guard_counts'][mode][label] += 1
            if label == 'export_materials':
                report['bake_calls'][mode] += 1
                materials, obj = values[0], values[1]
                resolution = values[3] if len(values) > 3 else options['resolution']
                report['bake_events'].append({'mode': mode, 'resolution': int(resolution), 'object': obj.name_full,
                                              'materials': [material.name_full for material in materials], 'fullsync': active_fullsync})
                report['bake_resolutions'].append(int(resolution))
                if resolution != 2048:
                    report['guard_violations'].append({'guard': label, 'mode': mode, 'resolution': resolution})
                    raise AssertionError('Production Full bake must remain 2048')
            if mode == 'preview':
                report['guard_violations'].append({'guard': label, 'mode': mode, 'fullsync': active_fullsync})
                raise AssertionError('Preview entered forbidden generation path: ' + label)
            return original(*values, **options)
        setattr(module, attribute, Wrapped)

    real_world_bake = world_sync._bake

    @functools.wraps(real_world_bake)
    def WorldBake(*values, **options):
        mode = Mode()
        report['world_calls'][mode] += 1
        world_started = time.perf_counter()
        try:
            return real_world_bake(*values, **options)
        finally:
            report['world_seconds'][mode] += time.perf_counter() - world_started

    def PathFacts(path):
        target = Path(path)
        facts = {'path': path, 'exists': target.is_file()}
        if facts['exists']:
            facts['bytes'] = target.stat().st_size
            with target.open('rb') as source:
                header = source.read(32)
            if header.startswith(b'\x89PNG\r\n\x1a\n') and header[12:16] == b'IHDR':
                facts['png_size'] = list(struct.unpack_from('>II', header, 16))
        return facts

    def Send(kind, payload=b''):
        mode = Mode()
        accepted = real_send(kind, payload)
        if not accepted:
            return accepted
        key = str(kind)
        counts = report['sent_types'].setdefault(mode, {})
        counts[key] = counts.get(key, 0) + 1
        item = {'kind': int(kind), 'mode': mode, 'bytes': len(payload), 'fullsync': active_fullsync,
                'sequence': getattr(link, '_sequence', 0) - 1}
        if kind in {protocol.FULL_SYNC_BEGIN, protocol.FULL_SYNC_END, protocol.OBJECT_UPSERT, protocol.MATERIAL_UPSERT,
                    protocol.LIGHT_UPSERT, protocol.WORLD_UPSERT, protocol.CONTROL_RESULT, protocol.ANALYSIS_END}:
            value = json.loads(payload.decode('utf-8'))
            item['json'] = value
            if kind == protocol.MATERIAL_UPSERT:
                paths = {key: PathFacts(path) for key, path in value.items() if key.endswith('_path') and isinstance(path, str) and path}
                item['paths'] = paths
                report['material_packets'].append({'mode': mode, 'fullsync': active_fullsync, **value, 'paths': paths})
                for name, destination in ((complex_material.name, 'complex_material_guids'), (direct.name, 'direct_material_guids')):
                    if value.get('name', '').split('@', 1)[0] == name:
                        guid = value['material_guid']
                        if guid not in report[destination][mode]:
                            report[destination][mode].append(guid)
            if kind == protocol.FULL_SYNC_BEGIN and value.get('sync_mode') != mode:
                report['guard_violations'].append({'guard': 'begin_mode', 'mode': mode, 'payload': value})
                raise AssertionError('Begin sync_mode does not match the production link policy')
            if kind == protocol.WORLD_UPSERT:
                report['world_packets'].append({'mode': mode, 'fullsync': active_fullsync, **value})
            if kind == protocol.CONTROL_RESULT and value.get('status') == 'failed':
                report['control_failures'].append(value)
        elif kind in {protocol.MESH_UPSERT, protocol.MESH_PROTOTYPE_UPSERT}:
            if len(payload) < 76:
                raise AssertionError('Truncated mesh header')
            guid, revision, vertices, submeshes, *bounds = struct.unpack_from('<36sQII6f', payload)
            item['mesh'] = {'guid': guid.decode('ascii'), 'revision': revision, 'vertices': vertices, 'submeshes': submeshes,
                            'bounds': bounds, 'payload_sha256': hashlib.sha256(payload).hexdigest(),
                            'position_sha256': hashlib.sha256(memoryview(payload)[76:76 + vertices * 12]).hexdigest()}
            report['meshes'].append({'mode': mode, 'fullsync': active_fullsync, **item['mesh']})
        else:
            return accepted
        if len(report['packets']) >= 512:
            raise AssertionError('Fixture packet metadata bound exceeded')
        report['packets'].append(item)
        return accepted

    @functools.wraps(real_full_sync)
    def FullSync(context, export_link):
        nonlocal active_fullsync
        if not getattr(export_link, 'control_busy', False) or not getattr(export_link, 'control_request_id', ''):
            report['guard_violations'].append({'guard': 'implicit_fullsync', 'mode': Mode()})
            raise AssertionError('Fixture permits only explicitly requested control Sync')
        report['fullsync_calls'] += 1
        report['full_sync_calls'] = report['fullsync_calls']
        active_fullsync = report['fullsync_calls']
        entry = {'index': active_fullsync, 'mode': Mode(), 'request_id': export_link.control_request_id,
                 'status': 'INCOMPLETE', 'bake_calls_before': dict(report['bake_calls']),
                 'start_ms': (time.monotonic() - started) * 1000}
        report['fullsyncs'].append(entry)
        try:
            result = real_full_sync(context, export_link)
            entry['status'] = 'SENDER_RETURNED'
            return result
        except Exception as error:
            entry.update(status='FAIL', error=repr(error))
            raise
        finally:
            entry['bake_calls_after'] = dict(report['bake_calls'])
            entry['end_ms'] = (time.monotonic() - started) * 1000
            active_fullsync = None

    def Snapshot():
        return {**report, 'connected': link.connected, 'connection_status': link.status, 'last_error': link.last_error,
                'queued_bytes': link.queued_bytes, 'sync_mode': Mode(),
                'link': {'sync_mode': Mode(), 'control_busy': link.control_busy, 'request_id': link.control_request_id},
                'scene': bpy.context.scene.name, 'world': bpy.context.scene.world.name if bpy.context.scene.world else None,
                'object_guids': {obj.name: obj.get('ailu_live_link_guid') for obj in (ordinary, complex_object) if obj is not None},
                'source_positions': {obj.name: list(obj.location) for obj in (ordinary, complex_object) if obj is not None},
                'source_objects': {obj.name: {'guid': obj.get('ailu_live_link_guid'), 'location': list(obj.location),
                                               'vertices': [list(vertex.co) for vertex in obj.data.vertices]}
                                   for obj in (ordinary, complex_object) if obj is not None},
                'material_guids': {material.name: material.get('ailu_live_link_guid') for material in (direct, complex_material)},
                'complex_values': {'base_noise_fac': mix.inputs[0].default_value, 'roughness': shader.inputs['Roughness'].default_value},
                'elapsed_seconds': time.monotonic() - started}

    try:
        for obj in list(bpy.data.objects):
            bpy.data.objects.remove(obj, do_unlink=True)
        bpy.context.scene.name = 'BlenderLinkSyncModesFixture'
        bpy.context.scene.world = None
        image = bpy.data.images.new('Sync modes source image', width=8, height=8, alpha=True)
        image.pixels[:] = [component for y in range(8) for x in range(8) for component in (.2 + x * .05, .3 + y * .04, .6, 1.0)]
        image.filepath_raw = str(output / 'source.png')
        image.file_format = 'PNG'
        image.save()
        image.source = 'FILE'
        direct = bpy.data.materials.new('Sync Modes Direct')
        direct.use_nodes = True
        direct_shader = direct.node_tree.nodes.get('Principled BSDF')
        direct_shader.inputs['Roughness'].default_value = .35
        texture = direct.node_tree.nodes.new('ShaderNodeTexImage')
        texture.image = image
        direct.node_tree.links.new(texture.outputs['Color'], direct_shader.inputs['Base Color'])
        complex_material = bpy.data.materials.new('Sync Modes Needs Bake')
        complex_material.use_nodes = True
        shader = complex_material.node_tree.nodes.get('Principled BSDF')
        shader.inputs['Roughness'].default_value = .4
        uv_source = complex_material.node_tree.nodes.new('ShaderNodeTexCoord')
        noise = complex_material.node_tree.nodes.new('ShaderNodeTexNoise')
        texture = complex_material.node_tree.nodes.new('ShaderNodeTexImage')
        texture.image = image
        mix = complex_material.node_tree.nodes.new('ShaderNodeMixRGB')
        mix.name = 'BaseNoiseFac'
        mix.blend_type = 'MULTIPLY'
        mix.inputs[0].default_value = .5
        for node in (texture, noise):
            complex_material.node_tree.links.new(uv_source.outputs['UV'], node.inputs['Vector'])
        complex_material.node_tree.links.new(texture.outputs['Color'], mix.inputs[1])
        complex_material.node_tree.links.new(noise.outputs['Fac'], mix.inputs[2])
        complex_material.node_tree.links.new(mix.outputs[0], shader.inputs['Base Color'])

        def Quad(name, material, x):
            mesh = bpy.data.meshes.new(name + ' data')
            mesh.from_pydata([(-1, 0, -1), (1, 0, -1), (1, 0, 1), (-1, 0, 1)], [], [(0, 1, 2, 3)])
            mesh.materials.append(material)
            uv = mesh.uv_layers.new(name='UVMap')
            uv.active_render = True
            for index, value in enumerate(((0, 0), (1, 0), (1, 1), (0, 1))):
                uv.data[index].uv = value
            mesh.update()
            obj = bpy.data.objects.new(name, mesh)
            obj.location.x = x
            bpy.context.scene.collection.objects.link(obj)
            return obj

        ordinary = Quad('Sync Modes Direct Mesh', direct, -1.5)
        complex_object = Quad('Sync Modes Bake Mesh', complex_material, 1.5)
        bpy.context.view_layer.update()
        reference = {'direct_object': ordinary.name, 'complex_object': complex_object.name, 'direct_material': direct.name,
                     'complex_material': complex_material.name, 'source_image': PathFacts(str(output / 'source.png')),
                     'expected_bake_resolution': 2048, 'initial_world': None,
                     'initial_values': {'base_noise_fac': .5, 'roughness': .4},
                     'edited_values': {'base_noise_fac': .75, 'roughness': .65, 'mesh_vertex_0_x_delta': .25, 'direct_location_x_delta': 1.0}}
        Write('reference.json', reference)
        Guard(material_bake, '_export_materials', 'export_materials')
        Guard(material_bake, 'prepared_mesh', 'prepared_mesh')
        originals.append((world_sync, '_bake', real_world_bake))
        world_sync._bake = WorldBake
        Guard(material_sync, '_export_scalar_texture', 'scalar_texture')
        Guard(material_sync, '_pack_base_alpha', 'base_alpha')
        object_sync.full_sync = FullSync
        link.send = Send
        addon.register()
        registered = True
        bpy.context.scene.ailu_live_link_host = '127.0.0.1'
        bpy.context.scene.ailu_live_link_port = port
        bpy.context.scene.ailu_live_link_auto_reconnect = True
        link.connect('127.0.0.1', port, True)
        Write('ready.json', {'status': 'PASS', 'pid': os.getpid(), 'reference': reference, 'deadline_seconds': 300})
        deadline = started + 300
        last_token = None
        snapshot_at = 0.0
        while time.monotonic() < deadline:
            try:
                command = json.loads((output / 'command.json').read_text(encoding='utf-8'))
            except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                command = None
            quit_requested = False
            if command is not None and str(command['token']) != last_token:
                token = str(command['token'])
                if not re.fullmatch(r'[A-Za-z0-9_-]{1,96}', token):
                    raise ValueError('Invalid fixture command token')
                last_token = token
                op = command['op']
                if op == 'move':
                    ordinary.location.x += 1.0
                elif op == 'material_edit':
                    mix.inputs[0].default_value = .75
                    shader.inputs['Roughness'].default_value = .65
                    complex_material.node_tree.update_tag()
                elif op == 'world_edit':
                    world = bpy.data.worlds.new('Sync Modes Preview World')
                    world.use_nodes = True
                    world.node_tree.nodes.get('Background').inputs['Color'].default_value = (.15, .25, .35, 1.0)
                    world.node_tree.nodes.get('Background').inputs['Strength'].default_value = .7
                    bpy.context.scene.world = world
                elif op == 'clear_world':
                    bpy.context.scene.world = None
                elif op == 'mesh_edit':
                    complex_object.data.vertices[0].co.x += .25
                    complex_object.data.update()
                elif op == 'quit':
                    quit_requested = True
                elif op != 'snapshot':
                    raise ValueError('Unknown fixture operation: ' + op)
                bpy.context.view_layer.update()
                report['ack_token'] = token
                report['commands'].append({'token': token, 'op': op, 'mode': Mode(), 'elapsed_ms': (time.monotonic() - started) * 1000})
                receipt = Snapshot()
                receipt.update(ack_token=token, op=op)
                Write('ack_' + token + '.json', receipt)
            if quit_requested:
                break
            addon._timer()
            if report['guard_violations']:
                raise AssertionError('Preview/quality guard violation: ' + repr(report['guard_violations']))
            if report['control_failures'] or any(entry['status'] == 'FAIL' for entry in report['fullsyncs']):
                raise RuntimeError('Production control operation failed; see captured ControlResult/fullsync evidence')
            if link.last_error and not link.connected:
                raise RuntimeError(link.last_error)
            if time.monotonic() >= snapshot_at:
                Write('snapshot.json', Snapshot())
                snapshot_at = time.monotonic() + .1
            time.sleep(.01)
        else:
            raise TimeoutError('Sync modes host did not finish within 300 seconds')
        report.update(Snapshot())
        report['status'] = 'PASS'
    except Exception as error:
        report.update(status='FAIL', error=repr(error))
        traceback.print_exc()
    finally:
        if registered:
            try:
                addon.unregister()
            except Exception as error:
                report['cleanup_errors'].append('unregister: ' + repr(error))
        link.send = real_send
        object_sync.full_sync = real_full_sync
        for module, attribute, original in reversed(originals):
            setattr(module, attribute, original)
        for key, original in original_environment.items():
            if original is None:
                os.environ.pop(key, None)
            else:
                os.environ[key] = original
        tempfile.tempdir = original_tempdir
        report['restoration'] = {'addon_unregistered': not bpy.app.timers.is_registered(addon._timer) and addon._on_load not in bpy.app.handlers.load_post,
                                 'guards_restored': all(getattr(module, attribute) is original for module, attribute, original in originals),
                                 'fullsync_restored': object_sync.full_sync is real_full_sync,
                                 'send_restored': link.send == real_send,
                                 'environment_restored': all(os.environ.get(key) == original for key, original in original_environment.items()),
                                 'tempdir_restored': tempfile.tempdir == original_tempdir,
                                 'user_blend_loaded_or_saved': False, 'preferences_saved': False}
        if report['cleanup_errors'] or not all(value for key, value in report['restoration'].items()
                                              if key not in ('user_blend_loaded_or_saved', 'preferences_saved')):
            report['status'] = 'FAIL'
        report['elapsed_seconds'] = time.monotonic() - started
        Write('result.json', report)
    if report['status'] != 'PASS':
        raise RuntimeError(report.get('error', 'Fixture restoration failed'))


if __name__ == '__main__':
    Main()
