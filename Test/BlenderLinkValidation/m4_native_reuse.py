"""Bounded real-wire reuse/lifecycle assertions inside the existing owned Performance Runner."""
import json
import os
from pathlib import Path
import shutil
import struct
import time
import uuid

import BlenderLinkPerformance as performance
import runner as lifecycle
from m3_native_failures import LastSnapshot, ReadJson, Write


def Run(project, output, port, baseline_packets, owned_editor_pid, *, peer, diagnostics, timeout=60, env=None):
    project, output = Path(project).resolve(), Path(output).resolve()
    if project.is_file():
        project = project.parent
    if lifecycle.RUN_LOCK is None or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()) or output.exists():
        raise ValueError('M4 reuse validation requires the existing lock and a fresh owned F: directory')
    output.mkdir(parents=True)
    timeout = min(float(timeout), 90)
    original = LastSnapshot(Path(baseline_packets))
    sequence = performance.packet_manifest(Path(baseline_packets))['last_sequence']
    entity_lifecycle_enabled = (os.environ if env is None else env).get('AILU_BLENDER_M4_ENTITY_LIFECYCLE') == '1'
    report = {'status': 'INCOMPLETE', 'scope': 'Small real-wire resource lifecycle; separate from performance/visual cohorts.',
              'checks': [], 'steps': [], 'editor_pid': owned_editor_pid, 'owned_observer_pid': None,
              'entity_lifecycle_enabled': entity_lifecycle_enabled,
              'limits': ['Mutations are applied only to disposable copied inputs and project documents.',
                         'Counter assertions are supplemented by actual Engine bindings, mesh arrays and durable source bytes.',
                         'This is not a native Blender dirty-handler test or GPU pixel acceptance.']}
    observer = log = None
    command_index = 0
    original_hash = lifecycle.sha256(Path(baseline_packets))

    def Wait(predicate, label):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            value = predicate()
            if value:
                return value
            if observer is not None and observer.poll() is not None:
                value = predicate()
                if value:
                    return value
                raise RuntimeError('Observer exited during ' + label)
            time.sleep(.025)
        raise TimeoutError(label)

    def Check(name, passed, **evidence):
        report['checks'].append({'name': name, 'pass': bool(passed), **evidence})
        Write(output / 'm4_native_reuse.json', report)
        if not passed:
            raise AssertionError(name)

    def Observe(op='snapshot', asset_guids=None):
        nonlocal command_index
        command_index += 1
        token = f'{command_index:03d}_{op}'
        command = {'token': token, 'op': op}
        if asset_guids is not None:
            command['asset_guids'] = sorted(set(asset_guids))
        Write(output / 'observer_command.json', command)
        ack = Wait(lambda: ReadJson(output / ('observer_ack_' + token + '.json')), 'Observer ' + token)
        if ack.get('token') != token or ack.get('status') != 'PASS':
            raise RuntimeError('Observer rejected command: ' + json.dumps(ack))
        Write(output / ('snapshot_' + token + '.json'), ack['actual'])
        return ack['actual']

    def SceneConsumers(label, asset_guids):
        actual = Observe('residency', asset_guids)
        rows = {row['asset_guid']: row for row in actual['assets']}
        Check(label + '_real_scene_consumer_demand', set(rows) == set(asset_guids) and all(
              row.get('resident') is True and row.get('state') == 'ready' and row.get('evictable') is False
              and row.get('pin_counts', {}).get('consumer', 0) > 0 and row.get('pin_counts', {}).get('explicit_keep', 0) == 0
              for row in rows.values()), actual=actual)
        return rows

    def Send(kind, payload):
        nonlocal sequence
        sequence += 1
        peer.sendall(performance.HEADER.pack(0x4B4C4C41, 1, kind, len(payload), sequence) + payload)

    def Sync(label, snapshot, failed=False, before_end=None):
        run_id = str(uuid.uuid4())
        item = {'name': label, 'run_id': run_id, 'status': 'INCOMPLETE'}
        report['steps'].append(item)
        for kind, payload in snapshot:
            if kind == 11 and before_end is not None:
                def AppliedWithoutEnd():
                    value = ReadJson(Path(diagnostics) / run_id / 'engine_summary.json')
                    return value if value and value.get('run_id') == run_id and value.get('current_sequence') == sequence and (
                        value.get('boundaries', {}).get('begin_applied') is True and value['boundaries'].get('end_applied') is False
                        and value.get('apply_failure_observed') is False) else None
                checkpoint = Wait(AppliedWithoutEnd, 'actual last non-End packet ' + label)
                before_actual = Observe()
                item['before_end_checkpoint'] = {'last_sent_sequence': sequence, 'receipt': checkpoint, 'actual': before_actual}
                before_end(before_actual)
            if kind == 10:
                begin = json.loads(payload)
                begin.update(run_id=run_id, mode='m4_lifecycle_' + label)
                payload = json.dumps(begin, separators=(',', ':')).encode()
            Send(kind, payload)
        def Receipt():
            value = ReadJson(Path(diagnostics) / run_id / 'engine_summary.json')
            return value if value and value.get('run_id') == run_id and value.get('matched_run_id') and (
                value.get('status') == ('failed' if failed else 'completed')) else None
        receipt = Wait(Receipt, 'actual applied receipt ' + label)
        Check(label + '_real_completion', receipt.get('apply_failure_observed') is failed and
              receipt.get('boundaries', {}).get('end_applied') is (not failed))
        item.update(status='PASS', receipt=receipt)
        Write(output / 'm4_native_reuse.json', report)
        return receipt

    def JsonEdit(snapshot, kind, edit):
        result, changed = [], False
        for packet_kind, payload in snapshot:
            if packet_kind == kind and not changed:
                value = json.loads(payload)
                edit(value)
                payload = json.dumps(value, separators=(',', ':')).encode()
                changed = True
            result.append((packet_kind, payload))
        if not changed:
            raise ValueError('Required fixture packet kind is unavailable: ' + str(kind))
        return result

    def Slots(snapshot):
        return {item['entity_guid']: item['mesh_data']['material_slots'] for item in snapshot['inspections']}

    def Shape(snapshot):
        return {item['entity_guid']: {key: item['mesh_data'][key] for key in
                ('vertex_count', 'triangle_count', 'vertices', 'normals', 'tangents', 'uv0', 'submeshes')}
                for item in snapshot['inspections']}

    def Warm(label):
        receipt = Sync(label, fixture)
        phases = receipt['phases']
        Check(label + '_no_expensive_resource_work', all(phases.get(name, {}).get('count', 0) == 0 for name in (
            'texture.load_external', 'mesh.create_from_data', 'mesh.build_derived_data', 'asset.save_candidate', 'asset.save_database')))
        actual = Observe()
        Check(label + '_same_geometry_bindings', Shape(actual) == Shape(baseline) and Slots(actual) == Slots(baseline))
        Check(label + '_no_asset_growth', len(actual['index']['assets']) == len(baseline['index']['assets']))
        return actual

    def EntityLifecycle():
        session_guid = json.loads(fixture[0][1])['session_guid']
        source_objects = [json.loads(payload) for kind, payload in fixture if kind == 12]
        template = next(value for value in source_objects if value.get('object_type') == 'MESH' and len(value.get('material_guids', [])) == 1)
        template_guid = template['guid']
        root_ids = {item['entity_guid'] for item in baseline['queried_entities'] if item.get('name') == '__BlenderLiveLink_' + session_guid[:8]}
        template_row = next(item for item in baseline['inspections'] if item['entity_guid'] == template_guid)
        if (len(Slots(baseline)[template_guid]) != 1 or template_row['parent_guid'] not in root_ids
                or Slots(baseline)[template_guid][0]['source_guid'] != template['material_guids'][0]):
            raise ValueError('Entity lifecycle requires an existing one-slot material binding')
        identities = {name: str(uuid.uuid5(uuid.NAMESPACE_URL, session_guid + ':m4-entity-lifecycle:' + name))
                      for name in ('ordinary', 'prototype', 'instance_a', 'instance_b')}
        positions = [[0.0, 0.0, 0.0], [0.25, 0.0, 0.0], [0.0, 0.25, 0.0]]
        normals, tangents, uv = [[0.0, 0.0, 1.0]] * 3, [[1.0, 0.0, 0.0, 1.0]] * 3, [[0.0, 0.0], [1.0, 0.0], [0.0, 1.0]]
        expected_shape = {'vertex_count': 3, 'triangle_count': 1, 'vertices': positions, 'normals': normals,
                          'tangents': tangents, 'uv0': uv, 'submeshes': [[0, 1, 2]]}

        def MeshPayload(guid):
            header = guid.encode('ascii') + struct.pack('<QII6f', 1, 3, 1, 0.0, 0.0, 0.0, 0.25, 0.25, 0.0)
            arrays = b''.join(struct.pack('<' + 'f' * len(row), *row) for values in (positions, normals, tangents, uv) for row in values)
            return header + arrays + struct.pack('<IIIII', 0, 3, 0, 1, 2)

        objects = {name: {'guid': identities[name], 'name': 'M4EntityLifecycle_' + name, 'parent_guid': '', 'object_type': 'MESH',
                         'position': [float(index + 4), 0.0, 0.0], 'rotation': [0.0, 0.0, 0.0, 1.0], 'scale': [1.0, 1.0, 1.0],
                         'visible': True, 'material_guids': list(template['material_guids'])}
                   for index, name in enumerate(('ordinary', 'instance_a', 'instance_b'))}
        base_ids = {item['entity_guid'] for item in baseline['queried_entities']}
        if base_ids & set(identities.values()):
            raise ValueError('Entity lifecycle identities must be fresh and disjoint from baseline entities')
        base_shapes, base_slots = Shape(baseline), Slots(baseline)
        base_assets = {item['guid'] for item in baseline['index']['assets']}
        base_mesh_guids = {row['mesh_data']['mesh_guid'] for row in baseline['inspections']}
        base_material_guids = {slot['asset_guid'] for slots in base_slots.values() for slot in slots}
        base_consumer_guids = base_mesh_guids | base_material_guids
        base_demand = SceneConsumers('entity_baseline', base_consumer_guids)
        template_material_guid = base_slots[template_guid][0]['asset_guid']
        template_base_consumers = base_demand[template_material_guid]['pin_counts']['consumer']
        expected_assets = None
        shared_mesh_guid = None
        report['entity_lifecycle_expectation'] = {'identities': identities, 'objects': objects, 'mesh_shape': expected_shape,
                                                'baseline_entities': sorted(base_ids), 'baseline_asset_guids': sorted(base_assets)}

        def SnapshotWith(names):
            packets = list(fixture[:-1])
            if 'ordinary' in names:
                packets.extend(((12, json.dumps(objects['ordinary'], separators=(',', ':')).encode()),
                                (20, MeshPayload(identities['ordinary']))))
            instances = [objects[name] for name in ('instance_a', 'instance_b') if name in names]
            if instances:
                packets.extend(((24, MeshPayload(identities['prototype'])), (31, json.dumps(
                    {'prototype_guid': identities['prototype'], 'instances': instances}, separators=(',', ':')).encode())))
            return packets + [fixture[-1]]

        def AssertState(label, actual, names):
            actual_ids = {item['entity_guid'] for item in actual['queried_entities']}
            Check(label + '_exact_entity_membership', actual_ids == base_ids | {identities[name] for name in names}, actual=sorted(actual_ids))
            shapes, slots = Shape(actual), Slots(actual)
            Check(label + '_unrelated_geometry_bindings', all(shapes.get(guid) == value and slots.get(guid) == base_slots[guid]
                  for guid, value in base_shapes.items()))
            inspections = {item['entity_guid']: item for item in actual['inspections']}
            baseline_rows = {item['entity_guid']: item for item in baseline['inspections']}
            Check(label + '_unrelated_registered_mesh_identity', all(
                  inspections[guid]['mesh_data']['mesh_guid'] == row['mesh_data']['mesh_guid'] for guid, row in baseline_rows.items()))
            Check(label + '_unrelated_hierarchy_visibility_transform', all(all(inspections[guid][key] == row[key]
                  for key in ('world_matrix', 'parent_guid', 'visible', 'name')) for guid, row in baseline_rows.items()))
            for name in names:
                guid = identities[name]
                row = inspections.get(guid, {})
                matrix = [[1.0, 0.0, 0.0, 0.0], [0.0, 1.0, 0.0, 0.0], [0.0, 0.0, 1.0, 0.0], objects[name]['position'] + [1.0]]
                Check(label + '_' + name + '_independent_shape_binding_pose', shapes.get(guid) == expected_shape
                      and slots.get(guid) == base_slots[template_guid] and row.get('name') == objects[name]['name']
                      and row.get('visible') is True and row.get('world_matrix') == matrix
                      and row.get('parent_guid') == baseline_rows[template_guid]['parent_guid'])
                if shared_mesh_guid is not None:
                    Check(label + '_' + name + '_same_shared_mesh_asset', row['mesh_data']['mesh_guid'] == shared_mesh_guid)
            if expected_assets is not None:
                Check(label + '_bounded_asset_membership', {item['guid'] for item in actual['index']['assets']} == expected_assets)

        def AssertWork(label, receipt, creates):
            phases, counters = receipt['phases'], receipt['counters']
            Check(label + '_only_expected_geometry_work', phases.get('mesh.create_from_data', {}).get('count', 0) == creates
                  and phases.get('mesh.build_derived_data', {}).get('count', 0) == creates
                  and phases.get('texture.load_external', {}).get('count', 0) == 0
                  and phases.get('asset.save_candidate', {}).get('count', 0) == creates
                  and phases.get('asset.save_database', {}).get('count', 0) == creates)
            Check(label + '_unrelated_resource_hits', counters.get('live_link.material_reuse_hits', 0) >= 2
                  and counters.get('live_link.texture_reuse_hits', 0) > 0)
            queue = receipt.get('queue', {})
            Check(label + '_queue_and_apply_failure_free', queue.get('available') is True and queue.get('overflows') == 0
                  and queue.get('coalesced') == 0 and counters.get('apply_failures', 0) == 0
                  and receipt.get('boundaries', {}).get('begin_applied') is True)

        def AddedConsumers(label):
            rows = SceneConsumers(label, base_consumer_guids | {shared_mesh_guid})
            Check(label + '_actual_material_demand_above_baseline',
                  rows[template_material_guid]['pin_counts']['consumer'] > template_base_consumers)

        def ReleasedAndEvicted(label, mesh_guid):
            actual = Observe('residency', base_consumer_guids | {mesh_guid})
            rows = {row['asset_guid']: row for row in actual['assets']}
            Check(label + '_last_mesh_consumer_released', rows[mesh_guid]['pin_count'] == 0
                  and rows[mesh_guid]['pin_counts']['consumer'] == 0 and rows[mesh_guid]['pin_counts']['explicit_keep'] == 0,
                  actual=actual)
            Check(label + '_material_demand_returns_to_baseline',
                  rows[template_material_guid]['pin_counts']['consumer'] == template_base_consumers)
            def Evicted():
                result = Observe('trim_residency', base_consumer_guids | {mesh_guid})
                current = {row['asset_guid']: row for row in result['assets']}
                if current[mesh_guid]['state'] == 'unloaded' and current[mesh_guid]['resident'] is False:
                    return result
                time.sleep(.1)
                return None
            evicted = Wait(Evicted, 'outside-consumer actual eviction ' + label)
            Check(label + '_outside_consumer_asset_evicts',
                  next(row for row in evicted['assets'] if row['asset_guid'] == mesh_guid)['pin_count'] == 0, actual=evicted)
            SceneConsumers(label + '_unrelated_live_consumers', base_consumer_guids)

        all_names = ('ordinary', 'instance_a', 'instance_b')
        added_fixture = SnapshotWith(all_names)
        receipt = Sync('entity_add', added_fixture)
        added = Observe()
        AssertState('entity_add', added, all_names)
        added_rows = {item['entity_guid']: item for item in added['inspections']}
        shared_guids = {added_rows[identities[name]]['mesh_data']['mesh_guid'] for name in all_names}
        expected_assets = {item['guid'] for item in added['index']['assets']}
        Check('entity_add_one_new_shared_mesh_asset', len(shared_guids) == 1 and '' not in shared_guids
              and expected_assets - base_assets == shared_guids and base_assets <= expected_assets)
        shared_mesh_guid = next(iter(shared_guids))
        AssertWork('entity_add', receipt, 1)
        Check('entity_add_actual_geometry_cache_miss', receipt['counters'].get('live_link.mesh_cache_misses', 0) >= 1)
        AddedConsumers('entity_add')

        receipt = Sync('entity_unchanged_warm', added_fixture)
        AssertState('entity_unchanged_warm', Observe(), all_names)
        AssertWork('entity_unchanged_warm', receipt, 0)
        AddedConsumers('entity_unchanged_warm')
        hold_start = time.monotonic()
        report['entity_lifecycle_grace_probe'] = {'expected_default_grace_seconds': 10, 'required_hold_seconds': 11,
                                                'purpose': 'Exercise actual Scene-owned demand; no test-session pin or budget/grace override.'}
        Write(output / 'm4_native_reuse.json', report)
        while time.monotonic() - hold_start < 11:
            if observer.poll() is not None:
                raise RuntimeError('Observer exited during the actual Scene consumer grace probe')
            time.sleep(.25)
        report['entity_lifecycle_grace_probe']['actual_hold_seconds'] = time.monotonic() - hold_start
        AddedConsumers('entity_after_default_grace')
        AssertState('entity_after_default_grace', Observe(), all_names)

        # Prove explicit OBJECT_DELETE before another Begin/End could hide it by pruning the same unseen entity.
        item = {'name': 'entity_explicit_delete', 'kind': 'OBJECT_DELETE', 'status': 'INCOMPLETE', 'guid': identities['ordinary']}
        report['steps'].append(item)
        Send(13, json.dumps({'guid': identities['ordinary']}, separators=(',', ':')).encode())
        def Deleted():
            actual = Observe()
            return actual if identities['ordinary'] not in {row['entity_guid'] for row in actual['queried_entities']} else None
        actual = Wait(Deleted, 'actual explicit OBJECT_DELETE before next Begin')
        AssertState('entity_explicit_delete', actual, ('instance_a', 'instance_b'))
        AddedConsumers('entity_explicit_delete')
        item.update(status='PASS', applied_sequence=sequence)

        # Existing B's real Scene demand, not its plain Mesh snapshot Ref, must retain the shared Registry asset.
        def BeforePruneEnd(actual):
            AssertState('entity_before_end_no_early_prune', actual, ('instance_a', 'instance_b'))
            AddedConsumers('entity_before_end_no_early_prune')
        receipt = Sync('entity_legal_end_prune', SnapshotWith(('instance_b',)), before_end=BeforePruneEnd)
        AssertState('entity_legal_end_prune', Observe(), ('instance_b',))
        AssertWork('entity_legal_end_prune', receipt, 0)
        AddedConsumers('entity_legal_end_prune')
        receipt = Sync('entity_readd', added_fixture)
        AssertState('entity_readd', Observe(), all_names)
        AssertWork('entity_readd', receipt, 0)
        AddedConsumers('entity_readd')
        receipt = Sync('entity_restore_baseline', fixture)
        restored = Observe()
        AssertState('entity_restore_baseline', restored, ())
        AssertWork('entity_restore_baseline', receipt, 0)
        previous_shared = shared_mesh_guid
        previous_assets = set(expected_assets)
        ReleasedAndEvicted('entity_restore_baseline', previous_shared)

        # A legitimate no-consumer eviction may require one rebuild. An alive stale candidate must not hide the newly valid one.
        shared_mesh_guid = expected_assets = None
        receipt = Sync('entity_evicted_readd', added_fixture)
        actual = Observe()
        AssertState('entity_evicted_readd', actual, all_names)
        actual_rows = {row['entity_guid']: row for row in actual['inspections']}
        shared_guids = {actual_rows[identities[name]]['mesh_data']['mesh_guid'] for name in all_names}
        expected_assets = {row['guid'] for row in actual['index']['assets']}
        Check('entity_evicted_readd_one_canonical_mesh_not_duplicates', len(shared_guids) == 1 and '' not in shared_guids
              and previous_assets <= expected_assets and expected_assets - previous_assets <= shared_guids)
        shared_mesh_guid = next(iter(shared_guids))
        AssertWork('entity_evicted_readd', receipt, 1)
        AddedConsumers('entity_evicted_readd')
        receipt = Sync('entity_evicted_readd_warm', added_fixture)
        AssertState('entity_evicted_readd_warm', Observe(), all_names)
        AssertWork('entity_evicted_readd_warm', receipt, 0)
        receipt = Sync('entity_evicted_restore_baseline', fixture)
        restored = Observe()
        AssertState('entity_evicted_restore_baseline', restored, ())
        AssertWork('entity_evicted_restore_baseline', receipt, 0)
        ReleasedAndEvicted('entity_evicted_restore_baseline', shared_mesh_guid)
        report['entity_lifecycle_restored'] = True
        return restored

    def TextureChain(actual, source_guid, property_name='_NormalTex'):
        slot = next(slot for slots in Slots(actual).values() for slot in slots if slot['source_guid'] == source_guid)
        rows = {row['guid']: row['path'] for row in actual['index']['assets']}
        material_path = project / 'Assets' / rows[slot['asset_guid']].removeprefix('project://')
        material_document = ReadJson(material_path)
        texture_guid = next(item['_texture_guid'] for item in material_document['_texture_properties'] if item['_name'] == property_name)
        texture_path = project / 'Assets' / rows[texture_guid].removeprefix('project://')
        texture_document = ReadJson(texture_path)
        source = texture_document['_file']
        source_path = (project / 'Assets' / source.removeprefix('project://') if source.startswith('project://') else texture_path.parent / source)
        if not source_path.resolve().is_relative_to((project / 'Assets').resolve()):
            raise ValueError('Actual aliased texture source is outside the disposable project')
        return {'material_guid': slot['asset_guid'], 'material_path': str(material_path), 'texture_guid': texture_guid,
                'texture_path': str(texture_path), 'settings': texture_document['_import_setting'], 'source_path': str(source_path),
                'source_sha256': lifecycle.sha256(source_path)}

    def DeltaMaterial(label, value, roughness):
        item = {'name': label, 'kind': 'incremental_single_material', 'status': 'INCOMPLETE', 'material_source_guid': value['material_guid']}
        report['steps'].append(item)
        changed = dict(value, roughness=roughness)
        Send(21, json.dumps(changed, separators=(',', ':')).encode())
        def Applied():
            actual = Observe()
            slots = [slot for values in Slots(actual).values() for slot in values if slot['source_guid'] == changed['material_guid']]
            return actual if slots and all(abs(slot['roughness'] - roughness) < 1e-6 for slot in slots) else None
        actual = Wait(Applied, 'actual single-material delta ' + label)
        item.update(status='PASS', actual=actual)
        Write(output / 'm4_native_reuse.json', report)
        return actual

    try:
        session = ReadJson(project / '.ailu/editor_session.json')
        if not session or session['pid'] != int(owned_editor_pid):
            raise RuntimeError('M4 lifecycle Editor ownership mismatch')
        # All writable inputs belong to this new directory. Never rewrite historical captures or source .blend dependencies.
        inputs = output / 'inputs'
        inputs.mkdir()
        rewritten, paths = [], {}
        for kind, payload in original:
            if kind in (21, 26):
                value = json.loads(payload)
                for key, source in value.items():
                    if key.endswith('_path') and isinstance(source, str) and source:
                        if source not in paths:
                            target = inputs / (str(len(paths)) + Path(source).suffix)
                            shutil.copy2(source, target)
                            paths[source] = str(target)
                        value[key] = paths[source]
                payload = json.dumps(value, separators=(',', ':')).encode()
            rewritten.append((kind, payload))
        fixture = rewritten
        material = next(json.loads(payload) for kind, payload in fixture if kind == 21)
        base_key = next(key for key, value in material.items() if key.endswith('_path') and value and 'base' in key)
        source = Path(material[base_key])
        # A fixed-size, uncompressed PNG provides an independent same-size/same-mtime content mutation.
        from PIL import Image
        Image.new('RGBA', (32, 32), (192, 96, 32, 255)).save(source, format='PNG', compress_level=0)
        original_source = source.read_bytes()
        original_stamp = source.stat()
        log = (output / 'observer.log').open('wb')
        observer = lifecycle.start_hidden(['node', str(Path(__file__).with_suffix('.mjs')), str(project), str(output), str(owned_editor_pid)],
                                          lifecycle.ROOT, log, dict(os.environ if env is None else env))
        report['owned_observer_pid'] = observer.pid
        Wait(lambda: ReadJson(output / 'observer_ready.json'), 'M4 observer ready')
        Sync('fixture_baseline', fixture)
        baseline = Observe()
        Warm('unchanged_full_sync')
        if entity_lifecycle_enabled:
            baseline = EntityLifecycle()

        # A-only deltas are essential: resending B in a FullSync can hide an overwritten shared Texture GUID by reimporting B.
        material_values = [json.loads(payload) for kind, payload in fixture if kind == 21]
        if len(material_values) < 2 or material_values[0]['material_guid'] == material_values[1]['material_guid']:
            raise ValueError('Shared-texture alias fixture requires two independent material identities')
        shared_normal = inputs / 'shared_alias_normal.png'
        Image.new('RGBA', (32, 32), (128, 128, 255, 255)).save(shared_normal, format='PNG', compress_level=0)
        shared_bytes = shared_normal.read_bytes()
        alias_fixture, alias_materials = [], []
        for kind, payload in fixture:
            if kind == 21 and len(alias_materials) < 2:
                value = dict(json.loads(payload), normal_path=str(shared_normal), normal_mode='TANGENT', normal_height_srgb=False)
                alias_materials.append(value)
                payload = json.dumps(value, separators=(',', ':')).encode()
            alias_fixture.append((kind, payload))
        Sync('shared_normal_setup', alias_fixture)
        actual = Observe()
        shared_a, shared_b = (TextureChain(actual, value['material_guid']) for value in alias_materials)
        Check('shared_normal_actual_guid', shared_a['texture_guid'] == shared_b['texture_guid'] and
              shared_a['settings']['_content'] == shared_b['settings']['_content'] == 'kNormal' and
              shared_a['settings']['_is_srgb'] is shared_b['settings']['_is_srgb'] is False, a=shared_a, b=shared_b)
        alias_receipt = Sync('shared_normal_unchanged_warm', alias_fixture)
        Check('shared_normal_warm_no_resource_work', all(alias_receipt['phases'].get(name, {}).get('count', 0) == 0 for name in (
              'texture.load_external', 'mesh.create_from_data', 'mesh.build_derived_data', 'asset.save_candidate', 'asset.save_database')))
        recipe_a = dict(alias_materials[0], normal_mode='OBJECT_BOX_HEIGHT', normal_height_srgb=True,
                        normal_height_provides_color=False, normal_strength=.6, normal_distance=.1, normal_box_blend=.5)
        actual = DeltaMaterial('shared_normal_recipe_a_only', recipe_a, .719123)
        recipe_new_a = TextureChain(actual, alias_materials[0]['material_guid'])
        recipe_old_b = TextureChain(actual, alias_materials[1]['material_guid'])
        Check('shared_normal_recipe_preserves_unmodified_consumer', recipe_new_a['texture_guid'] != shared_b['texture_guid'] and
              recipe_new_a['settings']['_content'] == 'kColor' and recipe_new_a['settings']['_is_srgb'] is True and
              recipe_old_b == shared_b, a=recipe_new_a, old_b=shared_b, actual_b=recipe_old_b)
        Sync('shared_normal_recipe_restore', alias_fixture)
        actual = Observe()
        shared_a, shared_b = (TextureChain(actual, value['material_guid']) for value in alias_materials)
        Image.new('RGBA', (32, 32), (192, 64, 160, 255)).save(shared_normal, format='PNG', compress_level=0)
        actual = DeltaMaterial('shared_normal_content_a_only', alias_materials[0], .628392)
        content_new_a = TextureChain(actual, alias_materials[0]['material_guid'])
        content_old_b = TextureChain(actual, alias_materials[1]['material_guid'])
        Check('shared_normal_content_preserves_unmodified_consumer', content_new_a['texture_guid'] != shared_b['texture_guid'] and
              content_new_a['source_sha256'] == lifecycle.sha256(shared_normal) != shared_b['source_sha256'] and
              content_old_b == shared_b, a=content_new_a, old_b=shared_b, actual_b=content_old_b)
        shared_normal.write_bytes(shared_bytes)
        Sync('shared_normal_content_restore', alias_fixture)
        Sync('shared_normal_fixture_restore', fixture)
        baseline = Observe()

        # Paths remain individually read/leased, but equal encoded content and complete recipes may share one immutable version.
        cross_paths = [inputs / 'cross_path_a.png', inputs / 'cross_path_b.PNG']
        for path in cross_paths:
            path.write_bytes(shared_bytes)
        cross_fixture, cross_materials = [], []
        for kind, payload in fixture:
            if kind == 21 and len(cross_materials) < 2:
                value = dict(json.loads(payload), normal_path=str(cross_paths[len(cross_materials)]),
                             normal_mode='TANGENT', normal_height_srgb=False)
                cross_materials.append(value)
                payload = json.dumps(value, separators=(',', ':')).encode()
            cross_fixture.append((kind, payload))
        Sync('cross_path_same_encoded_setup', cross_fixture)
        actual = Observe()
        cross_a, cross_b = (TextureChain(actual, value['material_guid']) for value in cross_materials)
        Check('cross_path_equal_encoded_content_shares_actual_guid', cross_paths[0] != cross_paths[1] and
              lifecycle.sha256(cross_paths[0]) == lifecycle.sha256(cross_paths[1]) and
              cross_a['texture_guid'] == cross_b['texture_guid'], a=cross_a, b=cross_b)
        cross_stamp = cross_paths[0].stat()
        Image.new('RGBA', (32, 32), (192, 64, 160, 255)).save(cross_paths[0], format='PNG', compress_level=0)
        os.utime(cross_paths[0], ns=(cross_stamp.st_atime_ns, cross_stamp.st_mtime_ns))
        Check('cross_path_rewrite_same_size_mtime', cross_paths[0].stat().st_size == len(shared_bytes) and
              cross_paths[0].stat().st_mtime_ns == cross_stamp.st_mtime_ns and cross_paths[0].read_bytes() != shared_bytes)
        actual = DeltaMaterial('cross_path_content_a_only', cross_materials[0], .537291)
        cross_changed_a, cross_kept_b = (TextureChain(actual, value['material_guid']) for value in cross_materials)
        Check('cross_path_content_preserves_unmodified_consumer', cross_changed_a['texture_guid'] != cross_b['texture_guid'] and
              cross_changed_a['source_sha256'] == lifecycle.sha256(cross_paths[0]) != cross_b['source_sha256'] and
              cross_kept_b == cross_b, a=cross_changed_a, old_b=cross_b, actual_b=cross_kept_b)
        cross_paths[0].write_bytes(shared_bytes)
        os.utime(cross_paths[0], ns=(cross_stamp.st_atime_ns, cross_stamp.st_mtime_ns))
        Sync('cross_path_content_restore', cross_fixture)
        cross_b = TextureChain(Observe(), cross_materials[1]['material_guid'])
        cross_recipe_a = dict(cross_materials[0], normal_mode='OBJECT_BOX_HEIGHT', normal_height_srgb=True,
                              normal_height_provides_color=False, normal_strength=.6, normal_distance=.1, normal_box_blend=.5)
        actual = DeltaMaterial('cross_path_recipe_a_only', cross_recipe_a, .446182)
        cross_changed_a, cross_kept_b = (TextureChain(actual, value['material_guid']) for value in cross_materials)
        Check('cross_path_recipe_preserves_unmodified_consumer', cross_changed_a['texture_guid'] != cross_b['texture_guid'] and
              cross_changed_a['settings']['_content'] == 'kColor' and cross_changed_a['settings']['_is_srgb'] is True and
              cross_kept_b == cross_b, a=cross_changed_a, old_b=cross_b, actual_b=cross_kept_b)
        # JPEG is valid under both supported extensions; do not make an invalid EXR/HDR rename pretend to decode successfully.
        jpeg_a, jpeg_b = inputs / 'decoder_a.jpg', inputs / 'decoder_b.jpeg'
        Image.new('RGB', (32, 32), (128, 128, 255)).save(jpeg_a, format='JPEG')
        jpeg_b.write_bytes(jpeg_a.read_bytes())
        extension_fixture, extension_materials = [], []
        for kind, payload in fixture:
            if kind == 21 and len(extension_materials) < 2:
                value = dict(json.loads(payload), normal_path=str((jpeg_a, jpeg_b)[len(extension_materials)]),
                             normal_mode='TANGENT', normal_height_srgb=False)
                extension_materials.append(value)
                payload = json.dumps(value, separators=(',', ':')).encode()
            extension_fixture.append((kind, payload))
        Sync('cross_path_decoder_extension', extension_fixture)
        actual = Observe()
        extension_a, extension_b = (TextureChain(actual, value['material_guid']) for value in extension_materials)
        Check('different_decoder_extensions_remain_distinct', lifecycle.sha256(jpeg_a) == lifecycle.sha256(jpeg_b) and
              extension_a['texture_guid'] != extension_b['texture_guid'] and
              extension_a['source_sha256'] == extension_b['source_sha256'] == lifecycle.sha256(jpeg_a),
              a=extension_a, b=extension_b)
        Sync('cross_path_fixture_restore', fixture)
        baseline = Observe()

        changed_factor = JsonEdit(fixture, 21, lambda value: value['base_color'].__setitem__(0, .25))
        Sync('material_factor', changed_factor)
        actual = Observe()
        expected_guid = material['material_guid']
        changed_slots = [slot for slots in Slots(actual).values() for slot in slots if slot['source_guid'] == expected_guid]
        Check('factor_reaches_actual_binding', bool(changed_slots) and all(abs(slot['base_color'][0] - .25) < 1e-6 for slot in changed_slots))
        Check('factor_keeps_geometry', Shape(actual) == Shape(baseline))
        Sync('factor_restore', fixture)
        baseline = Observe()

        changed_import = JsonEdit(fixture, 21, lambda value: value.update(normal_mode='OBJECT_BOX_HEIGHT',
            normal_height_srgb=True, normal_height_provides_color=False, normal_strength=.6, normal_distance=.1, normal_box_blend=.5))
        receipt = Sync('normal_recipe_change', changed_import)
        actual = Observe()
        rows = {row['guid']: row['path'] for row in actual['index']['assets']}
        actual_slot = next(slot for slots in Slots(actual).values() for slot in slots if slot['source_guid'] == expected_guid)
        material_path = project / 'Assets' / rows[actual_slot['asset_guid']].removeprefix('project://')
        document = ReadJson(material_path)
        normal_guid = next(item['_texture_guid'] for item in document['_texture_properties'] if item['_name'] == '_NormalTex')
        texture_document = ReadJson(project / 'Assets' / rows[normal_guid].removeprefix('project://'))
        Check('normal_recipe_affects_only_one_decode', receipt['phases'].get('texture.load_external', {}).get('count', 0) == 1)
        Check('normal_recipe_durable_settings', texture_document['_import_setting']['_is_srgb'] is True and
              texture_document['_import_setting']['_content'] == 'kColor')
        Check('normal_recipe_keeps_geometry', Shape(actual) == Shape(baseline))
        Sync('normal_recipe_restore', fixture)
        baseline = Observe()

        changed_geometry, changed_guid, expected_vertex = [], None, None
        for kind, payload in fixture:
            if kind == 20 and changed_guid is None:
                body = bytearray(payload)
                changed_guid = payload[:36].decode('ascii')
                count = struct.unpack_from('<I', body, 44)[0]
                positions = list(struct.unpack_from('<' + 'f' * count * 3, body, 76))
                positions[0] += .03125
                struct.pack_into('<' + 'f' * count * 3, body, 76, *positions)
                bounds = [min(positions[axis::3]) for axis in range(3)] + [max(positions[axis::3]) for axis in range(3)]
                struct.pack_into('<6f', body, 52, *bounds)
                expected_vertex = positions[:3]
                payload = bytes(body)
            changed_geometry.append((kind, payload))
        if changed_guid is None:
            raise ValueError('Fixture has no direct mesh for geometry mutation')
        receipt = Sync('same_revision_changed_geometry', changed_geometry)
        actual = Observe()
        target = next(item for item in actual['inspections'] if item['entity_guid'] == changed_guid)
        Check('changed_geometry_reaches_actual_arrays', all(abs(a - b) < 1e-6 for a, b in
              zip(target['mesh_data']['vertices'][0], expected_vertex)))
        Check('changed_geometry_rebuilt', receipt['phases'].get('mesh.create_from_data', {}).get('count', 0) >= 1)
        Check('changed_geometry_keeps_unrelated_mesh', all(Shape(actual)[guid] == geometry for guid, geometry in Shape(baseline).items()
              if guid != changed_guid))
        Sync('geometry_restore', fixture)
        baseline = Observe()

        Image.new('RGBA', (32, 32), (16, 224, 64, 255)).save(source, format='PNG', compress_level=0)
        os.utime(source, ns=(original_stamp.st_atime_ns, original_stamp.st_mtime_ns))
        Check('source_rewrite_same_size_mtime', source.stat().st_size == len(original_source) and
              source.stat().st_mtime_ns == original_stamp.st_mtime_ns and source.read_bytes() != original_source)
        receipt = Sync('same_stamp_source_rewrite', fixture)
        Check('rewritten_source_decoded', receipt['phases'].get('texture.load_external', {}).get('count', 0) >= 1)
        # Check actual durable source documents, not merely the diagnostic miss counter.
        expected_hash = lifecycle.sha256(source)
        actual = Observe()
        rows = {row['guid']: row['path'] for row in actual['index']['assets']}
        actual_slot = next(slot for slots in Slots(actual).values() for slot in slots if slot['source_guid'] == expected_guid)
        material_path = project / 'Assets' / rows[actual_slot['asset_guid']].removeprefix('project://')
        material_document = ReadJson(material_path)
        texture_guid = next(item['_texture_guid'] for item in material_document['_texture_properties'] if item['_name'] == '_AlbedoTex')
        texture_path = project / 'Assets' / rows[texture_guid].removeprefix('project://')
        reference = ReadJson(texture_path)['_file']
        target = project / 'Assets' / reference.removeprefix('project://') if reference.startswith('project://') else texture_path.parent / reference
        Check('rewritten_bytes_referenced_by_actual_material', target.is_file() and lifecycle.sha256(target) == expected_hash,
              actual_material_guid=actual_slot['asset_guid'], actual_texture_guid=texture_guid, source_sha256=expected_hash)
        source.write_bytes(original_source)
        os.utime(source, ns=(original_stamp.st_atime_ns, original_stamp.st_mtime_ns))
        Sync('source_restore', fixture)
        baseline = Observe()

        missing = source.with_suffix('.held')
        source.rename(missing)
        try:
            # Existing Material contract is a null texture slot with a warning, not a failed FullSync.
            receipt = Sync('missing_source_not_stale_hit', fixture)
            actual = Observe()
            rows = {row['guid']: row['path'] for row in actual['index']['assets']}
            actual_slot = next(slot for slots in Slots(actual).values() for slot in slots if slot['source_guid'] == expected_guid)
            document = ReadJson(project / 'Assets' / rows[actual_slot['asset_guid']].removeprefix('project://'))
            albedo = next(item for item in document['_texture_properties'] if item['_name'] == '_AlbedoTex')
            Check('missing_source_uses_existing_null_slot_contract', not albedo['_texture_guid'] and
                  receipt['phases'].get('asset.save_candidate', {}).get('count', 0) >= 1)
        finally:
            missing.rename(source)
        Sync('missing_source_recovery', fixture)
        baseline = Observe()

        world = next(json.loads(payload) for kind, payload in fixture if kind == 26)
        world_source = Path(world['lighting_path'])
        held_world = world_source.with_suffix('.held')
        world_source.rename(held_world)
        try:
            # World has a stricter existing contract: failed input must not become a successful End.
            Sync('missing_world_not_stale_hit', fixture, failed=True)
        finally:
            held_world.rename(world_source)
        Sync('missing_world_recovery', fixture)
        baseline = Observe()

        session_guid = json.loads(fixture[0][1])['session_guid']
        document_path = project / 'Assets/BlenderLiveLink' / session_guid / 'Materials' / (material['material_guid'] + '.alasset')
        if not document_path.resolve().is_relative_to(project / 'Assets/BlenderLiveLink' / session_guid) or not document_path.is_file():
            raise ValueError('Expected disposable material document is unavailable')
        document_path.unlink()
        receipt = Sync('deleted_document', fixture)
        Check('deleted_document_restored', document_path.is_file() and receipt['phases'].get('asset.save_candidate', {}).get('count', 0) >= 1)
        baseline = Observe()

        peer.close()
        peer = None
        time.sleep(.2)
        if entity_lifecycle_enabled:
            SceneConsumers('disconnect_preserves_actual_scene_consumers',
                           {row['mesh_data']['mesh_guid'] for row in baseline['inspections']})
        # Replay's existing handshake and End gating are reused; only the owned peer changes.
        reconnect_file = output / 'reconnect.bin'
        with reconnect_file.open('wb') as stream:
            for index, (kind, payload) in enumerate(fixture, 2):
                if kind == 10:
                    value = json.loads(payload)
                    value.update(run_id=str(uuid.uuid4()), mode='m4_reconnect')
                    payload = json.dumps(value, separators=(',', ':')).encode()
                    reconnect_run = value['run_id']
                stream.write(performance.HEADER.pack(0x4B4C4C41, 1, kind, len(payload), index) + payload)
        peer = performance.replay(reconnect_file, port, timeout)
        Wait(lambda: (value if (value := ReadJson(Path(diagnostics) / reconnect_run / 'engine_summary.json')) and
             value.get('status') == 'completed' and not value.get('apply_failure_observed') else None), 'reconnect actual End')
        sequence = len(fixture) + 1
        actual = Observe()
        Check('reconnect_reconciles_geometry_bindings', Shape(actual) == Shape(baseline) and Slots(actual) == Slots(baseline))
        if entity_lifecycle_enabled:
            SceneConsumers('reconnect_preserves_actual_scene_consumers',
                           {row['mesh_data']['mesh_guid'] for row in actual['inspections']})
        report['status'] = 'PASS'
    except Exception as error:
        report.update(status='FAIL', error=f'{type(error).__name__}: {error}')
    finally:
        cleanup = []
        try:
            if peer is not None:
                Sync('restore_original_inputs', original)
                report['restored_original_inputs'] = True
        except Exception as error:
            cleanup.append(str(error))
        try:
            if observer is not None and observer.poll() is None:
                Observe('exit')
                observer.wait(timeout=10)
        except Exception as error:
            cleanup.append(str(error))
        lifecycle.stop_owned(observer)
        if log is not None:
            log.close()
        report.update(cleanup_errors=cleanup, observer_exited=observer is None or observer.poll() is not None,
                      observer_exit_code=observer.returncode if observer is not None else None,
                      original_recording_unchanged=lifecycle.sha256(Path(baseline_packets)) == original_hash)
        if (cleanup or not report['observer_exited'] or report['observer_exit_code'] not in (None, 0) or
                not report['original_recording_unchanged'] or not report.get('restored_original_inputs')):
            report['status'] = 'FAIL'
        Write(output / 'm4_native_reuse.json', report)
    return report, peer
