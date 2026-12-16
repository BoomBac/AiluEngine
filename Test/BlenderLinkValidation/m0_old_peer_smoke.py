"""Replay one recorded Full Sync without optional diagnostic fields using the existing performance runner.

The runner's strict run-ID audit is expected to fail; this helper preserves that report and independently
checks old-peer compatibility and cleanup. It never treats a runner/process failure as that expected failure.
--prepare-only and --self-test do not launch Blender or Editor. This is not a rendering/material parity test.
"""
import argparse
import copy
import json
import subprocess
import sys
import uuid
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import BlenderLinkPerformance as performance


def rewrite_record(header, kind, payload):
    if kind != 10:
        return header, payload
    document = json.loads(payload)
    document.pop('run_id', None)
    document.pop('mode', None)
    changed = json.dumps(document, separators=(',', ':')).encode('utf-8')
    magic, version, message_type, _, sequence = performance.HEADER.unpack(header)
    return performance.HEADER.pack(magic, version, message_type, len(changed), sequence), changed


def prepare(source, target, sync_index=0):
    original = performance.packet_manifest(source)
    if sync_index < 0 or sync_index >= len(original['syncs']):
        raise ValueError('sync-index must select an existing complete Full Sync')
    selected = original['syncs'][sync_index]
    first, last = selected['begin']['sequence'], selected['end_sequence']

    def selected_records():
        return (record for record in performance.packet_records(source) if first <= record[2] <= last)

    with target.open('xb') as stream:
        for header, kind, _, payload in selected_records():
            changed_header, changed_payload = rewrite_record(header, kind, payload)
            stream.write(changed_header)
            stream.write(changed_payload)
    changed = performance.packet_manifest(target)
    for before, after in zip(selected_records(), performance.packet_records(target), strict=True):
        if before[1] != 10 and (before[0], before[3]) != (after[0], after[3]):
            raise AssertionError('A non-Begin packet changed')
        if before[1] == 10:
            expected = json.loads(before[3])
            expected.pop('run_id', None)
            expected.pop('mode', None)
            if json.loads(after[3]) != expected or before[1:3] != after[1:3]:
                raise AssertionError('Begin changed beyond optional diagnostic fields')
    if performance.lifecycle.sha256(source) != original['sha256']:
        raise AssertionError('Source recording changed during preparation')
    return {'status': 'PREPARED', 'original': original, 'old_peer': changed, 'selected_sync_index': sync_index,
            'selected_sequence_range': [first, last],
            'changes': 'Selected one complete Full Sync; only its Begin run_id/mode removed and header length updated; other selected packets byte-identical'}


