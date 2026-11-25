"""Read-only AiluEngine asset inventory. Python standard library only."""
import json
import os
from pathlib import Path, PureWindowsPath
import stat

kSchemaVersion = 1


class InputError(ValueError):
    pass


def Guid(value):
    # Guid.cpp preserves opaque strings; only empty/whitespace/null normalize to empty.
    return value if isinstance(value, str) and value.strip() and value.strip() != 'null' else None


def IsLink(path):
    info = path.lstat()
    if not getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
        return path.is_symlink()
    # IO_REPARSE_TAG_CLOUD family is a storage provider, not a filesystem name alias.
    tag = getattr(info, 'st_reparse_tag', 0)
    return tag & 0xffff0fff != 0x9000001a


def HasLinkedAncestor(path):
    path = Path(path).absolute()
    return any(part.exists() and IsLink(part) for part in [path, *path.parents])


def ArrayField(document, key, source, diagnostics):
    value = document.get(key, [])
    if not isinstance(value, list):
        diagnostics.append({'code': 'INVALID_METADATA', 'severity': 'error', 'source': str(source), 'field': key})
        return []
    return value


def SafePath(root, relative):
    if not isinstance(relative, str) or not relative or '\x00' in relative:
        raise InputError('Expected a nonempty relative path')
    if HasLinkedAncestor(root):
        raise InputError('Linked root rejected: ' + str(root))
    native = PureWindowsPath(relative)
    if native.is_absolute() or native.drive or native.root or '..' in native.parts or '://' in relative:
        raise InputError('Path escapes explicit root: ' + relative)
    candidate = root.joinpath(*native.parts)
    if not candidate.resolve().is_relative_to(root.resolve()):
        raise InputError('Path escapes explicit root: ' + relative)
    cursor = root
    for part in native.parts:
        cursor = cursor / part
        if cursor.exists() and IsLink(cursor):
            raise InputError('Linked path rejected: ' + str(cursor))
    return candidate


def ReadJson(path, diagnostics):
    try:
        value = json.loads(path.read_text(encoding='utf-8-sig'))
        return value
    except FileNotFoundError:
        code = 'MISSING_FILE'
    except (PermissionError, OSError):
        code = 'UNREADABLE_FILE'
    except (ValueError, UnicodeError, RecursionError):
        code = 'INVALID_JSON'
    diagnostics.append({'code': code, 'severity': 'error', 'source': str(path)})
    return None


def Walk(root, diagnostics):
    if not root.exists():
        diagnostics.append({'code': 'MISSING_DIRECTORY', 'severity': 'error', 'source': str(root)})
        return
    if IsLink(root):
        diagnostics.append({'code': 'UNSAFE_PATH', 'severity': 'error', 'source': str(root)})
        return
    def WalkError(error):
        diagnostics.append({'code': 'UNREADABLE_DIRECTORY', 'severity': 'error', 'source': error.filename})
    for directory, directories, files in os.walk(root, followlinks=False, onerror=WalkError):
        for name in sorted(directories + files):
            path = Path(directory) / name
            try:
                linked = IsLink(path)
            except OSError:
                diagnostics.append({'code': 'UNREADABLE_FILE', 'severity': 'error', 'source': str(path)})
                linked = True
            if linked:
                diagnostics.append({'code': 'UNSAFE_PATH', 'severity': 'error', 'source': str(path)})
                if name in directories:
                    directories.remove(name)
            elif name in files:
                yield path
        directories.sort()


