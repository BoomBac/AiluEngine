"""Compare M3 real-source cold/warm persistence work, imported state and actual render captures."""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from material_capture_pixels import LoadFrame
from validate_material_bindings import ReadPackets


def Read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--before', type=Path, required=True)
    parser.add_argument('--after', type=Path, required=True)
    parser.add_argument('--source-reference', type=Path, required=True)
    parser.add_argument('--dependencies', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--reopen', type=Path)
    parser.add_argument('--work-only', action='store_true', help='Structural/work counters only; visible render is a separate explicit gate')
    args = parser.parse_args()
    report = {'status': 'PASS', 'checks': [], 'arms': [], 'scope': 'Fixed two-object The Shed input; original World/Camera/AUTO2048.',
              'limits': ['One sequential Debug sample per arm with cold/warm cycles; no stable throughput or full-scene claim.',
                         'Fresh process is not cold filesystem cache. Inclusive phase times overlap.',
                         'Native producer paths/run IDs differ; replay must retain byte-identical packets and original dependency paths.']}
    def Check(name, condition):
        report['checks'].append({'name': name, 'pass': bool(condition)})
        if not condition:
            report['status'] = 'FAIL'
    reference = Read(args.source_reference)
    for item in Read(args.dependencies)['dependencies']:
        Check('unchanged_dependency_' + item['original_path'],
              hashlib.sha256(Path(item['original_path']).read_bytes()).hexdigest() == item['sha256'])
    summaries = [Read(stage / 'summary.json') for stage in (args.before, args.after)]
    same_input = (summaries[0]['recording']['sha256'] == summaries[1]['recording']['sha256']
                  if summaries[1]['mode'] == 'replay' else summaries[0]['source_sha256'] == summaries[1]['source_sha256'])
    addon_matches = summaries[0]['addon_source_sha256'] == summaries[1]['addon_source_sha256']
    # A replay executes the recorded producer bytes, not the current checkout's Blender Python.
    # Native comparisons still require addon equality; replay independently checks every source dependency.
    producer_matches = addon_matches or (summaries[1]['mode'] == 'replay' and same_input)
    report['producer_provenance'] = {'same_checkout_addon': addon_matches, 'after_mode': summaries[1]['mode'],
        'comparison_basis': 'exact recorded packet SHA plus dependency hashes' if summaries[1]['mode'] == 'replay' else 'native source and addon hashes'}
    Check('same_input_and_quality_settings', same_input and producer_matches and
          summaries[0]['engine_config'] == summaries[1]['engine_config'] and
          all(summary['configuration_changes'] == [] for summary in summaries))
    for stage, summary in zip((args.before, args.after), summaries):
        Check(stage.parent.name + '_completed_and_cleaned', summary['status'] == 'PASS' and summary['owned_processes_exited'] and
              summary['source_unchanged'] and summary['source_dependencies_unchanged'] and
              all(item['restored'] for item in summary['restoration']))
        wire = ReadPackets(Path(summary['recording']['path']))
        actual = {item['entity_guid']: item['mesh_data'] for item in Read(stage / 'capture/engine_snapshot.json')['inspections']}
        Check(stage.parent.name + '_mesh_membership', set(actual) == set(wire['meshes']))
        for name, expected in reference['selected_objects'].items():
            guid = reference['fixed_guids']['Object:' + name]
            mesh = actual.get(guid, {})
            Check(stage.parent.name + name + '_geometry', mesh.get('vertex_count') == expected['loops'] == wire['meshes'][guid]['loop_vertices'] and
                  mesh.get('triangle_count') == expected['triangles'] == wire['meshes'][guid]['triangles'])
            slots = mesh.get('material_slots', [])
            guids = wire['objects'][guid]['material_guids']
            Check(stage.parent.name + name + '_binding', len(slots) == len(expected['slots']) and all(
                not slot['is_fallback'] and slot['source_guid'] == guids[index] and
                slot['name'] == wire['materials'][guids[index]]['name'] for index, slot in enumerate(slots)))
            for index, slot in enumerate(slots):
                material = wire['materials'][guids[index]]
                Check(stage.parent.name + name + '_factors_' + str(index),
                      np.allclose(slot['base_color'], material['base_color'], atol=1e-6, rtol=0) and
                      abs(slot['metallic'] - material['metallic']) < 1e-6 and abs(slot['roughness'] - material['roughness']) < 1e-6)
        cycles = []
        for index, begin in enumerate(summary['recording']['begins']):
            engine = summary['diagnostic_runs'][begin['run_id']]['engine_summary']
            Check(stage.parent.name + '_end_' + str(index), engine['status'] == 'completed' and engine['boundaries']['end_applied'] and
                  not engine['apply_failure_observed'])
            phases, counters = engine['phases'], engine['counters']
            cycles.append({'index': index, 'condition': 'cold project' if index == 0 else 'same-session warm',
                'db_calls': phases.get('asset.save_database', {}).get('count', 0),
                'db_entries': counters.get('asset.database.entries_written', 0),
                'db_bytes': counters.get('asset.database.serialized_bytes', 0),
                'db_backup_bytes': counters.get('asset.db_backup_bytes'),
                'all_file_write_bytes': counters.get('asset.file_write.bytes', 0),
                'all_backup_bytes': counters.get('asset.backup.bytes', 0),
                'save_us': phases.get('asset.save_candidate', {}).get('total_us', 0),
                'batch_us': phases.get('asset.batch.save', {}).get('total_us', 0),
                'apply_us': phases['live_link.apply']['total_us'], 'counters': counters, 'phases': phases})
        report['arms'].append({'stage': str(stage), 'cycles': cycles,
            'binaries': {key: summary[key] for key in ('editor_sha256', 'engine_sha256', 'plugin_sha256')}})
    before, after = [arm['cycles'] for arm in report['arms']]
    Check('two_confirmed_cycles_each', len(before) == len(after) == 2)
    if len(before) == len(after) == 2:
        for index in range(2):
            small_groups = after[index]['counters'].get('live_link.texture_batch_policy_small_group_single', 0)
            single_policy = summaries[1].get('asset_batch_policy') == 'auto' and small_groups > 0
            if single_policy:
                Check('small_group_policy_observed_' + str(index),
                      after[index]['counters'].get('live_link.source_safe_single_committed') == 9 and
                      after[index]['counters'].get('live_link.texture_batches', 0) == 0)
            # A cold small group still creates every durable index row through the normal single-save transaction.
            # Warm identity proofs must reduce writes; the generic 32-item batch reduction has its own CPU gate.
            allow_equal = single_policy and index == 0
            Check('db_calls_' + ('not_increased_' if allow_equal else 'reduced_') + str(index),
                  after[index]['db_calls'] <= before[index]['db_calls'] if allow_equal else after[index]['db_calls'] < before[index]['db_calls'])
            Check('db_entries_bytes_' + ('not_increased_' if allow_equal else 'reduced_') + str(index),
                  (after[index]['db_entries'] <= before[index]['db_entries'] and after[index]['db_bytes'] <= before[index]['db_bytes'])
                  if allow_equal else (after[index]['db_entries'] < before[index]['db_entries'] and after[index]['db_bytes'] < before[index]['db_bytes']))
            Check('necessary_decode_retained_' + str(index),
                  before[index]['counters']['texture.decoded_bytes'] == after[index]['counters']['texture.decoded_bytes'] and
                  before[index]['counters']['texture.decoded_pixels'] == after[index]['counters']['texture.decoded_pixels'])
    if args.work_only:
        report['visual_comparison'] = 'NOT_EVALUATED: source-camera captures were empty; use visible closeups and asset-payload parity gates.'
        args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
        print(json.dumps({'status': report['status'], 'scope': 'structure/work only', 'checks': len(report['checks']),
                          'failures': [item for item in report['checks'] if not item['pass']]}))
        return 0 if report['status'] == 'PASS' else 1
    poses = [Read(stage / 'capture/test_camera.json') for stage in (args.before, args.after)]
    Check('same_capture_configuration', all(poses[0][key] == poses[1][key] for key in (
        'target_position', 'fov_degrees', 'aa_mode', 'physical_settings', 'projection_stable', 'render_width', 'render_height')))
    Check('actual_camera_rounding_only', max(float(np.max(np.abs(np.asarray(poses[0][key]) - np.asarray(poses[1][key]))))
        for key in ('position', 'forward', 'rotation', 'vp_stable', 'vp_render')) <= 2e-6)
    for name in ('geometry', 'final'):
        arrays, hashes = [], []
        stages = [args.before / 'capture', args.after / 'capture'] + ([args.reopen] if args.reopen else [])
        for directory in stages:
            manifest_path = next((directory / name).glob('session_*/capture.json'))
            manifest = Read(manifest_path)
            frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
            Check(str(directory) + name + '_consecutive_frames', manifest['state'] == 'completed' and len(frames) == 3 and all(
                right['engine_frame'] == left['engine_frame'] + 1 for left, right in zip(frames, frames[1:])))
            paths = [manifest_path.parent / item['file'] for item in frames]
            arrays.append(np.stack([LoadFrame(path, manifest) for path in paths]))
            hashes.append([hashlib.sha256(path.read_bytes()).hexdigest() for path in paths])
            if name == 'geometry':
                Check(str(directory) + '_visible_geometry_coverage', all(
                    np.count_nonzero(np.max(frame, axis=2) > 1 / 255) >= max(256, frame.shape[0] * frame.shape[1] * .0025)
                    for frame in arrays[-1]))
        noise = float(np.max(np.abs(arrays[0] - arrays[0][0])))
        report[name + '_comparison'] = {'baseline_aa_max_abs': noise, 'tolerance': noise + 2e-6, 'pairs': []}
        for index in range(1, len(arrays)):
            difference = float(np.max(np.abs(arrays[0] - arrays[index])))
            Check(name + '_finite_' + str(index), np.isfinite(arrays[index]).all())
            Check(name + '_equivalent_' + str(index), difference <= noise + 2e-6)
            report[name + '_comparison']['pairs'].append({'after': str(stages[index]), 'max_abs': difference,
                                                        'byte_identical': hashes[0] == hashes[index]})
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'], 'checks': len(report['checks']),
                      'failures': [item for item in report['checks'] if not item['pass']]}))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
