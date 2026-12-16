"""Correlate consecutive capture pixels with camera values copied at RenderGraph recording time."""
import argparse
import json
from pathlib import Path

import numpy as np

from material_capture_pixels import LoadFrame


def Analyze(manifest_path):
    manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
    frames = sorted(manifest['frames'], key=lambda frame: frame['capture_index'])
    if manifest['state'] != 'completed' or len(frames) < 3 or any(
            right['engine_frame'] != left['engine_frame'] + 1 or right['capture_index'] != left['capture_index'] + 1
            for left, right in zip(frames, frames[1:])):
        raise ValueError('Requires at least three consecutive completed capture frames: ' + str(manifest_path))
    if manifest.get('engine_frame_domain') != 'submission_frame':
        raise ValueError('Camera correlation requires submission-frame identity')
    states = [frame.get('view_state') for frame in frames]
    if any(state is None for state in states):
        return {'manifest': str(manifest_path), 'status': 'INCONCLUSIVE', 'reason': 'Per-frame camera metadata unavailable'}
    keys = ('position', 'vp_stable', 'vp_render', 'projection_stable')
    for state in states:
        if not state['camera_id'] or any(len(state[key]) != (3 if key == 'position' else 16) or
                not np.isfinite(state[key]).all() for key in keys):
            raise ValueError('Invalid per-frame camera metadata')
    if len({(state['view_id'], state['camera_id']) for state in states}) != 1:
        raise ValueError('Capture changed camera/view identity')
    arrays = [LoadFrame(manifest_path.parent / frame['file'], manifest) for frame in frames]
    pairs = []
    for index, (left, right) in enumerate(zip(arrays, arrays[1:])):
        deltas = {key: float(np.max(np.abs(np.asarray(states[index][key]) - np.asarray(states[index + 1][key])))) for key in keys}
        difference = np.abs(right - left)
        pairs.append({'engine_frames': [frames[index]['engine_frame'], frames[index + 1]['engine_frame']],
                      'camera_max_abs': deltas, 'camera_bit_equal': all(value == 0 for value in deltas.values()),
                      'pixel_max_abs': float(np.max(difference)), 'pixel_rms': float(np.sqrt(np.mean(difference ** 2))),
                      'pixels_over_one_lsb': int(np.count_nonzero(np.max(difference, axis=2) > 1 / 255 + 2e-6))})
    return {'manifest': str(manifest_path), 'status': 'MEASURED', 'camera_id': states[0]['camera_id'],
            'view_id': states[0]['view_id'], 'pairs': pairs,
            'stable_camera_pairs_over_one_lsb': sum(pair['camera_bit_equal'] and pair['pixels_over_one_lsb'] > 0 for pair in pairs),
            'moving_camera_pairs_over_one_lsb': sum(not pair['camera_bit_equal'] and pair['pixels_over_one_lsb'] > 0 for pair in pairs)}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--capture', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    manifests = sorted(args.capture.glob('visible/*/*/session_*/capture.json'))
    if not manifests:
        raise ValueError('No visible closeup manifests found')
    results = [Analyze(path) for path in manifests]
    report = {'status': 'MEASURED' if all(item['status'] == 'MEASURED' for item in results) else 'INCONCLUSIVE',
              'results': results, 'limits': ['Camera values are copied at graph recording, not independently read from GPU constants.',
              'Correlation alone does not prove causation or material parity; strict pixel thresholds remain unchanged.']}
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'status': report['status'], 'captures': len(results), 'report': str(args.output)}))


if __name__ == '__main__':
    Main()
