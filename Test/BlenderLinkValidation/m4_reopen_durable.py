"""Explicit durable-only reopen classification. A verified type32 source representation is the sole geometry exclusion authority."""
import json
from pathlib import Path
import re
import uuid

from m4_texture_duplicates import HashFile, Resolve
from m4_validate_shed import Validate


def MeshFingerprints(snapshot):
    rows = snapshot.get('inspections', [])
    actual = {row['entity_guid']: row for row in rows}
    if len(actual) != len(rows):
        raise ValueError('Duplicate inspected entity GUIDs in mesh fingerprint snapshot')
    table = snapshot.get('mesh_content_fingerprints')
    bindings, objects = {}, {}
    if table is not None:
        if not isinstance(table, dict) or type(table.get('schema')) is not int or any(table.get(key) != value for key, value in
                (('schema', 1), ('algorithm', 'sha256'), ('source', 'current_cpu_mesh'))):
            raise ValueError('Invalid current CPU mesh fingerprint table')
        objects = table.get('by_mesh_object_id', {})
        if not isinstance(objects, dict) or table.get('unique_mesh_count') != len(objects):
            raise ValueError('Invalid mesh fingerprint object table')
        for binding in table.get('entity_mesh_bindings', []):
            guid = binding.get('entity_guid')
            if guid not in actual or guid in bindings:
                raise ValueError('Unknown or duplicate mesh fingerprint entity binding')
            bindings[guid] = binding.get('mesh_object_id')
        if set(bindings) != set(actual):
            raise ValueError('Mesh fingerprint table must cover every inspected entity')
    result = {}
    for guid, row in actual.items():
        mesh = row.get('mesh_data')
        if not isinstance(mesh, dict):
            continue
        object_id = mesh.get('mesh_object_id')
        if not isinstance(object_id, str) or re.fullmatch(r'(0|[1-9][0-9]*)', object_id) is None:
            raise ValueError('Missing process-local MeshObjectID: ' + guid)
        fingerprint = mesh.get('content_fingerprints')
        if table is not None:
            if bindings.get(guid) != object_id:
                raise ValueError('Mesh fingerprint binding differs from actual object: ' + guid)
            entry = objects.get(object_id, {})
            representative = entry.get('representative_entity_guid')
            if bindings.get(representative) != object_id or actual.get(representative, {}).get('mesh_data', {}).get('mesh_object_id') != object_id:
                raise ValueError('Mesh fingerprint representative is not an actual local owner: ' + guid)
            value = entry.get('content_fingerprints')
            if fingerprint is not None and fingerprint != value:
                raise ValueError('Inline mesh fingerprint disagrees with local object table: ' + guid)
            fingerprint = value
        if not isinstance(fingerprint, dict) or type(fingerprint.get('schema')) is not int or any(fingerprint.get(key) != value for key, value in
                (('schema', 1), ('algorithm', 'sha256'), ('source', 'current_cpu_mesh'), ('mesh_object_id', object_id))):
            raise ValueError('Required current CPU mesh content fingerprint unavailable: ' + guid)
        streams, submeshes = fingerprint.get('streams'), fingerprint.get('submeshes')
        widths = {'positions': 12, 'normals': 12, 'tangents': 16, 'uv0': 8}
        if not isinstance(streams, dict) or set(streams) != set(widths) or not isinstance(submeshes, list):
            raise ValueError('Invalid mesh fingerprint stream/submesh layout: ' + guid)
        for name, width in widths.items():
            stream = streams[name]
            if not isinstance(stream, dict) or type(stream.get('count')) is not int or stream['count'] < 0 or stream['count'] != mesh.get('vertex_count') or \
                    type(stream.get('bytes')) is not int or stream['bytes'] != stream['count'] * width or \
                    re.fullmatch(r'[0-9a-f]{64}', str(stream.get('sha256'))) is None:
                raise ValueError('Invalid mesh stream fingerprint: ' + guid + ':' + name)
        for submesh in submeshes:
            if not isinstance(submesh, dict) or type(submesh.get('index_count')) is not int or submesh['index_count'] < 0 or \
                    submesh['index_count'] % 3 or type(submesh.get('triangle_count')) is not int or \
                    submesh['triangle_count'] != submesh['index_count'] // 3 or \
                    re.fullmatch(r'[0-9a-f]{64}', str(submesh.get('ordered_triangle_multiset_sha256'))) is None:
                raise ValueError('Invalid winding-preserving topology fingerprint: ' + guid)
        if sum(item['triangle_count'] for item in submeshes) != mesh.get('triangle_count') or \
                ('submesh_count' in mesh and len(submeshes) != mesh['submesh_count']):
            raise ValueError('Mesh fingerprint topology differs from actual summary: ' + guid)
        result[guid] = {'mesh_object_id': object_id, 'streams': streams, 'submeshes': submeshes}
    return result


def CompareMeshContent(before, after, excluded=()):
    expected, current = MeshFingerprints(before), MeshFingerprints(after)
    excluded = set(excluded)
    checks = []
    for guid, fingerprint in expected.items():
        if guid in excluded:
            continue
        value = current.get(guid)
        checks.append({'entity_guid': guid, 'pass': value is not None and all(value[key] == fingerprint[key] for key in ('streams', 'submeshes')),
            'before_mesh_object_id': fingerprint['mesh_object_id'], 'after_mesh_object_id': value.get('mesh_object_id') if value else None})
    return {'status': 'PASS' if all(row['pass'] for row in checks) else 'FAIL', 'checks': checks,
        'scope': 'Entity-GUID join across processes; four CPU streams and winding-preserving triangle multisets. ObjectIDs are joined only within each snapshot.',
        'excluded_transient_geometry': sorted(excluded), 'gpu_readback': False}


