"""Check independently expected UV motion directions and actual camera-mode observations."""
import json
import re
import sys
from pathlib import Path

import numpy as np
sys.dont_write_bytecode = True
from AnalyzeTaaSceneAcceptance import Decode

root = Path(sys.argv[1])
report = {'motion': {}}
for name, axis, expected_sign in [('camera_right_motion', 0, -1), ('camera_up_motion', 1, 1), ('object_right_motion', 0, 1)]:
    paths = list((root / name).glob('session_*/capture.json'))
    if len(paths) != 1:
        raise RuntimeError('Missing/ambiguous capture: ' + name)
    manifest = json.loads(paths[0].read_text(encoding='utf-8-sig'))
    frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
    if manifest['state'] != 'completed' or len(frames) != manifest['frame_count']:
        raise RuntimeError('Incomplete: ' + name)
    if any(b['engine_frame'] != a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])):
        raise RuntimeError('Frame gap: ' + name)
    values = []
    for frame in frames[4:]:
        array = Decode(paths[0].parent / frame['file'], manifest['format'], manifest['width'], manifest['height'])
        if not np.isfinite(array).all():
            raise RuntimeError('Nonfinite MV: ' + name)
        motion = array[..., axis]
        values.extend(motion[(abs(motion) > 1e-5) & (abs(motion) < .1)].tolist())
    values = np.asarray(values)
    expected_fraction = float(np.mean(values * expected_sign > 0)) if values.size else 0.
    report['motion'][name] = {'frames': len(frames), 'signal_pixels': int(values.size), 'expected_uv_sign': expected_sign,
                              'axis': axis, 'expected_sign_fraction': expected_fraction,
                              'median_uv': float(np.median(values)) if values.size else None,
                              'passed': values.size > 100 and expected_fraction > .98}
report['modes'] = {}
for name in ['fsr', 'cut', 'dlss', 'taa', 'spatial', 'restored']:
    path = root / (name + '_camera.json')
    if path.exists():
        camera = json.loads(path.read_text())
        report['modes'][name] = {key: camera[key] for key in ['sr_mode', 'temporal_mode', 'fsr_active', 'dlss_active',
                                                            'history_reset_revision', 'render_width', 'render_height']}
report['driver_completed'] = (root / 'completed.json').exists()
before = json.loads((root / 'moving_entity_before.json').read_text())
after = json.loads((root / 'moving_entity_after.json').read_text())
original_camera = json.loads((root / 'original_camera.json').read_text())
restored_camera = json.loads((root / 'restored_camera.json').read_text())
report['entity_restored'] = before['entity_guid'] == after['entity_guid'] and np.allclose(before['world_matrix'], after['world_matrix'], atol=1e-5)
report['camera_restored'] = (original_camera['sr_mode'] == restored_camera['sr_mode'] and original_camera['aa_mode'] == restored_camera['aa_mode']
                             and np.allclose(original_camera['position'], restored_camera['position'], atol=1e-4)
                             and abs(original_camera['fov_degrees'] - restored_camera['fov_degrees']) < 1e-4)
log = (root / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
report['sdk_dispatch_revisions'] = {}
for camera, revision, reset, result in re.findall(r'FsrDispatch camera=(\d+) revision=(\d+) reset=(true|false).*? result=(\d+)', log):
    entry = report['sdk_dispatch_revisions'].setdefault(camera + ':' + revision, {'dispatches': 0, 'resets': 0, 'failures': 0})
    entry['dispatches'] += 1
    entry['resets'] += reset == 'true'
    entry['failures'] += result != '0'
cut_revision = str(report['modes']['cut']['history_reset_revision'])
cut_entries = [entry for key, entry in report['sdk_dispatch_revisions'].items() if key.split(':')[1] == cut_revision]
report['cut_reset_once'] = len(cut_entries) == 1 and cut_entries[0]['resets'] == 1
report['passed'] = (report['driver_completed'] and report['entity_restored'] and report['camera_restored'] and report['cut_reset_once']
                    and all(item['passed'] for item in report['motion'].values()))
(root / 'mode_mv_analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps(report, indent=2))
if not report['passed']:
    sys.exit(1)
