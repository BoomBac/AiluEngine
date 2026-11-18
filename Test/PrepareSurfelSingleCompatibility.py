"""Prepare and restore private shaders for input-matched M5/single native HDR acceptance."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil


def Digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--engine-root', required=True, type=Path)
    parser.add_argument('--m5-source', type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--restore', action='store_true')
    parser.add_argument('--negative-control', action='store_true')
    args = parser.parse_args()
    root = args.engine_root.resolve() / 'Shaders/hlsl'
    artifact_root = Path('F:/AiluEngine/TestArtifacts').resolve()
    if not root.is_relative_to(artifact_root) or not args.output.resolve().is_relative_to(artifact_root):
        parser.error('Private shaders and evidence must reside under F:/AiluEngine/TestArtifacts')
    if args.restore:
        manifest = json.loads((args.output / 'contract.json').read_text())
        for name, expected in manifest['production_sha256'].items():
            shutil.copy2(args.output / 'production-shaders' / name, root / name)
            if Digest(root / name) != expected:
                raise ValueError(f'Restore failed: {name}')
        return 0
    if args.m5_source is None:
        parser.error('--m5-source is required to prepare shaders')
    args.output.mkdir(parents=True, exist_ok=False)
    names = ['Compute/surfel_placement.hlsl', 'ray_trace/surfel_lighting.hlsl', 'Compute/surfel_gather.hlsl', 'deferred_lighting.hlsl']
    hashes = {}
    for name in names:
        backup = args.output / 'production-shaders' / name
        backup.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / name, backup)
        hashes[name] = Digest(root / name)
    for name, frame in [(names[0], '_FrameIndex'), (names[1], '_SurfelFrameIndex')]:
        path = root / name
        text = path.read_text(encoding='utf-8')
        for kernel in re.findall(r'^#pragma kernel (\w+)', text, re.MULTILINE):
            pattern = rf'\bvoid\s+{kernel}\s*\([^)]*\)\s*\{{'
            text, count = re.subn(pattern, lambda match: match[0] + f'\n    if ({frame} >= 500u) return;', text)
            if count != 1:
                raise ValueError(f'Cannot freeze {kernel}')
        path.write_text(text, encoding='utf-8')
    old_path = args.m5_source / 'surfel_query.hlsli'
    old = old_path.read_text(encoding='utf-8')
    current = (root / 'surfel_query.hlsli').read_text(encoding='utf-8')
    entry = 'bool SampleSurfelIrradiance'
    if old[:old.index(entry)] != current[:current.index(entry)]:
        raise ValueError('Shared query helpers differ from sealed M5; a new reference implementation is required')
    body = old[old.index(entry):old.rindex('#endif')].strip().replace('SampleSurfelIrradiance(', 'SampleSurfelIrradianceM5(')
    if args.negative_control:
        body = body.replace('return geometry_confidence > 1e-5f;', 'irradiance *= 1.1f;\n    return geometry_confidence > 1e-5f;')
    path = root / names[2]
    text = path.read_text(encoding='utf-8')
    # Runtime preprocessing registers kernels in source order, so the variant declaration must follow its kernel declaration.
    text = text.replace('#pragma kernel SurfelGatherCS', '#pragma kernel SurfelGatherCS\n#pragma multi_compile SurfelGatherCS _ M6_COMPAT_M5', 1)
    text = text.replace('CBUFFER_END', 'CBUFFER_END\n#define _SurfelTimeTick 40960u', 1)
    text = text.replace('[numthreads(8, 8, 1)]', body + '\n\n[numthreads(8, 8, 1)]', 1)
    original = '    const bool valid = SampleSurfelIrradianceWithSupport(position, normal, _GatherSupportScale.x, _GatherSupportScale.y, irradiance);'
    if original not in text:
        raise ValueError('Current gather entry has changed')
    text = text.replace(original, '#if defined(M6_COMPAT_M5)\n    const bool valid = SampleSurfelIrradianceM5(position, normal, irradiance);\n#else\n' +
                        original + '\n#endif')
    path.write_text(text, encoding='utf-8')
    path = root / names[3]
    text = path.read_text(encoding='utf-8')
    marker = '\tbool has_static_probe_irradiance = false;'
    if marker not in text:
        raise ValueError('Deferred entry has changed')
    path.write_text(text.replace(marker, '\treturn float4(diffuse_irradiance, 1.0f);\n' + marker, 1), encoding='utf-8')
    contract = {'roi': [192, 96, 320, 160], 'relative_mean_hdr_limit': 0.01, 'frames_per_path': 32,
                'capture_local_frames': [569, 632], 'freeze_graphics_frame': 500, 'query_tick': 40960,
                'reference_query_sha256': Digest(old_path), 'shared_helpers_equal': True, 'negative_control': args.negative_control,
                'production_sha256': hashes, 'private_sha256': {name: Digest(root / name) for name in names},
                'scope': 'Frozen shared inputs, full native query/gather/deferred/format/capture path; old independent-field FAIL retained.'}
    (args.output / 'contract.json').write_text(json.dumps(contract, indent=2))
    for name in names:
        target = args.output / 'private-shaders' / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / name, target)
    return 0


if __name__ == '__main__':
    raise SystemExit(Main())
