"""Build a controlled heavy mesh recording, then reuse Performance CLI for replay, snapshot and cleanup.

Only offline --prepare-only/--self-test are needed to prepare this case. A native run uses the existing
--capture driver for its read-only Engine snapshot; capture overhead occurs after the End measurement.
Runtime bounds are not exposed by that API: bounds below are independently read from the persisted .almesh.
"""
import argparse
import hashlib
import json
import math
import shutil
import struct
import subprocess
import sys
from array import array
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import BlenderLinkPerformance as performance

MESH_HEADER = struct.Struct('<36sQII6f')
ARTIFACT_HEADER = struct.Struct('<IHHIIQQ')
ARTIFACT_SECTION = struct.Struct('<IIQQII')


def float32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def parse_mesh(payload):
    guid, revision, vertices, submesh_count, *bounds = MESH_HEADER.unpack_from(payload)
    if not vertices or not 0 < submesh_count <= 32 or not all(math.isfinite(value) for value in bounds):
        raise ValueError('Invalid mesh shape or unsupported inspection size')
    offset = MESH_HEADER.size
    streams = []
    for stride in (12, 12, 16, 8):
        size = vertices * stride
        if offset + size > len(payload):
            raise ValueError('Truncated vertex stream')
        streams.append(payload[offset:offset + size])
        offset += size
    submeshes = []
    for _ in range(submesh_count):
        slot, count = struct.unpack_from('<II', payload, offset)
        offset += 8
        if count % 3 or count > vertices * 3 or offset + count * 4 > len(payload):
            raise ValueError('Invalid submesh index count')
        indices = array('I')
        indices.frombytes(payload[offset:offset + count * 4])
        if sys.byteorder != 'little':
            indices.byteswap()
        if indices and max(indices) >= vertices:
            raise ValueError('Index outside vertex range')
        submeshes.append((slot, indices))
        offset += count * 4
    if offset != len(payload) or sum(len(indices) for _, indices in submeshes) > vertices * 3:
        raise ValueError('Invalid mesh trailer or total index count')
    return {'guid': guid.decode('ascii'), 'revision': revision, 'vertices': vertices, 'bounds': bounds,
            'streams': streams, 'submeshes': submeshes}