def LoadGraph(path, diagnostics, gaps):
    if path is None:
        gaps.append('No build graph supplied: document header dependencies are partial; build closure and typed field references unavailable.')
        return None
    path = Path(path).absolute()
    if HasLinkedAncestor(path):
        raise InputError('Linked graph report rejected')
    document = ReadJson(path, diagnostics)
    if document is None:
        return None
    if not isinstance(document, dict) or type(document.get('version')) is not int or document['version'] != 1 or not isinstance(document.get('nodes'), list):
        diagnostics.append({'code': 'UNSUPPORTED_GRAPH_SCHEMA', 'severity': 'error', 'source': str(path)})
        return None
    nodes, references = [], []
    for node in document['nodes']:
        if not isinstance(node, dict) or not Guid(node.get('guid')) or not isinstance(node.get('references'), list):
            diagnostics.append({'code': 'INVALID_GRAPH_NODE', 'severity': 'error', 'source': str(path)})
            continue
        nodes.append(node)
        for reference in node['references']:
            if not isinstance(reference, dict) or not Guid(reference.get('guid')) or reference.get('kind') not in (
                    'runtime_required', 'build_input', 'optional_runtime') or not isinstance(reference.get('origin'), str):
                diagnostics.append({'code': 'INVALID_GRAPH_REFERENCE', 'severity': 'error', 'source': str(path), 'guid': node['guid']})
                continue
            references.append({'source_guid': node['guid'], 'guid': reference['guid'], 'owner_guid': Guid(reference.get('ownerGuid')),
                               'kind': reference['kind'], 'origin': reference['origin'], 'provenance': 'build_graph'})
    gaps.append('Build graph v1 does not export roots or project identity; closure membership is profile-specific, not a deletion oracle.')
    return {'version': 1, 'profile': document.get('profile'), 'graph_hash': document.get('graphHash'), 'roots': None,
            'nodes': sorted(nodes, key=lambda node: node['guid']), 'references': sorted(references, key=lambda item: json.dumps(item, sort_keys=True))}


