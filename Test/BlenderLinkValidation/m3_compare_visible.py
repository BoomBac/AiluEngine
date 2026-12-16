"""Compare the same required visible closeups before/after real Editor reopen."""
import argparse
import hashlib
import json
from pathlib import Path

import numpy as np
from material_capture_pixels import LoadFrame


def Read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--before', type=Path, required=True)
    parser.add_argument('--after', type=Path, required=True)
    parser.add_argument('--plan', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    report = {'status': 'PASS', 'checks': [], 'comparisons': [],
              'scope': 'Matched visible actual-source closeups across native import/save/fresh Editor reload; old source camera was empty.',
              'limits': ['No pre-M3 visible image baseline. Separate exact source/document/TextureArtifact parity supplies before-M3 content evidence.']}
    def Check(name, value):
        report['checks'].append({'name': name, 'pass': bool(value)})
        if not value:
            report['status'] = 'FAIL'
    views = Read(args.plan)['views']
    for guid in views:
        if guid == 'common':
            continue
        directories = [root / 'visible' / guid for root in (args.before, args.after)]
        poses = [Read(directory / 'test_camera.json') for directory in directories]
        Check(guid + '_same_render_settings', all(poses[0][key] == poses[1][key] for key in (
            'target_position', 'fov_degrees', 'aa_mode', 'physical_settings', 'projection_stable', 'render_width', 'render_height')))
        Check(guid + '_same_actual_pose', max(float(np.max(np.abs(np.asarray(poses[0][key]) - np.asarray(poses[1][key]))))
            for key in ('position', 'forward', 'rotation', 'vp_stable', 'vp_render')) <= 2e-6)
        if any(poses[0][key] != poses[1][key] for key in ('render_width', 'render_height')):
            report['comparisons'].append({'guid': guid, 'status': 'INCONCLUSIVE',
                'reason': 'Different actual render dimensions; no resampling or pixel equivalence claim.',
                'before_size': [poses[0]['render_width'], poses[0]['render_height']],
                'after_size': [poses[1]['render_width'], poses[1]['render_height']]})
            continue
        interior = None
        for name in ('geometry', 'final'):
            arrays, hashes = [], []
            for directory in directories:
                manifests = list((directory / name).glob('session_*/capture.json'))
                if len(manifests) != 1:
                    raise ValueError('Expected one closeup capture manifest: ' + str(directory))
                manifest_path = manifests[0]
                manifest = Read(manifest_path)
                frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
                Check(str(directory) + name + '_consecutive', manifest['state'] == 'completed' and len(frames) == 3 and all(
                    right['engine_frame'] == left['engine_frame'] + 1 for left, right in zip(frames, frames[1:])))
                files = [manifest_path.parent / item['file'] for item in frames]
                arrays.append(np.stack([LoadFrame(path, manifest) for path in files]))
                hashes.append([hashlib.sha256(path.read_bytes()).hexdigest() for path in files])
            Check(guid + name + '_finite', all(np.isfinite(value).all() for value in arrays))
            if name == 'geometry':
                Check(guid + '_nonempty_visible_geometry', all(np.count_nonzero(np.max(frame, axis=2) > 1 / 255) >=
                    max(256, frame.shape[0] * frame.shape[1] * .0025) for value in arrays for frame in value))
                interior = np.logical_and.reduce([np.max(frame, axis=2) > 1 / 255 for value in arrays for frame in value])
                # Remove only the three-pixel silhouette border; interior seams and texture details remain in the test.
                padded = np.pad(interior, 3, constant_values=False)
                height, width = interior.shape
                interior = np.logical_and.reduce([padded[y:y + height, x:x + width] for y in range(7) for x in range(7)])
                Check(guid + '_nonempty_common_interior', np.count_nonzero(interior) >= 4096)
            if interior is None or not np.any(interior):
                raise ValueError('No visible common interior')
            noise = float(np.max(np.abs(arrays[0][:, interior] - arrays[0][0, interior])))
            after_noise = float(np.max(np.abs(arrays[1][:, interior] - arrays[1][0, interior])))
            differences = [np.abs(left[interior] - right[interior]) for left in arrays[0] for right in arrays[1]]
            difference = max(float(np.max(value)) for value in differences)
            if name == 'geometry':
                Check(guid + '_stationary_geometry_sequence', max(noise, after_noise) <= 1 / 255 + 2e-6)
            Check(guid + name + '_equivalent_interior', difference <= noise + 2e-6)
            report['comparisons'].append({'guid': guid, 'capture': name, 'measured_aa_max_abs': noise,
                'after_sequence_max_abs': after_noise, 'ab_max_abs': difference, 'tolerance': noise + 2e-6,
                'interior_pixels': int(np.count_nonzero(interior)), 'ab_worst_rms': max(float(np.sqrt(np.mean(value ** 2))) for value in differences),
                'ab_worst_p99': max(float(np.quantile(value, .99)) for value in differences), 'whole_png_byte_identical': hashes[0] == hashes[1]})
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'], 'checks': len(report['checks']), 'comparisons': report['comparisons'],
                      'failures': [item for item in report['checks'] if not item['pass']]}))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
