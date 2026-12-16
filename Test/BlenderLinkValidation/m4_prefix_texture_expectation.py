"""Read-only expected Texture decode bytes for a prepared partial prefix, including records after the last native checkpoint."""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import re
import sys

from m4_texture_duplicates import EncodedLogicalBytes, HashFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from prepare_blender_link_prefix import Records


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--durable-report', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--checkpoint-sequence', type=int, action='append', default=[], help='Additional independently labelled prefix ranges')
    parser.add_argument('--observed-durable-snapshot', action='store_true',
        help='Crash evidence only: report later durable snapshot/checkpoint differences instead of asserting equal ranges')
    parser.add_argument('--apply-log', type=Path, help='CPU Slow Apply evidence only; never GPU completion')
    args = parser.parse_args()
    if args.output.exists():
        raise ValueError('Do not overwrite evidence')
    manifest = json.loads(args.manifest.read_text())
    durable = json.loads(args.durable_report.read_text())
    source = Path(manifest['source'])
    prepared = Path(manifest['output'])
    portable_path = Path(manifest['portable'])
    portable = {sequence: json.loads(payload) for kind, sequence, payload in Records(portable_path, True) if kind in (21, 26)}
    dependencies = {row['source_path']: row for row in manifest['dependencies']}
    checks, fallback = [], []
    def Check(name, expected, actual):
        checks.append({'name': name, 'expected': expected, 'actual': actual, 'pass': expected == actual})
    Check('raw_sha256', manifest['source_sha256'], HashFile(source))
    Check('prepared_sha256', manifest['output_sha256'], HashFile(prepared))
    Check('portable_sha256', manifest['portable_sha256'], HashFile(portable_path))
    dependency_hashes = {}
    for original, dependency in dependencies.items():
        digest = HashFile(Path(dependency['target']))
        Check('target_full_sha256:' + original, dependency['sha256'], digest)
        Check('preserved_full_sha256:' + original, dependency['sha256'], HashFile(Path(dependency['preserved_from'])))
        dependency_hashes[dependency['target']] = digest
    engine_path = next((Path(durable['stage']) / 'diagnostics').glob('*/engine_summary.json'))
    engine = json.loads(engine_path.read_text())
    # This is the exact serialized default recipe already independently captured from current native output.
    template = next(row['import_setting'] for row in durable['documents']
        if row['import_setting']['_content'] == 'kData' and row['import_setting']['_sampler_desc']['_filter'] == 'kTrilinear')
    rows, unique, through_checkpoint, path_keys = [], {}, {}, set()
    raw = list(Records(source))
    prefix = list(Records(prepared))
    Check('record_count', len(raw), len(prefix))
    calls = 0
    roles = {'base_color_path': 'kColor', 'normal_path': 'kNormal', 'emission_path': 'kColor',
        'roughness_path': 'kData', 'metallic_path': 'kData'}
    for left, right in zip(raw, prefix):
        kind, sequence, payload = left
        Check('record_identity:' + str(sequence), (kind, sequence), right[:2])
        if kind not in (21, 26):
            Check('unchanged_record:' + str(sequence), payload.hex() if len(payload) < 256 else hashlib.sha256(payload).hexdigest(),
                right[2].hex() if len(right[2]) < 256 else hashlib.sha256(right[2]).hexdigest())
            continue
        original, actual = json.loads(payload), json.loads(right[2])
        rewritten = {key: dependencies[value]['target'] if key.endswith('_path') and isinstance(value, str) and value else value
            for key, value in original.items()}
        Check('only_verified_paths_rewritten:' + str(sequence), rewritten, actual)
        for field, path in actual.items():
            if not field.endswith('_path') or not isinstance(path, str) or not path:
                continue
            alternate = portable.get(sequence, {}).get(field)
            used_original = alternate is None or Path(dependencies[original[field]]['preserved_from']).resolve() != Path(alternate).resolve()
            if used_original:
                fallback.append({'sequence': sequence, 'field': field, 'original': original[field], 'portable': alternate,
                    'preserved_from': dependencies[original[field]]['preserved_from']})
            settings = copy.deepcopy(template)
            role = 'Texture'
            if kind == 26:
                settings['_content'], settings['_is_srgb'] = 'kHdr', False
                role = 'World/' + ('Lighting' if field == 'lighting_path' else 'Background')
            else:
                if field not in roles:
                    raise ValueError('Unknown Material texture role: ' + field)
                settings['_content'] = roles[field]
                settings['_is_srgb'] = roles[field] == 'kColor'
                if field == 'normal_path' and actual.get('normal_mode') == 'OBJECT_BOX_HEIGHT':
                    settings['_is_srgb'] = actual.get('normal_height_srgb', False)
                    settings['_content'] = 'kColor' if settings['_is_srgb'] else 'kData'
                    settings['_sampler_desc']['_filter'] = 'kAnisotropic'
            digest = dependency_hashes[path]
            extension = Path(path).suffix.lower()
            key = (role, digest, extension, json.dumps(settings, sort_keys=True, separators=(',', ':')))
            prediction = EncodedLogicalBytes(Path(path), settings)
            if prediction is None:
                raise ValueError('Unproven decoder format: ' + extension)
            calls += 1
            path_keys.add((path, key))
            fresh = key not in unique
            row = {'sequence': sequence, 'field': field, 'role': role, 'sha256': digest, 'extension': extension, 'import_setting': settings,
                'input_path': path, 'logical_bytes': prediction['texel_payload_bytes'], 'first_canonical_use': fresh}
            rows.append(row)
            unique.setdefault(key, row)
            if sequence <= engine['current_sequence']:
                through_checkpoint.setdefault(key, row)
    total = lambda values: sum(row['logical_bytes'] for row in values)
    checkpoint_bytes, full_bytes = total(through_checkpoint.values()), total(unique.values())
    Check('through_native_checkpoint_bytes', engine['counters']['texture.decoded_bytes'], checkpoint_bytes)
    durable_keys = {(row['source']['sha256'], row['source']['extension'], json.dumps(row['import_setting'], sort_keys=True, separators=(',', ':')))
        for row in durable['documents']}
    checkpoint_keys = {key[1:] for key in through_checkpoint}
    if not args.observed_durable_snapshot:
        Check('through_checkpoint_matches_durable_full_content_recipe_set', sorted(durable_keys), sorted(checkpoint_keys))
    ranges = []
    for sequence in sorted(set([engine['current_sequence'], raw[-1][1], *args.checkpoint_sequence])):
        entries = {}
        for row in rows:
            if row['sequence'] > sequence:
                continue
            key = (row['role'], row['sha256'], row['extension'], json.dumps(row['import_setting'], sort_keys=True, separators=(',', ':')))
            entries.setdefault(key, row)
        ranges.append({'last_sequence': sequence, 'canonical_decode_count': len(entries), 'decoded_bytes': total(entries.values()),
            'exact_durable_content_recipe_set_match': durable_keys == {key[1:] for key in entries},
            'semantics': 'Expected successful CPU decode for exactly this recorded sequence prefix; not proof of GPU upload/completion'})
    apply_log = None
    if args.apply_log:
        text = args.apply_log.read_text(encoding='utf-8')
        logged = [(int(kind), int(sequence), int(size)) for kind, sequence, size in
            re.findall(r'Slow Apply: type=(\d+), sequence=(\d+), payload_bytes=(\d+)', text)]
        apply_log = {'path': str(args.apply_log), 'sha256': HashFile(args.apply_log),
            'last_logged_sequence': max((sequence for _, sequence, _ in logged), default=None),
            'requested_range_evidence': [{'kind': kind, 'sequence': sequence, 'payload_bytes': size} for kind, sequence, size in logged
                if sequence >= engine['current_sequence']],
            'semantics': 'Only thresholded CPU Apply completion log records; no GPU completion assertion'}
    report = {'status': ('MEASURED_PARTIAL' if args.observed_durable_snapshot else 'PASS') if all(check['pass'] for check in checks) else 'FAIL',
        'manifest': str(args.manifest),
        'manifest_sha256': HashFile(args.manifest), 'durable_report_sha256': HashFile(args.durable_report),
        'last_sequence': raw[-1][1],
        'complete_records': len(raw), 'end_count': sum(kind == 11 for kind, _, _ in raw), 'dependency_paths': len(dependencies),
        'texture_binding_calls': calls, 'unique_path_recipe_pairs': len(path_keys), 'expected_canonical_decode_count': len(unique),
        'expected_decoded_bytes': full_bytes, 'native_checkpoint_sequence': engine['current_sequence'], 'native_checkpoint_decoded_bytes': checkpoint_bytes,
        'extra_unapplied_or_unreported_canonical_count': len(unique) - len(through_checkpoint), 'extra_expected_decode_bytes': full_bytes - checkpoint_bytes,
        'sequence_ranges': ranges, 'apply_log': apply_log,
        'durable_snapshot_observation': {'mode': 'observed_crash_snapshot' if args.observed_durable_snapshot else 'strict_same_checkpoint',
            'documents': len(durable['documents']), 'canonical_content_recipe_count': len(durable_keys),
            'logical_bytes': durable['encoded_header_prediction']['decoded_texel_bytes'],
            'exact_safe_checkpoint_content_recipe_match': durable_keys == checkpoint_keys,
            'exact_matching_prefix_ranges': [row['last_sequence'] for row in ranges if row['exact_durable_content_recipe_set_match']]},
        'extra_records': [{'sequence': sequence, 'kind': kind, 'payload_bytes': len(payload), 'name': json.loads(payload).get('name') if kind == 21 else None}
            for kind, sequence, payload in raw if sequence > engine['current_sequence']],
        'source_fallback_uses': fallback, 'source_fallback_count': len(fallback), 'checks': checks, 'failures': [check for check in checks if not check['pass']],
        'texture_inputs': rows, 'limits': ['No native replay or End. Header-derived expected logical decode bytes are not GPU allocation or private memory.',
            'Current material settings derived independently from recorded roles plus the complete native default recipe; World roles remain distinct.',
            'Expected totals assume successful completion of all prefix Apply operations; the original upload failure remains unresolved.',
            'Observed crash durable snapshots may contain CPU work after the last diagnostic checkpoint. Distinct ranges are reported separately, never subtracted as optimization benefit.']}
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ('texture_inputs', 'checks', 'limits')}))


if __name__ == '__main__':
    Main()