def Scan(project_file, engine_root, graph_report=None):
    project_file, engine_root = Path(project_file).absolute(), Path(engine_root).absolute()
    diagnostics, gaps, assets, sub_assets, databases = [], [], [], [], []
    if not project_file.is_file() or HasLinkedAncestor(project_file) or not engine_root.is_dir() or HasLinkedAncestor(engine_root):
        raise InputError('Explicit project file and engine asset root must exist and must not be links')
    descriptor = ReadJson(project_file, diagnostics)
    if not isinstance(descriptor, dict) or descriptor.get('_file_version', 1) != 1:
        raise InputError('Unsupported or unreadable project descriptor')
    project_root = project_file.parent
    project_assets = SafePath(project_root, descriptor.get('_asset_directory', 'Assets'))
    project_library = SafePath(project_root, descriptor.get('_library_directory', 'Library'))
    roots = {'project': project_assets, 'engine': engine_root}
    for domain, root in roots.items():
        database = SafePath(project_library, 'AssetDatabase.json') if domain == 'project' else SafePath(root, 'assetdb.alasset')
        entries = ReadJson(database, diagnostics)
        if not isinstance(entries, dict) or not isinstance(entries.get('assets'), list):
            gaps.append(domain + ' AssetDB is missing or malformed; registration coverage unavailable.')
        else:
            for entry in entries['assets']:
                if not isinstance(entry, dict) or not Guid(entry.get('guid')) or not isinstance(entry.get('path'), str) or not isinstance(entry.get('type'), str):
                    diagnostics.append({'code': 'INVALID_ASSET_DB_ENTRY', 'severity': 'error', 'source': str(database)})
                    continue
                try:
                    prefix = domain + '://'
                    if not entry['path'].startswith(prefix):
                        raise InputError('Incorrect domain')
                    target = SafePath(root, entry['path'][len(prefix):])
                    databases.append({**entry, 'source': str(database), 'system_path': str(target)})
                    if not target.exists():
                        diagnostics.append({'code': 'MISSING_DOCUMENT', 'severity': 'error', 'source': str(target), 'guid': entry['guid']})
                except InputError:
                    diagnostics.append({'code': 'INVALID_URI', 'severity': 'error', 'source': str(database), 'path': entry['path']})
        for path in Walk(root, diagnostics):
            registered = {entry['system_path'] for entry in databases}
            if (path.suffix.lower() != '.alasset' and str(path) not in registered) or path == database:
                continue
            document = ReadJson(path, diagnostics)
            if document is None:
                continue
            header = document.get('_header') if isinstance(document, dict) else None
            if not isinstance(header, dict):
                diagnostics.append({'code': 'MISSING_HEADER', 'severity': 'error', 'source': str(path)})
                continue
            guid = Guid(header.get('_guid'))
            if not guid:
                diagnostics.append({'code': 'MISSING_GUID', 'severity': 'error', 'source': str(path)})
            if header.get('_format_version', 1) != 1:
                diagnostics.append({'code': 'UNSUPPORTED_DOCUMENT_VERSION', 'severity': 'error', 'source': str(path)})
            asset_type = header.get('_asset_type')
            if not isinstance(asset_type, str) or not asset_type:
                diagnostics.append({'code': 'MISSING_ASSET_TYPE', 'severity': 'error', 'source': str(path)})
            asset = {'guid': guid, 'type': asset_type, 'uri': domain + '://' + path.relative_to(root).as_posix(), 'source': str(path),
                     'domain': domain, 'document_version': header.get('_format_version', 1), 'document': document}
            assets.append(asset)
            if guid and isinstance(asset_type, str) and asset_type.endswith(('::Mesh', '::SkeletonMesh')):
                for material_index, material in enumerate(ArrayField(document, '_embedded_materials', path, diagnostics)):
                    if not isinstance(material, dict) or not isinstance(material.get('_local_id'), str) or not material['_local_id']:
                        gaps.append(asset['uri'] + ': embedded material without local_id cannot be identified.')
                        continue
                    identities = [(material['_local_id'], 'embedded_material')]
                    slots = ArrayField(material, '_legacy_slots', path, diagnostics)
                    if document.get('_material_identity_version', 0) == 0 and not slots and type(material.get('_slot')) is int:
                        slots = [material['_slot']]
                    identities += [(str(slot), 'legacy_alias') for slot in slots if type(slot) is int and 0 <= slot <= 65535]
                    for local_id, identity in identities:
                        sub_assets.append({'guid': guid + ':EmbeddedMaterial:' + local_id, 'owner_guid': guid, 'identity': identity, 'source': str(path), 'definition': '_embedded_materials[' + str(material_index) + ']'})
            if guid and isinstance(asset_type, str) and asset_type.endswith('::SpriteAtlas'):
                for sprite_index, sprite in enumerate(ArrayField(document, '_sprites', path, diagnostics)):
                    if isinstance(sprite, dict) and Guid(sprite.get('_guid')):
                        sub_assets.append({'guid': sprite['_guid'], 'owner_guid': guid, 'identity': 'sprite', 'source': str(path), 'definition': '_sprites[' + str(sprite_index) + ']'})
    registrations = {}
    for entry in databases:
        registrations.setdefault(entry['guid'], set()).add((entry['path'], entry['type']))
    for guid, records in registrations.items():
        if len(records) > 1:
            diagnostics.append({'code': 'DUPLICATE_GUID', 'severity': 'error', 'guid': guid,
                                'registrations': [{'path': uri, 'type': asset_type} for uri, asset_type in sorted(records)]})
    identities = {}
    for item in assets + sub_assets:
        if item['guid']:
            identities.setdefault(item['guid'], set()).add(item['source'])
    for guid, sources in identities.items():
        if len(sources) > 1:
            diagnostics.append({'code': 'DUPLICATE_GUID', 'severity': 'error', 'guid': guid, 'sources': sorted(sources)})
    definitions = {}
    for item in sub_assets:
        definitions.setdefault((item['guid'], item['source']), set()).add(item['definition'])
    for (guid, source), origins in definitions.items():
        if len(origins) > 1:
            diagnostics.append({'code': 'DUPLICATE_SUBASSET_IDENTITY', 'severity': 'error', 'guid': guid,
                                'source': source, 'definitions': sorted(origins)})
    graph = LoadGraph(graph_report, diagnostics, gaps)
    return {'schema': 'ailu.asset_doctor.scan', 'version': kSchemaVersion,
            'inputs': {'project_file': str(project_file), 'engine_root': str(engine_root), 'graph_report': str(graph_report) if graph_report else None},
            'assets': sorted(assets, key=lambda item: item['uri']), 'sub_assets': sorted(sub_assets, key=lambda item: (item['guid'], item['source'])),
            'database_entries': sorted(databases, key=lambda item: (item['guid'], item['path'])), 'graph': graph,
            'diagnostics': sorted(diagnostics, key=lambda item: json.dumps(item, sort_keys=True)), 'coverage_gaps': sorted(set(gaps))}


