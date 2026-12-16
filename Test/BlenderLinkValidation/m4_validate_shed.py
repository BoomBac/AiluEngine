"""Independent bpy source facts -> protocol representation -> actual Engine bulk inspection. Streams large recordings."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import struct
import uuid

import numpy as np

kHeader = struct.Struct('<IHHIQ')


def ReadWire(path, sync_index=-1, include_content_fingerprints=False):
    current, last, index = None, None, -1
    with Path(path).open('rb') as stream:
        while header := stream.read(kHeader.size):
            if len(header) != kHeader.size:
                raise ValueError('Truncated protocol header')
            magic, version, kind, size, sequence = kHeader.unpack(header)
            if magic != 0x4B4C4C41 or version != 1 or size > 256 * 1024 * 1024:
                raise ValueError('Invalid protocol header')
            payload = stream.read(size)
            if len(payload) != size:
                raise ValueError('Truncated protocol payload')
            if kind == 10:
                index += 1
                current = {'begin': json.loads(payload), 'objects': {}, 'materials': {}, 'meshes': {}, 'sync_index': index}
            elif current is not None and (sync_index < 0 or index == sync_index):
                if kind == 11:
                    current['end_sequence'] = sequence
                    last = current
                    current = None
                    if sync_index >= 0:
                        break
                elif kind in (12, 21, 31):
                    value = json.loads(payload)
                    if kind == 12:
                        current['objects'][value['guid']] = value
                    elif kind == 21:
                        current['materials'][value['material_guid']] = value
                    else:
                        for instance in value['instances']:
                            current['objects'][instance['guid']] = dict(instance, prototype_guid=value['prototype_guid'])
                elif kind in (20, 24, 32):
                    guid = payload[:36].decode('ascii')
                    if len(payload) < 76:
                        raise ValueError('Truncated mesh header')
                    vertices, count = struct.unpack_from('<II', payload, 44)
                    offset = 76 + vertices * 48
                    if offset > len(payload):
                        raise ValueError('Truncated mesh vertex streams')
                    slot_triangles, topology = {}, []
                    for _ in range(count):
                        if offset + 8 > len(payload):
                            raise ValueError('Truncated mesh submesh header')
                        slot, indices = struct.unpack_from('<II', payload, offset)
                        if indices % 3 or offset + 8 + indices * 4 > len(payload) or str(slot) in slot_triangles:
                            raise ValueError('Malformed mesh submesh')
                        slot_triangles[str(slot)] = indices // 3
                        if include_content_fingerprints:
                            triangles = np.frombuffer(payload, dtype='<u4', count=indices, offset=offset + 8).reshape(-1, 3)
                            if indices and int(triangles.max()) >= vertices:
                                raise ValueError('Mesh index outside vertex stream')
                            order = np.lexsort((triangles[:, 2], triangles[:, 1], triangles[:, 0]))
                            ordered = triangles[order].astype('<u4', copy=False).tobytes()
                            topology.append({'index_count': indices, 'triangle_count': indices // 3,
                                             'ordered_triangle_multiset_sha256': hashlib.sha256(ordered).hexdigest()})
                        offset += 8 + indices * 4
                    if offset != len(payload):
                        raise ValueError('Malformed mesh payload size')
                    current['meshes'][guid] = {'kind': kind, 'loop_vertices': vertices, 'triangles': sum(slot_triangles.values()),
                        'used_slots': sorted(map(int, slot_triangles)), 'slot_triangles': slot_triangles, 'payload_bytes': len(payload),
                        'positions_sha256': hashlib.sha256(memoryview(payload)[76:76 + vertices * 12]).hexdigest()}
                    if include_content_fingerprints:
                        streams, start = {}, 76
                        for name, width in (('positions', 12), ('normals', 12), ('tangents', 16), ('uv0', 8)):
                            size = vertices * width
                            streams[name] = {'count': vertices, 'bytes': size,
                                             'sha256': hashlib.sha256(memoryview(payload)[start:start + size]).hexdigest()}
                            start += size
                        current['meshes'][guid]['content_fingerprints'] = {
                            'schema': 1, 'algorithm': 'sha256', 'source': 'wire_payload', 'streams': streams, 'submeshes': topology}

    if last is None:
        raise ValueError('No complete requested FullSync in recording')
    return last


def Validate(reference, wire, snapshot=None):
    checks, failures, unsupported = [], [], list(reference.get('unsupported', []))
    inspect_engine = snapshot is not None
    actual = {item['entity_guid']: item for item in (snapshot or {}).get('inspections', [])}
    expected = {}
    merged_position_hashes = {}
    resolved_materials = {}
    def Check(subject, field, wanted, value):
        result = {'subject': subject, 'field': field, 'expected': wanted, 'actual': value}
        (checks if wanted == value else failures).append(result)
    def Matrix(subject, wanted, value):
        if value is None:
            unsupported.append({'subject': subject, 'reason': 'Actual Engine world_matrix unavailable'})
            return
        left, right = np.asarray(wanted), np.asarray(value)
        difference = float(np.max(np.abs(left - right))) if left.shape == right.shape == (4, 4) and np.isfinite(right).all() else None
        Check(subject, 'engine.world_matrix_max_abs_le_1e-4', True, difference is not None and difference <= 1e-4)
    if inspect_engine:
        Check('engine', 'unique_inspection_entity_ids', len((snapshot or {}).get('inspections', [])), len(actual))
    fingerprint_table = (snapshot or {}).get('mesh_content_fingerprints')
    fingerprint_bindings = defaultdict(list)
    fingerprint_objects, validated_fingerprint_entities, observed_fingerprint_objects = {}, [], {}
    if fingerprint_table is not None:
        Check('engine', 'fingerprint_table.object', True, isinstance(fingerprint_table, dict))
        if isinstance(fingerprint_table, dict):
            for key, wanted in (('schema', 1), ('algorithm', 'sha256'), ('source', 'current_cpu_mesh')):
                Check('engine', 'fingerprint_table.' + key, wanted, fingerprint_table.get(key))
            Check('engine', 'fingerprint_table.schema_is_integer', True, type(fingerprint_table.get('schema')) is int)
            bindings = fingerprint_table.get('entity_mesh_bindings')
            Check('engine', 'fingerprint_table.bindings_array', True, isinstance(bindings, list))
            for binding in bindings if isinstance(bindings, list) else []:
                if isinstance(binding, dict) and isinstance(binding.get('entity_guid'), str):
                    fingerprint_bindings[binding['entity_guid']].append(binding)
                else:
                    Check('engine', 'fingerprint_table.binding_object', True, False)
            for entity_guid, rows in fingerprint_bindings.items():
                Check(entity_guid, 'fingerprint_table.unique_binding', 1, len(rows))
            fingerprint_objects = fingerprint_table.get('by_mesh_object_id', {})
            Check('engine', 'fingerprint_table.objects_map', True, isinstance(fingerprint_objects, dict))
            if not isinstance(fingerprint_objects, dict):
                fingerprint_objects = {}
            Check('engine', 'fingerprint_table.unique_mesh_count', len(fingerprint_objects), fingerprint_table.get('unique_mesh_count'))

    def ContentFingerprints(subject, guid, imported):
        inline = imported.get('content_fingerprints')
        if fingerprint_table is None:
            return inline
        bindings = fingerprint_bindings.get(guid, [])
        if not bindings:
            unsupported.append({'subject': subject, 'reason': 'Actual mesh fingerprint entity binding missing; counts are insufficient'})
            return None
        if len(bindings) != 1:
            return None
        object_id = bindings[0].get('mesh_object_id')
        Check(subject, 'engine.fingerprint.binding_matches_inspected_object', imported.get('mesh_object_id'), object_id)
        entry = fingerprint_objects.get(object_id) if isinstance(object_id, str) else None
        if not isinstance(entry, dict):
            unsupported.append({'subject': subject, 'reason': 'Actual mesh fingerprint object entry missing; counts are insufficient'})
            return None
        result = entry.get('content_fingerprints')
        representative = entry.get('representative_entity_guid')
        representative_bindings = fingerprint_bindings.get(representative, [])
        Check(subject, 'engine.fingerprint.representative_binding', True,
              len(representative_bindings) == 1 and representative_bindings[0].get('mesh_object_id') == object_id
              and actual.get(representative, {}).get('mesh_data', {}).get('mesh_object_id') == object_id)
        Check(subject, 'engine.fingerprint.entry_matches_object_id', object_id,
              result.get('mesh_object_id') if isinstance(result, dict) else None)
        if inline is not None:
            Check(subject, 'engine.fingerprint.inline_matches_table', inline, result)
        return result

    def MeshContent(subject, guid, mesh, imported):
        wanted, value = mesh.get('content_fingerprints'), ContentFingerprints(subject, guid, imported)
        if not isinstance(wanted, dict) or not isinstance(value, dict):
            unsupported.append({'subject': subject,
                                'reason': 'Wire/current CPU mesh content fingerprints unavailable; count-only checks cannot establish content parity',
                                'wire_available': isinstance(wanted, dict), 'actual_available': isinstance(value, dict)})
            return
        for key, expected_value in (('schema', 1), ('algorithm', 'sha256'), ('source', 'current_cpu_mesh')):
            Check(subject, 'engine.fingerprint.' + key, expected_value, value.get(key))
        Check(subject, 'engine.fingerprint.schema_is_integer', True, type(value.get('schema')) is int)
        object_id = value.get('mesh_object_id')
        Check(subject, 'engine.fingerprint.decimal_object_id', True,
              isinstance(object_id, str) and object_id.isascii() and object_id.isdecimal())
        if imported.get('mesh_object_id') is not None:
            Check(subject, 'engine.fingerprint.object_id', imported['mesh_object_id'], object_id)
        streams = value.get('streams', {})
        Check(subject, 'engine.fingerprint.four_streams', sorted(wanted['streams']), sorted(streams) if isinstance(streams, dict) else None)
        for name, expected_stream in wanted['streams'].items():
            stream = streams.get(name, {}) if isinstance(streams, dict) else {}
            for field in ('count', 'bytes', 'sha256'):
                Check(subject, 'engine.fingerprint.' + name + '.' + field, expected_stream[field],
                      stream.get(field) if isinstance(stream, dict) else None)
                if field in ('count', 'bytes'):
                    Check(subject, 'engine.fingerprint.' + name + '.' + field + '_is_integer', True,
                          isinstance(stream, dict) and type(stream.get(field)) is int)
        submeshes = value.get('submeshes')
        Check(subject, 'engine.fingerprint.submesh_count', len(wanted['submeshes']), len(submeshes) if isinstance(submeshes, list) else None)
        for ordinal, expected_submesh in enumerate(wanted['submeshes']):
            submesh = submeshes[ordinal] if isinstance(submeshes, list) and ordinal < len(submeshes) else {}
            for field in ('index_count', 'triangle_count', 'ordered_triangle_multiset_sha256'):
                Check(subject, f'engine.fingerprint.submesh[{ordinal}].' + field, expected_submesh[field],
                      submesh.get(field) if isinstance(submesh, dict) else None)
                if field in ('index_count', 'triangle_count'):
                    Check(subject, f'engine.fingerprint.submesh[{ordinal}].' + field + '_is_integer', True,
                          isinstance(submesh, dict) and type(submesh.get(field)) is int)
        if isinstance(object_id, str) and object_id.isascii() and object_id.isdecimal():
            content = {'streams': streams, 'submeshes': submeshes}
            if object_id in observed_fingerprint_objects:
                Check(subject, 'engine.fingerprint.shared_object_content_consistent', observed_fingerprint_objects[object_id], content)
            else:
                observed_fingerprint_objects[object_id] = content
        validated_fingerprint_entities.append({'entity_guid': guid, 'wire_mesh_guid': mesh.get('wire_guid'), 'mesh_object_id': object_id})

    Check('source', 'readonly_restoration', True, reference.get('source_restored'))
    if reference.get('status') != 'CAPTURED':
        unsupported.append({'reason': 'Independent source capture is not complete', 'status': reference.get('status')})
    Check('source', 'source_session', reference['session_guid'], wire['begin'].get('session_guid'))
    if reference.get('missing_source_guids'):
        unsupported.append({'reason': 'Reference has missing source GUID associations', 'count': len(reference['missing_source_guids'])})

    def Materials(owner, shape):
        key = (owner['guid'], bool(owner.get('generated_component')), tuple((item['source_guid'], item['name']) if item else None for item in shape['materials']))
        if key in resolved_materials:
            return resolved_materials[key]
        result = []
        for material in shape['materials']:
            if material is None:
                result.append('')
                continue
            base = material['source_guid']
            if not base:
                unsupported.append({'subject': material['source_key'], 'reason': 'Source material GUID missing'})
                result.append('')
                continue
            candidate = ''
            if not owner.get('generated_component'):
                if owner.get('object_identity_bake'):
                    identity = owner.get('source_guid', owner['guid'])
                elif owner.get('data_guid'):
                    slots = ':'.join(item['source_guid'] if item else '' for item in shape['materials'])
                    identity = owner['data_guid'] + ':' + owner['data_name'] + ':' + slots + ':' + owner['scale_tuple']
                else:
                    identity = ''
                if identity:
                    derived = str(uuid.uuid5(uuid.NAMESPACE_URL, identity + ':' + base))
                    if wire['materials'].get(derived, {}).get('name', '').startswith(material['name'] + '@'):
                        candidate = derived
            if not candidate and wire['materials'].get(base, {}).get('name') == material['name']:
                candidate = base
            Check(owner['name'], 'source_material_published:' + material['name'], True, bool(candidate))
            result.append(candidate)
        resolved_materials[key] = result
        return result

    for source in reference['objects']:
        if not source['guid']:
            continue
        row = dict(source)
        if row['geometry']:
            row['material_guids'] = Materials(row, row['geometry'])
        expected[row['guid']] = row
    instances = reference['instances']
    use_merge = len(instances) >= 4096
    groups = defaultdict(list)
    regular_count = 0
    for instance in instances:
        prototype = reference['prototypes'][instance['prototype_key']]
        shape = prototype['geometry']
        material_guids = Materials(prototype, shape)
        if use_merge and shape['loop_vertices'] <= 200000 and shape['triangles'] <= 400000:
            groups[(tuple(material_guids), bool(instance['visible']))].append(instance)
        else:
            regular_count += 1
            expected[instance['guid']] = dict(instance, geometry=shape, material_guids=material_guids, parent_guid='',
                                              prototype_guid=prototype['guid'])
    for (material_guids, visible), members in groups.items():
        group_guid = str(uuid.uuid5(uuid.NAMESPACE_URL, reference['session_guid'] + ':static-merge:' + ','.join(material_guids) + ':' + str(int(visible))))
        chunks, chunk, vertices, triangles = [], [], 0, 0
        for instance in sorted(members, key=lambda row: row['guid']):
            shape = reference['prototypes'][instance['prototype_key']]['geometry']
            if chunk and (vertices + shape['loop_vertices'] > 200000 or triangles + shape['triangles'] > 400000 or len(chunk) >= 1024):
                chunks.append(chunk)
                chunk, vertices, triangles = [], 0, 0
            chunk.append(instance)
            vertices += shape['loop_vertices']
            triangles += shape['triangles']
        if chunk:
            chunks.append(chunk)
        for index, chunk in enumerate(chunks):
            guid = str(uuid.uuid5(uuid.NAMESPACE_URL, group_guid + ':object:' + str(index)))
            mesh_guid = str(uuid.uuid5(uuid.NAMESPACE_URL, group_guid + ':mesh:' + str(index)))
            digest, slots = hashlib.sha256(), Counter()
            vertices, triangles = 0, 0
            for instance in chunk:
                shape = reference['prototypes'][instance['prototype_key']]['geometry']
                local = np.asarray(shape['blender_loop_positions'], dtype=np.float32)
                local = np.column_stack((local[:, 0], local[:, 2], -local[:, 1]))
                matrix = np.asarray(instance['world_matrix'], dtype=np.float64)
                transformed = local @ matrix[:3, :3] + matrix[3, :3]
                digest.update(transformed.astype('<f4').tobytes())
                vertices += shape['loop_vertices']
                triangles += shape['triangles']
                slots.update(shape['slot_triangles'])
            first = reference['prototypes'][chunk[0]['prototype_key']]
            geometry = {'loop_vertices': vertices, 'triangles': triangles, 'used_slots': sorted(map(int, slots)),
                        'slot_triangles': dict(slots), 'materials': first['geometry']['materials']}
            expected[guid] = {'guid': guid, 'name': first['name'] + ' [Merged Batch ' + str(index) + ']', 'visible': visible,
                'world_matrix': np.eye(4).tolist(), 'parent_guid': '', 'geometry': geometry, 'material_guids': list(material_guids),
                'prototype_guid': mesh_guid, 'merged_source_instances': len(chunk)}
            merged_position_hashes[mesh_guid] = digest.hexdigest()
    source_ids = set(expected)
    queried = {item['entity_guid']: item for item in (snapshot or {}).get('queried_entities', [])}
    roots = {guid for guid, row in (queried | actual).items() if row.get('name') == '__BlenderLiveLink_' + reference['session_guid'][:8]}
    if inspect_engine:
        Check('engine', 'one_source_root', 1, len(roots))
    def LogicalParent(row):
        parent, seen = row.get('parent_guid', ''), set()
        while parent and parent not in source_ids and parent not in roots:
            if parent in seen:
                return 'CYCLIC_PARENT'
            seen.add(parent)
            helper = actual.get(parent)
            if helper is None:
                return None
            if not helper.get('name', '').startswith('__AiluAffine_'):
                return parent
            parent = helper.get('parent_guid', '')
        return '' if parent in roots else parent
    for guid, source in expected.items():
        obj = wire['objects'].get(guid)
        Check(source['name'], 'wire.object_present', True, obj is not None)
        if obj is None:
            continue
        Check(source['name'], 'wire.name', source['name'], obj.get('name'))
        Check(source['name'], 'wire.visible', source['visible'], obj.get('visible'))
        current = actual.get(guid)
        if inspect_engine:
            if current is None and guid in queried:
                unsupported.append({'subject': source['name'], 'reason': 'Source entity exists but was not independently inspected'})
            else:
                Check(source['name'], 'engine.entity_present', True, current is not None)
            if current is not None:
                Check(source['name'], 'engine.name', source['name'], current.get('name'))
                Check(source['name'], 'engine.visible', source['visible'], current.get('visible'))
                Matrix(source['name'], source['world_matrix'], current.get('world_matrix'))
                parent = LogicalParent(current)
                if parent is None:
                    unsupported.append({'subject': source['name'], 'reason': 'Parent/helper omitted from Engine snapshot'})
                else:
                    Check(source['name'], 'engine.logical_parent', source['parent_guid'], parent)
        geometry = source.get('geometry')
        if not geometry:
            continue
        mesh_guid = source.get('prototype_guid', guid)
        mesh = wire['meshes'].get(mesh_guid)
        Check(source['name'], 'wire.mesh_present', True, mesh is not None)
        if mesh is None:
            continue
        for field in ('loop_vertices', 'triangles', 'used_slots', 'slot_triangles'):
            Check(source['name'], 'wire.' + field, geometry[field], mesh[field])
        position_hash = merged_position_hashes.get(mesh_guid, geometry.get('positions_sha256'))
        Check(source['name'], 'wire.source_positions_sha256', position_hash, mesh['positions_sha256'])
        Check(source['name'], 'wire.material_table', source['material_guids'], obj.get('material_guids'))
        if not inspect_engine or current is None:
            continue
        imported = current.get('mesh_data')
        Check(source['name'], 'engine.mesh_present', True, isinstance(imported, dict))
        if not isinstance(imported, dict):
            continue
        MeshContent(source['name'], guid, dict(mesh, wire_guid=mesh_guid), imported)
        Check(source['name'], 'engine.vertex_count', geometry['loop_vertices'], imported.get('vertex_count'))
        Check(source['name'], 'engine.triangle_count', geometry['triangles'], imported.get('triangle_count'))
        bindings = imported.get('material_slots', [])
        Check(source['name'], 'engine.submesh_material_count', len(geometry['used_slots']), len(bindings))
        for ordinal, slot in enumerate(geometry['used_slots']):
            material = geometry['materials'][slot] if slot < len(geometry['materials']) else None
            if material is None:
                continue
            binding = bindings[ordinal] if ordinal < len(bindings) else {}
            Check(source['name'], f'engine.material[{slot}].source_guid', source['material_guids'][slot], binding.get('source_guid'))
            Check(source['name'], f'engine.material[{slot}].unexpected_checker', False, binding.get('is_fallback'))
            published = wire['materials'].get(source['material_guids'][slot], {})
            for field in ('base_color_uv_transform', 'normal_uv_transform', 'roughness_uv_transform', 'metallic_uv_transform', 'emission_uv_transform'):
                if field not in published:
                    continue
                wanted, value = np.asarray(published[field]), np.asarray(binding.get(field))
                matches = wanted.shape == value.shape == (4,) and np.isfinite(value).all() and np.allclose(wanted, value, rtol=1e-6, atol=1e-7)
                Check(source['name'], f'engine.material[{slot}].' + field, True, bool(matches))
    legal_helpers = {str(uuid.uuid5(uuid.NAMESPACE_URL, guid + ':affine-parent')) for guid in expected}
    Check('wire', 'no_unaccounted_entities', [], sorted(set(wire['objects']) - set(expected) - legal_helpers))
    return {'status': 'FAIL' if failures else 'INCONCLUSIVE' if unsupported else 'PASS', 'check_count': len(checks),
        'evidence_level': 'source_wire_engine' if inspect_engine else 'source_wire_only',
        'failure_count': len(failures), 'checks': checks, 'failures': failures, 'unsupported': unsupported,
        'mesh_content': {'required': inspect_engine, 'entity_mappings': validated_fingerprint_entities,
                         'contract': 'Four raw float streams and ordered triangle multisets; missing summaries never fall back to counts'},
        'representation': {'source_objects': len(reference['objects']), 'source_instances': len(instances),
            'regular_instances': regular_count, 'merged_batches': len(merged_position_hashes), 'expected_engine_entities': len(expected)},
        'limits': ['Source counts/material names/visibility/world matrices/positions come from independent bpy evaluation.',
            'Published derived material IDs associate the source material with transport resources; complete shader/bake-pixel parity is separate.',
            'Viewport/camera-ray visibility is checked. Offline-render hide_render flags and original baked UV layout are not equivalent contracts.',
            'Fresh isolated project identity association assumes no pre-existing Engine GUID collision.',
            'Source-to-wire independently checks positions; other vertex streams and triangle multiplicity/winding are strict wire-to-current-CPU checks.',
            'Historical count-only Engine reports are not retroactively upgraded to full mesh content parity.']}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('reference', 'packets', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--snapshot', type=Path)
    parser.add_argument('--sync-index', type=int, default=-1)
    args = parser.parse_args()
    reference = json.loads(args.reference.read_text(encoding='utf-8'))
    snapshot = json.loads(args.snapshot.read_text(encoding='utf-8')) if args.snapshot else None
    report = Validate(reference, ReadWire(args.packets, args.sync_index, include_content_fingerprints=snapshot is not None), snapshot)
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ('checks', 'failures', 'unsupported')}))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
