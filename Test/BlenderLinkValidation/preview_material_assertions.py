"""Offline focused Shot_01 wire/current-material/capture assertions. Never starts an app, renders or writes a source scene.

python -B preview_material_assertions.py --baseline <scene_0> --after <scene_0> --output F:/.../TestArtifacts/<fresh>
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import re
import struct

TARGETS = ('shed_frames_wood', 'shed_boards_wood', 'ph_shed_brick', 'brick_wall_001.001',
           'shed_dust_particle', 'greenhouse_dust_particle')
DUST_SHADER_GUID = 'd2c40b72-ae60-4b47-8f64-123ae6c99601'


def Read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def Near(actual, expected, tolerance=1e-5):
    if isinstance(expected, list):
        return isinstance(actual, list) and len(actual) == len(expected) and all(Near(a, e, tolerance) for a, e in zip(actual, expected))
    return type(actual) in (int, float) and math.isfinite(actual) and abs(actual - expected) <= tolerance


def Wire(stage):
    header, active, runs, materials, previous = struct.Struct('<IHHIQ'), None, [], {}, -1
    wire_path = stage / 'export/packets.bin'
    if not wire_path.is_file():
        summary = Read(stage / 'summary.json')
        if summary.get('mode') != 'replay':
            raise AssertionError('Native wire recording is missing')
        recording = summary['recording']
        wire_path = Path(recording['path']).resolve()
        digest = hashlib.sha256()
        with wire_path.open('rb') as recorded:
            for chunk in iter(lambda: recorded.read(1024 * 1024), b''):
                digest.update(chunk)
        if digest.hexdigest() != recording.get('sha256'):
            raise AssertionError('Replay wire SHA differs from the actual runner provenance')
    with wire_path.open('rb') as source:
        while raw := source.read(header.size):
            if len(raw) != header.size:
                raise AssertionError('Truncated wire header')
            magic, version, kind, size, sequence = header.unpack(raw)
            if magic != 0x4b4c4c41 or version != 1 or sequence <= previous:
                raise AssertionError('Invalid wire framing/order')
            payload = source.read(size)
            if len(payload) != size:
                raise AssertionError('Truncated wire payload')
            previous = sequence
            if kind == 10:
                if active is not None:
                    raise AssertionError('Crossed wire Begin')
                active = json.loads(payload)
                runs.append(active)
            elif kind == 21:
                if active is None:
                    raise AssertionError('Material mutation outside active sync')
                value = json.loads(payload)
                name = value.get('name')
                if name in TARGETS:
                    if name in materials:
                        raise AssertionError('Ambiguous repeated target material: ' + name)
                    materials[name] = value
            elif kind == 11:
                if active is None:
                    raise AssertionError('Wire End without Begin')
                active = None
    if active is not None or len(runs) != 1 or not runs[0].get('run_id'):
        raise AssertionError('Focused assertions require one complete owned sync')
    return runs[0], materials


def Slots(snapshot, protocol_guid):
    result = []
    for entity in snapshot.get('inspections', []):
        for slot in entity.get('mesh_data', {}).get('material_slots', []):
            match = re.fullmatch(r'([0-9a-fA-F-]{36})_([0-9a-fA-F]{8})', slot.get('source_guid', ''))
            if match and match[1] == protocol_guid:
                result.append({'entity_guid': entity['entity_guid'], 'slot': slot})
    return result


def CaptureProof(stage):
    output, camera = {}, Read(stage / 'capture/test_camera.json')
    p = camera['projection_stable']
    if len(p) != 16 or not p[0] or not p[5]:
        raise AssertionError('Missing actual stable camera projection')
    dimensions = [camera['width'], camera['height']]
    aspect, fovy = abs(p[5] / p[0]), math.degrees(2 * math.atan(1 / abs(p[5])))
    if abs(aspect - dimensions[0] / dimensions[1]) > 1e-4 or not Near(fovy, camera['fov_degrees'], 1e-3):
        raise AssertionError('Actual vertical projection/aspect differs from output camera metadata')
    for label, expected_pass in [('geometry', 'DeferedGeometryPass'), ('final', 'FinalBlit')]:
        status = Read(stage / 'capture' / (label + '_status.json'))
        if status.get('state') != 'completed' or status.get('pass_name') != expected_pass \
                or status.get('requested_frames') != 3 or status.get('completed_frames') != 3 \
                or (label == 'geometry' and status.get('resource_name') != '_GBuffer1'):
            raise AssertionError('Capture terminal state/selector/count mismatch: ' + label)
        manifests = list((stage / 'capture' / label).rglob('capture.json'))
        if len(manifests) != 1:
            raise AssertionError('Expected one capture manifest: ' + label)
        manifest = Read(manifests[0])
        if manifests[0].parent.name != 'session_' + str(status['session_id']) or manifest.get('state') != 'completed':
            raise AssertionError('Capture manifest session/state mismatch: ' + label)
        frames = sorted(manifest['frames'], key=lambda frame: frame['capture_index'])
        if len(frames) != 3 or any(frames[i]['capture_index'] != frames[i - 1]['capture_index'] + 1
                or frames[i]['engine_frame'] != frames[i - 1]['engine_frame'] + 1 for i in range(1, 3)):
            raise AssertionError('Not three consecutive actual capture/Engine frames: ' + label)
        files = []
        for frame in frames:
            view = frame.get('view_state', {})
            if view.get('camera_id') != camera.get('camera_id') or not Near(view.get('position'), camera['position']) \
                    or not Near(view.get('vp_stable'), camera['vp_stable'], 1e-4):
                raise AssertionError('Captured frame did not use the controlled actual camera: ' + label)
            file = (manifests[0].parent / frame['file']).resolve()
            if not file.is_relative_to((stage / 'capture' / label).resolve()):
                raise AssertionError('Capture file escaped owned output')
            data = file.read_bytes()
            size = list(struct.unpack_from('>II', data, 16)) if len(data) >= 24 and data[:8] == b'\x89PNG\r\n\x1a\n' else None
            if size != dimensions:
                raise AssertionError('Actual capture PNG size differs from controlled projection')
            files.append({'file': str(file), 'sha256': hashlib.sha256(data).hexdigest(), 'dimensions': size})
        output[label] = {'manifest': str(manifests[0]), 'expected_selector': expected_pass, 'frames': frames, 'files': files}
    before, restored = Read(stage / 'capture/original_camera.json'), Read(stage / 'capture/restored_camera.json')
    for key in ('target_position', 'forward', 'fov_degrees', 'pitch_degrees', 'yaw_degrees', 'aa_mode'):
        if not Near(restored.get(key), before.get(key), 1e-4):
            raise AssertionError('Capture did not restore controlled camera property: ' + key)
    if type(before.get('reverse_projection_x')) is not bool or type(restored.get('reverse_projection_x')) is not bool \
            or restored['reverse_projection_x'] != before['reverse_projection_x']:
        raise AssertionError('Capture did not record/restore the exact reverse_projection_x boolean')
    output['camera'] = camera
    output['reference_spec'] = {'width': dimensions[0], 'height': dimensions[1], 'pixel_aspect': [1, 1],
        'vertical_fov_degrees': fovy, 'aspect': aspect, 'p00': p[0], 'p11': p[5],
        'temporary_vertical_sensor_fit_lens_per_sensor_height': abs(p[5]) / 2,
        'instruction': 'On an unsaved Shot_01 copy, set matching output dimensions and solve camera projection to these actual P00/P11. '
            'For zero shift and square pixels, sensor_fit=VERTICAL and lens_mm=sensor_height_mm*abs(P11)/2 reproduces this projection. '
            'Use Blender calc_matrix_camera to verify absolute projection scales on both axes; handedness/reverse_projection_x is recorded separately. '
            'Changing resolution alone with AUTO sensor fit does not preserve vertical FOV. '
            'Render Eevee separately with recorded display settings. Existing 960x540 Cycles image is a diagnostic reference.'}
    return output


def Evaluate(stage, require_fix):
    begin, materials = Wire(stage)
    snapshot = Read(stage / 'capture/engine_snapshot.json')
    summary = Read(stage / 'summary.json')
    engine = Read(stage / 'diagnostics' / begin['run_id'] / 'engine_summary.json')
    if engine.get('run_id') != begin['run_id'] or engine.get('status') != 'completed' or engine.get('apply_failure_observed') is not False \
            or snapshot.get('editor_pid') != engine.get('host_pid') or summary.get('status') != 'PASS':
        raise AssertionError('Capture is not correlated with this successful owned applied-End run')
    checks, subjects = [], {}
    def Check(name, actual, expected):
        status = 'INCONCLUSIVE' if actual is None else 'PASS' if (Near(actual, expected) if type(expected) in (int, float, list)
                                                               else actual == expected) else 'FAIL'
        checks.append({'check': name, 'actual': actual, 'expected': expected, 'status': status})
    for name in TARGETS:
        wire = materials.get(name)
        Check(name + '.wire_present', wire is not None, True)
        if wire is None:
            continue
        actual = Slots(snapshot, wire['material_guid'])
        Check(name + '.actual_consumers', bool(actual), True)
        subjects[name] = {'wire': wire, 'consumers': actual}
        if name.startswith('shed_frames') or name.startswith('shed_boards'):
            for field, expected, runtime in [('roughness_channel', 1, 'roughness_texture_channel'), ('metallic_channel', 2, 'metallic_texture_channel')]:
                Check(name + '.wire.' + field, wire.get(field, 0), expected)
                for item in actual:
                    Check(name + '.' + item['entity_guid'] + '.' + runtime, item['slot'].get(runtime), expected)
        elif 'brick' in name:
            for channel in ('base_color', 'normal', 'roughness', 'metallic'):
                if not wire.get(channel + '_path'):
                    continue
                field = channel + '_uv_transform'
                Check(name + '.wire.' + field, wire.get(field, [1, 1, 0, 0]), [1.5, 2, 0, -1])
                for item in actual:
                    Check(name + '.' + item['entity_guid'] + '.' + field, item['slot'].get(field), [1.5, 2, 0, -1])
        else:
            recipe = wire.get('dust_recipe')
            Check(name + '.wire.recipe_schema', recipe.get('schema', 0) if isinstance(recipe, dict) else 0, 1)
            Check(name + '.wire.alpha_blend', wire.get('alpha_blend', False), True)
            if not recipe:
                continue
            vectors = {'_DustEmission': recipe['emission_rgb'] + [recipe['strength_scale']],
                '_DustFresnelRamp': [recipe['fresnel_ior'], recipe['fresnel_scale']] + recipe['ramp_positions'],
                '_DustRampSpatial': recipe['ramp_values'] + [recipe['spatial_gain'], recipe['spatial_floor']],
                '_DustControlCount': len(recipe['control_rows'])}
            rows = recipe['control_rows'] or [[[0] * 4 for _ in range(3)] for _ in range(2)]
            for control in range(2):
                for row in range(3):
                    vectors[f'_DustControl{control}Row{row}'] = rows[control][row]
            for item in actual:
                slot, prefix = item['slot'], name + '.' + item['entity_guid']
                Check(prefix + '.surface_type', slot.get('surface_type'), 'transparent')
                Check(prefix + '.shader_name', slot.get('shader_name'), 'blender_dust')
                guid = slot.get('shader_asset_guid')
                Check(prefix + '.shader_asset_guid', guid.lower() if isinstance(guid, str) else None, DUST_SHADER_GUID)
                for field, expected in vectors.items():
                    Check(prefix + '.' + field, slot.get('dust_parameters', {}).get(field), expected)
    return {'run_id': begin['run_id'], 'stage': str(stage), 'subjects': subjects, 'checks': checks,
        'status': 'FAIL' if any(c['status'] == 'FAIL' for c in checks) else 'INCONCLUSIVE' if any(c['status'] == 'INCONCLUSIVE' for c in checks) else 'PASS',
        'scope': 'Required corrected behavior' if require_fix else 'Baseline characterization; known old-route failures are retained',
        'capture': CaptureProof(stage)}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', type=Path, required=True)
    parser.add_argument('--after', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if output.drive.lower() != 'f:' or 'testartifacts' not in [p.lower() for p in output.parts]:
        parser.error('Use a fresh F:/.../TestArtifacts output')
    output.mkdir(parents=True, exist_ok=False)
    report = {'status': 'FAIL', 'pixel_and_visual_acceptance': 'INCONCLUSIVE; material routing and capture integrity do not prove rendered pixel correctness.'}
    try:
        report['baseline'] = Evaluate(args.baseline.resolve(), False)
        report['after'] = Evaluate(args.after.resolve(), True)
        before, after = report['baseline']['capture']['camera'], report['after']['capture']['camera']
        match = all(Near(before.get(k), after.get(k), 1e-4) for k in ('position', 'forward', 'fov_degrees', 'width', 'height', 'projection_stable'))
        match = match and type(before.get('reverse_projection_x')) is bool and type(after.get('reverse_projection_x')) is bool \
            and before['reverse_projection_x'] == after['reverse_projection_x']
        report.update(status=report['after']['status'] if match else 'FAIL', matched_camera_and_projection=match)
    except Exception as error:
        report['error'] = repr(error)
    (output / 'assertions.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'], 'report': str(output / 'assertions.json')}))
    return 1 if report['status'] == 'FAIL' else 0


if __name__ == '__main__':
    raise SystemExit(Main())
