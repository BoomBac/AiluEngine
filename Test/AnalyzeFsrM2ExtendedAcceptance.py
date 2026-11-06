"""Check capture completeness, finite HDR outputs, restoration, native validation, and create review sheets."""
import json
import sys
from pathlib import Path

sys.dont_write_bytecode = True
import numpy as np
from PIL import Image, ImageDraw
from AnalyzeTaaSceneAcceptance import Decode

root = Path(sys.argv[1])
Read = lambda name: json.loads((root / name).read_text(encoding='utf-8-sig'))
report = {'captures': {}, 'stationary': {}, 'limitations': 'Image sheets require inspection; no general scene or performance claim.'}
report['rotation_coverage'] = {}
tiles = []
for manifest_path in sorted(root.glob('*/session_*/capture.json')):
    manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
    frames = sorted(manifest['frames'], key=lambda frame: frame['capture_index'])
    name = manifest_path.parent.parent.name
    complete = (manifest['state'] == 'completed' and len(frames) == manifest['frame_count']
                and all((manifest_path.parent / frame['file']).is_file() for frame in frames))
    gaps = [b['engine_frame'] - a['engine_frame'] for a, b in zip(frames, frames[1:]) if b['engine_frame'] - a['engine_frame'] != 1]
    report['captures'][name] = {'complete': complete, 'frames': len(frames), 'gaps': gaps,
                                'dimensions': [manifest['width'], manifest['height']]}
    if not complete or gaps:
        raise RuntimeError('Capture integrity: ' + name)
    observations_path = root / (name + '_observations.json')
    if name == 'material_rotation' and not observations_path.is_file():
        observations_path = root / 'rotation_observations.json'
    if observations_path.is_file() and ('rotate' in name or 'rotation' in name):
        observations = json.loads(observations_path.read_text(encoding='utf-8-sig'))
        first_control, last_control = observations[0]['frame'], observations[-1]['frame']
        report['rotation_coverage'][name] = {'capture_range': [frames[0]['engine_frame'], frames[-1]['engine_frame']],
                                              'control_range': [first_control, last_control],
                                              'covers_full_motion_and_tail': frames[0]['engine_frame'] <= first_control
                                              and frames[-1]['engine_frame'] > last_control + 32}
    files = [manifest_path.parent / frame['file'] for frame in frames]
    if files[0].suffix.lower() == '.dds':
        arrays = [Decode(file, manifest['format'], manifest['width'], manifest['height']) for file in files]
        report['captures'][name]['finite'] = all(bool(np.isfinite(array).all()) for array in arrays)
        report['captures'][name]['minimum'] = min(float(np.nanmin(array)) for array in arrays)
        report['captures'][name]['maximum'] = max(float(np.nanmax(array)) for array in arrays)
        if not report['captures'][name]['finite']:
            raise RuntimeError('Non-finite HDR: ' + name)
        continue
    if 'settled' in name or 'static' in name or (name.startswith('fallback') and name.endswith('final')):
        arrays = [np.asarray(Image.open(file).convert('RGB'), dtype=np.float32) for file in files]
        deltas = [np.abs(b - a) for a, b in zip(arrays, arrays[1:])]
        h, w = arrays[0].shape[:2]
        roi = [delta[int(h * .3):int(h * .8), int(w * .3):int(w * .75)] for delta in deltas]
        report['stationary'][name] = {'max_roi_rms_8bit': max(float(np.sqrt(np.mean(delta ** 2))) for delta in roi),
                                      'max_roi_p99_8bit': max(float(np.percentile(delta, 99)) for delta in roi)}
        worst = max(range(len(roi)), key=lambda index: float(np.mean(roi[index] ** 2)))
        pair = Image.new('RGB', (w * 3, h))
        for index, array in enumerate([arrays[worst], arrays[worst + 1], np.clip(deltas[worst] * 8, 0, 255)]):
            pair.paste(Image.fromarray(array.astype(np.uint8)), (index * w, 0))
        pair.save(root / (name + '_worst.png'))
    moving = ('rotate' in name or 'rotation' in name) and 'settled' not in name
    indices = [0, len(files) // 4, len(files) // 2, len(files) - 1] if moving else [len(files) - 1]
    for index in indices:
        image = Image.open(files[index]).convert('RGB')
        image.thumbnail((528, 300))
        tile = Image.new('RGB', (528, 326), '#202020')
        tile.paste(image, (0, 26))
        ImageDraw.Draw(tile).text((5, 5), f'{name} frame {index}', fill='white')
        tiles.append(tile)
sheet = Image.new('RGB', (528 * 4, 326 * ((len(tiles) + 3) // 4)), '#202020')
for index, tile in enumerate(tiles):
    sheet.paste(tile, ((index % 4) * 528, (index // 4) * 326))
sheet.save(root / 'review.png')
original, restored = Read('original_camera.json'), Read('restored_camera.json')
report['camera_restored'] = (original['sr_mode'] == restored['sr_mode'] and original['aa_mode'] == restored['aa_mode']
                             and np.allclose(original['target_position'], restored['target_position'], atol=1e-4)
                             and all(abs(original[key] - restored[key]) < 1e-4
                                     for key in ['pitch_degrees', 'yaw_degrees', 'fov_degrees']))
report['native_validation'] = Read('native-validation.json')
report['normal_exit'] = Read('run-summary.json')['EditorExitCode'] == 0 and not Read('run-summary.json')['ForcedTermination']
report['workspace_restored'] = all(entry['Restored'] for entry in Read('workspace-integrity.json'))
report['driver_completed'] = (root / 'completed.json').is_file()
if 'material_bloom' in report['captures']:
    def MeanCapture(name):
        manifest_path = next((root / name).glob('session_*/capture.json'))
        manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
        return np.mean([Decode(manifest_path.parent / frame['file'], manifest['format'], manifest['width'], manifest['height'])[:, :, :3]
                        for frame in manifest['frames']], axis=0)

    vendor, bloom = MeanCapture('material_vendor'), MeanCapture('material_bloom')
    delta = bloom - vendor
    report['hdr_bloom'] = {'vendor_max_rgb': float(vendor.max()), 'bloom_max_rgb': float(bloom.max()),
                           'mean_rgb_energy_added': float(delta.mean()),
                           'pixels_with_more_than_0_005_added': int(np.count_nonzero(np.max(delta, axis=2) > .005))}
    report['hdr_bloom']['positive_hdr_bloom'] = (report['hdr_bloom']['vendor_max_rgb'] > 1
                                                 and report['hdr_bloom']['mean_rgb_energy_added'] > .001)
    if not report['hdr_bloom']['positive_hdr_bloom']:
        raise RuntimeError('HDR fixture did not prove positive Bloom energy')
if (root / 'main_active.json').is_file():
    main = Read('main_active.json')
    report['main_camera'] = main
    expected_size = [main['output_width'], main['output_height']]
    report['main_capture_sizes_match'] = all(report['captures'][name]['dimensions'] == expected_size
                                               for name in ['main_vendor', 'main_bloom', 'main_final'])
    if not report['main_capture_sizes_match']:
        raise RuntimeError('Main capture dimensions do not match independent Main Camera')
report['transport_and_runtime_passed'] = (report['camera_restored'] and report['normal_exit'] and report['workspace_restored']
                                         and report['driver_completed'] and report['native_validation']['completed']
                                         and report['native_validation']['errors'] == 0
                                         and all(item['covers_full_motion_and_tail'] for item in report['rotation_coverage'].values()))
report['visual_thresholds'] = {'max_roi_rms_8bit': 1.0, 'max_roi_p99_8bit': 2.0,
                               'scope': 'Stationary central ROI; image inspection remains required'}
report['visual_stability_passed'] = (all(item['max_roi_rms_8bit'] <= 1.0 and item['max_roi_p99_8bit'] <= 2.0
                                        for item in report['stationary'].values()) if report['stationary'] else None)
report['passed'] = report['transport_and_runtime_passed'] and report['visual_stability_passed'] is not False
(root / 'extended-analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps(report, indent=2))
sys.exit(0 if report['passed'] else 1)
