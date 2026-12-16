"""Compare durable material/texture semantics and exact texture artifact payloads across isolated M3 projects."""
import argparse
import hashlib
import json
from pathlib import Path
import struct


def Read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def Digest(data):
    return hashlib.sha256(data).hexdigest()


def Inspect(root):
    rows = Read(root / 'Library/AssetDatabase.json')['assets']
    identities = {row['guid']: row['path'] for row in rows}
    def Normalize(value):
        if isinstance(value, str):
            return identities.get(value, value)
        if isinstance(value, list):
            values = [Normalize(item) for item in value]
            return sorted(values, key=lambda item: json.dumps(item, sort_keys=True)) if values and isinstance(values[0], dict) else values
        if isinstance(value, dict):
            return {key: Normalize(item) for key, item in value.items()}
        return value
    documents = {}
    for row in rows:
        uri = row['path']
        if '/Materials/' not in uri and '/Textures/' not in uri:
            continue
        path = root / 'Assets' / uri.removeprefix('project://')
        document = Read(path)
        if document['_header']['_guid'] != row['guid']:
            raise ValueError('Header/catalog identity mismatch: ' + uri)
        if '_file' in document:
            reference = document['_file']
            source = root / 'Assets' / reference.removeprefix('project://') if reference.startswith('project://') else path.parent / reference
            document['_file'] = {'source_sha256': Digest(source.read_bytes()), 'bytes': source.stat().st_size}
        documents[uri] = Normalize(document)
    artifacts = {}
    for path in (root / 'Library/Artifacts').rglob('*.artifact'):
        raw = path.read_bytes()
        if len(raw) < 32:
            raise ValueError('Truncated artifact: ' + str(path))
        magic, container, kind, version, count, cache_key, size = struct.unpack_from('<IHHIIQQ', raw)
        if magic != 0x41494C55 or container != 1 or size != len(raw) or count > 1024 or 32 + count * 32 > len(raw):
            raise ValueError('Artifact header invalid: ' + str(path))
        if kind != 2:
            continue
        sections = []
        for index in range(count):
            section, flags, offset, length, elements, stride = struct.unpack_from('<IIQQII', raw, 32 + index * 32)
            if offset < 32 + count * 32 or offset + length > size:
                raise ValueError('Artifact section outside payload: ' + str(path))
            sections.append({'type': section, 'flags': flags, 'size': length, 'elements': elements,
                             'stride': stride, 'sha256': Digest(raw[offset:offset + length])})
        if {item['type'] for item in sections} != {1, 2, 3}:
            raise ValueError('Unexpected texture sections: ' + str(path))
        signature = Digest(json.dumps({'version': version, 'sections': sections}, sort_keys=True).encode())
        artifacts.setdefault(signature, []).append(str(path))
    return documents, artifacts


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--before', type=Path, required=True)
    parser.add_argument('--after', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    before, before_artifacts = Inspect(args.before)
    after, after_artifacts = Inspect(args.after)
    checks = [{'name': 'nonempty_scene_material_texture_documents', 'pass': len(before) >= 11},
              {'name': 'same_material_texture_membership', 'pass': set(before) == set(after)}]
    checks.extend({'name': uri + '_exact_semantics_and_source_bytes', 'pass': before[uri] == after.get(uri)} for uri in before)
    checks.append({'name': 'actual_texture_artifact_payloads_preserved',
                   'pass': len(before_artifacts) >= 9 and set(before_artifacts) <= set(after_artifacts)})
    report = {'status': 'PASS' if all(item['pass'] for item in checks) else 'FAIL', 'checks': checks,
              'before_artifact_signatures': before_artifacts, 'after_artifact_signatures': after_artifacts,
              'scope': 'All scene Material/Texture docs with GUID normalized to stable URI, full source bytes/import settings, and exact Texture artifact sections.',
              'limits': ['Artifact cache-key/container filenames differ across projects; compare decoded descriptor/subresources/pixel sections.',
                         'This proves persisted asset semantics/payload parity; visible render and fresh Editor reload are separate gates.']}
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'], 'checks': len(checks), 'texture_payloads': len(before_artifacts),
                      'failures': [item for item in checks if not item['pass']]}))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
