"""Bounded HDR/material transport and image review; animation artifacts need explicit visual conclusions."""
import json
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

sys.dont_write_bytecode = True
from AnalyzeTaaSceneAcceptance import Decode


def Read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def Require(value, message):
    if not value:
        raise RuntimeError(message)


def Main(root):
    run, validation, completed = (Read(root / name) for name in ['run-summary.json', 'native-validation.json', 'completed.json'])
    Require(run['DriverExitCode'] == run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Unclean material run')
    Require(validation['completed'] and validation['errors'] == 0, 'Native validation failed')
    Require(all(item['Restored'] for item in Read(root / 'workspace-integrity.json')), 'Workspace restoration failed')
    log = (root / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
    results = re.findall(r'DlssDispatch .*?quality=(\d+).*?result=(\d+) ', log)
    Require({int(item[0]) for item in results} == {0, 1, 2} and all(int(item[1]) == 0 for item in results), 'Real SDK mode/dispatch failure')
    report = {'fixture': completed['fixture'], 'binaries': run['Binaries'], 'native': validation,
              'validation_scope': 'LIVE_GBV' if validation['gbv'] else 'LIVE_DEBUG_LAYER_ONLY',
              'options': Read(root / 'acceptance-options.json'), 'dispatches': len(results), 'captures': {}}
    arrays_by_name = {}
    tiles = []
    for manifest_path in sorted(root.glob('*/session_*/capture.json')):
        manifest = Read(manifest_path)
        frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
        Require(manifest['state'] == 'completed' and len(frames) == manifest['frame_count'], 'Incomplete capture')
        Require(all(b['engine_frame'] == a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])), 'Frame gap')
        name = manifest_path.parent.parent.name
        arrays = []
        for frame in frames:
            file = manifest_path.parent / frame['file']
            array = np.asarray(Image.open(file).convert('RGB'), dtype=np.float32) if file.suffix == '.png' else Decode(
                file, manifest['format'], manifest['width'], manifest['height'])[..., :3]
            Require(np.isfinite(array).all(), 'Nonfinite material output')
            arrays.append(array)
        item = {'frames': len(frames), 'size': [manifest['width'], manifest['height']], 'finite': True,
                'engine_frames': [frames[0]['engine_frame'], frames[-1]['engine_frame']]}
        if name.endswith('_bloom') or name.endswith('_vendor'):
            arrays_by_name[name] = np.mean(arrays, axis=0)
            item['hdr_max_rgb'] = float(max(array.max() for array in arrays))
        else:
            Require(all(array.mean() > 1 and array.max() > 32 for array in arrays), 'Black material output')
            indices = [0, len(frames) // 4, len(frames) // 2, len(frames) - 1] if name.endswith('_motion') else [len(frames) - 1]
            for index in indices:
                thumbnail = Image.fromarray(arrays[index].astype(np.uint8)); thumbnail.thumbnail((480, 280))
                tile = Image.new('RGB', (480, 304), '#202020'); tile.paste(thumbnail, (0, 24))
                ImageDraw.Draw(tile).text((4, 4), f'{name} [{index}]', fill='white'); tiles.append(tile)
        if name.endswith('_motion'):
            observations = Read(root / (name + '_observations.json'))
            directions = np.asarray([camera['forward'] for camera in observations])
            item['actual_forward_range'] = np.ptp(directions, axis=0).tolist()
            item['observed_frame_range'] = [observations[0]['frame'], observations[-1]['frame']]
            Require(float(np.linalg.norm(np.ptp(directions, axis=0))) > .01, 'No actual camera motion')
        report['captures'][name] = item
    report['hdr_bloom'] = {}
    for mode in ['quality', 'balanced', 'performance']:
        camera = Read(root / (mode + '_camera.json'))
        expected = [camera['width'], camera['height']]
        for kind in ['vendor', 'bloom', 'static', 'motion']:
            Require(report['captures'][mode + '_' + kind]['size'] == expected, 'Post-SR dimensions mismatch')
        vendor, bloom = arrays_by_name[mode + '_vendor'], arrays_by_name[mode + '_bloom']
        added = float((bloom - vendor).mean())
        report['hdr_bloom'][mode] = {'vendor_max_rgb': float(vendor.max()), 'mean_rgb_energy_added': added}
        if completed['fixture'] == 'AlphaTest':
            Require(vendor.max() > 1 and added > .001, 'Alpha-test HDR Bloom fixture did not add energy')
    sheet = Image.new('RGB', (480 * 4, 304 * ((len(tiles) + 3) // 4)), '#202020')
    for index, tile in enumerate(tiles):
        sheet.paste(tile, ((index % 4) * 480, (index // 4) * 304))
    sheet.save(root / 'material-review.png')
    report['bounded_numeric_passed'] = True
    report['visual_acceptance'] = 'PENDING_EXPLICIT_REVIEW'
    report['limitations'] = ['Alpha-test and actual water/grass fixtures only; no skinned mesh or general material certification.',
                             'Animated transparent water has no deformation MV/reactive mask; do not infer full artifact-free animation from transport/numeric checks.']
    (root / 'material-analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ['captures', 'binaries']}))


if __name__ == '__main__':
    Main(Path(sys.argv[1]))
