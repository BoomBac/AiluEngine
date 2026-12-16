"""Native Blender FullSync-to-recorder cache regression. No Editor/socket, source blend or user preferences are saved."""
import hashlib
import json
import os
from pathlib import Path
import struct
import sys
import time
import zlib
from unittest import mock

import bpy

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / 'Tools/Blender'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from ailu_live_link import bake_cache_proof, diagnostics, dirty_tracker, identity, material_bake, material_sync, mesh_sync, object_sync, protocol
from ailu_live_link.png_encoder import PngEncoder
import runner as lifecycle


class Recorder:
    sync_mode = 'full'
    connected = True
    control_supported = True
    sync_modes_supported = True
    def __init__(self):
        self.messages, self.materials, self.meshes, self.counters = [], {}, {}, {}
    def send_json(self, kind, value):
        self.messages.append(kind)
        if kind == protocol.MATERIAL_UPSERT:
            self.materials[value['material_guid']] = {key: hashlib.sha256(Path(item).read_bytes()).hexdigest()
                if key.endswith('_path') and item else item for key, item in value.items()}
        return True
    def send(self, kind, payload=b''):
        self.messages.append(kind)
        if kind in (protocol.MESH_UPSERT, protocol.MESH_PROTOTYPE_UPSERT):
            self.meshes[payload[:36].decode('ascii')] = hashlib.sha256(payload[44:]).hexdigest()
        return True
    def begin_diagnostic_batch(self, name):
        return 1
    def end_diagnostic_batch(self, *args):
        run = diagnostics.Current()
        self.counters = dict(run.counters) if run else {}
    def disconnect(self):
        self.connected = False


