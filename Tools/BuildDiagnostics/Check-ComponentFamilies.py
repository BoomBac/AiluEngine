"""Static component-family contracts. No compiler, build, codegen or test executable is invoked.

Textual includes traverse both conditional branches. External includes, macro includes and the
actual compiler include-search order are not modeled; unresolved paths are reported, not proved safe.
"""
import argparse
import collections
import hashlib
import json
import os
import pathlib
import re


def Read(path):
    return path.read_text(encoding='utf-8-sig', errors='strict')


def Closure(graph, start):
    seen = set()
    pending = list(graph.get(start, ()))
    while pending:
        current = pending.pop()
        if current not in seen:
            seen.add(current)
            pending.extend(graph.get(current, ()))
    return seen


def BuildGraph(root, overrides):
    roots = ['Engine/Inc', 'Engine/Src', 'Editor/Inc', 'Editor/Src', 'Player', 'Plugins', 'Test', 'Tools', 'AiluHeadTool', 'AiluMath']
    suffixes = {'.h', '.hpp', '.hxx', '.inl', '.cpp', '.cxx', '.cc'}
    files = {}
    for directory in roots:
        for path in (root / directory).rglob('*'):
            if path.is_file() and path.suffix.lower() in suffixes and 'Ext' not in path.relative_to(root).parts:
                files[path.relative_to(root).as_posix().lower()] = path
    include_roots = [root / value for value in ['Engine/Inc', 'Editor/Inc', 'Engine', 'Editor', '.', 'Engine/Src', 'Editor/Src']]
    include_roots.extend(sorted((root / 'Plugins').glob('*/Inc')))
    graph, unresolved, texts = {}, [], {}
    for key, path in sorted(files.items()):
        source = overrides.get(key, Read(path))
        texts[key] = source
        graph[key] = set()
        source = re.sub(r'/\*.*?\*/', '', source, flags=re.DOTALL)
        for delimiter, value in re.findall(r'^\s*#\s*include\s*([<"])([^>"\r\n]+)[>"]', source, re.MULTILINE):
            value = value.replace('\\', '/')
            candidates = ([path.parent] if delimiter == '"' else []) + include_roots
            found = None
            for parent in candidates:
                candidate = pathlib.Path(os.path.abspath(parent / value))
                if candidate.is_relative_to(root):
                    relative = candidate.relative_to(root).as_posix().lower()
                    if relative in files:
                        found = relative
                        break
            if found is not None:
                graph[key].add(found)
            elif delimiter == '"':
                unresolved.append({'source': path.relative_to(root).as_posix(), 'include': value})
    return files, texts, graph, unresolved


def Units(source):
    result = {}
    pattern = r'^        (?:(AENUM|ASTRUCT)\(\)\n        )?(?:enum class|struct(?: AILU_API)?) (\w+)'
    for match in re.finditer(pattern, source, re.MULTILINE):
        end = source.index('\n        };', match.end()) + len('\n        };')
        start = match.start()
        if match.group(2) == 'CCharacterController3D':
            start = source.rfind('        // Configuration only.', 0, start)
        if match.group(2) in result:
            raise ValueError('Duplicate definition: ' + match.group(2))
        result[match.group(2)] = {'kind': match.group(1), 'body': source[start:end]}
    return result


