"""Preserve Editor's configured project-reference closure before/after automatic regeneration.

XML conditions are retained, not evaluated. Actual binlog commands remain authoritative.
"""
import argparse
import datetime
import hashlib
import json
import pathlib
import shutil
import xml.etree.ElementTree as xml


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_directory', type=pathlib.Path)
    parser.add_argument('output_directory', type=pathlib.Path)
    parser.add_argument('phase', choices=('before', 'after'))
    args = parser.parse_args()
    build = args.build_directory.resolve()
    output = args.output_directory.resolve()
    if not output.is_relative_to(pathlib.Path('F:/AiluEngine/TestArtifacts').resolve()):
        parser.error('Output must be under F:/AiluEngine/TestArtifacts.')
    pending = [build / 'Editor/Editor.vcxproj']
    seen = set()
    records = []
    namespace = {'ms': 'http://schemas.microsoft.com/developer/msbuild/2003'}
    while pending:
        project = pending.pop().resolve()
        if project in seen:
            continue
        seen.add(project)
        if not project.is_file():
            records.append(dict(path=str(project), missing=True))
            continue
        relative = project.relative_to(build) if project.is_relative_to(build) else pathlib.Path('external') / (
            hashlib.sha256(str(project).encode()).hexdigest()[:16] + '-' + project.name)
        destination = output / ('project-snapshot-' + args.phase) / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(project, destination)
        tree = xml.fromstring(project.read_bytes())
        references = sorted({str((project.parent / item.attrib['Include']).resolve())
                             for item in tree.findall('.//ms:ProjectReference[@Include]', namespace)})
        records.append(dict(path=str(project), snapshot=str(destination), sha256=hashlib.sha256(project.read_bytes()).hexdigest(),
                            references=references, missing=False))
        pending.extend(pathlib.Path(value) for value in references)
    result = dict(captured_at=datetime.datetime.now().astimezone().isoformat(), phase=args.phase,
                  note='Configured XML closure; conditions not evaluated, not a frozen execution DAG.', projects=records)
    (output / ('project-snapshot-' + args.phase + '.json')).write_text(json.dumps(result, ensure_ascii=False, indent=2), encoding='utf-8')
    print(f'{args.phase}: {sum(not row["missing"] for row in records)} configured projects snapshotted')


if __name__ == '__main__':
    Main()
