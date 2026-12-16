"""Synthetic complete-source classification negatives and durable byte-proof mutation checks; no native rendering evidence."""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import uuid

import numpy as np

from m4_reopen_durable import CheckResources, Classify, CompareMeshContent, MeshFingerprints, ResourceProof


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        raise ValueError('Do not overwrite evidence')
    args.output.mkdir(parents=True)
    identity = lambda name: str(uuid.uuid5(uuid.NAMESPACE_URL, 'reopen-durable-smoke:' + name))
    session, material, direct, prototype, root = map(identity, ('session', 'material', 'direct', 'prototype', 'root'))
    matrix = np.eye(4).tolist()
    positions = np.asarray(((0, 0, 0), (1, 0, 0), (0, 0, -1)), dtype='<f4')
    shape = {'loop_vertices': 3, 'triangles': 1, 'used_slots': [0], 'slot_triangles': {'0': 1},
        'materials': [{'source_guid': material, 'source_key': 'Material', 'name': 'Material'}],
        'positions_sha256': hashlib.sha256(positions.tobytes()).hexdigest(), 'blender_loop_positions': [[0, 0, 0], [1, 0, 0], [0, 1, 0]]}
    reference = {'status': 'CAPTURED', 'source_restored': True, 'session_guid': session, 'unsupported': [], 'missing_source_guids': [],
        'objects': [{'guid': direct, 'name': 'Direct', 'visible': True, 'parent_guid': '', 'world_matrix': matrix, 'geometry': shape}],
        'prototypes': {prototype: {'guid': prototype, 'source_guid': prototype, 'name': 'Particle', 'generated_component': True, 'geometry': shape}},
        'instances': [{'guid': identity(str(index)), 'prototype_key': prototype, 'visible': True, 'world_matrix': matrix} for index in range(4096)]}
    wire = {'begin': {'session_guid': session}, 'end_sequence': 5000, 'objects': {}, 'meshes': {}, 'materials': {material: {'name': 'Material'}}}
    before = {'inspections': [{'entity_guid': root, 'name': '__BlenderLiveLink_' + session[:8], 'world_matrix': matrix}], 'queried_entities': []}
    def Add(guid, mesh_guid, name, count, kind):
        wire['objects'][guid] = {'guid': guid, 'prototype_guid': mesh_guid, 'name': name, 'visible': True, 'material_guids': [material]}
        wire['meshes'][mesh_guid] = {'kind': kind, 'loop_vertices': count * 3, 'triangles': count, 'used_slots': [0], 'slot_triangles': {'0': count},
            'positions_sha256': hashlib.sha256(np.tile(positions, (count, 1)).tobytes()).hexdigest()}
        streams = {'positions': np.tile(positions, (count, 1)).tobytes(),
            'normals': np.tile(np.asarray([[0, 1, 0]], dtype='<f4'), (count * 3, 1)).tobytes(),
            'tangents': np.tile(np.asarray([[1, 0, 0, -1]], dtype='<f4'), (count * 3, 1)).tobytes(),
            'uv0': np.zeros((count * 3, 2), dtype='<f4').tobytes()}
        fingerprints = {'schema': 1, 'algorithm': 'sha256', 'source': 'wire_payload',
            'streams': {key: {'count': count * 3, 'bytes': len(value), 'sha256': hashlib.sha256(value).hexdigest()}
                        for key, value in streams.items()},
            'submeshes': [{'index_count': count * 3, 'triangle_count': count,
                'ordered_triangle_multiset_sha256': hashlib.sha256(np.arange(count * 3, dtype='<u4').tobytes()).hexdigest()}]}
        wire['meshes'][mesh_guid]['content_fingerprints'] = fingerprints
        object_id = str(1000 + len(before['inspections']))
        before['inspections'].append({'entity_guid': guid, 'name': name, 'world_matrix': matrix, 'parent_guid': root, 'visible': True,
            'mesh_data': {'vertex_count': count * 3, 'triangle_count': count, 'mesh_object_id': object_id,
                'content_fingerprints': dict(copy.deepcopy(fingerprints), source='current_cpu_mesh', mesh_object_id=object_id),
                'material_slots': [{'source_guid': material, 'is_fallback': False}]}})
    Add(direct, direct, 'Direct', 1, 20)
    group = str(uuid.uuid5(uuid.NAMESPACE_URL, session + ':static-merge:' + material + ':1'))
    for index in range(4):
        Add(str(uuid.uuid5(uuid.NAMESPACE_URL, group + ':object:' + str(index))),
            str(uuid.uuid5(uuid.NAMESPACE_URL, group + ':mesh:' + str(index))), 'Particle [Merged Batch ' + str(index) + ']', 1024, 32)
    before['queried_entities'] = [{'entity_guid': row['entity_guid'], 'name': row['name']} for row in before['inspections']]
    results = []
    classified = Classify(reference, wire, before)
    results.append({'case': 'exact_type32_only_exclusions', 'pass': len(classified['excluded_transient_geometry']) == 4 and
        direct not in {row['entity_guid'] for row in classified['excluded_transient_geometry']}})
    def Reject(name, change):
        source, packets, snapshot = copy.deepcopy(reference), copy.deepcopy(wire), copy.deepcopy(before)
        change(source, packets, snapshot)
        try:
            Classify(source, packets, snapshot)
            results.append({'case': name, 'pass': False})
        except ValueError:
            results.append({'case': name, 'pass': True})
    Reject('incomplete_wire_rejected', lambda source, packets, snapshot: packets.pop('end_sequence'))
    Reject('direct_source_cannot_be_excluded_by_type32', lambda source, packets, snapshot: packets['meshes'][direct].update(kind=32))
    Reject('missing_durable_mesh_never_exempted', lambda source, packets, snapshot: snapshot['inspections'][1].pop('mesh_data'))
    Reject('wrong_transient_geometry_rejected', lambda source, packets, snapshot: snapshot['inspections'][2]['mesh_data'].update(vertex_count=1))
    Reject('count_only_actual_never_authorizes_exclusions', lambda source, packets, snapshot:
        snapshot['inspections'][1]['mesh_data'].pop('content_fingerprints'))
    Reject('count_only_wire_never_authorizes_exclusions', lambda source, packets, snapshot:
        packets['meshes'][direct].pop('content_fingerprints'))
    Reject('same_counts_wrong_actual_normals_rejected', lambda source, packets, snapshot:
        snapshot['inspections'][1]['mesh_data']['content_fingerprints']['streams']['normals'].update(sha256='0' * 64))
    Reject('unknown_source_never_exempted', lambda source, packets, snapshot: source.update(unsupported=[{'reason': 'unknown source'}]))
    Reject('uninspected_entity_rejected', lambda source, packets, snapshot: snapshot['inspections'].pop(0))
    Reject('nonmesh_transform_required', lambda source, packets, snapshot: snapshot['inspections'][0].pop('world_matrix'))
    altered = copy.deepcopy(before)
    altered['inspections'][1]['mesh_data']['mesh_guid'] = ''
    classified_empty = Classify(reference, wire, altered)
    results.append({'case': 'empty_durable_mesh_guid_creates_no_exemption', 'pass':
        direct not in {row['entity_guid'] for row in classified_empty['excluded_transient_geometry']}})
    ordinary = copy.deepcopy(wire)
    for value in ordinary['meshes'].values():
        value['kind'] = 24
    results.append({'case': 'ordinary_prototypes_not_exempted', 'pass': not Classify(reference, ordinary, before)['excluded_transient_geometry']})
    reopened = copy.deepcopy(before)
    for row in reopened['inspections']:
        if row.get('mesh_data'):
            mesh = row['mesh_data']
            mesh['mesh_object_id'] = str(int(mesh['mesh_object_id']) + 10000)
            mesh['content_fingerprints']['mesh_object_id'] = mesh['mesh_object_id']
    results.append({'case': 'new_process_object_ids_do_not_change_content', 'pass': CompareMeshContent(before, reopened)['status'] == 'PASS'})
    reopened['inspections'][1]['mesh_data']['content_fingerprints']['streams']['uv0']['sha256'] = '0' * 64
    results.append({'case': 'same_counts_reopened_uv_corruption_fails', 'pass': CompareMeshContent(before, reopened)['status'] == 'FAIL'})
    reopened = copy.deepcopy(before)
    reopened['inspections'][1]['mesh_data']['content_fingerprints']['submeshes'][0]['ordered_triangle_multiset_sha256'] = '0' * 64
    results.append({'case': 'same_counts_reopened_topology_corruption_fails', 'pass': CompareMeshContent(before, reopened)['status'] == 'FAIL'})
    reopened = copy.deepcopy(before)
    transient = [row['entity_guid'] for row in classified['excluded_transient_geometry']]
    for row in reopened['inspections']:
        if row['entity_guid'] in transient:
            row['mesh_data'] = None
    results.append({'case': 'only_classified_transient_content_can_be_absent', 'pass': CompareMeshContent(before, reopened, transient)['status'] == 'PASS'})
    deduplicated = copy.deepcopy(before)
    bindings, objects = [], {}
    for row in deduplicated['inspections']:
        mesh = row.get('mesh_data')
        object_id = mesh['mesh_object_id'] if mesh else None
        bindings.append({'entity_guid': row['entity_guid'], 'mesh_object_id': object_id})
        if mesh:
            objects[object_id] = {'representative_entity_guid': row['entity_guid'], 'content_fingerprints': mesh.pop('content_fingerprints')}
    deduplicated['mesh_content_fingerprints'] = {'schema': 1, 'algorithm': 'sha256', 'source': 'current_cpu_mesh',
        'unique_mesh_count': len(objects), 'entity_mesh_bindings': bindings, 'by_mesh_object_id': objects}
    results.append({'case': 'checkpoint_local_dedup_matches_inline_content', 'pass': CompareMeshContent(before, deduplicated)['status'] == 'PASS'})
    deduplicated['mesh_content_fingerprints']['entity_mesh_bindings'][1]['mesh_object_id'] = '123456789'
    try:
        MeshFingerprints(deduplicated)
        results.append({'case': 'wrong_checkpoint_local_binding_rejected', 'pass': False})
    except ValueError:
        results.append({'case': 'wrong_checkpoint_local_binding_rejected', 'pass': True})
    project = args.output / 'project'
    document = project / 'Assets/BlenderLiveLink/session/Textures/texture.alasset'
    document.parent.mkdir(parents=True)
    source_file = document.with_name('pixels.png')
    source_file.write_bytes(b'opaque-source-bytes')
    doc = {'_header': {'_guid': material, '_asset_type': 'Ailu::Render::Texture2D'}, '_file': source_file.name}
    document.write_text(json.dumps(doc), encoding='utf-8')
    catalog = {'assets': [{'guid': material, 'type': 'Ailu::Render::Texture2D',
        'path': 'project://BlenderLiveLink/session/Textures/texture.alasset'}]}
    (project / 'Library').mkdir()
    (project / 'Library/AssetDatabase.json').write_text(json.dumps(catalog), encoding='utf-8')
    proof = ResourceProof(project)
    results.append({'case': 'durable_unchanged_resources', 'pass': CheckResources(project, proof)['status'] == 'PASS'})
    source_file.write_bytes(b'changed-source-data')
    results.append({'case': 'durable_source_corruption_fails', 'pass': CheckResources(project, proof)['status'] == 'FAIL'})
    source_file.write_bytes(b'opaque-source-bytes')
    doc['_file'] = 'missing.png'
    document.write_text(json.dumps(doc), encoding='utf-8')
    try:
        CheckResources(project, proof)
        results.append({'case': 'durable_missing_source_fails', 'pass': False})
    except (OSError, ValueError):
        results.append({'case': 'durable_missing_source_fails', 'pass': True})
    report = {'status': 'PASS' if all(row['pass'] for row in results) else 'FAIL', 'evidence': 'Synthetic CPU contract only; native reopen pending',
        'checks': results}
    (args.output / 'summary.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps(report))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
