"""Controlled single-object edits after the owned full-scene benchmark; never save the source .blend."""
import hashlib
import json
import os
from pathlib import Path
import struct
import time
import uuid

import bpy
from mathutils import Matrix, Vector
from ailu_live_link import diagnostics, identity, material_bake, material_sync, object_sync

kMaxInspectableLoopVertices = 4096


def Write(path, value):
    temporary = path.with_suffix(path.suffix + '.writing')
    temporary.write_text(json.dumps(value, indent=2), encoding='utf-8')
    end = time.monotonic() + 5
    while True:
        try:
            temporary.replace(path)
            return
        except PermissionError:
            if time.monotonic() >= end:
                raise
            time.sleep(.01)


def Run(link, output, wire):
    stage = Path(output).parent
    if getattr(link, 'sync_mode', 'full') != 'full' or (stage / 'm4_shed_incremental_sender.json').exists():
        raise ValueError('Controlled whole-scene incremental case requires Full mode and fresh phase artifacts')
    started = time.monotonic()
    deadline = started + 300
    report = {'schema_version': 1, 'run_id': str(uuid.uuid4()), 'status': 'INCOMPLETE', 'steps': [],
              'clock': 'Blender perf_counter; trigger-to-drain/CPU observer ack are upper bounds including collection/RPC/poll overhead.',
              'limits': ['Post-benchmark single-object edits include production scene collection and observer/RPC/index costs; no GPU completion/pixel claim.',
                         'Uses a temporary single-user mesh/material/image; no original shared material or source .blend is saved.'],
              'wire_offset_start': wire.tell()}
    obj = original_data = temporary_data = material = image = shader = image_node = None
    original_transform = original_slots = None
    setup_acknowledged = False
    failure = None
    old_mode = os.environ.get('AILU_BLENDER_DIAGNOSTICS_MODE')

    def Wait(name, token=None, limit=60):
        end = min(deadline, time.monotonic() + limit)
        while time.monotonic() < end:
            try:
                value = json.loads((stage / name).read_text(encoding='utf-8'))
                if token is not None and (value.get('token') != token or value.get('run_id') != report['run_id']):
                    raise RuntimeError('Incremental observer ownership/token mismatch: ' + name)
                if value.get('status') != 'PASS':
                    raise RuntimeError('Incremental observer rejected ' + name + ': ' + json.dumps(value))
                return value
            except (FileNotFoundError, PermissionError):
                pass
            link.poll()
            if link.last_error or not link.connected:
                raise ConnectionError(link.last_error or 'Incremental peer disconnected')
            time.sleep(.01)
        raise TimeoutError('Incremental observer timeout: ' + name)

    def Drain():
        end = min(deadline, time.monotonic() + 45)
        while link.queued_bytes or link._wire_packet:
            if time.monotonic() >= end:
                raise TimeoutError('Controlled incremental send queue did not drain')
            link.poll()
            time.sleep(.001)
        if link.last_error or not link.connected:
            raise ConnectionError(link.last_error or 'Incremental peer disconnected')
        wire.flush()

    def Expected(temporary=False):
        # Independent row-vector Engine matrix from Blender's column-vector world transform, using the fixed axis basis.
        basis = Matrix(((1, 0, 0, 0), (0, 0, 1, 0), (0, -1, 0, 0), (0, 0, 0, 1)))
        converted = (basis @ obj.matrix_world @ basis.transposed()).transposed()
        graph = bpy.context.evaluated_depsgraph_get()
        evaluated = obj.evaluated_get(graph)
        mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
        try:
            mesh.calc_loop_triangles()
            if len(mesh.loops) > kMaxInspectableLoopVertices:
                raise ValueError('Controlled object exceeds the bounded mesh-array oracle')
            vertices = []
            for loop in mesh.loops:
                co = mesh.vertices[loop.vertex_index].co
                vertices.append([float(co.x), float(co.z), float(-co.y)])
            value = {'name': obj.name_full, 'source_guid': identity.get_guid(obj),
                     'world_matrix': [list(row) for row in converted], 'vertex_count': len(mesh.loops),
                     'triangle_count': len(mesh.loop_triangles), 'vertices': vertices, 'tolerance': 1e-4,
                     'submeshes': [[index for triangle in mesh.loop_triangles if triangle.material_index == slot for index in triangle.loops]
                                   for slot in sorted({triangle.material_index for triangle in mesh.loop_triangles})]}
        finally:
            evaluated.to_mesh_clear()
        if temporary:
            if image_node.image != image or not shader.inputs['Base Color'].is_linked:
                raise AssertionError('Controlled image is no longer the active source node')
            pixels = list(image.pixels[:])
            raw = struct.pack('<' + 'f' * len(pixels), *pixels)
            exported = Path(material_sync._image_path(image))
            value.update(material_source_guid=identity.get_guid(material), roughness=float(shader.inputs['Roughness'].default_value),
                         metallic=0.0, base_color=[1.0, 1.0, 1.0, 1.0],
                         texture={'width': int(image.size[0]), 'height': int(image.size[1]), 'image_name': image.name_full,
                                  'image_float_sha256': hashlib.sha256(raw).hexdigest(), 'first_pixel': pixels[:4],
                                  'exported_path': str(exported), 'exported_sha256': hashlib.sha256(exported.read_bytes()).hexdigest()})
        return value

    def Publish(token, mutate, geometry=False, materials=False, final=False):
        item = {'index': len(report['steps']), 'token': token, 'status': 'INCOMPLETE'}
        report['steps'].append(item)
        prepared = False
        try:
            Write(stage / 'm4_shed_incremental_prepare.json', {'schema_version': 1, 'run_id': report['run_id'], 'index': item['index'],
                  'token': token, 'final': final, 'material_source_guid': identity.get_guid(material) if material and not final else '',
                  'requires_material_publication': materials and not final})
            Wait('m4_shed_incremental_ready_' + token + '.json', token)
            prepared = True
            trigger = time.perf_counter()
            mutate()
            bpy.context.view_layer.update()
            os.environ['AILU_BLENDER_DIAGNOSTICS_MODE'] = 'incremental'
            session = identity.get_session_guid(bpy.context.scene)
            with diagnostics.Export(session, bpy.data.filepath) as run:
                item['diagnostic_run_id'] = run.run_id
                batch = link.begin_diagnostic_batch('m4_shed_' + token)
                try:
                    object_sync.sync_object(bpy.context, obj, link, set(), geometry, materials, False)
                finally:
                    elapsed = (time.perf_counter() - trigger) * 1000
                    link.end_diagnostic_batch(batch, elapsed, {'controlled_incremental_emit': elapsed}, {'objects': 1})
                Drain()
            item['trigger_to_drain_us'] = (time.perf_counter() - trigger) * 1e6
            expected = Expected(temporary=not final)
            command = {'schema_version': 1, 'run_id': report['run_id'], 'index': item['index'], 'token': token,
                       'expected': expected, 'final': final, 'sender_failed': failure is not None}
            Write(stage / 'm4_shed_incremental_command.json', command)
            Write(stage / ('m4_shed_incremental_command_' + token + '.json'), command)
            item['ack'] = Wait('m4_shed_incremental_ack_' + token + '.json', token)
            item['trigger_to_observer_ack_us'] = (time.perf_counter() - trigger) * 1e6
            item['expected'] = expected
            item['status'] = 'PASS'
        except Exception as error:
            item.update(status='FAIL', error=f'{type(error).__name__}: {error}')
            if prepared:
                # Let the observer leave this pending step and service the mandatory final restoration even after export failure.
                Write(stage / 'm4_shed_incremental_command.json', {'schema_version': 1, 'run_id': report['run_id'],
                      'index': item['index'], 'token': token, 'abort': True, 'final': final, 'sender_failed': True, 'error': item['error']})
            raise
        finally:
            Write(stage / 'm4_shed_incremental_sender.json', report)

    def RestoreSource():
        obj.data = original_data
        for slot, (old_link, old_material) in zip(obj.material_slots, original_slots):
            slot.link = old_link
            if slot.material != old_material:
                slot.material = old_material
        obj.location = original_transform['location']
        obj.rotation_mode = original_transform['rotation_mode']
        obj.rotation_euler = original_transform['rotation_euler']
        obj.rotation_quaternion = original_transform['rotation_quaternion']
        obj.rotation_axis_angle = original_transform['rotation_axis_angle']
        obj.scale = original_transform['scale']
        obj.matrix_parent_inverse = original_transform['matrix_parent_inverse']
        material_bake.invalidate_object(obj)

    try:
        Wait('m4_shed_incremental_observer_ready.json')
        graph = bpy.context.evaluated_depsgraph_get()
        candidates = sorted((item for item in bpy.context.scene.objects if item.type == 'MESH' and item.mode == 'OBJECT' and item.library is None
                             and not item.constraints and len(item.material_slots) == 1 and item.data.vertices
                             and all(modifier.type != 'NODES' for modifier in item.modifiers)),
                            key=lambda item: (item.name_full != 'panel_screw_022', item.name_full))
        for candidate in candidates:
            evaluated = candidate.evaluated_get(graph)
            mesh = evaluated.to_mesh(preserve_all_data_layers=True, depsgraph=graph)
            try:
                if (mesh.polygons and 0 < len(mesh.loops) <= kMaxInspectableLoopVertices and len(mesh.materials) == 1
                        and all(polygon.material_index == 0 for polygon in mesh.polygons)):
                    obj = candidate
                    break
            finally:
                evaluated.to_mesh_clear()
        if obj is None:
            raise ValueError('No bounded ordinary single-slot MESH is available for the controlled whole-scene incremental case')
        original_data = obj.data
        original_slots = [(slot.link, slot.material) for slot in obj.material_slots]
        original_transform = {'location': obj.location.copy(), 'rotation_mode': obj.rotation_mode, 'rotation_euler': obj.rotation_euler.copy(),
                              'rotation_quaternion': obj.rotation_quaternion.copy(), 'rotation_axis_angle': tuple(obj.rotation_axis_angle),
                              'scale': obj.scale.copy(), 'matrix_parent_inverse': obj.matrix_parent_inverse.copy()}
        original_world = obj.matrix_world.copy()
        original_vertex = obj.data.vertices[0].co.copy()
        setup = {'schema_version': 1, 'run_id': report['run_id'], 'session_guid': identity.get_session_guid(bpy.context.scene),
                 'name': obj.name_full, 'source_guid': identity.get_guid(obj), 'expected': Expected()}
        report['setup'] = setup
        Write(stage / 'm4_shed_incremental_setup.json', setup)
        Wait('m4_shed_incremental_setup_ack.json', 'setup')
        setup_acknowledged = True

        temporary_data = original_data.copy()
        temporary_data.name = 'M4IncrementalMesh_' + report['run_id'][:8]
        material = bpy.data.materials.new('M4IncrementalMaterial_' + report['run_id'][:8])
        material.use_nodes = True
        material[identity.OBJECT_GUID_KEY] = str(uuid.uuid4())
        material['ailu_export_mode'] = 'DIRECT'
        shader = next(node for node in material.node_tree.nodes if node.type == 'BSDF_PRINCIPLED')
        shader.inputs['Roughness'].default_value = .35
        shader.inputs['Metallic'].default_value = 0.0
        image = bpy.data.images.new('M4IncrementalImage_' + report['run_id'][:8], width=32, height=32, alpha=True)
        image_node = material.node_tree.nodes.new('ShaderNodeTexImage')
        image_node.image = image
        material.node_tree.links.new(image_node.outputs['Color'], shader.inputs['Base Color'])
        image.pixels.foreach_set([.2, .4, .6, 1.0] * 1024)
        image.update()

        def SetupTemporary():
            obj.data = temporary_data
            obj.material_slots[0].link = 'DATA'
            temporary_data.materials[0] = material
            if temporary_data.uv_layers.active is None:
                uv = temporary_data.uv_layers.new(name='M4IncrementalUV')
                for loop in temporary_data.loops:
                    co = temporary_data.vertices[loop.vertex_index].co
                    uv.data[loop.index].uv = (float(co.x), float(co.y))
            temporary_data.update()
            material_bake.invalidate_object(obj)
            material_bake.invalidate_material(material, obj)
            if material_bake.requires_bake_for_object(material, obj):
                raise ValueError('The controlled simple material unexpectedly requires native baking')

        Publish('temporary_setup', SetupTemporary, True, True)
        def SetTransform(changed):
            obj.location = original_transform['location'] + (Vector((.125, 0.0, 0.0)) if changed else Vector((0.0, 0.0, 0.0)))
            material_bake.invalidate_object(obj)
        Publish('transform_changed', lambda: SetTransform(True))
        Publish('transform_restored', lambda: SetTransform(False))
        def SetVertex(changed):
            temporary_data.vertices[0].co = original_vertex + (Vector((.0025, 0.0, 0.0)) if changed else Vector((0.0, 0.0, 0.0)))
            temporary_data.update()
            material_bake.invalidate_object(obj)
        Publish('vertex_changed', lambda: SetVertex(True), True)
        Publish('vertex_restored', lambda: SetVertex(False), True)
        def SetFactor(value):
            shader.inputs['Roughness'].default_value = value
            material_bake.invalidate_material(material, obj)
        Publish('factor_changed', lambda: SetFactor(.8), materials=True)
        Publish('factor_restored', lambda: SetFactor(.35), materials=True)
        def SetPixels(value):
            image.pixels.foreach_set(list(value) * 1024)
            image.update()
            material_sync.invalidate_image_cache()
            material_bake.invalidate_material(material, obj)
        Publish('pixels_changed', lambda: SetPixels((.8, .1, .3, 1.0)), materials=True)
        Publish('pixels_restored', lambda: SetPixels((.2, .4, .6, 1.0)), materials=True)
    except Exception as error:
        failure = error
        report.update(status='FAIL', error=f'{type(error).__name__}: {error}')
    finally:
        cleanup_errors = []
        if obj is not None and original_data is not None:
            try:
                RestoreSource()
                bpy.context.view_layer.update()
                if setup_acknowledged:
                    Publish('original_restore', lambda: None, True, True, final=True)
                    report['engine_restored'] = True
                report['source_restored'] = (obj.data == original_data and all(slot.link == link_mode and slot.material == old_material
                    for slot, (link_mode, old_material) in zip(obj.material_slots, original_slots))
                    and max(abs(obj.matrix_world[row][column] - original_world[row][column]) for row in range(4) for column in range(4)) < 1e-6)
            except Exception as error:
                cleanup_errors.append(f'{type(error).__name__}: {error}')
        else:
            report['source_restored'] = True
        for collection, block in ((bpy.data.meshes, temporary_data), (bpy.data.materials, material), (bpy.data.images, image)):
            try:
                if block is not None:
                    if block.users:
                        raise RuntimeError('Owned temporary datablock still has users: ' + block.name_full)
                    collection.remove(block)
            except Exception as error:
                cleanup_errors.append(f'{type(error).__name__}: {error}')
        material_sync.invalidate_image_cache()
        if old_mode is None:
            os.environ.pop('AILU_BLENDER_DIAGNOSTICS_MODE', None)
        else:
            os.environ['AILU_BLENDER_DIAGNOSTICS_MODE'] = old_mode
        report.update(cleanup_errors=cleanup_errors, elapsed_seconds=time.monotonic() - started, wire_offset_end=wire.tell())
        if failure is None and not cleanup_errors and report.get('source_restored') and report.get('engine_restored'):
            report['status'] = 'PASS'
        else:
            report['status'] = 'FAIL'
        Write(stage / 'm4_shed_incremental_sender.json', report)
    if report['status'] != 'PASS':
        raise RuntimeError('Controlled whole-scene incremental case failed: ' + json.dumps(report.get('error') or cleanup_errors)) from failure
    return report
