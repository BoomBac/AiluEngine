"""Compare full texture semantics/content across the deliberate immutable texture URI migration."""
import argparse
import json
from pathlib import Path

from m3_asset_parity import Digest, Inspect


def NormalizeProject(root):
    documents, artifacts = Inspect(root)
    textures, labels = {}, []
    for uri, document in documents.items():
        if '/Textures/' not in uri:
            continue
        body = dict(document)
        header = dict(body['_header'])
        labels.append({'uri': uri, 'name': header.pop('_asset_name'), 'identity': header.pop('_guid')})
        body['_header'] = header
        textures[uri] = Digest(json.dumps(body, sort_keys=True, separators=(',', ':')).encode())

    def Convert(value):
        if isinstance(value, str) and value in textures:
            return {'texture_semantics_sha256': textures[value]}
        if isinstance(value, list):
            items = [Convert(item) for item in value]
            return sorted(items, key=lambda item: json.dumps(item, sort_keys=True)) if items and isinstance(items[0], dict) else items
        if isinstance(value, dict):
            return {key: Convert(item) for key, item in value.items()}
        return value

    return {uri: Convert(document) for uri, document in documents.items() if '/Materials/' in uri}, textures, artifacts, labels


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('before', 'after', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        parser.error('Use a fresh report path')
    before, old_textures, old_artifacts, old_labels = NormalizeProject(args.before)
    after, new_textures, new_artifacts, new_labels = NormalizeProject(args.after)
    checks = [{'name': 'nonempty_material_texture_documents', 'pass': len(before) >= 2 and len(old_textures) >= 9},
              {'name': 'same_material_membership', 'pass': set(before) == set(after)},
              {'name': 'same_full_texture_semantics_and_encoded_source',
               'pass': set(old_textures.values()) == set(new_textures.values())},
              {'name': 'exact_texture_artifact_payloads_preserved',
               'pass': len(old_artifacts) >= 9 and set(old_artifacts) <= set(new_artifacts)}]
    checks.extend({'name': uri + '_same_material_semantics_and_texture_bindings', 'pass': body == after.get(uri)}
                  for uri, body in before.items())
    report = {'status': 'PASS' if all(check['pass'] for check in checks) else 'FAIL', 'checks': checks,
              'before_texture_labels': old_labels, 'after_texture_labels': new_labels,
              'before_texture_signatures': old_textures, 'after_texture_signatures': new_textures,
              'before_artifacts': old_artifacts, 'after_artifacts': new_artifacts,
              'scope': 'Complete Texture recipe/source bytes and Material bindings; exact descriptor/subresource/pixel artifact sections.',
              'limits': ['Texture URI/GUID/display filename change deliberately to isolate versions; both sets are retained in this report.',
                         'No texture field except Header GUID/display name is omitted. Material Header names remain compared.',
                         'Representative render, native source and fresh process persistence are separate gates.']}
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'], 'checks': checks}))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
