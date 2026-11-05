"""Compare stationary SR inputs, native vendor output and pre/post-overlay captures."""
import json
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image
sys.dont_write_bytecode = True
from AnalyzeTaaSceneAcceptance import Decode

root = Path(sys.argv[1])
report = {}
for manifest_path in sorted(root.glob('*/session_*/capture.json')):
    manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
    frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
    name = manifest_path.parent.parent.name
    if manifest['state'] != 'completed' or len(frames) != manifest['frame_count']:
        raise RuntimeError('Incomplete: ' + name)
    if any(b['engine_frame'] != a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])):
        raise RuntimeError('Frame gaps: ' + name)
    arrays = []
    for frame in frames:
        path = manifest_path.parent / frame['file']
        array = (np.asarray(Image.open(path).convert('RGB'), dtype=np.float32) if path.suffix == '.png'
                 else Decode(path, manifest['format'], manifest['width'], manifest['height']))
        if not np.isfinite(array).all():
            raise RuntimeError('Nonfinite pixels: ' + str(path))
        arrays.append(array)
    data = np.stack(arrays)
    if name.endswith('_motion'):
        report[name] = {'size': [manifest['width'], manifest['height']], 'frames': len(frames),
                        'max_abs_uv': np.abs(data[..., :2]).max(axis=(0, 1, 2)).tolist(),
                        'p99_abs_uv': np.percentile(np.abs(data[..., :2]), 99, axis=(0, 1, 2)).tolist()}
        continue
    rgb = data[..., :3]
    height, width = rgb.shape[1:3]
    roi = rgb[:, int(height * .3):int(height * .8), int(width * .3):int(width * .75)]
    differences = np.diff(roi, axis=0).astype(np.float64)
    rms = np.sqrt(np.mean(differences ** 2, axis=(1, 2, 3)))
    worst = int(np.argmax(rms))
    report[name] = {'size': [width, height], 'frames': len(frames), 'format': manifest['format'],
                    'roi_adjacent_rms_max': float(rms.max()), 'roi_adjacent_rms_median': float(np.median(rms)),
                    'roi_p99_max': float(np.max(np.percentile(np.abs(differences), 99, axis=(1, 2, 3)))),
                    'worst_engine_frames': [frames[worst]['engine_frame'], frames[worst + 1]['engine_frame']]}
    if name.endswith(('_tonemap', '_final')):
        tile = Image.new('RGB', (roi.shape[2] * 3, roi.shape[1]))
        for index, array in enumerate((roi[worst], roi[worst + 1], np.clip(np.abs(differences[worst]) * 8, 0, 255))):
            tile.paste(Image.fromarray(array.astype('uint8')), (roi.shape[2] * index, 0))
        tile.save(root / (name + '_worst.png'))
log_path = root / 'FileAppender_log.txt'
if log_path.is_file():
    log = log_path.read_text(encoding='utf-8-sig', errors='replace')
    dispatches = re.findall(r'FsrDispatch camera=(\d+) revision=(\d+) reset=(true|false).*? result=(\d+)', log)
    if dispatches:
        revisions = {}
        for camera, revision, reset, result in dispatches:
            entry = revisions.setdefault(camera + ':' + revision, {'dispatches': 0, 'resets': 0, 'failures': 0})
            entry['dispatches'] += 1
            entry['resets'] += reset == 'true'
            entry['failures'] += result != '0'
        report['sdk_dispatch_revisions'] = revisions
(root / 'diagnostic_analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps(report, indent=2))