def placement(copy_index, copies, step):
    side = math.isqrt(copies - 1) + 1
    return (copy_index % side * step, 0.0, copy_index // side * step)


def amplify_mesh(payload, copies):
    if copies < 1:
        raise ValueError('copies must be positive')
    source = parse_mesh(payload)
    vertices = source['vertices'] * copies
    size = MESH_HEADER.size + vertices * 48 + sum(8 + len(indices) * copies * 4 for _, indices in source['submeshes'])
    if vertices > 16 * 1024 * 1024 or size > 256 * 1024 * 1024:
        raise ValueError('Requested mesh exceeds existing protocol limits')
    step = float32(max(source['bounds'][axis + 3] - source['bounds'][axis] for axis in range(3)) + 1.0)
    positions = bytearray()
    points = list(struct.iter_unpack('<3f', source['streams'][0]))
    low, high = [math.inf] * 3, [-math.inf] * 3
    for copy_index in range(copies):
        shift = placement(copy_index, copies, step)
        for point in points:
            translated = tuple(float32(point[axis] + shift[axis]) for axis in range(3))
            if not all(math.isfinite(value) for value in translated):
                raise ValueError('Nonfinite translated position')
            positions.extend(struct.pack('<3f', *translated))
            low = [min(low[axis], translated[axis]) for axis in range(3)]
            high = [max(high[axis], translated[axis]) for axis in range(3)]
    bounds = low + high
    output = bytearray(MESH_HEADER.pack(source['guid'].encode(), source['revision'], vertices, len(source['submeshes']), *bounds))
    output.extend(positions)
    for stream in source['streams'][1:]:
        output.extend(stream * copies)
    for slot, indices in source['submeshes']:
        expanded = array('I', (index + copy_index * source['vertices'] for copy_index in range(copies) for index in indices))
        if sys.byteorder != 'little':
            expanded.byteswap()
        output.extend(struct.pack('<II', slot, len(expanded)))
        output.extend(expanded.tobytes())
    changed = bytes(output)
    verify_amplification(payload, changed, copies, step)
    return changed, {'guid': source['guid'], 'revision': source['revision'], 'copies': copies, 'step': step,
                     'vertex_count': vertices, 'triangle_count': sum(len(indices) for _, indices in source['submeshes']) * copies // 3,
                     'bounds': bounds, 'material_slot_indices': [slot for slot, _ in source['submeshes']],
                     'source_payload_bytes': len(payload), 'payload_bytes': len(changed),
                     'source_payload_sha256': hashlib.sha256(payload).hexdigest(), 'payload_sha256': hashlib.sha256(changed).hexdigest()}


def verify_amplification(original, changed, copies, step):
    source, target = parse_mesh(original), parse_mesh(changed)
    if target['guid'] != source['guid'] or target['revision'] != source['revision'] or target['vertices'] != source['vertices'] * copies:
        raise AssertionError('Mesh identity/revision/count changed incorrectly')
    for expected, actual in zip(source['streams'][1:], target['streams'][1:], strict=True):
        if actual != expected * copies:
            raise AssertionError('Normal/tangent/UV attributes changed')
    original_points = list(struct.iter_unpack('<3f', source['streams'][0]))
    minimum, maximum = [math.inf] * 3, [-math.inf] * 3
    for index, actual in enumerate(struct.iter_unpack('<3f', target['streams'][0])):
        shift = placement(index // source['vertices'], copies, step)
        point = original_points[index % source['vertices']]
        if actual != tuple(float32(point[axis] + shift[axis]) for axis in range(3)):
            raise AssertionError('Position copy/placement mismatch')
        minimum = [min(minimum[axis], actual[axis]) for axis in range(3)]
        maximum = [max(maximum[axis], actual[axis]) for axis in range(3)]
    if target['bounds'] != minimum + maximum:
        raise AssertionError('Header bounds do not match independently scanned positions')
    for (slot, indices), (actual_slot, actual_indices) in zip(source['submeshes'], target['submeshes'], strict=True):
        expected = (index + copy_index * source['vertices'] for copy_index in range(copies) for index in indices)
        if slot != actual_slot or any(left != right for left, right in zip(expected, actual_indices, strict=True)):
            raise AssertionError('Material-slot or index remapping mismatch')


def prepare(source_path, output, copies, sync_index, camera):
    original = performance.packet_manifest(source_path)
    if sync_index < 0 or sync_index >= len(original['syncs']):
        raise ValueError('sync-index must select an existing complete Full Sync')
    selected = original['syncs'][sync_index]
    first, last = selected['begin']['sequence'], selected['end_sequence']
    records = [row for row in performance.packet_records(source_path) if first <= row[2] <= last]
    meshes = [row for row in records if row[1] in (20, 24, 32)]
    if len(meshes) != 1 or meshes[0][1] != 20 or not selected['begin'].get('run_id'):
        raise ValueError('Requires one direct MeshUpsert and a diagnostic run_id in the selected fixture sync')
    changed_payload, expected = amplify_mesh(meshes[0][3], copies)
    expected['sequence'] = meshes[0][2]
    objects = {value['guid']: value for _, kind, _, payload in records if kind == 12 for value in [json.loads(payload)]}
    materials = {json.loads(payload)['material_guid'] for _, kind, _, payload in records if kind == 21}
    obj = objects[expected['guid']]
    table = obj.get('material_guids', [])
    expected['bindings'] = [{'source_guid': table[slot] if slot < len(table) and table[slot] in materials else None,
                             'is_fallback': not (slot < len(table) and table[slot] in materials)}
                            for slot in expected['material_slot_indices']]
    target = output / 'packets_heavy.bin'
    with target.open('xb') as stream:
        for header, kind, sequence, payload in records:
            if kind == 20:
                magic, version, _, _, _ = performance.HEADER.unpack(header)
                header, payload = performance.HEADER.pack(magic, version, kind, len(changed_payload), sequence), changed_payload
            stream.write(header)
            stream.write(payload)
    for before, after in zip(records, performance.packet_records(target), strict=True):
        if before[1] != 20 and before != after:
            raise AssertionError('A non-mesh packet changed')
    if performance.lifecycle.sha256(source_path) != original['sha256']:
        raise AssertionError('Original recording changed')
    camera = camera or source_path.parent / 'camera.json'
    if camera.is_file():
        shutil.copy2(camera, output / 'camera.json')
        camera_source = str(camera)
    else:
        if obj.get('position') != [0, 0, 0] or obj.get('rotation') != [0, 0, 0, 1] or obj.get('scale') != [1, 1, 1]:
            raise ValueError('Nonidentity object transform requires an explicit --camera')
        bounds = expected['bounds']
        center = [(bounds[axis] + bounds[axis + 3]) * 0.5 for axis in range(3)]
        distance = max(4.0, max(bounds[axis + 3] - bounds[axis] for axis in range(3)))
        performance.write_json(output / 'camera.json', {'position': [center[0], center[1] + distance, center[2] - distance],
            'pitch_degrees': 45, 'yaw_degrees': 0, 'fov_degrees': 60, 'aa_mode': 0, 'snap': True})
        camera_source = 'Generated test-only bounds camera for the identity-transform fixture; applied only after End timing'
    return {'schema_version': 1, 'status': 'PREPARED', 'native_test_executed': False, 'original': original,
            'recording': performance.packet_manifest(target), 'selected_sync_index': sync_index, 'expected': expected,
            'camera_available': (output / 'camera.json').is_file(), 'camera_source': camera_source,
            'changes': 'Selected one sync; only MeshUpsert geometry size/counts/positions/indices/bounds amplified. '
                       'GUID, revision, attributes, slots preserved.'}


def persisted_bounds(path):
    with path.open('rb') as stream:
        magic, container, kind, version, count, _, size = ARTIFACT_HEADER.unpack(stream.read(ARTIFACT_HEADER.size))
        if (magic, container, kind, version) != (0x41494C55, 1, 1, 3) or size != path.stat().st_size or count > 64:
            raise ValueError('Unsupported or invalid persisted mesh artifact header')
        sections = [ARTIFACT_SECTION.unpack(stream.read(ARTIFACT_SECTION.size)) for _ in range(count)]
        bounds = [section for section in sections if section[0] == 11]
        if len(bounds) != 1:
            raise ValueError('Missing/duplicate persisted bounds section')
        _, _, offset, section_size, element_count, _ = bounds[0]
        if offset < ARTIFACT_HEADER.size + count * ARTIFACT_SECTION.size or offset + section_size > size:
            raise ValueError('Invalid persisted bounds range')
        stream.seek(offset)
        data = stream.read(section_size)
        items = struct.unpack_from('<I', data)[0]
        if items != element_count or len(data) != 4 + items * 24 or not items:
            raise ValueError('Invalid persisted bounds array')
        return list(struct.unpack_from('<6f', data, 4))


def audit(output, prepared, exit_code=None):
    summary = json.loads((output / 'replay/scene_0/summary.json').read_text(encoding='utf-8'))
    snapshot = json.loads((output / 'replay/scene_0/capture/engine_snapshot.json').read_text(encoding='utf-8'))
    expected = prepared['expected']
    checks = []

    def check(name, passed, details=None):
        checks.append({'check': name, 'pass': bool(passed), 'details': details})

    check('normal_runner_completion_and_strict_audit', summary.get('status') == 'PASS'
          and summary.get('completion_audit', {}).get('status') == 'PASS' and exit_code in (None, 0))
    begin = prepared['recording']['begins'][0]
    engine = summary.get('diagnostic_runs', {}).get(begin['run_id'], {}).get('engine_summary', {})
    boundary = engine.get('boundaries', {})
    check('engine_correlated_applied_end', engine.get('status') == 'completed' and engine.get('run_id') == begin['run_id']
          and boundary.get('begin_applied') is True and boundary.get('end_applied') is True and engine.get('apply_failure_observed') is False)
    actual_types = {kind: {key: value.get(key) for key in ('count', 'bytes')}
                    for kind, value in engine.get('message_types', {}).items()}
    check('engine_actual_type_counts_and_bytes', actual_types == prepared['recording']['syncs'][0]['message_types'])
    heavy_apply_us = engine.get('message_types', {}).get('20', {}).get('max_apply_us')
    check('controlled_mesh_apply_exceeds_existing_50ms_slow_threshold', isinstance(heavy_apply_us, (int, float))
          and heavy_apply_us >= 50000, heavy_apply_us)
    check('snapshot_owned_pid', snapshot.get('editor_pid') in summary.get('owned_pids', []))
    matches = [item for item in snapshot.get('inspections', []) if item.get('entity_guid') == expected['guid']]
    check('one_imported_target', len(matches) == 1)
    mesh = matches[0].get('mesh_data', {}) if len(matches) == 1 else {}
    check('runtime_vertex_and_triangle_counts', mesh.get('vertex_count') == expected['vertex_count']
          and mesh.get('triangle_count') == expected['triangle_count'], mesh)
    bindings = mesh.get('material_slots', [])
    check('runtime_material_slot_count', len(bindings) == len(expected['bindings']))
    for index, binding in enumerate(expected['bindings']):
        actual = bindings[index] if index < len(bindings) else {}
        check('runtime_binding_' + str(index), actual.get('is_fallback') is binding['is_fallback']
              and (binding['source_guid'] is None or actual.get('source_guid') == binding['source_guid']), actual)
    project = output / 'replay/scene_0/project'
    database = json.loads((project / 'Library/AssetDatabase.json').read_text(encoding='utf-8'))
    records = [item for item in database['assets'] if item['guid'] == mesh.get('mesh_guid')]
    check('persisted_mesh_matches_runtime_asset', len(records) == 1)
    persisted = None
    if len(records) == 1:
        uri = records[0]['path']
        if not uri.startswith('project://'):
            raise ValueError('Heavy mesh was not persisted into the disposable project')
        document = (project / 'Assets' / uri[len('project://'):]).resolve()
        if not document.is_relative_to((project / 'Assets').resolve()):
            raise ValueError('Persisted mesh path escapes the disposable project')
        sidecar = Path(str(document) + '.almesh')
        persisted = {'path': str(sidecar), 'sha256': performance.lifecycle.sha256(sidecar), 'bounds': persisted_bounds(sidecar)}
    check('persisted_bounds_match_wire_geometry', persisted is not None and persisted['bounds'] == expected['bounds'], persisted)
    phases = engine.get('phases', {})
    required = ('live_link.decode_mesh', 'mesh.create_from_data', 'mesh.build_derived_data', 'mesh.upload_gpu_resources', 'asset.save_candidate')
    for name in required:
        phase = phases.get(name, {})
        check('scope_measured_' + name, phase.get('count', 0) > 0 and phase.get('total_us', 0) > 0 and phase.get('max_us', 0) > 0, phase)
    check('owned_processes_and_shared_state_clean', summary.get('owned_processes_exited') is True
          and bool(summary.get('restoration')) and all(item.get('restored') is True for item in summary['restoration'])
          and summary.get('process_exit_codes', {}).get('Editor') == 0 and not summary.get('cleanup_errors'))
    check('original_recording_unchanged', performance.lifecycle.sha256(Path(prepared['original']['path'])) == prepared['original']['sha256'])
    return {'schema_version': 1, 'status': 'PASS' if all(item['pass'] for item in checks) else 'FAIL', 'checks': checks,
            'evidence_level': 'native_mesh_summary_and_persisted_bounds', 'runner_exit_code': exit_code,
            'slow_apply_threshold_us': 50000, 'heavy_mesh_apply_us': heavy_apply_us,
            'top_apply_types': sorted([dict(message_type=kind, **value) for kind, value in engine.get('message_types', {}).items()],
                                     key=lambda item: item.get('max_apply_us', 0), reverse=True)[:10],
            'measured_scopes': sorted([dict(name=name, **value) for name, value in phases.items()],
                                      key=lambda item: item.get('total_us', 0), reverse=True),
            'slow_items': engine.get('slow_items', []),
            'limitations': ['Real amplified work; no injected sleep or performance speedup assertion.',
                            'Scope wall times are inclusive and overlap; do not add them.',
                            'Runtime mesh summary has no bounds field; bounds were read from this runtime asset persisted .almesh.',
                            'Existing snapshot/captures run after End timing; images are not material/visual acceptance.']}


def self_test():
    points = struct.pack('<9f', 0, 0, 0, 1, 0, 0, 0, 1, 0)
    attributes = struct.pack('<9f', *([0, 0, 1] * 3)) + struct.pack('<12f', *([1, 0, 0, 1] * 3)) + struct.pack('<6f', 0, 0, 1, 0, 0, 1)
    original = MESH_HEADER.pack(b'00000000-0000-0000-0000-000000000001', 1, 3, 1, 0, 0, 0, 1, 1, 0) + points + attributes
    original += struct.pack('<II3I', 2, 3, 0, 1, 2)
    changed, expected = amplify_mesh(original, 9)
    assert expected['vertex_count'] == 27 and expected['triangle_count'] == 9 and expected['bounds'] == [0, 0, 0, 5, 1, 4]
    assert parse_mesh(changed)['submeshes'][0][0] == 2
    corrupted = bytearray(changed)
    corrupted[MESH_HEADER.size + 27 * 12] ^= 1
    try:
        verify_amplification(original, bytes(corrupted), 9, expected['step'])
        raise AssertionError('Corrupt attributes were accepted')
    except AssertionError as error:
        assert str(error) == 'Normal/tangent/UV attributes changed'
    print(json.dumps({'status': 'PASS', 'evidence_level': 'offline_mesh_transform_only', 'native_test_executed': False,
                      'checks': ['identity', 'counts', 'bounds', 'attributes', 'slots', 'indices', 'corrupt_attribute_negative_control']}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--packets', type=Path)
    parser.add_argument('--output', type=Path)
    parser.add_argument('--copies', type=int, default=10000)
    parser.add_argument('--sync-index', type=int, default=0)
    parser.add_argument('--camera', type=Path)
    for name in ('editor', 'blender', 'project'):
        parser.add_argument('--' + name, type=Path)
    parser.add_argument('--timeout', type=float, default=300)
    parser.add_argument('--capture-timeout', type=float, default=180)
    parser.add_argument('--prepare-only', action='store_true')
    parser.add_argument('--audit-only', action='store_true')
    parser.add_argument('--self-test', action='store_true')
    args = parser.parse_args()
    if args.self_test:
        self_test()
        return 0
    if not args.output or (not args.audit_only and not args.packets):
        parser.error('--output and --packets required (audit-only needs existing output)')
    output = args.output.resolve()
    if args.audit_only:
        prepared = json.loads((output / 'prepare_summary.json').read_text(encoding='utf-8'))
    else:
        output.mkdir(parents=True, exist_ok=False)
        prepared = prepare(args.packets.resolve(), output, args.copies, args.sync_index, args.camera)
        performance.write_json(output / 'prepare_summary.json', prepared)
    if args.prepare_only:
        print(json.dumps({'status': 'PREPARED', 'native_test_executed': False, 'expected': prepared['expected']}))
        return 0
    exit_code = None
    if not args.audit_only:
        if not prepared['camera_available']:
            parser.error('Existing capture driver requires --camera or camera.json beside input packets')
        command = [sys.executable, str(performance.ROOT / 'Test/BlenderLinkPerformance.py'), '--mode', 'replay',
                   '--packets', str(output / 'packets_heavy.bin'), '--output', str(output), '--stage', 'replay',
                   '--timeout', str(args.timeout), '--capture', '--capture-camera', str(output / 'camera.json'),
                   '--capture-timeout', str(args.capture_timeout)]
        for name in ('editor', 'blender', 'project'):
            if value := getattr(args, name):
                command += ['--' + name, str(value.resolve())]
        performance.write_json(output / 'command.json', {'command': command, 'uses_existing_lifecycle': True})
        with (output / 'runner_console.log').open('wb') as log:
            exit_code = subprocess.run(command, cwd=performance.ROOT, stdout=log, stderr=subprocess.STDOUT).returncode
    try:
        result = audit(output, prepared, exit_code)
    except Exception as error:
        result = {'status': 'FAIL', 'error': f'{type(error).__name__}: {error}', 'runner_exit_code': exit_code,
                  'evidence_level': 'incomplete_native_evidence', 'limitations': ['See preserved runner reports and logs.']}
    performance.write_json(output / 'heavy_mesh_audit.json', result)
    print(json.dumps({'status': result['status'], 'report': str(output / 'heavy_mesh_audit.json')}))
    return 0 if result['status'] == 'PASS' else 1


if __name__ == '__main__':
    sys.exit(main())
