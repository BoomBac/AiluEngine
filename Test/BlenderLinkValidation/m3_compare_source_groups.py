"""Audit same-binary individual/sequential source saves for the bounded two-cycle M3 replay fixture."""
import argparse
import hashlib
import json
from pathlib import Path
import statistics


def Read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def Digest(path):
    digest = hashlib.sha256()
    with path.open('rb') as source:
        for block in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def IsDigest(value):
    return isinstance(value, str) and len(value) == 64 and all(character in '0123456789abcdef' for character in value)


def ConfigurationCohort(summary):
    if 'engine_config_load_verified' not in summary and 'resource_reuse_policy' not in summary:
        return 'historical_unverified_runtime_config' if summary.get('configuration_changes') == [] else None
    changes = summary.get('configuration_changes')
    config = summary.get('engine_config', {})
    if not (summary.get('engine_config_load_verified') is True and summary.get('resource_reuse_policy') == 'disabled'
            and config.get('_enable_rdc') is False and config.get('_enable_pix') is False
            and isinstance(changes, list) and len(changes) == 1 and isinstance(changes[0], dict)):
        return None
    change = changes[0]
    if (set(change) != {'purpose', 'path', 'changes', 'restoration'}
            or change['purpose'] != 'Explicit native capturer isolation; RenderGraph ImageCapture is independent.'
            or change['restoration'] != 'Exact pre-run bytes restored in finally.'
            or not isinstance(change['path'], str) or not change['path']
            or change['path'] != summary.get('engine_config_path') or not isinstance(change['changes'], dict)):
        return None
    if Path(change['path']).resolve() != (Path(summary['editor']).parent / 'EngineConfig.json').resolve():
        return None
    if not set(change['changes']).issubset({'_enable_rdc', '_enable_pix'}):
        return None
    for value in change['changes'].values():
        if (not isinstance(value, dict) or set(value) != {'before', 'after'} or value['after'] is not False
                or not (value['before'] is True or value['before'] is None)):
            return None
    return 'verified_native_capturers_disabled_reuse_disabled'


def Phase(engine, name, field='total_us'):
    value = engine['phases'][name][field]
    if isinstance(value, bool) or not isinstance(value, (int, float)) or value < 0:
        raise ValueError('Invalid phase metric: ' + name + '.' + field)
    return value


def Distribution(values):
    return {'samples': values, 'median': statistics.median(values), 'min': min(values), 'max': max(values)}


