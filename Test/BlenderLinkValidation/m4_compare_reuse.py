"""Audit an interleaved same-binary resource reuse control; timing never substitutes for correctness/visual gates."""
import argparse
import json
from pathlib import Path

from m3_compare_source_groups import CompareTiming, Digest, Read


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--disabled', type=Path, action='append', required=True)
    parser.add_argument('--enabled', type=Path, action='append', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        parser.error('Use a fresh report path')
    report = {'status': 'PASS', 'checks': [], 'arms': {'disabled': [], 'enabled': []}, 'timings': [],
        'scope': 'Bounded raw replay, same binary/settings and two cycles per fresh project; no native producer/GPU acceptance.',
        'limits': ['Disabled clears cross-sync resource facts/canonical meshes and also disables cross-Apply texture reuse.',
            'This is a current diagnostic control, not an exact historical M3 full-scene counterfactual.',
            'Full hashes/current snapshots remain required. Inclusive children are not summed into parent cost.',
            'Two repeats establish observed ranges, not statistical significance; OS cache is uncontrolled.',
            'Sampled process peaks are lower bounds and include Engine defaults; no causal memory improvement claim.']}

    def Check(name, condition, **evidence):
        report['checks'].append({'name': name, 'pass': bool(condition), **evidence})
        if not condition:
            report['status'] = 'FAIL'

    stages = args.disabled + args.enabled
    Check('distinct_equal_repeats_at_least_two', len(set(map(str, stages))) == len(stages)
          and len(args.disabled) == len(args.enabled) and len(args.enabled) >= 2)
    identity_keys = ('editor_sha256', 'engine_sha256', 'plugin_sha256', 'blender_sha256', 'addon_source_sha256',
                     'engine_config', 'asset_batch_policy', 'source_group_policy', 'os_cache_state', 'system', 'head')
    identity = packet_hash = cold_work = None
    for policy, paths in (('disabled', args.disabled), ('enabled', args.enabled)):
        for repetition, supplied in enumerate(paths):
            label, stage = f'{policy}_{repetition}', supplied.resolve()
            try:
                summary = Read(stage / 'summary.json')
                Check(label + '_completed_restored', summary['status'] == 'PASS' and summary['owned_processes_exited']
                      and summary['source_unchanged'] and summary['source_dependencies_unchanged']
                      and all(item['restored'] for item in summary['restoration'])
                      and not summary.get('cleanup_errors') and summary['completion_audit']['status'] == 'PASS'
                      and all(code in (0, None) for code in summary['process_exit_codes'].values()))
                Check(label + '_cohort', summary['mode'] == 'replay' and summary['sync_mode'] == 'cold'
                      and summary['resource_reuse_policy'] == policy and summary.get('engine_config_load_verified') is True
                      and summary['engine_config'].get('_enable_rdc') is False and summary['engine_config'].get('_enable_pix') is False)
                actual_identity = {key: summary[key] for key in identity_keys}
                identity = actual_identity if identity is None else identity
                Check(label + '_same_identity', actual_identity == identity)
                recording = summary['recording']
                actual_hash = Digest(Path(recording['path']))
                packet_hash = actual_hash if packet_hash is None else packet_hash
                Check(label + '_exact_input', actual_hash == recording['sha256'] == packet_hash)
                begins = recording['begins']
                Check(label + '_cold_warm_cycles', len(begins) == len(recording['ends']) == len(summary['engine_imports']) == 2)
                cycles = []
                for index, begin in enumerate(begins):
                    engine_path = stage / 'diagnostics' / begin['run_id'] / 'engine_summary.json'
                    engine = Read(engine_path)
                    embedded = summary['diagnostic_runs'][begin['run_id']]['engine_summary']
                    Check(label + f'_{index}_receipt', all(embedded.get(key) == value for key, value in engine.items())
                          and set(embedded) - set(engine) == {'report_kind', 'source_report'}
                          and embedded['report_kind'] == 'summary' and Path(embedded['source_report']).resolve() == engine_path.resolve()
                          and engine['status'] == 'completed' and engine['matched_run_id'] and not engine['apply_failure_observed']
                          and engine['boundaries']['end_applied'] and not engine['queue'].get('overflows'))
                    phases, counters = engine['phases'], engine['counters']
                    Count = lambda name: phases.get(name, {}).get('count', 0)
                    Time = lambda name: phases.get(name, {}).get('total_us', 0)
                    metrics = {'apply_us': Time('live_link.apply'), 'end_applied_us': engine['boundaries']['end_applied_us'],
                        'texture_loads': Count('texture.load_external'), 'mesh_builds': Count('mesh.build_derived_data'),
                        'mesh_creates': Count('mesh.create_from_data'), 'saves': Count('asset.save_candidate'),
                        'db_writes': Count('asset.database.write'), 'decoded_bytes': counters.get('texture.decoded_bytes', 0),
                        'source_copy_bytes': counters.get('asset.source_copy_bytes', 0),
                        'reuse_lookup_us': Time('live_link.reuse_lookup'), 'source_hash_us': Time('live_link.reuse_source_hash'),
                        'source_hash_bytes': counters.get('live_link.reuse_source_hash_bytes', 0),
                        'texture_snapshot_hash_us': Time('live_link.reuse_texture_snapshot_hash'),
                        'texture_snapshot_hash_bytes': counters.get('live_link.reuse_texture_snapshot_hash_bytes', 0),
                        'fact_entries': counters.get('live_link.reuse_fact_entries', 0),
                        'fact_bytes': counters.get('live_link.reuse_fact_bytes', 0),
                        'mesh_cache_bytes': counters.get('live_link.reuse_mesh_cache_payload_bytes', 0)}
                    if index == 0:
                        work = {key: metrics[key] for key in ('texture_loads', 'mesh_builds', 'mesh_creates', 'saves',
                                                              'db_writes', 'decoded_bytes', 'source_copy_bytes')}
                        cold_work = work if cold_work is None else cold_work
                        Check(label + '_same_cold_necessary_work', work == cold_work, actual=work)
                    elif policy == 'enabled':
                        Check(label + '_warm_zero_expensive_work', all(metrics[key] == 0 for key in
                              ('texture_loads', 'mesh_builds', 'mesh_creates', 'saves', 'db_writes', 'decoded_bytes', 'source_copy_bytes')),
                              actual=metrics)
                        Check(label + '_warm_full_validation', metrics['source_hash_bytes'] > 0
                              and metrics['texture_snapshot_hash_bytes'] > 0 and metrics['fact_entries'] <= 16384
                              and metrics['fact_bytes'] <= 64 * 1024**2 and metrics['mesh_cache_bytes'] <= 1024**3)
                    else:
                        Check(label + '_control_has_expensive_work', metrics['texture_loads'] > 0 and metrics['mesh_builds'] > 0
                              and metrics['saves'] > 0 and metrics['db_writes'] > 0)
                    cycles.append(metrics)
                report['arms'][policy].append({'stage': str(stage), 'cycles': cycles, 'memory': summary['memory']})
            except Exception as error:
                Check(label + '_readable', False, error=f'{type(error).__name__}: {error}')
    if report['status'] == 'PASS':
        for index, cycle in enumerate(('cold', 'warm')):
            for metric in ('apply_us', 'end_applied_us'):
                result = CompareTiming([item['cycles'][index][metric] for item in report['arms']['disabled']],
                                       [item['cycles'][index][metric] for item in report['arms']['enabled']])
                result['disabled_us'] = result.pop('single_us')
                result['enabled_us'] = result.pop('sequential_us')
                report['timings'].append({'cycle': cycle, 'metric': metric, **result})
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'], 'checks': len(report['checks']), 'timings': report['timings']}))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