def audit(summary, expected, runner_exit_code=None):
    checks = []

    def check(name, passed, details=None):
        checks.append({'check': name, 'pass': bool(passed), 'details': details})

    strict = summary.get('completion_audit', {})
    failures = [item.get('check') for item in strict.get('checks', []) if item.get('pass') is not True]
    check('only_expected_strict_id_audit_failed', summary.get('status') == 'FAIL'
          and summary.get('error') == 'Completion/run-ID/actual-packet audit failed; see completion_audit'
          and strict.get('status') == 'FAIL'
          and sorted(failures) == ['engine_packet_counts_and_payload_bytes', 'engine_run_id_and_applied_end'], failures)
    if runner_exit_code is not None:
        check('runner_expected_nonzero_exit', runner_exit_code == 1, runner_exit_code)
    reports = [entry['engine_summary'] for entry in summary.get('diagnostic_runs', {}).values() if 'engine_summary' in entry]
    check('exactly_one_engine_report', len(reports) == 1, len(reports))
    engine = reports[0] if len(reports) == 1 else {}
    begin = expected['begins'][0]
    try:
        local_id_valid = str(uuid.UUID(engine.get('run_id', ''))) == engine.get('run_id')
    except (ValueError, TypeError, AttributeError):
        local_id_valid = False
    check('locally_generated_unmatched_run_id', local_id_valid and engine.get('matched_run_id') is False
          and engine.get('run_id') != begin.get('session_guid'), engine.get('run_id'))
    check('source_session_preserved', engine.get('source_session_guid') == begin.get('session_guid'))
    boundary = engine.get('boundaries', {})
    check('engine_applied_successful_begin_end', engine.get('schema_version') == 1 and engine.get('status') == 'completed'
          and boundary.get('begin_applied') is True and boundary.get('end_applied') is True
          and engine.get('apply_failure_observed') is False, boundary)
    actual = {kind: {key: value.get(key) for key in ('count', 'bytes')}
              for kind, value in engine.get('message_types', {}).items()}
    check('actual_message_counts_and_payload_bytes', actual == expected['syncs'][0]['message_types'],
          {'expected': expected['syncs'][0]['message_types'], 'actual': actual})
    queue = engine.get('queue', {})
    check('queue_sample_available_without_overflow', queue.get('available') is True and queue.get('overflows') == 0, queue)
    check('owned_engine_report_pid', engine.get('host_pid') in summary.get('owned_pids', []))
    check('actual_recording_unchanged', summary.get('recording', {}).get('sha256') == expected.get('sha256'))
    check('owned_processes_cleanly_exited', summary.get('owned_processes_exited') is True
          and summary.get('process_exit_codes', {}).get('Editor') == 0
          and all(code in (None, 0) for code in summary.get('process_exit_codes', {}).values()))
    restoration = summary.get('restoration', [])
    check('shared_state_and_sources_restored', bool(restoration) and all(item.get('restored') is True for item in restoration)
          and summary.get('source_unchanged') is True and summary.get('source_dependencies_unchanged') is True
          and not summary.get('cleanup_errors') and not summary.get('restoration_error'))
    return {'schema_version': 1, 'status': 'PASS' if all(item['pass'] for item in checks) else 'FAIL', 'checks': checks,
            'evidence_level': 'native_protocol_and_cleanup',
            'limitations': ['Preserves the runner strict-ID FAIL; does not override it.',
                            'No rendering/material-binding parity or GPU completion assertion.',
                            'No controlled slow Apply injection was performed.']}