def CompareTiming(single, sequential):
    before, after = Distribution(single), Distribution(sequential)
    if after['max'] < before['min']:
        status, reason = 'PASS', 'All measured sequential samples are below all individual samples.'
    elif after['min'] > before['max']:
        status, reason = 'FAIL', 'All measured sequential samples exceed all individual samples.'
    else:
        status, reason = 'INCONCLUSIVE', 'Observed ranges overlap; these repeats do not separate a gain from run-to-run noise.'
    return {'status': status, 'reason': reason, 'single_us': before, 'sequential_us': after,
            'median_change_us': after['median'] - before['median'],
            'median_change_percent': 100 * (after['median'] / before['median'] - 1) if before['median'] else None}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--single', type=Path, action='append', required=True, help='Completed replay stage directory; repeat at least twice.')
    parser.add_argument('--sequential', type=Path, action='append', required=True, help='Completed replay stage directory; repeat at least twice.')
    parser.add_argument('--output', type=Path, required=True, help='New JSON report; this is the only file written.')
    args = parser.parse_args()
    if args.output.exists():
        parser.error('Output must be a new file')
    report = {'schema_version': 1, 'status': 'PASS', 'work_status': 'PASS', 'performance_status': 'INCONCLUSIVE',
              'scope': 'Same-binary bounded M3 raw replay, nine ready textures and cold plus same-session warm cycles; no visual acceptance.',
              'checks': [], 'arms': {'single': [], 'sequential': []}, 'timings': [],
              'timing_definition': 'texture_group_save + save_candidate - single_source.candidate; group save contains its source checks, '
                                   'copies, ordinary source candidates, shared provider/context lifetime and cleanup. Remaining candidates '
                                   'are added once. Inclusive child spans are not added separately.',
              'limitations': ['No claim about full The Shed, Release throughput, GPU completion, pixel parity or all M3 acceptance gates.',
                             'OS cache and system load remain as recorded; a fresh process is not a cold disk.',
                             'Two repeats only establish observed ranges, not statistical significance or an external noise model.',
                             'This same-binary comparison does not repair the older before baseline missing World source-copy timing.',
                             'Current same-binary source-group controls are not the historical M3 whole binary; source/URI behavior may differ.']}

    def Check(name, condition, expected=None, actual=None):
        item = {'name': name, 'pass': bool(condition)}
        if expected is not None or actual is not None:
            item.update(expected=expected, actual=actual)
        report['checks'].append(item)
        if not condition:
            report['status'] = report['work_status'] = 'FAIL'

    paths = [path.resolve() for path in args.single + args.sequential]
    Check('independent_stage_directories', len(set(paths)) == len(paths))
    Check('equal_independent_repeats_at_least_two', len(args.single) == len(args.sequential) and len(args.single) >= 2)
    identities = ('editor_sha256', 'engine_sha256', 'plugin_sha256', 'blender_sha256', 'addon_source_sha256', 'head', 'engine_config',
                  'system', 'sync_mode', 'asset_batch_policy', 'os_cache_state', 'resource_reuse_policy')
    equal_metrics = ('db_calls', 'db_entries', 'db_write_bytes', 'db_backup_bytes', 'index_required', 'index_skipped', 'all_file_write_bytes',
                     'all_backup_bytes', 'hash_file_bytes', 'hash_cache_misses', 'hash_cache_hits', 'hash_cache_bytes_reused',
                     'decoded_bytes', 'decoded_pixels', 'source_copy_files', 'source_copy_bytes', 'ready_items', 'ready_groups', 'candidate_calls')
    baseline_identity = baseline_recording = baseline_cycles = baseline_cohort = None
    for policy, stages in (('single', args.single), ('sequential', args.sequential)):
        for repetition, supplied in enumerate(stages):
            stage = supplied.resolve()
            label = f'{policy}_{repetition}'
            try:
                summary, run = Read(stage / 'summary.json'), Read(stage / 'run.json')
                Check(label + '_completed_and_restored', summary.get('status') == 'PASS' and summary.get('owned_processes_exited') is True
                      and summary.get('source_unchanged') is True and summary.get('source_dependencies_unchanged') is True
                      and bool(summary.get('restoration')) and all(item.get('restored') is True for item in summary['restoration'])
                      and not summary.get('cleanup_errors') and not summary.get('diagnostic_read_errors'))
                codes = summary.get('process_exit_codes', {})
                Check(label + '_normal_owned_exit', codes.get('Editor') == 0 and bool(summary.get('owned_pids'))
                      and all(code in (None, 0) for code in codes.values()))
                cohort = ConfigurationCohort(summary)
                Check(label + '_replay_policy_and_configuration', summary.get('mode') == 'replay' and summary.get('sync_mode') == 'cold'
                      and summary.get('source_group_policy') == policy and summary.get('asset_batch_policy') == 'auto'
                      and cohort is not None and summary.get('replay_end_gated') is True)
                if baseline_cohort is None:
                    baseline_cohort = cohort
                Check(label + '_same_configuration_cohort', cohort is not None and cohort == baseline_cohort)
                legacy_reuse_missing = cohort == 'historical_unverified_runtime_config'
                Check(label + '_run_identity_matches_summary', all(
                      (key not in run and key not in summary) if key == 'resource_reuse_policy' and legacy_reuse_missing
                      else key in run and key in summary and run[key] == summary[key]
                      for key in identities + ('mode', 'source_group_policy')))
                if not legacy_reuse_missing:
                    Check(label + '_run_runtime_configuration_matches_summary', all(key in run and key in summary and run[key] == summary[key]
                          for key in ('engine_config_load_verified', 'engine_config_path', 'configuration_changes')))
                identity = {key: summary.get(key) for key in identities}
                Check(label + '_valid_binary_and_addon_hashes', all(IsDigest(summary[key]) for key in identities[:4])
                      and bool(summary['addon_source_sha256']) and all(IsDigest(value) for value in summary['addon_source_sha256'].values()))
                if baseline_identity is None:
                    baseline_identity = identity
                Check(label + '_same_binaries_addon_and_settings', identity == baseline_identity)
                recording = summary['recording']
                packet_path = Path(recording['path'])
                Check(label + '_exact_raw_recording_file', IsDigest(recording.get('sha256')) and packet_path.is_file()
                      and packet_path.stat().st_size == recording.get('bytes') and Digest(packet_path) == recording['sha256'])
                recording_identity = {key: recording[key] for key in ('sha256', 'bytes', 'begins', 'ends', 'syncs')}
                if baseline_recording is None:
                    baseline_recording = recording_identity
                Check(label + '_same_exact_recording', recording_identity == baseline_recording)
                begins, ends, syncs = recording['begins'], recording['ends'], recording['syncs']
                Check(label + '_two_ordered_complete_cycles', len(begins) == len(ends) == len(syncs) == 2
                      and [item.get('mode') for item in begins] == ['cold', 'warm']
                      and recording.get('strict_sequence_and_non_crossing_pairs') is True and recording.get('full_sync_complete') is True
                      and recording.get('incomplete_prefix') is False and begins[0]['sequence'] < ends[0] < begins[1]['sequence'] < ends[1])
                audit = summary.get('completion_audit', {})
                Check(label + '_completion_audit', audit.get('status') == 'PASS' and bool(audit.get('checks'))
                      and all(item.get('pass') is True for item in audit['checks']))
                arm = {'stage': str(stage), 'repetition': repetition, 'summary_sha256': Digest(stage / 'summary.json'),
                       'run_sha256': Digest(stage / 'run.json'), 'cycles': []}
                for index, begin in enumerate(begins):
                    cycle_label = label + '_' + str(index)
                    run_id = begin['run_id']
                    embedded = summary['diagnostic_runs'][run_id]['engine_summary']
                    diagnostic_path = stage / 'diagnostics' / run_id / 'engine_summary.json'
                    engine = Read(diagnostic_path)
                    Check(cycle_label + '_diagnostic_matches_final_summary', all(embedded.get(key) == value for key, value in engine.items()))
                    bounds, queue, counters = engine['boundaries'], engine['queue'], engine['counters']
                    actual_types = {key: {field: value.get(field) for field in ('count', 'bytes')}
                                    for key, value in engine['message_types'].items()}
                    Check(cycle_label + '_actual_applied_end_and_exact_packets', engine.get('run_id') == run_id
                          and engine.get('status') == 'completed' and engine.get('matched_run_id') is True
                          and bounds.get('begin_applied') is True and bounds.get('end_applied') is True
                          and engine.get('apply_failure_observed') is False and actual_types == syncs[index]['message_types']
                          and engine.get('host_pid') in summary['owned_pids'])
                    Check(cycle_label + '_no_queue_or_apply_failure', queue.get('available') is True
                          and queue.get('overflows') == 0 and queue.get('coalesced') == 0 and counters.get('apply_failures', 0) == 0)
                    groups, items = counters['live_link.texture_ready_groups'], counters['live_link.texture_ready_group_items']
                    phases = engine['phases']
                    Count = lambda name: phases.get(name, {}).get('count', 0)
                    Counter = lambda name: counters.get(name, 0)
                    Check(cycle_label + '_bounded_ordinary_single_fixture', isinstance(groups, int) and 0 < groups <= items and items == 9
                          and Counter('live_link.source_safe_single_calls') == items
                          and Counter('live_link.source_safe_single_committed') == items and Counter('live_link.source_safe_single_failed') == 0
                          and Counter('live_link.texture_batch_policy_small_group_single') == groups
                          and Counter('live_link.texture_batches') == 0 and Count('asset.batch.save') == 0)
                    expected_providers = items if policy == 'single' else groups
                    expected_qualifications = expected_providers * (index + 1)
                    Check(cycle_label + '_actual_selected_source_group_path', Counter('live_link.source_group_' +
                          ('individual' if policy == 'single' else 'sequential')) == groups
                          and Counter('live_link.source_group_' + ('sequential' if policy == 'single' else 'individual')) == 0
                          and Count('asset.sequential.save') == (groups if policy == 'sequential' else 0))
                    Check(cycle_label + '_provider_and_qualification_work', Count('asset.batch.crypto_provider_acquire') == expected_providers
                          and Count('asset.batch.crypto_provider_release') == expected_providers
                          and Counter('asset.batch.hash_directory_qualification_misses') == expected_qualifications,
                          {'providers': expected_providers, 'directory_qualification_misses': expected_qualifications},
                          {'providers': Count('asset.batch.crypto_provider_acquire'),
                           'directory_qualification_misses': Counter('asset.batch.hash_directory_qualification_misses')})
                    group_us, candidate_us = Phase(engine, 'live_link.texture_group_save'), Phase(engine, 'asset.save_candidate')
                    source_candidate_us = Phase(engine, 'asset.single_source.candidate')
                    apply_us, decode_us = Phase(engine, 'live_link.apply'), Phase(engine, 'texture.load_external')
                    Check(cycle_label + '_nonoverlapping_timing_boundaries', group_us >= source_candidate_us
                          and candidate_us >= source_candidate_us and apply_us >= decode_us)
                    cycle = {'condition': ('cold_project', 'same_session_warm')[index], 'run_id': run_id,
                             'diagnostic_path': str(diagnostic_path), 'diagnostic_sha256': Digest(diagnostic_path),
                             'persistence_us': group_us + candidate_us - source_candidate_us,
                             'texture_group_save_us': group_us, 'save_candidate_us': candidate_us, 'source_candidate_us': source_candidate_us,
                             'apply_us': apply_us, 'decode_load_us': decode_us, 'non_decode_apply_us': apply_us - decode_us,
                             'providers': Count('asset.batch.crypto_provider_acquire'),
                             'qualification_phase_count_including_cache_hits': Count('asset.batch.hash_volume_qualification'),
                             'directory_qualification_misses': Counter('asset.batch.hash_directory_qualification_misses'),
                             'directory_qualification_hits': Counter('asset.batch.hash_directory_qualification_hits'),
                             'db_calls': Count('asset.save_database'), 'candidate_calls': Count('asset.save_candidate'),
                             'db_entries': counters['asset.database.entries_written'], 'db_write_bytes': counters['asset.db_write_bytes'],
                             'db_backup_bytes': counters['asset.db_backup_bytes'], 'index_required': Counter('asset.index_write_required'),
                             'index_skipped': Counter('asset.index_write_skipped'), 'all_file_write_bytes': counters['asset.file_write.bytes'],
                             'all_backup_bytes': counters['asset.backup.bytes'], 'hash_file_bytes': counters['asset.batch.hash_file_bytes'],
                             'hash_cache_misses': counters['asset.batch.hash_cache_misses'], 'hash_cache_hits': counters['asset.batch.hash_cache_hits'],
                             'hash_cache_bytes_reused': counters['asset.batch.hash_cache_bytes_reused'],
                             'decoded_bytes': counters['texture.decoded_bytes'], 'decoded_pixels': counters['texture.decoded_pixels'],
                             'source_copy_files': Counter('asset.single_source.copy_files'), 'source_copy_bytes': Counter('asset.single_source.copy_bytes'),
                             'ready_items': items, 'ready_groups': groups}
                    arm['cycles'].append(cycle)
                Check(label + '_exactly_two_usable_cycles', len(arm['cycles']) == 2)
                if baseline_cycles is None:
                    baseline_cycles = arm['cycles']
                for index, cycle in enumerate(arm['cycles']):
                    expected = {key: baseline_cycles[index][key] for key in equal_metrics}
                    actual = {key: cycle[key] for key in equal_metrics}
                    Check(label + '_necessary_work_unchanged_' + str(index), expected == actual, expected, actual)
                report['arms'][policy].append(arm)
            except (OSError, ValueError, TypeError, KeyError, IndexError, AttributeError) as error:
                Check(label + '_read_and_schema', False, 'Complete auditable stage', f'{type(error).__name__}: {error}')
    report.update(identity=baseline_identity, recording=baseline_recording, configuration_cohort=baseline_cohort)
    if baseline_cohort == 'historical_unverified_runtime_config':
        report['limitations'].append('Historical cohort records repository configuration only; actual runtime EngineConfig and capturer state '
                                     'were not verified. This report cannot establish a no-capturer baseline.')
    if report['work_status'] == 'PASS':
        for index, condition in enumerate(('cold_project', 'same_session_warm')):
            timing = {'condition': condition}
            for metric in ('persistence_us', 'non_decode_apply_us', 'apply_us'):
                timing[metric] = CompareTiming(*[[arm['cycles'][index][metric] for arm in report['arms'][policy]]
                                                 for policy in ('single', 'sequential')])
            report['timings'].append(timing)
        gains = [item['persistence_us']['status'] for item in report['timings']]
        regressions = any(item[metric]['status'] == 'FAIL' for item in report['timings']
                          for metric in ('persistence_us', 'non_decode_apply_us', 'apply_us'))
        report['performance_status'] = 'FAIL' if regressions else ('PASS' if all(value == 'PASS' for value in gains) else 'INCONCLUSIVE')
        report['performance_scope'] = 'Observed full persistence cost in this fixture; Apply distributions are separate regression guards.'
    else:
        report['performance_reason'] = 'Input/work audit failed; timing samples are not eligible for a performance conclusion.'
    if report['work_status'] == 'PASS':
        report['status'] = report['performance_status']
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'], 'work_status': report['work_status'], 'performance_status': report['performance_status'],
                      'report': str(args.output), 'failures': [item for item in report['checks'] if not item['pass']]}))
    return 1 if report['status'] == 'FAIL' else 0


if __name__ == '__main__':
    raise SystemExit(Main())
