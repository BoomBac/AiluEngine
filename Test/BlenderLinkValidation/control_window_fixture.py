"""Owned disposable Blender actor for manual-control acceptance; never opens or saves a user blend."""
import json
import os
from pathlib import Path
import sys
import time
import traceback

import bpy


def Main():
    args = sys.argv[sys.argv.index('--') + 1:]
    output, repo, port = Path(args[0]).resolve(), Path(args[1]).resolve(), int(args[2])
    analyzer_fixture = '--analyzer' in args[3:]
    if not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('Fixture output must be under F: test artifacts')
    output.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(repo / 'Tools/Blender'))
    from ailu_live_link import addon, analysis, connection, material_bake, object_sync
    report = {'status': 'INCOMPLETE', 'full_sync_calls': 0, 'analysis_calls': 0, 'bake_calls': 0, 'sent_types': {}, 'checks': []}
    allowed_sync = False
    legacy_analysis = False
    real_full_sync = object_sync.full_sync
    real_analyze = analysis.Analyze
    real_bake = material_bake._export_materials
    link = connection.connection
    real_send = link.send
    real_send_json = link.send_json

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
        raise RuntimeError('Could not atomically write fixture receipt')

    def FullSync(*values, **options):
        report['full_sync_calls'] += 1
        if not allowed_sync:
            raise AssertionError('Full Sync occurred without explicit test authorization')
        return real_full_sync(*values, **options)

    def Bake(*_values, **_options):
        report['bake_calls'] += 1
        raise AssertionError('This analysis/control fixture must never execute Cycles bake')

    def Analyze(*values, **options):
        report['analysis_calls'] += 1
        return real_analyze(*values, **options)

    def SendJson(kind, value):
        if legacy_analysis and kind in {41, 42}:
            value = dict(value)
            value.pop('analyzer_schema', None)
            value.pop('details', None)
        return real_send_json(kind, value)

    def Send(kind, payload=b''):
        key = str(kind)
        report['sent_types'][key] = report['sent_types'].get(key, 0) + 1
        if not allowed_sync and kind in {10, 11, 12, 13, 20, 21, 22, 23, 24, 25, 26, 31, 32}:
            raise AssertionError('Scene data sent before explicit test Sync')
        return real_send(kind, payload)

    def Snapshot():
        return {**report, 'connected': link.connected, 'connection_status': link.status, 'last_error': link.last_error,
                'queued_bytes': link.queued_bytes, 'scene': bpy.context.scene.name,
                'legacy_analysis': legacy_analysis, 'sync_mode': getattr(link, 'sync_mode', 'full'),
                'guids': {obj.name: obj.get('ailu_live_link_guid') for obj in bpy.data.objects},
                'material_guids': {mat.name: mat.get('ailu_live_link_guid') for mat in bpy.data.materials},
                'scene_guid': bpy.context.scene.get('ailu_live_link_session_guid')}

    registered = False
    try:
        # A fresh factory process owns this entire fixture. Original material defaults/quality are retained.
        for obj in list(bpy.data.objects):
            bpy.data.objects.remove(obj, do_unlink=True)
        bpy.context.scene.name = 'BlenderLinkControlFixture'
        bpy.context.scene.world = None
        image = bpy.data.images.new('Control source image', width=8, height=8, alpha=True)
        image.pixels[:] = [0.3, 0.5, 0.7, 1.0] * 64
        image.filepath_raw = str(output / 'source.png')
        image.file_format = 'PNG'
        image.save()
        image.source = 'FILE'
        direct = bpy.data.materials.new('Control Direct')
        direct.use_nodes = True
        node = direct.node_tree.nodes.new('ShaderNodeTexImage')
        node.image = image
        direct.node_tree.links.new(node.outputs['Color'], direct.node_tree.nodes.get('Principled BSDF').inputs['Base Color'])
        complex_material = bpy.data.materials.new('Control Needs Bake')
        complex_material.use_nodes = True
        noise = complex_material.node_tree.nodes.new('ShaderNodeTexNoise')
        texture = complex_material.node_tree.nodes.new('ShaderNodeTexImage')
        texture.image = image
        mix = complex_material.node_tree.nodes.new('ShaderNodeMixRGB')
        mix.blend_type = 'MULTIPLY'
        mix.inputs[0].default_value = .5
        complex_material.node_tree.links.new(texture.outputs['Color'], mix.inputs[1])
        complex_material.node_tree.links.new(noise.outputs['Fac'], mix.inputs[2])
        complex_material.node_tree.links.new(mix.outputs[0], complex_material.node_tree.nodes.get('Principled BSDF').inputs['Base Color'])

        def Triangle(name, material, collection):
            mesh = bpy.data.meshes.new(name + ' data')
            mesh.from_pydata([(-1, 0, 0), (1, 0, 0), (0, 0, 1)], [], [(0, 1, 2)])
            mesh.materials.append(material)
            uv = mesh.uv_layers.new(name='UVMap')
            for index, value in enumerate([(0, 0), (1, 0), (.5, 1)]):
                uv.data[index].uv = value
            obj = bpy.data.objects.new(name, mesh)
            collection.objects.link(obj)
            return obj
        ordinary = Triangle('Control Direct Mesh', direct, bpy.context.scene.collection)
        complex_object = Triangle('Control Bake Mesh', complex_material, bpy.context.scene.collection)
        extras = []
        for index in range(24):
            extra = bpy.data.objects.new('Control Extra Mesh ' + str(index).zfill(2), ordinary.data)
            bpy.context.scene.collection.objects.link(extra)
            extras.append(extra)
        prototypes = bpy.data.collections.new('Control Instanced Collection')
        prototype = Triangle('Control Instance Prototype', direct, prototypes)
        for index in range(2):
            instance = bpy.data.objects.new('Control Instance ' + str(index), None)
            instance.instance_type = 'COLLECTION'
            instance.instance_collection = prototypes
            bpy.context.scene.collection.objects.link(instance)
        analyzer_objects = []
        if analyzer_fixture:
            for index in range(256):
                extra = bpy.data.objects.new('Control Page Reference ' + str(index).zfill(3), ordinary.data)
                bpy.context.scene.collection.objects.link(extra)
                analyzer_objects.append(extra)
            first = bpy.data.materials.new('Control Page Material 000')
            page_object = Triangle('Control Page Materials', first, bpy.context.scene.collection)
            for index in range(1, 257):
                page_object.data.materials.append(bpy.data.materials.new('Control Page Material ' + str(index).zfill(3)))
            analyzer_objects.append(page_object)
        bpy.context.view_layer.update()
        reference = {'meshes': {ordinary.name: {'material': direct.name, 'bake_status': 'direct'},
                                complex_object.name: {'material': complex_material.name, 'bake_status': 'bake'},
                                prototype.name: {'material': direct.name, 'bake_status': 'direct', 'instances': 2}},
                     'texture_name': image.name, 'texture_path': str(output / 'source.png'),
                     'limits': ['8x8 image is an explicit disposable source fixture, not a change to production bake resolution.']}
        reference['meshes'].update({obj.name: {'material': direct.name, 'bake_status': 'direct'} for obj in extras})
        if analyzer_fixture:
            reference['meshes'].update({obj.name: {'material': direct.name, 'bake_status': 'direct'} for obj in analyzer_objects[:-1]})
            reference['meshes'][analyzer_objects[-1].name] = {'material': 'Control Page Material 000', 'bake_status': 'direct'}
            reference['analyzer'] = {'source_material_count': 259, 'direct_reference_count': 282, 'material_page_size': 256,
                                     'large_records_removed_before_sync': True}
        Write('reference.json', reference)
        object_sync.full_sync = FullSync
        analysis.Analyze = Analyze
        material_bake._export_materials = Bake
        link.send = Send
        link.send_json = SendJson
        addon.register()
        registered = True
        bpy.context.scene.ailu_live_link_host = '127.0.0.1'
        bpy.context.scene.ailu_live_link_port = port
        bpy.context.scene.ailu_live_link_auto_reconnect = True
        link.connect('127.0.0.1', port, True)
        Write('fixture_ready.json', {'status': 'PASS', 'pid': os.getpid(), 'reference': reference})
        deadline = time.monotonic() + (900 if analyzer_fixture else 240)
        last_token = None
        snapshot_at = 0
        while time.monotonic() < deadline:
            command_path = output / 'command.json'
            try:
                command = json.loads(command_path.read_text())
            except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                command = None
            quit_requested = False
            if command and command['token'] != last_token:
                last_token = command['token']
                op = command['op']
                if op == 'allow_sync':
                    allowed_sync = True
                    if complex_object is not None:
                        bpy.data.objects.remove(complex_object, do_unlink=True)
                        complex_object = None
                    for extra in extras:
                        bpy.data.objects.remove(extra, do_unlink=True)
                    extras.clear()
                    for extra in analyzer_objects:
                        bpy.data.objects.remove(extra, do_unlink=True)
                    analyzer_objects.clear()
                    bpy.context.view_layer.update()
                elif op == 'move':
                    ordinary.location.x += 1
                    bpy.context.view_layer.update()
                elif op == 'disconnect':
                    link.disconnect()
                elif op == 'reconnect':
                    link.connect('127.0.0.1', port, True)
                elif op == 'legacy_analysis':
                    legacy_analysis = True
                elif op == 'modern_analysis':
                    legacy_analysis = False
                elif op == 'switch_scene':
                    scene = bpy.data.scenes.new('Control Other Scene')
                    scene.world = None
                    bpy.context.window.scene = scene
                    allowed_sync = False
                elif op == 'quit':
                    quit_requested = True
                elif op != 'snapshot':
                    raise ValueError('Unknown fixture command ' + op)
                Write('ack_' + command['token'] + '.json', Snapshot())
            if quit_requested:
                break
            addon._timer()
            if link.last_error and not link.connected:
                raise RuntimeError(link.last_error)
            if time.monotonic() >= snapshot_at:
                Write('snapshot.json', Snapshot())
                snapshot_at = time.monotonic() + .1
            time.sleep(.01)
        else:
            raise TimeoutError('Fixture controller did not finish within its bounded native acceptance deadline')
        report['status'] = 'PASS'
    except Exception as error:
        report.update(status='FAIL', error=repr(error))
        traceback.print_exc()
    finally:
        if registered:
            addon.unregister()
        link.send = real_send
        link.send_json = real_send_json
        analysis.Analyze = real_analyze
        object_sync.full_sync = real_full_sync
        material_bake._export_materials = real_bake
        Write('fixture_result.json', report)
    if report['status'] != 'PASS':
        raise RuntimeError(report.get('error', 'Fixture failed'))


if __name__ == '__main__':
    Main()