def self_test():
    begin = {'session_guid': str(uuid.uuid4()), 'run_id': str(uuid.uuid4()), 'mode': 'cold', 'keep': 'unchanged'}
    payload = json.dumps(begin).encode()
    header = performance.HEADER.pack(0x4B4C4C41, 1, 10, len(payload), 3)
    changed_header, changed = rewrite_record(header, 10, payload)
    assert json.loads(changed) == {'session_guid': begin['session_guid'], 'keep': 'unchanged'}
    assert performance.HEADER.unpack(changed_header)[3:] == (len(changed), 3)
    assert rewrite_record(b'unchanged header', 20, b'unchanged mesh') == (b'unchanged header', b'unchanged mesh')
    expected = {'begins': [{'session_guid': begin['session_guid']}], 'sha256': 'offline-placeholder',
                'syncs': [{'message_types': {'10': {'count': 1, 'bytes': len(changed)}, '11': {'count': 1, 'bytes': 2}}}]}
    engine = {'schema_version': 1, 'run_id': str(uuid.uuid4()), 'matched_run_id': False, 'host_pid': 123,
              'source_session_guid': begin['session_guid'], 'status': 'completed', 'apply_failure_observed': False,
              'boundaries': {'begin_applied': True, 'end_applied': True},
              'message_types': expected['syncs'][0]['message_types'], 'queue': {'available': True, 'overflows': 0}}
    fixture = {'status': 'FAIL', 'error': 'Completion/run-ID/actual-packet audit failed; see completion_audit',
               'completion_audit': {'status': 'FAIL', 'checks': [{'check': name, 'pass': False} for name in
                    ('engine_run_id_and_applied_end', 'engine_packet_counts_and_payload_bytes')]},
               'diagnostic_runs': {'local': {'engine_summary': engine}}, 'owned_pids': [123],
               'recording': {'sha256': 'offline-placeholder'}, 'owned_processes_exited': True,
               'process_exit_codes': {'Editor': 0}, 'restoration': [{'restored': True}],
               'source_unchanged': True, 'source_dependencies_unchanged': True}
    assert audit(fixture, expected, 1)['status'] == 'PASS'
    for key, value in [('apply_failure_observed', True), ('matched_run_id', True), ('status', 'incomplete')]:
        invalid = copy.deepcopy(fixture)
        invalid['diagnostic_runs']['local']['engine_summary'][key] = value
        assert audit(invalid, expected, 1)['status'] == 'FAIL'
    assert audit(fixture, expected, 0)['status'] == 'FAIL'
    invalid = copy.deepcopy(fixture)
    invalid['process_exit_codes']['Editor'] = 3
    assert audit(invalid, expected, 1)['status'] == 'FAIL'
    invalid = copy.deepcopy(fixture)
    invalid['diagnostic_runs']['local']['engine_summary']['message_types']['10']['bytes'] += 1
    assert audit(invalid, expected, 1)['status'] == 'FAIL'
    invalid = copy.deepcopy(fixture)
    invalid['restoration'][0]['restored'] = False
    assert audit(invalid, expected, 1)['status'] == 'FAIL'
    print(json.dumps({'status': 'PASS', 'evidence_level': 'offline_transform_and_audit_logic_only',
                      'native_test_executed': False, 'negative_controls': 7}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--packets', type=Path)
    parser.add_argument('--sync-index', type=int, default=0)
    parser.add_argument('--output', type=Path)
    for option in ('editor', 'blender', 'project'):
        parser.add_argument('--' + option, type=Path)
    parser.add_argument('--timeout', type=float, default=180)
    parser.add_argument('--startup-timeout', type=float, default=180)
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
        prepared = prepare(args.packets.resolve(), output / 'packets_old_peer.bin', args.sync_index)
        performance.write_json(output / 'prepare_summary.json', prepared)
    if args.prepare_only:
        print(json.dumps({'status': 'PREPARED', 'native_test_executed': False, 'output': str(output)}))
        return 0
    exit_code = None
    if not args.audit_only:
        command = [sys.executable, str(performance.ROOT / 'Test/BlenderLinkPerformance.py'), '--mode', 'replay',
                   '--packets', str(output / 'packets_old_peer.bin'), '--output', str(output), '--stage', 'replay',
                   '--timeout', str(args.timeout), '--startup-timeout', str(args.startup_timeout)]
        for option in ('editor', 'blender', 'project'):
            if value := getattr(args, option):
                command += ['--' + option, str(value.resolve())]
        performance.write_json(output / 'command.json', {'command': command, 'uses_existing_lifecycle': True})
        with (output / 'runner_console.log').open('wb') as log:
            exit_code = subprocess.run(command, cwd=performance.ROOT, stdout=log, stderr=subprocess.STDOUT).returncode
    summary = json.loads((output / 'replay/scene_0/summary.json').read_text(encoding='utf-8'))
    expected = performance.packet_manifest(output / 'packets_old_peer.bin')
    result = audit(summary, expected, exit_code)
    original = prepared['original']
    source_unchanged = performance.lifecycle.sha256(Path(original['path'])) == original['sha256']
    result['checks'].append({'check': 'original_recording_unchanged', 'pass': source_unchanged})
    if not source_unchanged:
        result['status'] = 'FAIL'
    performance.write_json(output / 'old_peer_audit.json', result)
    print(json.dumps({'status': result['status'], 'report': str(output / 'old_peer_audit.json')}))
    return 0 if result['status'] == 'PASS' else 1


if __name__ == '__main__':
    sys.exit(main())
