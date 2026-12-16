"""Snapshot selected vcxproj files and MSVC tracked file dependencies; predict invalidation without touching headers."""
import collections
import json
import pathlib
import shutil
import sys
import xml.etree.ElementTree as xml

directory = pathlib.Path(sys.argv[1])
capture = json.loads((directory / 'capture.json').read_text(encoding='utf-8-sig'))
root = pathlib.Path(capture['binary_directory'])
repository = pathlib.Path(capture['repository'])
selected = {row['file'] for row in json.loads((directory / 'projects.json').read_text(encoding='utf-8'))}
namespace = {'ms': 'http://schemas.microsoft.com/developer/msbuild/2003'}
project_inventory = []
reads = collections.defaultdict(set)
writes = collections.defaultdict(set)
snapshots = directory / 'dependency-snapshot'
snapshots.mkdir(exist_ok=True)


def norm(value):
    return value.replace('\\', '/').lower()


def tlog_blocks(path):
    sources = []
    for line in path.read_text(encoding='utf-16').splitlines():
        if line.startswith('^'):
            sources = [norm(item) for item in line[1:].split('|')]
        elif line and sources:
            yield sources, norm(line)


for filename in sorted(selected):
    path = pathlib.Path(filename)
    if path.suffix != '.vcxproj':
        continue
    target_dir = snapshots / path.stem
    target_dir.mkdir(exist_ok=True)
    shutil.copy2(path, target_dir / path.name)
    tree = xml.parse(path)
    references = [item.attrib['Include'] for item in tree.findall('.//ms:ProjectReference[@Include]', namespace)]
    groups = []
    for group in tree.findall('.//ms:ItemDefinitionGroup', namespace):
        condition = group.attrib.get('Condition', '')
        if condition and 'Debug|x64' not in condition:
            continue
        compile_item = group.find('ms:ClCompile', namespace)
        if compile_item is not None:
            groups.append({child.tag.split('}')[-1]: child.text for child in compile_item})
    sources = [item.attrib['Include'] for item in tree.findall('.//ms:ClCompile[@Include]', namespace)]
    project_inventory.append(dict(project=filename, references=references, sources=sources, debug_compile_settings=groups))
    for candidate in path.parent.rglob('*CL.*.tlog'):
        if '.read.' not in candidate.name.lower() and '.write.' not in candidate.name.lower():
            continue
        # CMake generated projects use <target>.dir/<config>/<target>.tlog.
        if candidate.parent.name.lower() != path.stem.lower() + '.tlog' or candidate.parent.parent.name.lower() != 'debug':
            continue
        shutil.copy2(candidate, target_dir / candidate.name)
        destination = reads if '.read.' in candidate.name else writes
        for source_files, dependency in tlog_blocks(candidate):
            for source in source_files:
                destination[source].add(dependency)

reverse = collections.defaultdict(set)
for source, dependencies in reads.items():
    for dependency in dependencies:
        reverse[dependency].add(source)
for source, outputs in writes.items():
    reverse[source].update(outputs)

tu_work = {norm(row['path']): row['work_s'] for row in json.loads((directory / 'translation-units.json').read_text(encoding='utf-8'))}
impacts = []
for header in sorted(reverse):
    if (not header.endswith(('.h', '.hpp', '.inl', '.hxx')) or not header.startswith(norm(str(repository)) + '/')
            or '/engine/ext/' in header):
        continue
    visited = {header}
    pending = [header]
    while pending:
        current = pending.pop()
        for dependent in reverse.get(current, ()):
            if dependent not in visited:
                visited.add(dependent)
                pending.append(dependent)
    affected = sorted(visited & reads.keys())
    impacts.append(dict(header=header, direct_source_count=len(reverse[header] & reads.keys()),
                        affected_source_count=len(affected), affected_sources=affected,
                        affected_baseline_work_s=sum(tu_work.get(source, 0) for source in affected),
                        through_pch=any(item.endswith('.pch') for item in visited)))
impacts.sort(key=lambda item: (-item['affected_source_count'], -item['affected_baseline_work_s']))
for name, value in [('project-inventory', project_inventory), ('header-invalidation', impacts),
                    ('tracked-dependencies', {source: sorted(dependencies) for source, dependencies in reads.items()})]:
    (directory / (name + '.json')).write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')
print(json.dumps(dict(projects=len(project_inventory), tracked_sources=len(reads), headers=len(impacts))))
