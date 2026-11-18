"""Verify input identity and native M5/single HDR compatibility without relaxing the original ROI or 1% limit."""

import argparse
import csv
import hashlib
import json
from pathlib import Path

import numpy as np

from AnalyzeSurfelMultibounceAcceptance import DecodeHdr


def LoadCapture(folder):
    paths = list(folder.glob('session_*/capture.json'))
    if len(paths) != 1:
        raise ValueError(f'Missing/ambiguous capture: {folder}')
    manifest = json.loads(paths[0].read_text())
    if manifest['state'] != 'completed' or len(manifest['frames']) != 1:
        raise ValueError(f'Incomplete capture: {folder}')
    frame = manifest['frames'][0]
    return manifest, frame, paths[0].parent / frame['file']


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', required=True, type=Path)
    parser.add_argument('--contract', required=True, type=Path)
    args = parser.parse_args()
    contract = json.loads(args.contract.read_text())
    for name, expected in contract['private_sha256'].items():
        if hashlib.sha256((args.run / 'shaders' / name).read_bytes()).hexdigest() != expected:
            raise ValueError(f'As-run shader differs from the frozen contract: {name}')
    means = {'m5': [], 'single': []}
    upstream = {'m5': [], 'single': []}
    output_hashes = {phase: {'color': set(), 'gather': set()} for phase in means}
    reference_inputs = None
    identities = []
    frames = []
    for folder in sorted(args.run.iterdir()):
        parts = folder.name.split('_')
        if not folder.is_dir() or len(parts) != 3 or parts[0] not in means:
            continue
        phase = parts[0]
        manifest, frame, path = LoadCapture(folder)
        if manifest['format'] != 26 or (manifest['width'], manifest['height']) != (512, 256):
            raise ValueError('Final native HDR format/extent changed')
        image = DecodeHdr(path, manifest['format'], manifest['width'], manifest['height'])[:, :, :3]
        gm, gf, gp = LoadCapture(folder / 'gather')
        if gm['format'] != 10 or (gm['width'], gm['height']) != (512, 256) or gf['engine_frame'] != frame['engine_frame']:
            raise ValueError('Missing same-frame native RGBAHalf gather')
        gather = DecodeHdr(gp, gm['format'], gm['width'], gm['height'])[:, :, :3]
        if not np.isfinite(image).all() or not np.isfinite(gather).all():
            raise ValueError('Nonfinite HDR')
        x0, y0, x1, y1 = contract['roi']
        means[phase].append(image[y0:y1, x0:x1].mean(axis=(0, 1), dtype=np.float64))
        upstream[phase].append(gather[y0:y1, x0:x1].mean(axis=(0, 1), dtype=np.float64))
        output_hashes[phase]['color'].add(hashlib.sha256(path.read_bytes()).hexdigest())
        output_hashes[phase]['gather'].add(hashlib.sha256(gp.read_bytes()).hexdigest())
        inputs = {}
        expected = ['SurfelGI_Pool', 'SurfelGI_Lighting', 'SurfelGI_State', 'SurfelGI_QueryGridCells', 'SurfelGI_QueryGridIndices',
                    'SurfelGI_VisibilityBounds', 'camera']
        for name in expected:
            raw = (folder / f'{name}.bin').read_bytes()
            if not raw:
                raise ValueError(f'Empty input: {name}')
            inputs[name] = hashlib.sha256(raw).hexdigest()
        for name in ['normals', 'depth']:
            im, inf, ip = LoadCapture(folder / name)
            if (im['width'], im['height']) != (512, 256) or im['format'] != {'normals': 34, 'depth': 41}[name]:
                raise ValueError(f'Unexpected native {name} format/extent')
            if inf['engine_frame'] != frame['engine_frame']:
                raise ValueError(f'Unmatched {name} frame')
            inputs[name] = hashlib.sha256(ip.read_bytes()).hexdigest()
        if reference_inputs is None:
            reference_inputs = inputs
        identities.append(inputs == reference_inputs)
        frames.append(frame['engine_frame'])
    variants = list(csv.DictReader((args.run / 'variants.csv').open()))
    selected = [row for row in variants if 569 <= int(row['frame']) <= 632]
    variant_sets = {phase: sorted({row['variant'] for row in selected if row['phase'] == phase}) for phase in means}
    count_pass = all(len(values) == contract['frames_per_path'] for values in means.values())
    variants_pass = all(len(values) == 1 for values in variant_sets.values()) and variant_sets['m5'] != variant_sets['single']
    active = all(np.min(values) > 0.1 for values in means.values()) and all(np.min(values) > 0.1 for values in upstream.values())
    means = {phase: np.mean(values, axis=0) for phase, values in means.items()}
    upstream = {phase: np.mean(values, axis=0) for phase, values in upstream.items()}
    error = float(abs(means['single'].mean() - means['m5'].mean()) / max(means['m5'].mean(), 1e-8))
    upstream_error = float(abs(upstream['single'].mean() - upstream['m5'].mean()) / max(upstream['m5'].mean(), 1e-8))
    native_pass = int((args.run / 'exit-code.txt').read_text()) == 0 and 'InfoQueue available=1 errors=0' in (args.run / 'stdout.log').read_text()
    identity_pass = len(identities) == 64 and all(identities) and np.all(np.diff(sorted(frames)) == 1)
    result = {'input_identity_pass': bool(identity_pass), 'input_sha256': reference_inputs, 'frames_per_path_pass': count_pass,
              'variant_pass': variants_pass, 'variants': variant_sets, 'native_pass': native_pass, 'nonzero_reference_signal': bool(active),
              'native_mean_rgb': {phase: value.tolist() for phase, value in means.items()}, 'relative_mean_hdr_error': error,
              'gather_mean_rgb': {phase: value.tolist() for phase, value in upstream.items()}, 'relative_mean_gather_error': upstream_error,
              'energy_gate': error <= contract['relative_mean_hdr_limit'], 'negative_control': contract['negative_control'],
              'all_captured_outputs_bitwise_equal': {name: len(output_hashes['m5'][name] | output_hashes['single'][name]) == 1
                                                     for name in ['color', 'gather']}}
    valid = bool(identity_pass and count_pass and variants_pass and native_pass and active)
    result['pass'] = valid and (result['energy_gate'] != contract['negative_control'])
    result['status'] = ('EXPECTED_FAIL' if contract['negative_control'] else 'PASS') if result['pass'] else ('FAIL' if valid else 'INVALID_CONTROL')
    (args.run / 'compatibility-analysis.json').write_text(json.dumps(result, indent=2))
    print(json.dumps(result, indent=2))
    return 0 if result['pass'] else 1


if __name__ == '__main__':
    raise SystemExit(Main())
