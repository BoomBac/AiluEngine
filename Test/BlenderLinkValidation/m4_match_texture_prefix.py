"""Match an immutable partial recording to durable old/new Texture content and native counters, without launching native processes."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import struct

from m4_texture_duplicates import HashFile

kHeader = struct.Struct('<IHHIQ')
kRoles = {'base_color_path': '_AlbedoTex', 'normal_path': '_NormalTex', 'emission_path': '_EmissionTex',
    'roughness_path': '_RoughnessTex', 'metallic_path': '_MetallicTex'}


def Key(row):
    return row['source']['sha256'], row['source']['extension'], json.dumps(row['import_setting'], sort_keys=True, separators=(',', ':'))


def ReadRecording(path):
    counts, records, last = Counter(), [], None
    with path.open('rb') as stream:
        while header := stream.read(kHeader.size):
            if len(header) != kHeader.size:
                raise ValueError('Partial recording header')
            magic, version, kind, size, sequence = kHeader.unpack(header)
            if magic != 0x4b4c4c41 or version != 1 or size > 256 * 1024 * 1024:
                raise ValueError('Invalid recording header')
            payload = stream.read(size)
            if len(payload) != size:
                raise ValueError('Partial recording payload')
            counts[kind] += 1
            records.append({'sequence': sequence, 'kind': kind, 'bytes': size, 'json': json.loads(payload) if kind in (10, 12, 21, 22, 23, 25, 26) else None,
                'sha256': hashlib.sha256(payload).hexdigest()})
            last = sequence
    return records, {'path': str(path), 'sha256': HashFile(path), 'record_count': len(records), 'last_sequence': last,
        'message_counts': dict(counts), 'end_count': counts[11], 'clean_eof': True}


def Materials(stage):
    project = stage / 'project'
    index = json.loads((project / 'Library/AssetDatabase.json').read_text())['assets']
    return {row['path']: json.loads((project / 'Assets' / row['path'][10:]).read_text()) for row in index
        if row['type'] == 'Ailu::Render::Material' and row['path'].startswith('project://BlenderLiveLink/')}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        raise ValueError('Do not overwrite evidence')
    root = args.root
    old = json.loads((root / 'shed-full01-texture-content-duplicates03.json').read_text())
    new = json.loads((root / 'content-prefix01-texture-content-duplicates01.json').read_text())
    manifest_path = root / 'content-prefix-input01/prefix_manifest.json'
    manifest = json.loads(manifest_path.read_text())
    checks = []
    def Check(name, expected, actual):
        checks.append({'name': name, 'expected': expected, 'actual': actual, 'pass': expected == actual})
    dependencies = {row['source_path']: row for row in manifest['dependencies']}
    source_hashes = {}
    for source_path, dependency in dependencies.items():
        # Original temporary PNGs were removed by owned cleanup; hash the preserved complete bytes and each distinct replay input path.
        preserved_sha = HashFile(Path(dependency['preserved_from']))
        target_sha = HashFile(Path(dependency['target']))
        Check('preserved_dependency_bytes:' + source_path, dependency['sha256'], preserved_sha)
        Check('replay_input_bytes:' + source_path, dependency['sha256'], target_sha)
        source_hashes[source_path] = target_sha
    raw, raw_info = ReadRecording(Path(manifest['source']))
    prefix, prefix_info = ReadRecording(Path(manifest['output']))
    Check('raw_recording_sha_matches_manifest', manifest['source_sha256'], raw_info['sha256'])
    Check('prefix_recording_sha_matches_manifest', manifest['output_sha256'], prefix_info['sha256'])
    Check('same_record_count', len(raw), len(prefix))
    Check('same_message_counts', raw_info['message_counts'], prefix_info['message_counts'])
    Check('same_last_sequence', raw_info['last_sequence'], prefix_info['last_sequence'])
    def Rewrite(value):
        if isinstance(value, str):
            return dependencies[value]['target'] if value in dependencies else value
        if isinstance(value, list):
            return [Rewrite(item) for item in value]
        if isinstance(value, dict):
            return {key: Rewrite(item) for key, item in value.items()}
        return value
    for left, right in zip(raw, prefix):
        Check('record_identity:' + str(left['sequence']), (left['kind'], left['sequence']), (right['kind'], right['sequence']))
        Check('only_exact_path_rewrite:' + str(left['sequence']), Rewrite(left['json']) if left['json'] is not None else left['sha256'],
            right['json'] if right['json'] is not None else right['sha256'])
    old_rows = {row['asset_guid']: row for row in old['documents']}
    new_rows = {row['asset_guid']: row for row in new['documents']}
    for snapshot in (old, new):
        for row in snapshot['documents']:
            Check('current_document_unchanged:' + row['document'], row['document_sha256'], HashFile(Path(row['document'])))
            Check('current_source_full_sha:' + row['source']['path'], row['source']['sha256'], HashFile(Path(row['source']['path'])))
    old_materials, new_materials = Materials(Path(old['stage'])), Materials(Path(new['stage']))
    session = manifest['begin']['session_guid']
    linked_old, linked_new = set(), set()
    for record in raw:
        if record['kind'] != 21:
            continue
        material = record['json']
        uri = 'project://BlenderLiveLink/' + session + '/Materials/' + material['material_guid'] + '.alasset'
        Check('material_durable_both:' + uri, True, uri in old_materials and uri in new_materials)
        if uri not in old_materials or uri not in new_materials:
            continue
        for field, prop in kRoles.items():
            if not material.get(field):
                continue
            values = []
            for documents, textures, linked in ((old_materials, old_rows, linked_old), (new_materials, new_rows, linked_new)):
                guid = next(item['_texture_guid'] for item in documents[uri]['_texture_properties'] if item['_name'] == prop)
                row = textures[guid]
                linked.add(guid)
                Check('wire_source_matches_durable:' + uri + ':' + field, source_hashes[material[field]], row['source']['sha256'])
                values.append(Key(row))
            Check('full_recipe_equal:' + uri + ':' + field, values[0], values[1])
    # World source paths are the two EXR payloads; include their full independently read settings and encoded content too.
    world_hashes = {source_hashes[path] for path in dependencies if path.lower().endswith('.exr')}
    for textures, linked in ((old_rows, linked_old), (new_rows, linked_new)):
        linked.update(guid for guid, row in textures.items() if row['source']['sha256'] in world_hashes)
    matched_old = [old_rows[guid] for guid in linked_old]
    matched_new = [new_rows[guid] for guid in linked_new]
    old_keys, new_keys = {Key(row) for row in matched_old}, {Key(row) for row in matched_new}
    Check('matched_full_canonical_input_set_equal', sorted(old_keys), sorted(new_keys))
    Check('all_after_documents_accounted', len(new_rows), len(linked_new))
    Check('prefix_distinct_input_paths_equal_matched_old_documents', len(dependencies), len(matched_old))
    all_new_keys = {Key(row) for row in new_rows.values()}
    extra = [row for row in old_rows.values() if Key(row) not in all_new_keys]
    old_only_materials = []
    for uri in sorted(set(old_materials) - set(new_materials)):
        bindings = [{'property': item['_name'], 'texture_guid': item['_texture_guid']} for item in old_materials[uri]['_texture_properties']
            if item['_texture_guid']]
        old_only_materials.append({'uri': uri, 'bindings': bindings})
    old_engine_path = next((Path(old['stage']) / 'diagnostics').glob('*/engine_summary.json'))
    new_engine_path = next((Path(new['stage']) / 'diagnostics').glob('*/engine_summary.json'))
    old_engine, new_engine = json.loads(old_engine_path.read_text()), json.loads(new_engine_path.read_text())
    logical = lambda rows: sum(row['header_logical_prediction']['texel_payload_bytes'] for row in rows)
    unique_old = {Key(row): row for row in matched_old}
    baseline_bytes, canonical_bytes = logical(matched_old), logical(unique_old.values())
    Check('matched_canonical_equals_after_native_decode_bytes', canonical_bytes, new_engine['counters']['texture.decoded_bytes'])
    Check('matched_canonical_equals_after_durable_logical_bytes', canonical_bytes, logical(matched_new))
    Check('matched_path_duplicates_equal_native_hits', len(matched_old) - len(unique_old), new_engine['counters']['live_link.texture_reuse_hits'])
    Check('after_canonical_encoded_equals_source_copy_counter', sum(row['source']['bytes'] for row in unique_old.values()),
        new_engine['counters']['asset.source_copy_bytes'])
    Check('old_unmatched_five_explain_decoded_delta', logical(extra), old_engine['counters']['texture.decoded_bytes'] - baseline_bytes)
    Check('old_unmatched_five_explain_canonical_delta', logical(extra), old['encoded_header_prediction']['canonical_texel_bytes'] - canonical_bytes)
    log_path = Path(old['stage']) / 'engine.log'
    log = log_path.read_text()
    tail_evidence = re.findall(r'[^\r\n]*Slow Apply: type=21, sequence=139[56],[^\r\n]*', log)
    report = {'status': 'PASS' if all(item['pass'] for item in checks) else 'FAIL', 'scope': 'Exact stopped recording prefix matching; no FullSync End or full-scene acceptance',
        'raw': raw_info, 'prefix': prefix_info, 'manifest_sha256': HashFile(manifest_path),
        'old_document_report_sha256': HashFile(root / 'shed-full01-texture-content-duplicates03.json'),
        'new_document_report_sha256': HashFile(root / 'content-prefix01-texture-content-duplicates01.json'),
        'old_engine_sha256': HashFile(old_engine_path), 'new_engine_sha256': HashFile(new_engine_path), 'old_engine_log_sha256': HashFile(log_path),
        'old_engine': {'path': str(old_engine_path), 'current_sequence': old_engine['current_sequence'], 'message_counts': old_engine['message_types']},
        'new_engine': {'path': str(new_engine_path), 'current_sequence': new_engine['current_sequence'], 'message_counts': new_engine['message_types']},
        'native_tail_log_evidence': tail_evidence, 'old_only_materials': old_only_materials,
        'old_unmatched_textures': extra, 'matched_old_documents': len(matched_old), 'after_documents': len(matched_new),
        'matched_canonical_groups': len(unique_old), 'matched_duplicate_paths': len(matched_old) - len(unique_old),
        'matched_baseline_logical_bytes': baseline_bytes, 'matched_canonical_logical_bytes': canonical_bytes,
        'matched_logical_savings_bytes': baseline_bytes - canonical_bytes, 'old_unrecorded_tail_logical_bytes': logical(extra),
        'checks': checks, 'failures': [item for item in checks if not item['pass']],
        'interpretation': 'The raw file already ends cleanly at sequence1394, while old native applied two extra Material packets through1396. '
            'Their five unique textures are outside both raw and replay input. No pending-work coalescing is needed to explain the delta. '
            'Compare the matched500-path logical workload to313 canonical outputs, not old505docs to the new prefix.'}
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ('checks', 'old_unmatched_textures', 'old_engine', 'new_engine')}))


if __name__ == '__main__':
    Main()
