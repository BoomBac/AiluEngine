"""Hash tracked and untracked first-party compile inputs, without changing them.

Generated files are recorded separately: normal reflection codegen may update them.
This is an endpoint consistency check, not proof against edits reverted mid-build.
"""
import hashlib
import json
import pathlib
import subprocess
import sys


def Snapshot(repository, directory, phase):
    repository = pathlib.Path(repository).resolve()
    directory = pathlib.Path(directory)
    names = subprocess.check_output(
        ['git', '-C', str(repository), 'ls-files', '-z', '--cached', '--others', '--exclude-standard']
    ).decode('utf-8').split('\0')
    inputs = {}
    generated = {}
    for name in sorted(set(names)):
        path = repository / name
        if not name or not path.is_file() or name.startswith('Engine/Ext/'):
            continue
        if path.suffix.lower() not in ('.h', '.hpp', '.hxx', '.inl', '.cpp', '.c', '.cc', '.cxx', '.cmake') and path.name not in (
            'CMakeLists.txt', 'CMakePresets.json', 'CMakeUserPresets.json', 'Directory.Build.props', 'Directory.Build.targets'
        ):
            continue
        destination = generated if '/generated/' in name else inputs
        destination[name] = hashlib.sha256(path.read_bytes()).hexdigest()
    snapshot = dict(inputs=inputs, generated=generated)
    (directory / f'source-{phase}-hashes.json').write_text(json.dumps(snapshot, indent=2), encoding='utf-8')
    if phase == 'after':
        before = json.loads((directory / 'source-before-hashes.json').read_text(encoding='utf-8'))
        audit = {}
        for category in ('inputs', 'generated'):
            old = before[category]
            new = snapshot[category]
            audit[category] = dict(before_count=len(old), after_count=len(new),
                                   changed=[name for name in sorted(old.keys() | new.keys()) if old.get(name) != new.get(name)])
        (directory / 'source-audit.json').write_text(json.dumps(audit, indent=2), encoding='utf-8')
    print(f'{phase}: {len(inputs)} first-party inputs, {len(generated)} generated inputs hashed')


if __name__ == '__main__':
    Snapshot(*sys.argv[1:])
