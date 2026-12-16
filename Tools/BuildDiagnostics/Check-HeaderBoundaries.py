"""Check first-party textual include reachability without invoking CMake, codegen or a compiler.

Both conditional branches are traversed. Macro includes, external include trees and build-specific
include search order are not modeled; generated files are inspected exactly as they exist on disk.
This is a boundary regression check, not proof of standalone header compilation or performance.
"""
import argparse
import collections
import json
import os
import pathlib
import re
import sys


def Key(path):
    return path.as_posix().lower()


def FindChain(graph, source, target):
    previous = {source: None}
    pending = collections.deque([source])
    while pending:
        current = pending.popleft()
        if current == target:
            chain = []
            while current is not None:
                chain.append(current)
                current = previous[current]
            return list(reversed(chain))
        for child in sorted(graph.get(current, ())):
            if child not in previous:
                previous[child] = current
                pending.append(child)
    return []


def CyclicEdges(graph):
    """Return edges inside strongly connected components, using iterative traversal."""
    visited = set()
    order = []
    reverse = {node: set() for node in graph}
    for node, children in graph.items():
        for child in children:
            reverse[child].add(node)
    for node in sorted(graph):
        if node in visited:
            continue
        visited.add(node)
        stack = [(node, iter(sorted(graph[node])))]
        while stack:
            current, children = stack[-1]
            child = next(children, None)
            if child is None:
                order.append(current)
                stack.pop()
            elif child not in visited:
                visited.add(child)
                stack.append((child, iter(sorted(graph[child]))))
    visited.clear()
    components = []
    for node in reversed(order):
        if node in visited:
            continue
        members = set()
        pending = [node]
        visited.add(node)
        while pending:
            current = pending.pop()
            members.add(current)
            for child in reverse[current]:
                if child not in visited:
                    visited.add(child)
                    pending.append(child)
        if len(members) > 1 or node in graph[node]:
            edges = sorted((source, target) for source in members for target in graph[source] if target in members)
            components.append((sorted(members), edges))
    return sorted(components)


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[2])
    parser.add_argument('--output', type=pathlib.Path, required=True)
    parser.add_argument('--contracts', type=pathlib.Path, help='JSON list of {source, target} forbidden paths, relative to root')
    parser.add_argument('--milestone', choices=['M1', 'M2', 'M3', 'M4', 'M5'], help='Include contracts through this milestone')
    parser.add_argument('--baseline-cycles', type=pathlib.Path, help='Earlier report used to reject newly cyclic edges')
    parser.add_argument('--inspect', action='append', default=[], help='Relative header whose reachable first-party files should be listed')
    args = parser.parse_args()
    root = args.root.resolve()
    scan_roots = ['Engine/Inc', 'Engine/Src', 'Editor/Inc', 'Editor/Src', 'Player', 'Test', 'AiluHeadTool', 'Plugins']
    suffixes = {'.h', '.hpp', '.hxx', '.inl', '.cpp', '.cxx', '.cc'}
    files = {}
    for directory in scan_roots:
        for path in (root / directory).rglob('*'):
            if path.is_file() and path.suffix.lower() in suffixes and 'Ext' not in path.relative_to(root).parts:
                files[Key(path)] = path
    include_roots = [root / directory for directory in ['Engine/Inc', 'Editor/Inc', 'Engine', 'Editor', '.', 'Engine/Src', 'Editor/Src']]
    include_pattern = re.compile(r'^\s*#\s*include\s*([<"])([^>"\r\n]+)[>"]', re.MULTILINE)
    graph = {}
    unresolved_quotes = []
    reflection_outputs = []
    for key, path in sorted(files.items()):
        source = path.read_text(encoding='utf-8-sig', errors='replace')
        source = re.sub(r'/\*.*?\*/', '', source, flags=re.DOTALL)
        graph[key] = set()
        for delimiter, value in include_pattern.findall(source):
            if value.startswith('generated/') and value.endswith('.gen.h') and 'generated' not in path.parts:
                expected_header = path.parent / 'generated' / (path.stem + '.gen.h')
                expected_source = expected_header.with_suffix('.cpp')
                reflection_outputs.append(dict(source=path.relative_to(root).as_posix(), include=value,
                                               name_matches=value == 'generated/' + path.stem + '.gen.h',
                                               missing=[candidate.relative_to(root).as_posix()
                                                        for candidate in [expected_header, expected_source] if Key(candidate) not in files]))
            search_roots = ([path.parent] if delimiter == '"' else []) + include_roots
            candidates = [Key(pathlib.Path(os.path.abspath(directory / value))) for directory in search_roots]
            resolved = next((candidate for candidate in candidates if candidate in files), None)
            if resolved is not None:
                graph[key].add(resolved)
            elif delimiter == '"':
                unresolved_quotes.append({'source': path.relative_to(root).as_posix(), 'include': value})

    def Relative(key):
        return files[key].relative_to(root).as_posix()

    contracts = json.loads(args.contracts.read_text(encoding='utf-8-sig')) if args.contracts else []
    checks = []
    for contract in contracts:
        if args.milestone and contract.get('milestone', 'M1') > args.milestone:
            continue
        mode = contract.get('mode', 'transitive')
        if mode not in ('direct', 'transitive'):
            parser.error('Unknown contract mode: ' + mode)
        source, target = [Key((root / contract[name]).resolve()) for name in ['source', 'target']]
        missing = [contract[name] for name, key in [('source', source), ('target', target)] if key not in files]
        chain = []
        if not missing:
            if mode == 'direct':
                chain = [source, target] if target in graph[source] else []
            else:
                chain = FindChain(graph, source, target)
        checks.append(dict(source=contract['source'], target=contract['target'], mode=mode, passed=not missing and not chain,
                           missing=missing, chain=[Relative(key) for key in chain]))
    cycles = CyclicEdges(graph)
    cycle_reports = [dict(members=[Relative(key) for key in members],
                          edges=[[Relative(source), Relative(target)] for source, target in edges]) for members, edges in cycles]
    new_cycle_edges = []
    if args.baseline_cycles:
        baseline = json.loads(args.baseline_cycles.read_text(encoding='utf-8-sig'))
        if 'include_cycles' not in baseline:
            parser.error('Baseline report does not contain include_cycles')
        previous = {tuple(edge) for cycle in baseline['include_cycles'] for edge in cycle['edges']}
        new_cycle_edges = sorted([Relative(source), Relative(target)] for _, edges in cycles for source, target in edges
                                 if (Relative(source), Relative(target)) not in previous)
    inspected = []
    for value in args.inspect:
        source = Key((root / value).resolve())
        if source not in files:
            parser.error('Inspection source does not exist in scanned roots: ' + value)
        seen = {source}
        pending = [source]
        while pending:
            for child in graph.get(pending.pop(), ()):
                if child not in seen:
                    seen.add(child)
                    pending.append(child)
        inspected.append(dict(source=value, reachable_count=len(seen) - 1, reachable=sorted(Relative(key) for key in seen - {source})))
    result = dict(evidence='textual include graph; not compiler preprocessing or an After performance capture',
                  files=len(files), edges=sum(map(len, graph.values())), checks=checks, inspected=inspected,
                  include_cycles=cycle_reports, new_cyclic_edges=new_cycle_edges,
                  reflection_outputs=reflection_outputs,
                  unresolved_quoted_includes=unresolved_quotes)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    failed = sum(not check['passed'] for check in checks)
    print(json.dumps(dict(files=len(files), edges=result['edges'], checks=len(checks), failed=failed,
                          include_cycles=len(cycle_reports), new_cyclic_edges=len(new_cycle_edges),
                          reflection_owners=len(reflection_outputs), pending_generated_outputs=sum(len(row['missing']) for row in reflection_outputs),
                          unresolved_quoted_includes=len(unresolved_quotes), output=str(args.output)), ensure_ascii=False))
    return 1 if failed or new_cycle_edges else 0


if __name__ == '__main__':
    sys.exit(Main())
