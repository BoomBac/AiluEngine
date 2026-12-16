"""Seeded source/wire/inspection oracle checks; synthetic contract evidence, not native Engine acceptance."""
import argparse
import copy
import hashlib
import json
import struct
from pathlib import Path
import uuid

import numpy as np
from m4_validate_shed import ReadWire, Validate


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--packets', type=Path, help='Existing small complete wire fixture for fingerprint semantic cases')
    args = parser.parse_args()
    if args.output.exists():
        raise ValueError('Do not overwrite oracle evidence')
    identity = lambda name: str(uuid.uuid5(uuid.NAMESPACE_URL, 'm4-oracle-smoke:' + name))
    session, material_guid, direct_guid, prototype_guid, root_guid = map(identity, ('session', 'material', 'direct', 'prototype', 'root'))
    matrix = np.eye(4).tolist()
    local = np.asarray(((0, 0, 0), (1, 0, 0), (0, 1, 0)), dtype=np.float32)
    converted = np.column_stack((local[:, 0], local[:, 2], -local[:, 1]))
    shape = {'loop_vertices': 3, 'triangles': 1, 'materials': [{'source_guid': material_guid, 'source_key': 'SourceMaterial', 'name': 'SourceMaterial'}],
             'used_slots': [0], 'slot_triangles': {'0': 1}, 'positions_sha256': hashlib.sha256(converted.tobytes()).hexdigest(),
             'blender_loop_positions': local.tolist()}
    direct = {'guid': direct_guid, 'name': 'Direct', 'visible': True, 'parent_guid': '', 'world_matrix': matrix, 'geometry': shape}
    prototype = {'guid': prototype_guid, 'source_guid': prototype_guid, 'name': 'Particle', 'generated_component': True, 'geometry': shape}
    reference = {'status': 'CAPTURED', 'session_guid': session, 'source_restored': True, 'missing_source_guids': [], 'unsupported': [],
                 'objects': [direct], 'prototypes': {prototype_guid: prototype}, 'instances': [
                     {'guid': identity(str(index)), 'prototype_key': prototype_guid, 'visible': True, 'world_matrix': matrix} for index in range(4096)]}
    wire = {'begin': {'session_guid': session}, 'objects': {}, 'meshes': {}, 'materials': {material_guid: {'name': 'SourceMaterial'}}}
    snapshot = {'inspections': [{'entity_guid': root_guid, 'name': '__BlenderLiveLink_' + session[:8]}], 'queried_entities': []}
    def Add(guid, name, mesh_guid, count, position_hash):
        wire['objects'][guid] = {'guid': guid, 'name': name, 'visible': True, 'material_guids': [material_guid], 'prototype_guid': mesh_guid}
        wire['meshes'][mesh_guid] = {'kind': 32, 'loop_vertices': count * 3, 'triangles': count, 'used_slots': [0],
                                    'slot_triangles': {'0': count}, 'positions_sha256': position_hash}
        stream_bytes = {'positions': np.tile(converted, (count, 1)).astype('<f4').tobytes(),
                        'normals': np.tile(np.asarray([[0, 1, 0]], dtype='<f4'), (count * 3, 1)).tobytes(),
                        'tangents': np.tile(np.asarray([[1, 0, 0, -1]], dtype='<f4'), (count * 3, 1)).tobytes(),
                        'uv0': np.tile(np.asarray([[0, 0]], dtype='<f4'), (count * 3, 1)).tobytes()}
        triangles = np.arange(count * 3, dtype='<u4').tobytes()
        fingerprints = {'schema': 1, 'algorithm': 'sha256', 'source': 'wire_payload',
                        'streams': {key: {'count': count * 3, 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
                                    for key, data in stream_bytes.items()},
                        'submeshes': [{'index_count': count * 3, 'triangle_count': count,
                                       'ordered_triangle_multiset_sha256': hashlib.sha256(triangles).hexdigest()}]}
        wire['meshes'][mesh_guid]['content_fingerprints'] = fingerprints
        actual_fingerprints = dict(copy.deepcopy(fingerprints), source='current_cpu_mesh', mesh_object_id=str(len(snapshot['inspections']) + 1000))
        snapshot['inspections'].append({'entity_guid': guid, 'name': name, 'visible': True, 'parent_guid': root_guid, 'world_matrix': matrix,
            'mesh_data': {'vertex_count': count * 3, 'triangle_count': count, 'mesh_object_id': actual_fingerprints['mesh_object_id'],
                          'content_fingerprints': actual_fingerprints,
                          'material_slots': [{'source_guid': material_guid, 'is_fallback': False}]}})
    Add(direct_guid, 'Direct', direct_guid, 1, shape['positions_sha256'])
    group = str(uuid.uuid5(uuid.NAMESPACE_URL, session + ':static-merge:' + material_guid + ':1'))
    merged_positions = np.tile(converted @ np.eye(3) + np.zeros(3), (1024, 1)).astype('<f4')
    digest = hashlib.sha256(merged_positions.tobytes()).hexdigest()
    for index in range(4):
        Add(str(uuid.uuid5(uuid.NAMESPACE_URL, group + ':object:' + str(index))), 'Particle [Merged Batch ' + str(index) + ']',
            str(uuid.uuid5(uuid.NAMESPACE_URL, group + ':mesh:' + str(index))), 1024, digest)
    snapshot['queried_entities'] = [{'entity_guid': row['entity_guid'], 'name': row['name']} for row in snapshot['inspections']]
    baseline = Validate(reference, wire, snapshot)
    results = [{'case': 'consistent_4096_instance_static_merge', 'expected': 'PASS', 'actual': baseline['status']}]
    def Fault(name, change, expected='FAIL'):
        source, packets, imported = copy.deepcopy(reference), copy.deepcopy(wire), copy.deepcopy(snapshot)
        change(source, packets, imported)
        results.append({'case': name, 'expected': expected, 'actual': Validate(source, packets, imported)['status']})
    Fault('wrong_source_material', lambda source, packets, imported: packets['materials'][material_guid].update(name='Wrong'))
    Fault('wrong_engine_material', lambda source, packets, imported: imported['inspections'][1]['mesh_data']['material_slots'][0].update(source_guid=identity('wrong')))
    Fault('lost_instance_geometry', lambda source, packets, imported: packets['meshes'][next(key for key in packets['meshes'] if key != direct_guid)].update(triangles=1023))
    Fault('wrong_merged_world_positions', lambda source, packets, imported: packets['meshes'][next(key for key in packets['meshes'] if key != direct_guid)].update(positions_sha256='bad'))
    def Move(source, packets, imported):
        imported['inspections'][1]['world_matrix'] = copy.deepcopy(matrix)
        imported['inspections'][1]['world_matrix'][3][0] = 0.3
    Fault('wrong_engine_world_matrix', Move)
    Fault('wrong_visibility', lambda source, packets, imported: imported['inspections'][1].update(visible=False))
    def Missing(source, packets, imported):
        imported['inspections'] = [row for row in imported['inspections'] if row['entity_guid'] != direct_guid]
        imported['queried_entities'] = [row for row in imported['queried_entities'] if row['entity_guid'] != direct_guid]
    Fault('missing_engine_entity', Missing)
    Fault('unavailable_matrix_not_pass', lambda source, packets, imported: imported['inspections'][1].pop('world_matrix'), 'INCONCLUSIVE')
    Fault('unsupported_instances_not_pass', lambda source, packets, imported: source['unsupported'].append({'reason': 'Unsupported instance representation'}), 'INCONCLUSIVE')
    fingerprint_semantics = {'status': 'NOT_RUN', 'reason': 'Provide --packets with an existing small wire fixture'}
    if args.packets:
        parsed = ReadWire(args.packets, include_content_fingerprints=True)
        header = struct.Struct('<IHHIQ')
        original_payload = None
        with args.packets.open('rb') as stream:
            while raw_header := stream.read(header.size):
                _, _, kind, size, _ = header.unpack(raw_header)
                body = stream.read(size)
                if kind in (20, 24, 32) and body[:36].decode('ascii') in parsed['meshes']:
                    if parsed['meshes'][body[:36].decode('ascii')]['triangles'] >= 2:
                        original_payload = body
                        break
        if original_payload is None:
            raise ValueError('Semantic fixture needs an existing mesh with at least two triangles')

        # Standard struct/tuple implementation, independent from ReadWire's numpy lexsort implementation.
        def CpuFingerprint(body):
            vertices, submesh_count = struct.unpack_from('<II', body, 44)
            offset, streams = 76, {}
            for name, width in (('positions', 12), ('normals', 12), ('tangents', 16), ('uv0', 8)):
                data = body[offset:offset + vertices * width]
                streams[name] = {'count': vertices, 'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
                offset += len(data)
            submeshes, ranges = [], []
            for ordinal in range(submesh_count):
                slot, indices = struct.unpack_from('<II', body, offset)
                offset += 8
                triangles = list(struct.iter_unpack('<III', body[offset:offset + indices * 4]))
                ordered_bytes = b''.join(struct.pack('<III', *triangle) for triangle in sorted(triangles))
                submeshes.append({'index_count': indices, 'triangle_count': len(triangles),
                                  'ordered_triangle_multiset_sha256': hashlib.sha256(ordered_bytes).hexdigest()})
                ranges.append({'ordinal': ordinal, 'slot': slot, 'offset': offset, 'triangles': triangles})
                offset += indices * 4
            return {'schema': 1, 'algorithm': 'sha256', 'source': 'current_cpu_mesh', 'mesh_object_id': '9000001',
                    'streams': streams, 'submeshes': submeshes}, ranges

        mesh_guid = original_payload[:36].decode('ascii')
        original_fingerprints, submesh_ranges = CpuFingerprint(original_payload)
        source_mesh = parsed['meshes'][mesh_guid]
        semantic_shape = {key: source_mesh[key] for key in ('loop_vertices', 'triangles', 'used_slots', 'slot_triangles', 'positions_sha256')}
        semantic_shape['materials'] = []
        semantic_reference = {'status': 'CAPTURED', 'session_guid': session, 'source_restored': True, 'unsupported': [],
            'missing_source_guids': [], 'objects': [{'guid': mesh_guid, 'name': 'ExistingWireMesh', 'visible': True,
                'parent_guid': '', 'world_matrix': matrix, 'geometry': semantic_shape}], 'instances': [], 'prototypes': {}}
        semantic_wire = {'begin': {'session_guid': session}, 'materials': {}, 'meshes': {mesh_guid: source_mesh},
                         'objects': {mesh_guid: {'guid': mesh_guid, 'name': 'ExistingWireMesh', 'visible': True, 'material_guids': []}}}
        semantic_snapshot = {'queried_entities': [], 'inspections': [
            {'entity_guid': root_guid, 'name': '__BlenderLiveLink_' + session[:8]},
            {'entity_guid': mesh_guid, 'name': 'ExistingWireMesh', 'visible': True, 'parent_guid': root_guid, 'world_matrix': matrix,
             'mesh_data': {'vertex_count': semantic_shape['loop_vertices'], 'triangle_count': semantic_shape['triangles'],
                           'mesh_object_id': '9000001', 'content_fingerprints': original_fingerprints,
                           'material_slots': [{} for _ in semantic_shape['used_slots']]}}]}
        semantic_snapshot['queried_entities'] = [{'entity_guid': row['entity_guid'], 'name': row['name']}
                                               for row in semantic_snapshot['inspections']]
        semantic_cases = []
        def Semantic(name, change=None, wanted='FAIL', required_field=None):
            snapshot = copy.deepcopy(semantic_snapshot)
            if change:
                change(snapshot)
            result = Validate(semantic_reference, semantic_wire, snapshot)
            matched = required_field is None or any(required_field in row['field'] for row in result['failures'])
            row = {'case': name, 'expected': wanted, 'actual': result['status'], 'failure_count': result['failure_count'],
                   'required_failure_field': required_field, 'required_failure_observed': matched}
            semantic_cases.append(row)
            results.append({'case': name, 'expected': wanted, 'actual': result['status'] if matched else 'WRONG_FAILURE_FIELD'})
        Semantic('existing_wire_stream_and_topology_baseline', wanted='PASS')
        start = 76
        for name, width in (('positions', 12), ('normals', 12), ('tangents', 16), ('uv0', 8)):
            changed = bytearray(original_payload)
            changed[start] ^= 1
            fingerprints, _ = CpuFingerprint(changed)
            Semantic('same_counts_changed_' + name + '_byte',
                     lambda snapshot, fingerprints=fingerprints: snapshot['inspections'][1]['mesh_data'].update(content_fingerprints=fingerprints),
                     required_field='engine.fingerprint.' + name + '.sha256')
            start += semantic_shape['loop_vertices'] * width
        reordered = bytearray(original_payload)
        for row in submesh_ranges:
            for index, triangle in enumerate(reversed(row['triangles'])):
                struct.pack_into('<III', reordered, row['offset'] + index * 12, *triangle)
        fingerprints, _ = CpuFingerprint(reordered)
        Semantic('whole_triangle_permutation_preserves_content',
                 lambda snapshot: snapshot['inspections'][1]['mesh_data'].update(content_fingerprints=fingerprints), wanted='PASS')
        target = next(row for row in submesh_ranges if len(set(row['triangles'])) >= 2)
        changed = bytearray(original_payload)
        first = next(triangle for triangle in target['triangles'] if len(set(triangle)) == 3)
        first_index = target['triangles'].index(first)
        struct.pack_into('<III', changed, target['offset'] + first_index * 12, first[0], first[2], first[1])
        fingerprints, _ = CpuFingerprint(changed)
        Semantic('same_counts_reversed_triangle_winding',
                 lambda snapshot: snapshot['inspections'][1]['mesh_data'].update(content_fingerprints=fingerprints),
                 required_field='ordered_triangle_multiset_sha256')
        changed = bytearray(original_payload)
        duplicate = target['triangles'][0]
        replacement_index = next(index for index, triangle in enumerate(target['triangles']) if triangle != duplicate)
        struct.pack_into('<III', changed, target['offset'] + replacement_index * 12, *duplicate)
        fingerprints, _ = CpuFingerprint(changed)
        Semantic('same_counts_changed_triangle_duplicate_multiplicity',
                 lambda snapshot: snapshot['inspections'][1]['mesh_data'].update(content_fingerprints=fingerprints),
                 required_field='ordered_triangle_multiset_sha256')
        Semantic('missing_actual_fingerprints_not_count_only_pass',
                 lambda snapshot: snapshot['inspections'][1]['mesh_data'].pop('content_fingerprints'), wanted='INCONCLUSIVE')
        def Dedup(snapshot):
            fingerprint = snapshot['inspections'][1]['mesh_data'].pop('content_fingerprints')
            snapshot['mesh_content_fingerprints'] = {'schema': 1, 'source': 'current_cpu_mesh', 'algorithm': 'sha256', 'unique_mesh_count': 1,
                'entity_mesh_bindings': [{'entity_guid': mesh_guid, 'name': 'ExistingWireMesh', 'mesh_object_id': '9000001'}],
                'by_mesh_object_id': {'9000001': {'representative_entity_guid': mesh_guid, 'content_fingerprints': fingerprint}}}
        Semantic('deduplicated_snapshot_binding_baseline', Dedup, wanted='PASS')
        def WrongBinding(snapshot):
            Dedup(snapshot)
            snapshot['mesh_content_fingerprints']['entity_mesh_bindings'][0]['mesh_object_id'] = '9000002'
        Semantic('deduplicated_snapshot_wrong_object_binding', WrongBinding,
                 required_field='binding_matches_inspected_object')
        def DuplicateBinding(snapshot):
            Dedup(snapshot)
            snapshot['mesh_content_fingerprints']['entity_mesh_bindings'] *= 2
        Semantic('deduplicated_snapshot_duplicate_entity_binding', DuplicateBinding, required_field='unique_binding')
        fingerprint_semantics = {'status': 'PASS' if all(row['expected'] == row['actual'] and row['required_failure_observed']
            for row in semantic_cases) else 'FAIL', 'original_wire': str(args.packets),
            'original_wire_sha256': hashlib.sha256(args.packets.read_bytes()).hexdigest(), 'mesh_payload_sha256': hashlib.sha256(original_payload).hexdigest(),
            'mesh_guid': mesh_guid, 'vertex_count': semantic_shape['loop_vertices'], 'triangle_count': semantic_shape['triangles'], 'cases': semantic_cases,
            'scope': 'CPU semantic contract from existing raw payload and independently synthesized inspection metadata; not native Engine content evidence.'}
    report = {'status': 'PASS' if all(row['expected'] == row['actual'] for row in results) else 'FAIL', 'checks': results,
              'baseline_check_count': baseline['check_count'], 'scope': __doc__, 'fingerprint_semantics': fingerprint_semantics}
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps(report))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
