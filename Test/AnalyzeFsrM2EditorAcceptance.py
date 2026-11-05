"""Validate capture integrity and report stationary-tail changes for the FSR depth driver."""
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

root = Path(sys.argv[1])
observations = json.loads((root / 'motion_observations.json').read_text(encoding='utf-8-sig'))
report = {'captures': {}, 'motion': {}}
for manifest_path in sorted(root.glob('*/session_*/capture.json')):
    manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
    frames = sorted(manifest['frames'], key=lambda frame: frame['capture_index'])
    name = manifest_path.parent.parent.name
    gaps = [b['engine_frame'] - a['engine_frame'] for a, b in zip(frames, frames[1:]) if b['engine_frame'] - a['engine_frame'] != 1]
    complete = (manifest['state'] == 'completed' and len(frames) == manifest['frame_count']
                and all((manifest_path.parent / frame['file']).is_file() for frame in frames))
    report['captures'][name] = {'complete': complete, 'frames': len(frames), 'frame_gaps': gaps,
                                'dimensions': [manifest['width'], manifest['height']], 'format': manifest['format']}
    if not complete or gaps:
        raise RuntimeError('Incomplete/noncontiguous capture: ' + name)
    if name not in ('off_motion', 'fsr_motion', 'off_stationary', 'fsr_stationary'):
        continue
    last_control = max((item['camera']['frame'] for item in observations if item['name'] == name), default=-1)
    # Leave 32 engine frames for the smoothed camera controller to approach its final target.
    tail = [frame for frame in frames if frame['engine_frame'] > last_control + 32]
    arrays = [np.asarray(Image.open(manifest_path.parent / frame['file']).convert('RGB'), dtype=np.float32) for frame in tail]
    changes = [np.abs(b - a) for a, b in zip(arrays, arrays[1:])]
    width, height = manifest['width'], manifest['height']
    left, top, right, bottom = int(width * .3), int(height * .3), int(width * .75), int(height * .8)
    roi_changes = [delta[top:bottom, left:right] for delta in changes]
    report['motion'][name] = {'last_control_frame': last_control, 'tail_frames': len(tail),
                              'tail_max_rms_8bit': max((float(np.sqrt(np.mean(delta ** 2))) for delta in changes), default=None),
                              'tail_max_p99_8bit': max((float(np.percentile(delta, 99)) for delta in changes), default=None),
                              'roi_xyxy': [left, top, right, bottom],
                              'roi_max_rms_8bit': max((float(np.sqrt(np.mean(delta ** 2))) for delta in roi_changes), default=None),
                              'roi_max_p99_8bit': max((float(np.percentile(delta, 99)) for delta in roi_changes), default=None)}
    if name == 'fsr_stationary' and roi_changes:
        worst = max(range(len(roi_changes)), key=lambda index: np.mean(roi_changes[index] ** 2))
        report['motion'][name]['worst_capture_indices'] = [tail[worst]['capture_index'], tail[worst + 1]['capture_index']]
        report['motion'][name]['worst_engine_frames'] = [tail[worst]['engine_frame'], tail[worst + 1]['engine_frame']]
        report['motion'][name]['worst_capture_indices'] = [tail[worst]['capture_index'], tail[worst + 1]['capture_index']]
        report['motion'][name]['worst_engine_frames'] = [tail[worst]['engine_frame'], tail[worst + 1]['engine_frame']]
        sheet = Image.new('RGB', ((right - left) * 3, bottom - top))
        for index, array in enumerate((arrays[worst], arrays[worst + 1], np.clip(changes[worst] * 8, 0, 255))):
            sheet.paste(Image.fromarray(array[top:bottom, left:right].astype('uint8')), ((right - left) * index, 0))
        sheet.save(root / 'fsr_stationary_worst.png')

active = json.loads((root / 'fsr_active_camera.json').read_text())
taa = json.loads((root / 'taa_camera.json').read_text())
original = json.loads((root / 'original_camera.json').read_text())
restored = json.loads((root / 'restored_camera.json').read_text())
report['fsr_active'] = active['fsr_active']
report['render_size'] = [active['render_width'], active['render_height']]
report['output_size'] = [active['width'], active['height']]
report['taa_restored'] = taa['aa_mode'] == 2 and not taa['fsr_active']
report['camera_restored'] = (original['fsr_enabled'] == restored['fsr_enabled'] and original['aa_mode'] == restored['aa_mode']
                             and np.allclose(original['position'], restored['position'], atol=1e-4)
                             and abs(original['fov_degrees'] - restored['fov_degrees']) < 1e-4)
if not (report['fsr_active'] and report['taa_restored'] and report['camera_restored']):
    raise RuntimeError('FSR activation or camera restoration failed')

thumbnails = []
for name in ('off_final', 'fsr_final', 'taa_final'):
    source = sorted((root / name).glob('session_*/*.png'))[-1]
    image = Image.open(source).convert('RGB')
    image.thumbnail((704, 384))
    tile = Image.new('RGB', (704, 410), '#202020')
    tile.paste(image, (0, 26))
    ImageDraw.Draw(tile).text((8, 6), name, fill='white')
    thumbnails.append(tile)
sheet = Image.new('RGB', (704 * len(thumbnails), 410))
for index, tile in enumerate(thumbnails):
    sheet.paste(tile, (704 * index, 0))
sheet.save(root / 'comparison.png')
report['limitations'] = 'Capture load and fog affect metrics; no quality equivalence, MV direction, reset, barrier replay or live UI acceptance claim.'
(root / 'analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps(report, indent=2))
