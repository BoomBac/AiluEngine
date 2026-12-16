"""Observe an existing owned Performance Runner session; never starts/stops applications.

Explicit SaveAssets validation is restricted to stage/project. Use --capture only with exclusive capture ownership.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import sys
import time
import traceback
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from WidgetAuthoringEditorAcceptance import RpcClient

STATUS_FIELDS = ('preview_ready', 'preview_pending_materials', 'preview_texture_failures',
                 'refinement_pending', 'refinement_failed', 'full_resolution_ready')


def ProtocolMaterialGuid(source_guid):
    match = re.fullmatch(r'([0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})_([0-9a-f]{8})', source_guid or '')
    if not match:
        raise AssertionError('Actual material URI identity must be exactly UUID_8hex')
    return match[1]


def WireMaterialProof(file, expected):
    header = struct.Struct('<IHHIQ')
    active, materials, last_sequence = None, [], -1
    with file.open('rb') as stream:
        while data := stream.read(header.size):
            if len(data) != header.size:
                break  # A concurrently recorded tail is not treated as a complete packet.
            magic, version, kind, size, sequence = header.unpack(data)
            if magic != 0x4b4c4c41 or version != 1 or sequence <= last_sequence or size > 64 * 1024 * 1024:
                raise AssertionError('Invalid fixture packet header/sequence/size')
            payload = stream.read(size)
            if len(payload) != size:
                break
            last_sequence = sequence
            if kind == 10:
                if active is not None:
                    raise AssertionError('Unexpected second fixture Begin')
                active = json.loads(payload)
                if active.get('session_guid') != expected['session_guid'] or not isinstance(active.get('run_id'), str) or not active['run_id']:
                    raise AssertionError('Recorded Begin does not identify this fixture source session/run')
            if kind == 21:
                material = json.loads(payload)
                if active is None or material.get('material_guid') != expected['preview_material_guid']:
                    raise AssertionError('Current-run wire MATERIAL_UPSERT protocol GUID differs from independent preview GUID')
                materials.append({'sequence': sequence, 'payload': material})
    if active is None or len(materials) != 1:
        raise AssertionError('Expected exactly one recorded current-run fixture MATERIAL_UPSERT')
    return {'status': 'PASS', 'run_id': active['run_id'], 'session_guid': active['session_guid'], 'materials': materials}


def SaveAttempt(rpc):
    try:
        return {'success': True, 'data': rpc.Call('blender_link.save_assets')}
    except AssertionError:
        response = rpc.records[-1].get('result', {})
        if response.get('success') is not False:
            raise
        return response


def PendingSaveProof(rpc):
    before = rpc.Call('blender_link.status')
    ValidateStatus(before)
    if before['refinement_pending'] == 0:
        return {'status': 'INCONCLUSIVE', 'reason': 'Refinement completed before the negative SaveAssets RPC', 'before': before}
    attempt = SaveAttempt(rpc)
    after = rpc.Call('blender_link.status')
    ValidateStatus(after)
    if attempt['success']:
        if attempt['data'].get('accepted') is not True or not after['full_resolution_ready'] or after['refinement_pending']:
            raise AssertionError('SaveAssets accepted while original refinement is still pending')
        return {'status': 'INCONCLUSIVE', 'reason': 'Full-ready raced the negative SaveAssets RPC; accepted save is not a rejection PASS',
            'before': before, 'attempt': attempt, 'after': after}
    error = attempt.get('error', {})
    if error.get('code') != 'asset_save_failed' or error.get('message') != \
            'Original texture refinement is pending or failed; preview textures cannot be saved as full-resolution assets':
        raise AssertionError('SaveAssets rejection did not prove the refinement guard: ' + json.dumps(attempt))
    return {'status': 'PASS', 'before': before, 'attempt': attempt, 'after': after}


def SavedTextureProof(rpc, project, expected, inspection):
    root = (project / 'Assets').resolve()
    prefix = 'project://BlenderLiveLink/' + expected['session_guid'] + '/Textures/'
    proofs = []
    for image in expected['images']:
        texture = inspection['resident_texture_validation']['roles'][image['role']]
        asset = rpc.Call('asset.inspect', {'asset_guid': texture['asset_guid']})
        uri = asset.get('path', '')
        if not uri.startswith(prefix):
            raise AssertionError('Saved texture escaped the fixture source-session asset scope')
        document_path = (root / uri[len('project://'):]).resolve()
        if not document_path.is_relative_to(root):
            raise AssertionError('Saved texture document escaped the isolated project Assets')
        document = Read(document_path)
        if document.get('_header', {}).get('_guid') != texture['asset_guid']:
            raise AssertionError('Saved texture document GUID differs from actual binding')
        setting = document.get('_import_setting', {})
        maximum = re.fullmatch(r'k([0-9]+)x\1', setting.get('_max_size', ''))
        if not maximum or int(maximum[1]) < max(image['width'], image['height']) or setting.get('_is_srgb') is not image['srgb']:
            raise AssertionError('Saved texture recipe would clamp/reinterpret the original source: ' + image['role'])
        stored = document.get('_file', '')
        if not stored:
            raise AssertionError('Saved texture has no durable source')
        source = ((root / stored[len('project://'):]) if stored.startswith('project://') else document_path.parent / stored).resolve()
        if not source.is_relative_to(root):
            raise AssertionError('Saved texture source escaped the isolated project Assets')
        data = source.read_bytes()
        dimensions = list(struct.unpack_from('>II', data, 16)) if len(data) >= 24 and data[:8] == b'\x89PNG\r\n\x1a\n' else None
        digest = hashlib.sha256(data).hexdigest()
        if dimensions != [image['width'], image['height']] or digest != image['sha256']:
            raise AssertionError('Saved texture source is not the original fixture PNG bytes/dimensions')
        proofs.append({'role': image['role'], 'asset': asset, 'document': str(document_path), 'source': str(source),
            'sha256': digest, 'dimensions': dimensions, 'import_setting': setting})
    return {'status': 'PASS', 'textures': proofs, 'scope': 'Durable original source/recipe proof; fresh-process reopen remains a separate gate.'}


def Read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def Write(path, value):
    path.write_text(json.dumps(value, indent=2), encoding='utf-8')


def SourceProof(fixture):
    expected = Read(fixture)
    proofs = []
    for item in expected['images']:
        file = (fixture.parent / item['file']).resolve()
        if file.parent != fixture.parent.resolve():
            raise ValueError('Fixture image escaped its source folder')
        data = file.read_bytes()
        if hashlib.sha256(data).hexdigest() != item['sha256'] or data[:8] != b'\x89PNG\r\n\x1a\n':
            raise AssertionError('Source PNG signature/hash mismatch: ' + str(file))
        width, height = struct.unpack_from('>II', data, 16)
        if [width, height] != [item['width'], item['height']] or data[24:29] != bytes([8, 6, 0, 0, 0]):
            raise AssertionError('Expected source RGBA8 dimensions: ' + str(file))
        chunks, offset = [], 8
        while offset < len(data):
            size = struct.unpack_from('>I', data, offset)[0]
            kind, body = data[offset + 4:offset + 8], data[offset + 8:offset + 8 + size]
            if offset + size + 12 > len(data) or zlib.crc32(kind + body) & 0xffffffff != struct.unpack_from('>I', data, offset + size + 8)[0]:
                raise AssertionError('Source PNG chunk CRC/truncation')
            if kind == b'IDAT':
                chunks.append(body)
            offset += size + 12
        raw, stride = zlib.decompress(b''.join(chunks)), width * 4 + 1
        if len(raw) != stride * height or any(raw[y * stride] != 0 for y in range(height)):
            raise AssertionError('Fixture source must retain independent unfiltered RGBA8 rows')
        for sample in item['rgba8_samples']:
            x, y = sample['xy_top_left']
            if list(raw[y * stride + 1 + x * 4:y * stride + 5 + x * 4]) != sample['rgba8']:
                raise AssertionError('Source PNG marker mismatch')
        proofs.append(dict(item, actual_sha256=hashlib.sha256(data).hexdigest(), actual_dimensions=[width, height], samples_verified=True))
    return expected, proofs


def ValidateStatus(status):
    if any(key not in status for key in STATUS_FIELDS):
        raise AssertionError('Engine lacks progressive status contract: ' + ','.join(key for key in STATUS_FIELDS if key not in status))
    if any(type(status[key]) is not bool for key in ('preview_ready', 'full_resolution_ready')):
        raise AssertionError('Progressive ready fields must be booleans')
    for key in ('preview_pending_materials', 'preview_texture_failures', 'refinement_pending', 'refinement_failed'):
        if type(status[key]) is not int or status[key] < 0:
            raise AssertionError('Invalid progressive status counter: ' + key)
    if status['preview_texture_failures'] or status['refinement_failed']:
        raise AssertionError('Progressive texture failure: ' + json.dumps(status))
    if status['preview_ready'] and status['preview_pending_materials']:
        raise AssertionError('preview_ready contradicts pending materials')
    if status['full_resolution_ready'] and (not status['preview_ready'] or status['refinement_pending']):
        raise AssertionError('full_resolution_ready contradicts preview/refinement state')


def Capture(rpc, output, label, deadline):
    previous = rpc.Call('render.capture_status')
    if previous['state'] not in ('idle', 'completed', 'failed', 'cancelled'):
        raise RuntimeError('Another capture is active; observer will not replace it')
    destination = output / label
    armed = rpc.Call('render.capture_pass', {'pass_name': 'DeferedGeometryPass', 'resource_name': '_GBuffer1',
        'access_index': 1, 'camera_ordinal': 0, 'capture_output': True, 'frame_count': 3,
        'output_directory': str(destination), 'file_prefix': label, 'output_format': 'png'})
    while time.monotonic() < deadline:
        status = rpc.Call('render.capture_status')
        if status['session_id'] != armed['session_id']:
            raise RuntimeError('Capture ownership changed; no completion claim')
        if status['state'] == 'failed':
            raise RuntimeError('Capture failed: ' + json.dumps(status))
        if status['state'] == 'completed':
            manifests = list(destination.rglob('capture.json'))
            if len(manifests) != 1:
                raise AssertionError('Expected one actual GPU capture manifest')
            manifest = Read(manifests[0])
            frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
            if len(frames) != 3 or any(frames[i]['capture_index'] != frames[i - 1]['capture_index'] + 1
                    or frames[i]['engine_frame'] != frames[i - 1]['engine_frame'] + 1 for i in range(1, len(frames))):
                raise AssertionError('Capture frames are not three consecutive actual Engine frames')
            for frame in frames:
                file = (manifests[0].parent / frame['file']).resolve()
                if not file.is_relative_to(destination.resolve()):
                    raise AssertionError('Capture file escaped owned output')
                data = file.read_bytes()
                if len(data) < 29 or data[:8] != b'\x89PNG\r\n\x1a\n' or min(struct.unpack_from('>II', data, 16)) <= 0:
                    raise AssertionError('Invalid actual capture PNG')
            return {'status': 'CAPTURED', 'manifest': str(manifests[0]), 'selector': armed,
                'engine_frames': [frame['engine_frame'] for frame in frames],
                'claim': 'GPU readback witness after observed ready; not the earliest displayed frame or pixel-color acceptance.'}
        time.sleep(.025)
    raise TimeoutError('Observer capture timeout')


def ValidateTextures(slot, expected, phase, previous=None):
    textures = slot.get('textures')
    if not isinstance(textures, list) or not textures:
        raise AssertionError('Actual material texture binding metadata is unavailable')
    by_property = {}
    for texture in textures:
        property_name = texture.get('property')
        if not isinstance(property_name, str) or property_name in by_property:
            raise AssertionError('Invalid/duplicate actual material texture property')
        by_property[property_name] = texture
        if any(type(texture.get(key)) is not int or texture[key] <= 0 for key in ('width', 'height', 'mip_count')):
            raise AssertionError('Actual texture dimensions/mip count unavailable: ' + property_name)
        if texture.get('gpu_ready') is not True or texture.get('is_current_asset_snapshot') is not True:
            raise AssertionError('Actual consumer texture is not GPU-ready/current: ' + property_name)
        if not isinstance(texture.get('object_id'), str) or not texture['object_id'].isdigit() or int(texture['object_id']) <= 0:
            raise AssertionError('Actual texture requires a full-width decimal object_id string')
    properties = {'base_color': '_AlbedoTex', 'normal': '_NormalTex', 'roughness': '_RoughnessTex'}
    roles, preview_observed = {}, all(max(item['width'], item['height']) <= 512 for item in textures)
    for image in expected['images']:
        role, property_name = image['role'], properties[image['role']]
        texture = by_property.get(property_name)
        if texture is None or type(texture.get('srgb')) is not bool or texture['srgb'] != image['srgb']:
            raise AssertionError('Actual role binding/sRGB differs from source: ' + role)
        guid = texture.get('asset_guid')
        if not isinstance(guid, str) or not guid or guid == '00000000-0000-0000-0000-000000000000':
            raise AssertionError('Actual source texture has no persistent asset GUID: ' + role)
        dimensions = [texture['width'], texture['height']]
        if phase == 'full':
            if dimensions != [image['width'], image['height']]:
                raise AssertionError('Full-resolution consumer dimensions differ from original: ' + role)
        elif dimensions != image['preview_dimensions']:
            if dimensions != [image['width'], image['height']]:
                raise AssertionError('Actual texture is neither the expected preview nor original dimensions: ' + role)
            preview_observed = False
        roles[role] = texture
    replacement_status = 'INCONCLUSIVE'
    if phase == 'full' and previous is not None and previous['resident_texture_validation']['status'] == 'PASS':
        prior = previous['resident_texture_validation']['roles']
        for role, texture in roles.items():
            if texture['asset_guid'] != prior[role]['asset_guid'] or texture['object_id'] == prior[role]['object_id']:
                raise AssertionError('Full-resolution replacement must retain GUID and acquire a new object_id: ' + role)
        if slot['asset_guid'] != previous['entity']['mesh_data']['material_slots'][0]['asset_guid']:
            raise AssertionError('Progressive refinement changed material asset GUID')
        replacement_status = 'PASS'
    return {'status': 'PASS' if phase == 'full' or preview_observed else 'INCONCLUSIVE', 'phase': phase,
        'roles': roles, 'all_bound_textures_at_most_512': preview_observed if phase == 'preview' else None,
        'replacement_status': replacement_status,
        'reason': ('Actual bound current GPU-ready texture metadata; pixel correctness remains a separate GPU/source oracle.'
                   if phase == 'full' or preview_observed else '512px preview window was missed or partially refined during RPC; no preview PASS.')}


def Inspect(rpc, expected, phase, previous=None):
    started = time.monotonic()
    actual = rpc.Call('scene.inspect_entity', {'entity_guid': expected['entity_guid'], 'include_components': False,
        'include_mesh_summary': True, 'include_mesh_data': True})
    completed = time.monotonic()
    slots = actual.get('mesh_data', {}).get('material_slots', [])
    if actual.get('name') != expected['entity_name'] or len(slots) != 1 or slots[0].get('is_fallback') is not False:
        raise AssertionError('Expected controlled actual entity and one non-fallback material')
    slot = slots[0]
    if ProtocolMaterialGuid(slot.get('source_guid')) != expected['preview_material_guid']:
        raise AssertionError('Actual material is not the current preview source material')
    for role in ('base_color', 'normal', 'roughness', 'metallic', 'emission'):
        if slot.get(role + '_uv_transform') != [1, 1, 0, 0]:
            raise AssertionError('Actual material UV differs from independent identity fixture: ' + role)
    validation = ValidateTextures(slot, expected, phase, previous)
    material = rpc.Call('asset.inspect', {'asset_guid': slot['asset_guid']})
    assets = []
    for dependency in material.get('dependencies', []):
        guid = dependency.get('asset_guid')
        if guid:
            assets.append(rpc.Call('asset.inspect', {'asset_guid': guid}))
    return {'entity': actual, 'material': material, 'dependencies': assets,
        'scene_inspection_monotonic_seconds': [started, completed], 'resident_texture_validation': validation}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--stage', type=Path, required=True, help='Existing Performance Runner scene_0 with export/ and diagnostics/')
    parser.add_argument('--fixture', type=Path, required=True, help='Independent expected.json beside self-contained fixture PNGs')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--pid', type=int, required=True)
    parser.add_argument('--timeout', type=float, default=120)
    parser.add_argument('--capture', action='store_true', help='Requires exclusive capture ownership; do not overlap runner --capture')
    args = parser.parse_args()
    output, project, stage = args.output.resolve(), args.project.resolve(), args.stage.resolve()
    if output.drive.lower() != 'f:' or 'testartifacts' not in [part.lower() for part in output.parts] or not 0 < args.timeout <= 600:
        parser.error('Use a fresh F:/.../TestArtifacts output and timeout in (0,600]')
    if project != (stage / 'project').resolve():
        parser.error('SaveAssets validation requires the existing Performance Runner isolated stage/project')
    output.mkdir(parents=True, exist_ok=False)
    started, deadline = time.monotonic(), time.monotonic() + args.timeout
    report = {'schema_version': 1, 'status': 'INCOMPLETE', 'editor_pid': args.pid, 'samples': [],
        'clock': 'observer monotonic clock; observation latency only, no cross-process clock subtraction',
        'gpu_first_frame': 'INCONCLUSIVE: earliest displayed GPU frame is not exposed by editor.get_state.'}
    original_camera = None
    rpc = None
    try:
        expected, report['source_proof'] = SourceProof(args.fixture.resolve())
        session = Read(project / '.ailu/editor_session.json')
        if session['pid'] != args.pid:
            raise AssertionError('Owned Editor PID mismatch')
        rpc = RpcClient(session, output, caller='ProgressiveTextureObserver')
        def Owner():
            current, state = Read(project / '.ailu/editor_session.json'), rpc.Call('editor.get_state')
            if current['pid'] != args.pid or current['session_id'] != session['session_id'] or state['editor_mode'] != 'edit' \
                    or Path(state['project_path']).resolve() != project:
                raise AssertionError('Editor session/project ownership changed')
            return state
        Owner()
        Write(output / 'ready.writing', {'status': 'ready', 'editor_pid': args.pid, 'observer_pid': os.getpid(),
            'session_id': session['session_id'], 'project': str(project), 'source_proof': 'PASS'})
        (output / 'ready.writing').replace(output / 'ready.json')
        while time.monotonic() < deadline:
            status = rpc.Call('blender_link.status')
            ValidateStatus(status)
            sample = {'observer_elapsed_ms': (time.monotonic() - started) * 1000,
                'status': {key: status[key] for key in STATUS_FIELDS}}
            report['samples'].append(sample)
            if status['preview_ready'] and 'preview' not in report:
                # The first RPC after preview_ready captures actual bindings before background refinement can replace them.
                inspection = Inspect(rpc, expected, 'preview')
                Owner()
                report['preview'] = dict(sample, inspection=inspection,
                    refinement_still_pending_at_observation=status['refinement_pending'] > 0)
                report['wire_material'] = WireMaterialProof(stage / 'export/packets.bin', expected)
                if status['refinement_pending'] > 0 and inspection['resident_texture_validation']['status'] == 'PASS':
                    report['pending_save_negative'] = PendingSaveProof(rpc)
                else:
                    report['pending_save_negative'] = {'status': 'INCONCLUSIVE', 'reason': 'No pending 512px preview window observed'}
                if args.capture:
                    camera_path = stage / 'export/camera.json'
                    original_camera = rpc.Call('editor.get_scene_camera')
                    rpc.Call('editor.set_scene_camera', Read(camera_path))
                    report['preview']['capture'] = Capture(rpc, output, 'preview_gpu', deadline)
                    report['preview']['status_after_capture'] = rpc.Call('blender_link.status')
                    after_capture = Inspect(rpc, expected, 'preview')
                    report['preview']['inspection_after_capture'] = after_capture
                    report['preview']['capture']['preview_metadata_bracket_status'] = ('PASS'
                        if inspection['resident_texture_validation']['status'] == 'PASS'
                        and after_capture['resident_texture_validation']['status'] == 'PASS'
                        and inspection['resident_texture_validation']['roles'] == after_capture['resident_texture_validation']['roles'] else 'INCONCLUSIVE')
            if status['full_resolution_ready']:
                inspection = Inspect(rpc, expected, 'full', report['preview']['inspection'])
                Owner()
                report['full_resolution'] = dict(sample, inspection=inspection)
                if args.capture:
                    report['full_resolution']['capture'] = Capture(rpc, output, 'full_gpu', deadline)
                # A raced negative save may already be draining. Keep its result and wait before the explicit full-ready save.
                while True:
                    pending_save = rpc.Call('blender_link.status')
                    ValidateStatus(pending_save)
                    if pending_save.get('save_error'):
                        raise AssertionError('Raced SaveAssets failed: ' + pending_save['save_error'])
                    if pending_save.get('saving') is False:
                        break
                    if time.monotonic() >= deadline:
                        raise TimeoutError('Raced SaveAssets did not finish')
                    time.sleep(.025)
                Owner()
                report['full_save_attempt'] = SaveAttempt(rpc)
                if not report['full_save_attempt']['success'] or report['full_save_attempt']['data'].get('accepted') is not True:
                    raise AssertionError('Full-ready SaveAssets was not accepted')
                while time.monotonic() < deadline:
                    saved = rpc.Call('blender_link.status')
                    ValidateStatus(saved)
                    if saved.get('save_error'):
                        raise AssertionError('Full-ready SaveAssets failed: ' + saved['save_error'])
                    if saved.get('saving') is False:
                        if saved.get('pending_assets') != 0 or saved.get('save_completed_assets') != saved.get('save_total_assets'):
                            raise AssertionError('SaveAssets stopped without saving every isolated pending asset')
                        report['full_save_completion'] = saved
                        after_save = Inspect(rpc, expected, 'full', report['preview']['inspection'])
                        report['full_resolution_after_save'] = after_save
                        report['saved_originals'] = SavedTextureProof(rpc, project, expected, after_save)
                        break
                    time.sleep(.025)
                else:
                    raise TimeoutError('Full-ready SaveAssets did not finish')
                break
            sample['camera'] = rpc.Call('editor.get_scene_camera')
            Write(output / 'partial.json', report)
            time.sleep(.025)
        else:
            raise TimeoutError('Progressive status did not reach full_resolution_ready')
        while time.monotonic() < deadline:
            export_path = stage / 'export/export.json'
            if export_path.is_file():
                export = Read(export_path)
                runs = export.get('sync_runs', [])
                if len(runs) != 1 or runs[0].get('session_guid') != expected['session_guid']:
                    raise AssertionError('Exporter Begin does not identify this fixture source session')
                run_id = runs[0]['run_id']
                if report['wire_material']['run_id'] != run_id:
                    raise AssertionError('Wire material proof belongs to a different run than the applied End')
                engine_path = stage / 'diagnostics' / run_id / 'engine_summary.json'
                if engine_path.is_file():
                    engine = Read(engine_path)
                    if engine.get('host_pid') != args.pid or engine.get('run_id') != run_id or engine.get('source_session_guid') != expected['session_guid'] \
                            or engine.get('apply_failure_observed') is not False or engine.get('status') != 'completed' \
                            or engine.get('boundaries', {}).get('end_applied') is not True or not export.get('source_restored'):
                        raise AssertionError('Current owned Engine applied End/source restoration was not established')
                    report['completion'] = {'run_id': run_id, 'engine_report': str(engine_path), 'sender_report': str(export_path)}
                    break
            time.sleep(.025)
        else:
            raise TimeoutError('Current-run sender/applied-End correlation unavailable')
        preview_validation = report['preview']['inspection']['resident_texture_validation']
        full_validation = report['full_resolution']['inspection']['resident_texture_validation']
        report.update(status='INCONCLUSIVE', readiness_status='PASS', source_marker_status='PASS',
            preview_resident_status=preview_validation['status'], full_resident_status=full_validation['status'],
            replacement_status=full_validation['replacement_status'],
            preview_pending_stage_status='PASS' if report['preview']['refinement_still_pending_at_observation']
                and preview_validation['status'] == 'PASS' else 'INCONCLUSIVE',
            limitation='Current bound texture dimensions/sRGB/identity and GPU capture integrity are separate from rendered pixel correctness and earliest displayed frame.')
    except Exception:
        report.update(status='FAIL', error=traceback.format_exc())
    finally:
        if original_camera is not None:
            try:
                rpc.Call('editor.set_scene_camera', {'position': original_camera['target_position'], 'pitch_degrees': original_camera['pitch_degrees'],
                    'yaw_degrees': original_camera['yaw_degrees'], 'fov_degrees': original_camera['fov_degrees'], 'aa_mode': original_camera['aa_mode'], 'snap': True})
                report['camera_restored'] = True
            except Exception:
                report.update(status='FAIL', camera_restore_error=traceback.format_exc())
        Write(output / 'result.json', report)
    print(json.dumps({'status': report['status'], 'report': str(output / 'result.json')}), flush=True)
    return 1 if report['status'] == 'FAIL' else 0


if __name__ == '__main__':
    sys.exit(Main())
