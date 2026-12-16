"""Independent four-color plane oracle for progressive_texture_fixture GPU GBuffer captures.

Uses source PNG bytes and the captured view matrix, never production material/UV conversion helpers.
Only analyzes existing images. Does not generate or modify media.
"""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from PIL import Image


def Analyze(fixture, manifest_path):
    fixture, manifest_path = Path(fixture), Path(manifest_path)
    expected = json.loads(fixture.read_text(encoding='utf-8-sig'))
    manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
    source = next(item for item in expected['images'] if item['role'] == 'base_color')
    source_path = fixture.parent / source['file']
    if hashlib.sha256(source_path.read_bytes()).hexdigest() != source['sha256']:
        raise AssertionError('Fixture source changed')
    source_rgb = np.asarray(Image.open(source_path).convert('RGB'))
    frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
    if manifest.get('format') != 28 or len(frames) != 3 or any(
            frames[i]['engine_frame'] != frames[i - 1]['engine_frame'] + 1 for i in range(1, len(frames))):
        raise AssertionError('Requires three consecutive RGBA8_UNORM GBuffer frames')
    assertions = []
    for frame in frames:
        path = (manifest_path.parent / frame['file']).resolve()
        if not path.is_relative_to(manifest_path.parent.resolve()):
            raise AssertionError('Capture path escaped session')
        actual = np.asarray(Image.open(path).convert('RGB'))
        height, width = actual.shape[:2]
        vp = np.asarray(frame['view_state']['vp_render'], dtype=float).reshape(4, 4)
        for u, v in ((.25, .25), (.75, .25), (.25, .75), (.75, .75)):
            # Fixture plane: Blender XY size 3, UV = (x/3+.5,y/3+.5).
            # PNG has top-left origin. Engine axes map Blender (x,y,z) to (x,z,-y).
            world = np.array([3 * (u - .5), 0, 3 * (v - .5), 1])
            clip = world @ vp
            if clip[3] <= 0:
                raise AssertionError('Marker is behind the captured camera')
            x = round((clip[0] / clip[3] * .5 + .5) * width - .5)
            y = round((.5 - clip[1] / clip[3] * .5) * height - .5)
            if not (3 <= x < width - 3 and 3 <= y < height - 3):
                raise AssertionError('Marker projection lies outside capture')
            sx, sy = round(u * source['width']), round(v * source['height'])
            target = source_rgb[sy - 16:sy + 16, sx - 16:sx + 16].mean(axis=(0, 1))
            sampled = actual[y - 2:y + 3, x - 2:x + 3].mean(axis=(0, 1))
            error = float(np.max(np.abs(sampled - target)))
            assertions.append({'engine_frame': frame['engine_frame'], 'uv': [u, v], 'pixel_xy': [x, y],
                'expected_rgb8': target.tolist(), 'actual_rgb8': sampled.tolist(), 'max_error': error,
                'tolerance_rgb8': 8, 'pass': error <= 8})
    return {'status': 'PASS' if all(item['pass'] for item in assertions) else 'FAIL', 'assertions': assertions,
        'manifest': str(manifest_path), 'source_sha256': source['sha256'],
        'scope': 'Projected source albedo markers, RGB8 output domain; not final lighting or earliest displayed frame.'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--fixture', type=Path, required=True)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    report = Analyze(args.fixture, args.manifest)
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(report['status'])
    raise SystemExit(0 if report['status'] == 'PASS' else 1)