def Finding(rule, severity, evidence, confidence='confirmed', **fields):
    return {'rule_id': rule, 'severity': severity, 'evidence': evidence, 'confidence': confidence, **fields}


def Diagnose(scan, dependency_report=None):
    """Add evidence-backed rules/indexes without mutating the scan or resolving runtime objects."""
    findings = [Finding(item['code'], item['severity'], item) for item in scan['diagnostics']]
    gaps = list(scan['coverage_gaps'])
    assets = {item['guid']: item for item in scan['assets'] if item['guid']}
    owners = {item['guid']: item['owner_guid'] for item in scan['sub_assets']}
    references = list(scan['graph']['references']) if scan['graph'] else []
    graph_sources = {item['guid'] for item in scan['graph']['nodes']} if scan['graph'] else set()
    for asset in scan['assets']:
        guid, document = asset['guid'], asset['document']
        if not guid:
            continue
        metadata_errors = []
        dependencies = ArrayField(document.get('_header', {}), '_dependencies', asset['source'], metadata_errors)
        findings += [Finding(item['code'], item['severity'], item) for item in metadata_errors]
        for dependency in dependencies:
            if not isinstance(dependency, dict) or not Guid(dependency.get('_guid')):
                findings.append(Finding('INVALID_METADATA', 'error', {'source': asset['source'], 'field': '_header._dependencies'}))
                continue
            kind = dependency.get('_type', 'kRuntime')
            kinds = ['build_input'] if kind == 'kBuild' else ['runtime_required']
            if kind not in ('kRuntime', 'kBuild', 'kBuildAndRuntime', 'kHard', 'kSoft', 'kEditorOnly'):
                findings.append(Finding('INVALID_METADATA', 'error', {'source': asset['source'], 'field': '_dependencies._type', 'value': kind}))
                continue
            if guid not in graph_sources:
                for edge_kind in kinds:
                    references.append({'source_guid': guid, 'guid': dependency['_guid'], 'owner_guid': None, 'kind': edge_kind,
                                       'origin': 'Header.Dependencies', 'provenance': 'document_header'})
        if guid not in graph_sources:
            gaps.append(asset['uri'] + ': only header dependencies available; type-specific and dynamic references not reconstructed.')
    for entry in scan['database_entries']:
        matches = [asset for asset in scan['assets'] if asset['uri'] == entry['path']]
        if matches and any(asset['guid'] != entry['guid'] or asset['type'] != entry['type'] for asset in matches):
            findings.append(Finding('HEADER_MISMATCH', 'error', {'database': entry['source'], 'path': entry['path'], 'guid': entry['guid']}))
    forward, reverse = {}, {}
    known = set(assets) | set(owners) | graph_sources
    for reference in references:
        source = reference['source_guid']
        target = reference['owner_guid'] or owners.get(reference['guid']) or reference['guid']
        reference = {**reference, 'resolved_guid': target}
        forward.setdefault(source, []).append(reference)
        reverse.setdefault(target, []).append(reference)
        if reference['guid'] not in known and target not in known:
            findings.append(Finding('MISSING_REFERENCE', 'warning' if reference['kind'] == 'optional_runtime' else 'error', reference))
        if reference['owner_guid'] and reference['guid'] in owners and reference['owner_guid'] != owners[reference['guid']]:
            findings.append(Finding('SUBASSET_OWNER_MISMATCH', 'error', reference))
    # Iterative DFS: bounded by node/edge count; deep/cyclic graphs do not consume Python recursion depth.
    state, emitted = {}, set()
    for start in sorted(set(forward) | set(reverse)):
        if state.get(start):
            continue
        active, positions, stack = [start], {start: 0}, [(start, iter(sorted({edge['resolved_guid'] for edge in forward.get(start, [])})))]
        state[start] = 1
        while stack:
            node, iterator = stack[-1]
            target = next(iterator, None)
            if target is None:
                state[node] = 2
                stack.pop()
                positions.pop(node, None)
                active.pop()
            elif state.get(target) == 1:
                cycle = active[positions[target]:] + [target]
                key = tuple(sorted(cycle[:-1]))
                if key not in emitted:
                    findings.append(Finding('REFERENCE_CYCLE', 'warning', {'chain': cycle}))
                    emitted.add(key)
            elif not state.get(target):
                state[target] = 1
                positions[target] = len(active)
                active.append(target)
                stack.append((target, iter(sorted({edge['resolved_guid'] for edge in forward.get(target, [])}))))
    candidates = []
    if scan['graph']:
        for guid in sorted(set(assets) - graph_sources):
            candidates.append({'guid': guid, 'uri': assets[guid]['uri'], 'status': 'outside_supplied_build_closure_candidate',
                               'confidence': 'partial', 'safe_to_delete': False})
        gaps.append('Unused candidates do not cover dynamic script paths, other profiles or additionalAssets; graph v1 exports no roots.')
    if dependency_report:
        path = Path(dependency_report).absolute()
        if HasLinkedAncestor(path):
            raise InputError('Linked dependency report rejected')
        errors = []
        report = ReadJson(path, errors)
        findings += [Finding(item['code'], item['severity'], item) for item in errors]
        if not isinstance(report, dict) or report.get('version') != 1 or not isinstance(report.get('diagnostics'), list):
            findings.append(Finding('UNSUPPORTED_DEPENDENCY_REPORT', 'error', {'source': str(path)}))
        else:
            for diagnostic in report['diagnostics']:
                if not isinstance(diagnostic, dict) or not isinstance(diagnostic.get('code'), str) or diagnostic.get('severity') not in ('error', 'warning'):
                    findings.append(Finding('INVALID_DEPENDENCY_DIAGNOSTIC', 'error', {'source': str(path)}))
                    continue
                findings.append(Finding('BUILD_GRAPH.' + diagnostic['code'], diagnostic['severity'], diagnostic,
                                        'producer_report', producer_source=str(path)))
    return {**scan, 'diagnostics': sorted(findings, key=lambda item: json.dumps(item, sort_keys=True)),
            'coverage_gaps': sorted(set(gaps)), 'forward': dict(sorted(forward.items())), 'reverse': dict(sorted(reverse.items())),
            'unused_candidates': candidates}


def ReferenceChain(report, source_guid, target_guid):
    """Deterministic shortest chain; absent means unreachable within supplied coverage."""
    from collections import deque
    pending, previous = deque([source_guid]), {source_guid: None}
    while pending:
        current = pending.popleft()
        if current == target_guid:
            chain = []
            while current is not None:
                chain.append(current)
                current = previous[current]
            return list(reversed(chain))
        for edge in sorted(report['forward'].get(current, []), key=lambda item: item['resolved_guid']):
            target = edge['resolved_guid']
            if target not in previous:
                previous[target] = current
                pending.append(target)
    return None
