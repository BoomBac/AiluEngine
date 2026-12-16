"""Read-only independent BUFFER-READBACK initial/version payload and owned native evidence audit."""
import argparse
from array import array
from collections import Counter
import csv
import hashlib
import json
from pathlib import Path
import re
import sys

kBytes = 3 * 1024 * 1024
kSeeds = (0xD3010000, 0xD3020000, 0xD3010000, 0xD3020000, 0xD3010000, 0xD3030000)
kBoundaries = (
    'gpu-only-pre-native-data-has-one-immutable-upload-and-no-heap-shadow',
    'gpu-only-frame-fixture-captures-current-open-ticket-version',
    'gpu-only-recreate-does-not-trust-an-ephemeral-frame-source-as-persistent-initial-data',
    'gpu-only-create-reuses-version-native-pages-without-a-command-large-staging-copy',
    'gpu-only-initial-source-owners-released-while-exact-native-copies-remain-in-flight',
    'gpu-only-initial-payload-completed-without-watchdog',
    'gpu-only-initial-six-full-payloads-map',
    'gpu-only-initial-full-payload-evidence-written',
)


def Read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def Rows(path):
    with path.open(encoding='utf-8-sig', newline='') as source:
        return list(csv.DictReader(source))


def ExpectedHash(seed):
    words = array('I', (seed ^ ((index * 997) & 0xffffffff) for index in range(kBytes // 4)))
    if words.itemsize != 4:
        raise ValueError('This evidence requires 32-bit unsigned integer words')
    if sys.byteorder != 'little':
        words.byteswap()
    value = 14695981039346656037
    for byte in words.tobytes():
        value = ((value ^ byte) * 1099511628211) & 0xffffffffffffffff
    return value


def Analyze(directory, ledger):
    native, run, workload, initial = (Read(directory / name) for name in (
        'result.json', 'run-summary.json', 'buffer-readback-summary.json', 'buffer-initial-summary.json'))
    owner = Read(ledger)
    if native['case_id'] != 'BUFFER-READBACK' or native['status'] != 'PASS' or native['build_config'] != 'Debug':
        raise ValueError('Wrong or failed native case/build')
    validation = native['validation']
    if (validation['errors'] != 0 or validation['debug_layer'] is not True or
            validation['complete_callback_evidence'] is not True or validation['complete_message_evidence'] is not True):
        raise ValueError('Debug/InfoQueue evidence is incomplete or contains errors')
    if run['ExitCode'] != 0 or run['TimedOut'] is not False or owner['PID'] != run['PID'] or int(owner['StartTimeUtcTicks']) <= 0:
        raise ValueError('Owned process identity, exit or timeout evidence failed')
    if Path(owner['Executable']).resolve() != Path(run['Executable']).resolve():
        raise ValueError('Owner ledger and run executable differ')
    args = [str(value) for value in run['Arguments']]
    if args[args.index('--case') + 1] != 'BUFFER-READBACK' or Path(args[args.index('--output') + 1].strip('"')).resolve() != directory:
        raise ValueError('Owned invocation does not describe this case/output')
    for key in ('ExecutableSHA256', 'EngineSHA256'):
        if not re.fullmatch(r'[0-9a-fA-F]{64}', run[key]):
            raise ValueError('Missing frozen binary identity: ' + key)
    integrity = Read(directory / 'workspace-integrity.json')
    if not integrity or len({row['Path'] for row in integrity}) != len(integrity) or any(
            row['Unchanged'] is not True or row['Before'] != row['After'] for row in integrity):
        raise ValueError('Protected workspace restoration/integrity failed')
    checks = Rows(directory / 'buffer-readback.csv')
    if workload['result'] != 'PASS' or workload['checks'] != len(checks) or not checks or any(
            row['result'] != 'PASS' or int(row['checks']) != index for index, row in enumerate(checks, 1)):
        raise ValueError('Incomplete or failed full BUFFER-READBACK workload')
    names = Counter(row['case'] for row in checks)
    if any(names[name] != 1 for name in kBoundaries) or names['gpu-only-initial-recreate-old-new-old-full-payload-equals-independent-sentinel'] != 6:
        raise ValueError('A required initial/version/owner/retire boundary is missing or duplicated')
    # Existing GPUOnly and CpuUpload version sequences remain mandatory; do not replace them with the new large fixture.
    if names['version-sequence-v1-v2-v1-gpu-copy-payloads'] != 2 or names['parallel-version-lists-preserve-snapshots-after-wrapper-release'] != 2:
        raise ValueError('Missing pre-existing GPUOnly/CpuUpload version or parallel owner coverage')
    expected_summary = {'status': 'PASS', 'payload_cases': 6, 'payload_bytes_checked': kBytes * 6,
                        'heap_shadow_bytes': 0, 'command_large_staging_bytes': 0}
    if any(initial.get(key) != value for key, value in expected_summary.items()):
        raise ValueError('Initial source/copy workload or shadow/large staging bytes differ')
    payloads = Rows(directory / 'buffer-initial-payloads.csv')
    if len(payloads) != 6 or {int(row['case']) for row in payloads} != set(range(6)):
        raise ValueError('Missing, unknown or duplicate complete payload cases')
    hashes = {seed: ExpectedHash(seed) for seed in set(kSeeds)}
    for row in payloads:
        index = int(row['case'])
        seed = kSeeds[index]
        expected_last = seed ^ (((kBytes // 4 - 1) * 997) & 0xffffffff)
        if (int(row['bytes']) != kBytes or int(row['seed']) != seed or int(row['expected_fnv64']) != hashes[seed] or
                int(row['actual_fnv64']) != hashes[seed] or int(row['first_word']) != seed or int(row['last_word']) != expected_last):
            raise ValueError('Independent complete payload seed/bytes/checksum failed: ' + str(index))
    evidence = [directory / name for name in ('result.json', 'run-summary.json', 'workspace-integrity.json', 'buffer-readback-summary.json',
                                             'buffer-readback.csv', 'buffer-initial-summary.json', 'buffer-initial-payloads.csv')]
    evidence.append(ledger)
    return {'status': 'PASS', 'directory': str(directory), 'owned_pid': run['PID'], 'native_checks': len(checks),
            'payload_cases_checked': 6, 'payload_bytes_checked': kBytes * 6, 'independent_fnv64': {str(key): value for key, value in hashes.items()},
            'heap_shadow_bytes': 0, 'command_large_staging_bytes': 0, 'command_large_and_retire_zero_assert': True,
            'retire_evidence': 'The required native zero-staging boundary conjunctively checks large capacity and retire bytes are both zero; '
                               'retire bytes have no separate numeric JSON field in this frozen fixture.',
            'gpu_based_validation': validation['gpu_based_validation'], 'executable_sha256': run['ExecutableSHA256'], 'engine_sha256': run['EngineSHA256'],
            'evidence_sha256': {str(path): hashlib.sha256(path.read_bytes()).hexdigest() for path in evidence},
            'scope': 'Independent fixed-seed complete FNV/size/end-word audit plus real native whole-body comparisons and owner/queue assertions; '
                     'not full-scene OOM recovery or a GPU completion latency measurement.'}


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('directory', type=Path)
    parser.add_argument('--owner-ledger', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    try:
        directory = args.directory.resolve(strict=True)
        ledger = (args.owner_ledger or directory.parent / 'native.process.json').resolve(strict=True)
        result = Analyze(directory, ledger)
    except (OSError, ValueError, KeyError, TypeError, IndexError) as error:
        result = {'status': 'FAIL', 'error': str(error)}
    payload = json.dumps(result, indent=2)
    print(payload)
    if args.output:
        args.output.write_text(payload + '\n', encoding='utf-8')
    return 0 if result['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