def Classify(reference, wire, before):
    if not isinstance(wire.get('end_sequence'), int):
        raise ValueError('Durable-only classification requires a complete benchmark FullSync End')
    validation = Validate(reference, wire, before)
    if validation['status'] != 'PASS' or validation['evidence_level'] != 'source_wire_engine':
        raise ValueError('Durable-only classification requires a complete independent source/wire/actual Engine PASS')
    MeshFingerprints(before)
    actual = {row['entity_guid']: row for row in before['inspections']}
    queried = {row['entity_guid'] for row in before['queried_entities']}
    if set(actual) != queried:
        raise ValueError('Durable-only reopen requires every baseline entity inspected; no entity/hierarchy exemptions')
    for row in actual.values():
        matrix = row.get('world_matrix')
        if not isinstance(matrix, list) or len(matrix) != 4 or any(not isinstance(line, list) or len(line) != 4 for line in matrix):
            raise ValueError('Every baseline entity must expose its world matrix')
    excluded = []
    source_entity_guids = {row['guid'] for row in reference['objects']} | {row['guid'] for row in reference['instances']}
    for guid, obj in wire['objects'].items():
        prototype = obj.get('prototype_guid')
        mesh = wire['meshes'].get(prototype)
        if not mesh or mesh['kind'] != 32:
            continue
        if guid in source_entity_guids:
            raise ValueError('A direct or ordinary source instance can never be classified as excluded merged geometry: ' + guid)
        match = re.search(r' \[Merged Batch (\d+)\]$', obj.get('name', ''))
        if match is None:
            raise ValueError('Transient packet does not have a validated source static-merge representation')
        group = str(uuid.uuid5(uuid.NAMESPACE_URL, reference['session_guid'] + ':static-merge:' +
            ','.join(obj['material_guids']) + ':' + str(int(obj['visible']))))
        index = match.group(1)
        if guid != str(uuid.uuid5(uuid.NAMESPACE_URL, group + ':object:' + index)) or \
                prototype != str(uuid.uuid5(uuid.NAMESPACE_URL, group + ':mesh:' + index)):
            raise ValueError('Transient packet GUIDs disagree with the independently validated source static-merge identity')
        current = actual.get(guid)
        if current is None or not current.get('mesh_data') or current.get('name') != obj.get('name'):
            raise ValueError('Transient classification lacks the verified pre-reopen actual geometry association: ' + guid)
        excluded.append({'entity_guid': guid, 'name': obj['name'], 'prototype_guid': prototype, 'wire_kind': 32,
            'loop_vertices': mesh['loop_vertices'], 'triangles': mesh['triangles'],
            'reason': 'Complete benchmark wire MeshStaticBatchUpsert(type32) maps to UpsertMesh(..., transient=true); '
                'independent source/wire/actual Engine validation passed. Only its reopened geometry/material slots are excluded; '
                'entity membership, name, hierarchy, world transform and visibility remain mandatory.'})
    return {'schema_version': 1, 'mode': 'durable_only_explicit_opt_in', 'status': 'CLASSIFIED',
        'full_scene_offline_geometry': 'UNSUPPORTED', 'source_session_guid': reference['session_guid'],
        'excluded_transient_geometry': excluded, 'baseline_entity_count': len(actual),
        'source_validation': {'status': validation['status'], 'evidence_level': validation['evidence_level'],
            'check_count': validation['check_count'], 'representation': validation['representation']},
        'limits': ['A PASS applies only to the declared durable geometry/resources and all entity state; never whole-scene offline geometry.',
            'No missing mesh, empty mesh_guid, missing resource or failed source oracle can create an exemption.',
            'Live-session all-geometry acceptance is required separately. Full-scene offline image parity remains INCONCLUSIVE.']}


def ResourceProof(project):
    project = Path(project)
    if project.is_file():
        project = project.parent
    assets = project / 'Assets'
    index = json.loads((project / 'Library/AssetDatabase.json').read_text(encoding='utf-8'))['assets']
    files, documents = {}, []
    for row in index:
        if not row['path'].startswith('project://BlenderLiveLink/'):
            continue
        document_path = assets / row['path'][len('project://'):]
        document = json.loads(document_path.read_text(encoding='utf-8'))
        if document['_header']['_guid'] != row['guid'] or document['_header']['_asset_type'] != row['type']:
            raise ValueError('Durable catalog/document identity mismatch: ' + row['path'])
        files[str(document_path)] = {'path': str(document_path), 'sha256': HashFile(document_path), 'role': 'durable_document'}
        if document.get('_file'):
            source = Resolve(document_path, document['_file'], assets)
            files[str(source)] = {'path': str(source), 'sha256': HashFile(source), 'role': 'durable_source'}
        documents.append({'guid': row['guid'], 'uri': row['path'], 'type': row['type']})
    return {'documents': documents, 'files': list(files.values())}


def CheckResources(project, proof):
    current = ResourceProof(project)
    old_documents = {row['guid']: row for row in proof['documents']}
    current_documents = {row['guid']: row for row in current['documents']}
    failures = []
    for guid, row in old_documents.items():
        if current_documents.get(guid) != row:
            failures.append({'role': 'durable_catalog_identity', 'expected': row, 'actual': current_documents.get(guid)})
    current_files = {row['path']: row for row in current['files']}
    for row in proof['files']:
        actual = current_files.get(row['path'])
        if actual != row:
            failures.append({'role': 'durable_full_bytes', 'path': row['path'], 'expected': row, 'actual': actual})
    return {'status': 'FAIL' if failures else 'PASS', 'document_count': len(old_documents), 'file_count': len(proof['files']),
        'failures': failures, 'scope': 'All pre-reopen durable BlenderLiveLink catalog identities, document bytes and referenced source bytes'}