def Main():
    output = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
    if output.exists() or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('Requires a fresh task artifact directory')
    lifecycle.acquire_run_lock(output)
    active = lifecycle.active_interactive_processes()
    if any(row['Id'] != os.getpid() for row in active):
        raise RuntimeError('Another user Blender/Editor process is active')
    output.mkdir(parents=True)
    os.environ['AILU_BLENDER_DIAGNOSTICS_DIR'] = str(output / 'diagnostics')
    os.environ['AILU_BLENDER_BAKE_DEVICE'] = 'CPU'
    os.environ['AILU_BLENDER_BAKE_PNG_PROCESS'] = '1'
    mesh_sync._session_temp_dir = str(output / 'cache')
    Path(mesh_sync._session_temp_dir).mkdir()
    report = {'status': 'FAIL', 'checks': [], 'cases': [], 'scope': __doc__, 'pid': os.getpid(),
              'blender': bpy.app.version_string, 'blender_sha256': lifecycle.sha256(Path(bpy.app.binary_path)),
              'source_sha256': {file.name: lifecycle.sha256(file) for file in (root / 'Tools/Blender/ailu_live_link').glob('*.py')}}
    def Check(name, condition):
        report['checks'].append({'name': name, 'pass': bool(condition)})
        if not condition:
            raise AssertionError(name)
    def Sync(name, builds):
        bpy.context.view_layer.update()
        link = Recorder()
        started = time.perf_counter()
        object_sync.full_sync(bpy.context, link)
        row = {'name': name, 'wall_seconds': time.perf_counter() - started, 'counters': link.counters,
               'materials': link.materials, 'meshes': link.meshes}
        report['cases'].append(row)
        (output / 'progress.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        Check(name + '_actual_begin_end', link.messages.count(protocol.FULL_SYNC_BEGIN) == 1 and link.messages.count(protocol.FULL_SYNC_END) == 1)
        Check(name + '_build_count', link.counters.get('bake_material_builds', 0) == builds)
        Check(name + '_bounded', len(material_bake._meshes) <= 4 and len(material_bake._payloads) <= material_bake.kPayloadCacheLimit)
        return row
    try:
        bpy.ops.object.select_all(action='SELECT')
        bpy.ops.object.delete(use_global=False)
        bpy.context.scene.world = None
        objects, materials = [], []
        for index in range(2):
            bpy.ops.mesh.primitive_plane_add(location=(index * 3, 0, 0))
            obj = bpy.context.object
            obj.name = 'ProofTarget' if not index else 'Unaffected'
            material = bpy.data.materials.new(obj.name + 'Material')
            material.use_nodes = True
            material['ailu_bake_resolution'] = 32
            obj.data.materials.append(material)
            nodes, links = material.node_tree.nodes, material.node_tree.links
            shader = next(node for node in nodes if node.type == 'BSDF_PRINCIPLED')
            checker = nodes.new('ShaderNodeTexChecker')
            uv = nodes.new('ShaderNodeTexCoord')
            links.new(uv.outputs['UV'], checker.inputs['Vector'])
            links.new(checker.outputs['Color'], shader.inputs['Base Color'])
            math = nodes.new('ShaderNodeMath')
            math.operation = 'MULTIPLY'
            math.inputs[0].default_value, math.inputs[1].default_value = 0.2, 0.5
            links.new(math.outputs[0], shader.inputs['Roughness'])
            objects.append(obj)
            materials.append(material)
        target, material = objects[0], materials[0]
        other_guid = material_bake.material_guid(materials[1], objects[1])
        cold = Sync('cold32', 2)
        warm = Sync('warm32', 0)
        Check('warm_material_mesh_parity', cold['materials'] == warm['materials'] and cold['meshes'] == warm['meshes'])
        baseline_unaffected = warm['materials'][other_guid]
        def Edit(name, edit, builds=1):
            edit()
            row = Sync(name, builds)
            Check(name + '_unaffected_hit', row['materials'][other_guid] == baseline_unaffected)
            return row
        math = next(node for node in material.node_tree.nodes if node.type == 'MATH')
        Edit('node_operation', lambda: setattr(math, 'operation', 'ADD'))
        Edit('node_input', lambda: setattr(math.inputs[0], 'default_value', 0.35))
        group = bpy.data.node_groups.new('ProofGroup', 'ShaderNodeTree')
        group.interface.new_socket(name='Value', in_out='OUTPUT', socket_type='NodeSocketFloat')
        group_output = group.nodes.new('NodeGroupOutput')
        group_math = group.nodes.new('ShaderNodeMath')
        group_math.operation = 'MULTIPLY'
        group_math.inputs[0].default_value, group_math.inputs[1].default_value = 0.3, 0.2
        group.links.new(group_math.outputs[0], group_output.inputs[0])
        group_node = material.node_tree.nodes.new('ShaderNodeGroup')
        group_node.node_tree = group
        shader = next(node for node in material.node_tree.nodes if node.type == 'BSDF_PRINCIPLED')
        Edit('node_group_route', lambda: material.node_tree.links.new(group_node.outputs[0], shader.inputs['Roughness']))
        Edit('node_group_edit', lambda: setattr(group_math, 'operation', 'ADD'))
        Edit('uv', lambda: setattr(target.data.uv_layers.active.data[0].uv, 'x', 0.173))
        Edit('modifier', lambda: target.modifiers.new('ProofSubdivision', 'SUBSURF'))
        Edit('uv_only_transform', lambda: setattr(target.location, 'x', 0.25), builds=0)
        shader = next(node for node in material.node_tree.nodes if node.type == 'BSDF_PRINCIPLED')
        checker = next(node for node in material.node_tree.nodes if node.type == 'TEX_CHECKER')
        uv = next(node for node in material.node_tree.nodes if node.type == 'TEX_COORD')
        Edit('spatial_route', lambda: material.node_tree.links.new(uv.outputs['Generated'], checker.inputs['Vector']))
        Edit('spatial_transform', lambda: setattr(target.location, 'x', 0.5))
        Edit('resolution', lambda: material.__setitem__('ailu_bake_resolution', 64))
        Sync('resolution_warm', 0)
        guid = material_bake.material_guid(material, target)
        png = Path(material_bake._payloads[guid]['base_color_path'])
        Check('nonuniform_output_exists', png.is_file())
        Edit('missing_png', png.unlink)
        png = Path(material_bake._payloads[guid]['base_color_path'])
        def CorruptPng():
            stamp, raw = png.stat(), bytearray(png.read_bytes())
            raw[-8] ^= 1
            png.write_bytes(raw)
            os.utime(png, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        Edit('same_stamp_corrupt_png', CorruptPng)
        # Actual file source with fixed BMP length; explicit reload is Blender's source-image edit operation.
        source = output / 'source.bmp'
        def Bmp(red):
            pixels = bytes((0, 0, red)) * 2 + b'\0\0'
            data = pixels * 2
            return b'BM' + struct.pack('<IHHI', 54 + len(data), 0, 0, 54) + struct.pack('<IiiHHIIIIII', 40, 2, 2, 1, 24, 0, len(data), 2835, 2835, 0, 0) + data
        source.write_bytes(Bmp(50))
        image = bpy.data.images.load(str(source), check_existing=False)
        texture = material.node_tree.nodes.new('ShaderNodeTexImage')
        texture.image = image
        material['ailu_export_mode'] = 'BAKE'
        material.node_tree.links.new(texture.outputs['Color'], shader.inputs['Base Color'])
        Edit('file_image_route', lambda: None)
        def RewriteImage():
            stamp = source.stat()
            source.write_bytes(Bmp(200))
            os.utime(source, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
            image.reload()
        Edit('same_stamp_source_reload', RewriteImage)
        Sync('file_image_warm', 0)
        generated = bpy.data.images.new('ProofGenerated', width=2, height=2, float_buffer=True)
        generated.pixels.foreach_set([0.1, 0.2, 0.3, 1] * 4)
        Edit('generated_image_route', lambda: setattr(texture, 'image', generated))
        def ChangePixels():
            generated.pixels.foreach_set([0.6, 0.2, 0.3, 1] * 4)
            generated.update()
        Edit('generated_image_pixels', ChangePixels)
        Sync('generated_image_warm', 0)
        dirty_tracker.install_handler()
        Sync('handler_warm', 0)
        Edit('handler_geometry', lambda: setattr(target.data.vertices[0].co, 'x', -1.125))
        dirty_tracker.remove_handler()
        # remove_handler deliberately ends its cache lifetime; establish the next acceptance baseline explicitly.
        Sync('handler_detach_cold', 2)
        # Default stays 2048; only this explicit acceptance case removes the fixture override.
        Edit('default_2048', lambda: material.__delitem__('ailu_bake_resolution'))
        Check('default_2048_used', report['cases'][-1]['counters'].get('bake_resolution_2048_batches') == 1)
        Sync('default_2048_warm', 0)
        original_send = PngEncoder.SendPixels
        def FailWorker(self, path, pixels):
            result = original_send(self, path, pixels)
            self._process.terminate()
            self._process.wait(timeout=10)
            Path(path + '.done').unlink(missing_ok=True)
            return result
        material['ailu_bake_resolution'] = 32
        material.node_tree.links.new(checker.outputs['Color'], shader.inputs['Base Color'])
        failed_link = Recorder()
        with mock.patch.object(PngEncoder, 'SendPixels', FailWorker):
            try:
                object_sync.full_sync(bpy.context, failed_link)
                Check('worker_failure_aborts', False)
            except RuntimeError:
                Check('worker_failure_aborts', True)
        Check('failed_snapshot_no_end_or_reusable_payload', protocol.FULL_SYNC_END not in failed_link.messages and
              not material_bake._payloads and not material_bake._meshes and not material_bake._session_active)
        Sync('worker_recovery', 2)
        image.pack()
        material.node_tree.links.new(texture.outputs['Color'], shader.inputs['Base Color'])
        Edit('packed_image_route', lambda: setattr(texture, 'image', image))
        def ChangePackedPixels():
            image.pixels.foreach_set([0.05, 0.1, 0.8, 1] * 4)
            image.update()
            image.pack()
        packed_before = report['cases'][-1]['materials'][material_bake.material_guid(material, target)]
        packed_after = Edit('packed_image_pixels', ChangePackedPixels)
        Check('packed_bake_pixels_changed', packed_before != packed_after['materials'][material_bake.material_guid(material, target)])
        Sync('packed_image_warm', 0)
        unknown = material.node_tree.nodes.new('ShaderNodeTexWhiteNoise')
        Edit('unsupported_graph', lambda: None)
        Edit('unsupported_graph_repeated_conservative_miss', lambda: None)
        Edit('supported_graph_restored', lambda: material.node_tree.nodes.remove(unknown))
        Sync('supported_graph_warm', 0)
        target.data.materials.append(materials[1])
        Edit('slot_binding', lambda: setattr(target.data.polygons[0], 'material_index', 1), builds=2)
        def RestoreSlots():
            target.data.polygons[0].material_index = 0
            target.data.materials.pop(index=1)
        Edit('slot_restore', RestoreSlots)
        preview = Recorder()
        preview.sync_mode = 'preview'
        object_sync.full_sync(bpy.context, preview)
        Check('preview_mode_never_bakes', preview.counters.get('bake_material_builds', 0) == 0 and not material_bake._payloads)
        Sync('full_after_preview', 2)
        Sync('full_after_preview_warm', 0)
        old_limit = material_bake.kPayloadCacheLimit
        try:
            material_bake.kPayloadCacheLimit = 1
            material_bake.invalidate()
            Sync('eviction_cold', 2)
            Check('payload_lru_hard_cap', len(material_bake._payloads) == 1 and len(material_bake._payload_proofs) == 1)
            Sync('eviction_repeat_safe_miss', 2)
        finally:
            material_bake.kPayloadCacheLimit = old_limit
            material_bake.invalidate()
        Sync('after_eviction_cold', 2)
        Sync('after_eviction_warm', 0)
        material.node_tree.nodes.remove(texture)
        material.node_tree.links.new(checker.outputs['Color'], shader.inputs['Base Color'])
        Sync('isolate_direct_image_inputs', 1)
        # Exercise the separate production direct-image preparation path with no depsgraph handler installed.
        bpy.ops.mesh.primitive_plane_add(location=(6, 0, 0))
        direct_obj = bpy.context.object
        direct_material = bpy.data.materials.new('DirectImageProof')
        direct_material.use_nodes = True
        direct_obj.data.materials.append(direct_material)
        direct_shader = next(node for node in direct_material.node_tree.nodes if node.type == 'BSDF_PRINCIPLED')
        direct_texture = direct_material.node_tree.nodes.new('ShaderNodeTexImage')
        direct_texture.image = generated
        direct_material.node_tree.links.new(direct_texture.outputs['Color'], direct_shader.inputs['Base Color'])
        direct_guid = identity.get_guid(direct_material)
        def DirectSync(name):
            row = Sync(name, 0)
            Check(name + '_actual_direct', not material_bake.requires_bake_for_object(direct_material, direct_obj))
            return row['materials'][direct_guid]
        direct_generated = DirectSync('direct_generated')
        Check('direct_generated_warm_same', DirectSync('direct_generated_warm') == direct_generated)
        generated.pixels.foreach_set([0.2, 0.8, 0.1, 1] * 4)
        generated.update()
        Check('direct_generated_pixel_edit_changes_png', DirectSync('direct_generated_edit') != direct_generated)
        direct_texture.image = image
        direct_packed = DirectSync('direct_packed')
        image.pixels.foreach_set([0.8, 0.1, 0.05, 1] * 4)
        image.update()
        image.pack()
        direct_packed_changed = DirectSync('direct_packed_edit')
        Check('direct_packed_pixel_edit_changes_png', direct_packed != direct_packed_changed)
        prepared_path = Path(material_sync._packed_image_cache[(image.as_pointer(), 'packed')])
        stamp, raw = prepared_path.stat(), bytearray(prepared_path.read_bytes())
        raw[-8] ^= 1
        prepared_path.write_bytes(raw)
        os.utime(prepared_path, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
        Check('direct_output_corrupt_rebuilt', DirectSync('direct_corrupt_output') == direct_packed_changed)
        prepared_path.unlink()
        Check('direct_output_missing_rebuilt', DirectSync('direct_missing_output') == direct_packed_changed)
        alpha_image = bpy.data.images.new('DirectAlpha', width=2, height=2, float_buffer=True)
        alpha_image.pixels.foreach_set([1, 1, 1, 0.25] * 4)
        alpha_texture = direct_material.node_tree.nodes.new('ShaderNodeTexImage')
        alpha_texture.image = alpha_image
        direct_material.node_tree.links.new(alpha_texture.outputs['Alpha'], direct_shader.inputs['Alpha'])
        composed = DirectSync('direct_base_alpha')
        alpha_image.pixels.foreach_set([1, 1, 1, 0.75] * 4)
        alpha_image.update()
        composed_alpha = DirectSync('direct_alpha_edit')
        Check('alpha_input_changes_composite', composed != composed_alpha)
        image.pixels.foreach_set([0.05, 0.8, 0.1, 1] * 4)
        image.update()
        Check('base_input_changes_composite', DirectSync('direct_base_edit') != composed_alpha)
        for link in list(direct_shader.inputs['Alpha'].links):
            direct_material.node_tree.links.remove(link)
        painted_file = bpy.data.images.load(str(source), check_existing=False)
        direct_texture.image = painted_file
        file_before = DirectSync('direct_unpacked_file')
        original_file_hash = lifecycle.sha256(source)
        painted_file.pixels.foreach_set([0.2, 0.7, 0.9, 1] * 4)
        painted_file.update()
        Check('file_paint_is_unsaved', painted_file.is_dirty and not painted_file.packed_file)
        file_painted = DirectSync('direct_unpacked_file_paint')
        Check('unsaved_file_pixels_exported_without_source_save', file_painted != file_before and painted_file.is_dirty and
              lifecycle.sha256(source) == original_file_hash)
        Check('unsaved_file_warm_retains_painted_pixels', DirectSync('direct_unpacked_file_paint_warm') == file_painted and
              painted_file.is_dirty and lifecycle.sha256(source) == original_file_hash)
        exr_source = bpy.data.images.new('ProofEXRSource', width=2, height=2, float_buffer=True)
        exr_source.pixels.foreach_set([0.2, 0.6, 0.8, 1] * 4)
        exr_source.file_format = 'OPEN_EXR'
        exr_source.filepath_raw = str(output / 'proof.exr')
        exr_source.save()
        exr_image = bpy.data.images.load(exr_source.filepath_raw, check_existing=False)
        # This fixture explicitly exercises the linear-color conversion branch; Blender's load default may be sRGB.
        exr_image.colorspace_settings.name = 'Linear Rec.709'
        direct_texture.image = exr_image
        normal = direct_material.node_tree.nodes.new('ShaderNodeNormalMap')
        direct_material.node_tree.links.new(direct_texture.outputs['Color'], normal.inputs['Color'])
        direct_material.node_tree.links.new(normal.outputs['Normal'], direct_shader.inputs['Normal'])
        exr_before = DirectSync('direct_exr_color_and_data')
        Check('exr_color_data_roles_separate', exr_before['base_color_path'] and exr_before['normal_path'] and
              exr_before['base_color_path'] != exr_before['normal_path'])
        Check('exr_roles_warm', DirectSync('direct_exr_warm') == exr_before)
        exr_source.pixels.foreach_set([0.8, 0.4, 0.2, 1] * 4)
        exr_source.save()
        exr_image.reload()
        exr_after = DirectSync('direct_exr_source_edit')
        Check('exr_both_recipes_invalidate', exr_after['base_color_path'] != exr_before['base_color_path'] and
              exr_after['normal_path'] != exr_before['normal_path'])
        original_scene = bpy.context.scene
        alternate_scene = bpy.data.scenes.new('AlternateProofSource')
        for obj in original_scene.objects:
            alternate_scene.collection.objects.link(obj)
        bpy.context.window.scene = alternate_scene
        Sync('source_scene_switch', 2)
        Sync('source_scene_switch_warm', 0)
        bpy.context.window.scene = original_scene
        Sync('source_scene_return', 2)
        Sync('source_scene_return_warm', 0)
        def TilePng(red):
            def Chunk(kind, data):
                return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
            rows = (b'\0' + bytes((red, 20, 40, 255)) * 2) * 2
            return b'\x89PNG\r\n\x1a\n' + Chunk(b'IHDR', struct.pack('>IIBBBBB', 2, 2, 8, 6, 0, 0, 0)) + \
                   Chunk(b'IDAT', zlib.compress(rows, level=0)) + Chunk(b'IEND', b'')
        tile_path = output / 'proof_tile.1001.png'
        tile_path.write_bytes(TilePng(50))
        tiled = bpy.data.images.new('ProofSingleTile', width=2, height=2, tiled=True)
        tiled.filepath = str(output / 'proof_tile.<UDIM>.png')
        tiled.reload()
        tile_texture = material.node_tree.nodes.new('ShaderNodeTexImage')
        tile_texture.image = tiled
        material.node_tree.links.new(tile_texture.outputs['Color'], shader.inputs['Base Color'])
        tile_cold = Edit('single1001_tiled_cold', lambda: None)
        Sync('single1001_tiled_warm', 0)
        def RewriteTile():
            stamp = tile_path.stat()
            tile_path.write_bytes(TilePng(200))
            os.utime(tile_path, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
            Check('tile_rewrite_preserves_size_mtime', tile_path.stat().st_size == stamp.st_size and tile_path.stat().st_mtime_ns == stamp.st_mtime_ns)
            tiled.reload()
        tile_after = Edit('single1001_same_stamp_reload', RewriteTile)
        Check('single1001_bake_pixels_changed', tile_cold['materials'][material_bake.material_guid(material, target)] !=
              tile_after['materials'][material_bake.material_guid(material, target)])
        Edit('multitile_conservative_miss', lambda: tiled.tiles.new(1002))
        Edit('multitile_repeat_conservative_miss', lambda: None)
        tiled.tiles.remove(tiled.tiles[1])
        tiled.filepath = str(output / 'proof_tile.<UNKNOWN>.png')
        try:
            bake_cache_proof.Image(tiled, {}, bpy)
            Check('unknown_tile_path_is_unproven', False)
        except ValueError:
            Check('unknown_tile_path_is_unproven', True)
        Check('unknown_tile_path_cannot_hit_payload', not material_bake._PayloadHit(material, target, 32))
        Check('prepared_metadata_bounded', len(material_sync._packed_image_cache) <= material_sync.kPackedCacheLimit and
              len(material_sync._packed_image_cache) == len(material_sync._packed_image_proofs))
        report['status'] = 'PASS'
    except Exception as error:
        report['error'] = f'{type(error).__name__}: {error}'
        raise
    finally:
        material_bake.invalidate()
        dirty_tracker.remove_handler()
        report['cleanup'] = {'session_inactive': not material_bake._session_active, 'payloads': len(material_bake._payloads),
                             'atlases': len(material_bake._meshes), 'prepared_images': len(material_sync._packed_image_cache),
                             'source_saved': False, 'preferences_saved': False}
        (output / 'report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        lifecycle.release_run_lock()
    print(json.dumps({'status': report['status'], 'checks': len(report['checks']), 'report': str(output / 'report.json')}))


if __name__ == '__main__':
    Main()