def Normalize(body):
    body = re.sub(r'\bRender::(?=Mesh\b|SkeletonMesh\b|Material\b|RenderTexture\b|Camera\b)', '', body)
    return body.replace('Math::Colors::', 'Colors::')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[2])
    parser.add_argument('--output', type=pathlib.Path, required=True)
    parser.add_argument('--baseline-source', type=pathlib.Path, help='Capture original aggregate graph before consumer migration')
    parser.add_argument('--types-baseline', type=pathlib.Path)
    parser.add_argument('--pending-codegen', action='store_true')
    parser.add_argument('--families-only', action='store_true', help='M1: defer consumer migration checks')
    args = parser.parse_args()
    root = args.root.resolve()
    config = json.loads(Read(root / 'Tools/BuildDiagnostics/ComponentFamilyContracts.json'))
    aggregate = 'engine/inc/scene/component.h'
    overrides = {aggregate: Read(args.baseline_source)} if args.baseline_source else {}
    files, texts, graph, unresolved = BuildGraph(root, overrides)
    reverse = collections.defaultdict(set)
    for source, children in graph.items():
        for child in children:
            reverse[child].add(source)

    def Names(keys):
        return sorted(files[key].relative_to(root).as_posix() for key in keys)

    def Metric(key):
        return {'direct': Names(reverse[key]), 'reachable': Names(Closure(reverse, key))}

    result = {'evidence': 'textual static graph, not preprocessing, actual TUs, compilation or performance',
              'files': len(files), 'aggregate': Metric(aggregate), 'families': {}, 'errors': [], 'unresolved': unresolved}
    if not args.baseline_source:
        family_keys = ['engine/inc/scene/components/' + name.lower() + 'components.h' for name in config['families']]
        if graph[aggregate] != set(family_keys) | {'engine/inc/scene/componenttypes.h'}:
            result['errors'].append('Compatibility aggregate must contain exactly the family and ID contracts')
        if Units(texts[aggregate]) or 'generated/Component.gen.h' in texts[aggregate]:
            result['errors'].append('Compatibility aggregate still owns definitions or generated output')
        definitions = {}
        for name, expected in config['families'].items():
            key = 'engine/inc/scene/components/' + name.lower() + 'components.h'
            found = Units(texts[key])
            result['families'][name] = Metric(key)
            if set(found) != set(expected):
                result['errors'].append('Definition ownership mismatch: ' + name)
            for type_name, value in found.items():
                if type_name in definitions:
                    result['errors'].append('Duplicate type: ' + type_name)
                definitions[type_name] = value
            reachable = Closure(graph, key)
            forbidden = reachable.intersection(set(family_keys) | {aggregate})
            if forbidden:
                result['errors'].append('Family dependency: ' + key + ' -> ' + ', '.join(Names(forbidden)))
            if not texts[key].startswith('#pragma once'):
                result['errors'].append('Missing protection: ' + key)
            includes = re.findall(r'^\s*#\s*include\s*[<"]([^>"\r\n]+)', texts[key], re.MULTILINE)
            reflected = any(value['kind'] for value in found.values())
            generated = 'generated/' + name + 'Components.gen.h'
            if reflected and (not includes or includes[-1] != generated):
                result['errors'].append('Generated include must be last: ' + key)
            if not args.pending_codegen and reflected:
                for suffix in ['.h', '.cpp']:
                    if not (root / 'Engine/Inc/Scene/Components/generated' / (name + 'Components.gen' + suffix)).is_file():
                        result['errors'].append('Missing generated output: ' + name + suffix)
        if args.types_baseline:
            baseline = json.loads(Read(args.types_baseline))
            if set(baseline) != set(definitions):
                result['errors'].append('Type identity set changed')
            for name in baseline.keys() & definitions.keys():
                if baseline[name]['kind'] != definitions[name]['kind'] or Normalize(baseline[name]['body']) != Normalize(definitions[name]['body']):
                    result['errors'].append('Type body/annotation changed: ' + name)
        allowlist = {value.lower() for value in config['aggregate_allowlist']}
        if not args.families_only:
            for source in Closure(reverse, aggregate):
                if files[source].suffix.lower() in {'.h', '.hpp', '.hxx', '.inl'}:
                    result['errors'].append('Header reaches aggregate: ' + source)
            for source in reverse[aggregate] - allowlist:
                if args.pending_codegen and source == 'engine/inc/scene/generated/component.gen.cpp':
                    result['deferred_generated'] = source
                else:
                    result['errors'].append('Aggregate consumer outside allowlist: ' + source)
        if not args.pending_codegen:
            for row in unresolved:
                source, include = row['source'].lower(), row['include'].lower()
                if source.startswith('engine/inc/scene/components/') or 'scene/components/' in include or include.endswith('component.h'):
                    result['errors'].append('Unresolved component include: ' + row['source'] + ' -> ' + row['include'])
            for suffix in ['.h', '.cpp']:
                if (root / ('Engine/Inc/Scene/generated/Component.gen' + suffix)).exists():
                    result['errors'].append('Superseded generated output remains: ' + suffix)
        result['type_count'] = len(definitions)
        result['type_fingerprints'] = {name: hashlib.sha256(Normalize(value['body']).encode('utf-8')).hexdigest()
                                       for name, value in definitions.items()}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(json.dumps({'files': len(files), 'aggregate_direct': len(result['aggregate']['direct']),
                      'aggregate_reachable': len(result['aggregate']['reachable']), 'errors': result['errors'],
                      'unresolved': len(unresolved), 'output': str(args.output)}, ensure_ascii=False))
    return bool(result['errors'])


if __name__ == '__main__':
    raise SystemExit(Main())
