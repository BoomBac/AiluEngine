"""Verify strict Shader package failure contracts against a disposable package copy."""
import argparse
import copy
import json
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import tempfile
import uuid


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', required=True, type=Path)
    parser.add_argument('--tool', required=True, type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    package = args.package.resolve()
    tool = args.tool.resolve()
    original = json.loads((package / 'Data/manifest.json').read_text(encoding='utf-8'))
    if not original.get('strictShaders'):
        raise RuntimeError('A strict package is required')
    results = []
    fixture = (Path(tempfile.gettempdir()) / ('AiluShaderFailure_' + uuid.uuid4().hex)).resolve()
    fixture.mkdir()
    try:
        if not fixture.is_relative_to(Path(tempfile.gettempdir()).resolve()):
            raise RuntimeError('Fixture escaped the system temporary directory')
        shutil.copytree(package / 'Data', fixture / 'Data')
        for file in package.iterdir():
            if file.is_file() and (file.suffix.lower() in ('.dll', '.exe') or file.name in ('player.json', 'EngineConfig.json')):
                shutil.copy2(file, fixture / file.name)
        shader_uris = set()
        for asset in original['assets']:
            if not asset['type'].endswith(('::Shader', '::ComputeShader', '::RayTracingShader')):
                continue
            document = json.loads((package / 'Data' / asset['payload']).read_text(encoding='utf-8-sig'))
            shader_uris.add(str(PurePosixPath(asset['logicalPath'].split('://', 1)[1]).parent / document['_file']).lower())
        target = next(shader for shader in original['shaders'] if shader['logicalPath'].split('://', 1)[1].lower() in shader_uris)

        def Verify(name, manifest, expected=None, native=False):
            (fixture / 'Data/manifest.json').write_text(json.dumps(manifest), encoding='utf-8')
            command = [str(fixture / 'Player.exe')] if native else [str(tool), 'verify', '--package', str(fixture)]
            startup = subprocess.STARTUPINFO()
            startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startup.wShowWindow = 0
            result = subprocess.run(command, cwd=fixture, startupinfo=startup, capture_output=True, timeout=30)
            diagnostic = (result.stdout + result.stderr).decode('utf-8', errors='replace')
            if expected is None:
                if result.returncode != 0:
                    raise RuntimeError(f'{name}: valid package rejected: {diagnostic}')
            elif result.returncode == 0 or expected not in diagnostic:
                raise RuntimeError(f'{name}: wrong failure ({result.returncode}): {diagnostic}')
            results.append({'case': name, 'exitCode': result.returncode, 'diagnostic': expected})

        Verify('valid', original)
        missing_key = copy.deepcopy(original)
        missing_key['shaders'] = [shader for shader in missing_key['shaders'] if shader['logicalPath'] != target['logicalPath']]
        Verify('missing-key', missing_key, 'PACKAGE_SHADER_KEY_MISSING')
        Verify('native-missing-key', missing_key, 'PACKAGE_SHADER_KEY_MISSING', native=True)
        missing_variant = copy.deepcopy(original)
        shader = next(shader for shader in missing_variant['shaders'] if shader['logicalPath'] == target['logicalPath'])
        unused_hash = 0xffffffff
        while any(variant['variant'] == unused_hash for variant in shader['variants']):
            unused_hash -= 1
        shader['variants'][0]['variant'] = unused_hash
        Verify('missing-variant', missing_variant, 'PACKAGE_SHADER_VARIANT_CATALOG_MISMATCH')
        Verify('native-missing-variant', missing_variant, 'PACKAGE_SHADER_VARIANT_CATALOG_MISMATCH', native=True)
        bad_abi = copy.deepcopy(original)
        bad_abi['shaderAbiVersion'] += 1
        Verify('abi', bad_abi, 'shader ABI mismatch')
        bad_metadata_version = copy.deepcopy(original)
        bad_metadata_version['shaders'][0]['metadataVersion'] += 1
        Verify('metadata-version', bad_metadata_version, 'invalid shader metadata entry')
        for name, file, expected in (
            ('corrupt-metadata', target['metadata']['path'], 'invalid shader metadata entry'),
            ('corrupt-artifact', target['variants'][0]['file']['path'], 'invalid shader variant entry'),
        ):
            path = fixture / 'Data' / file
            payload = path.read_bytes()
            try:
                path.write_bytes(b'corrupted shader payload')
                Verify(name, original, expected)
            finally:
                path.write_bytes(payload)
    finally:
        resolved_fixture = fixture.resolve()
        if not resolved_fixture.is_relative_to(Path(tempfile.gettempdir()).resolve()):
            raise RuntimeError('Cleanup target escaped the system temporary directory')
        shutil.rmtree(resolved_fixture)
    output = json.dumps({'success': True, 'cases': results}, indent=2)
    if args.output:
        args.output.write_text(output, encoding='utf-8')
    print(output)


if __name__ == '__main__':
    Main()
