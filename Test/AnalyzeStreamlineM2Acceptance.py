"""Check bounded DLSS runtime evidence; capture, numeric checks and visual acceptance remain separate."""
import json
import re
import sys
from collections import Counter, defaultdict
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


def Analyze(directory):
    run = Read(directory / 'run-summary.json')
    completed = Read(directory / 'completed.json')
    validation = Read(directory / 'native-validation.json')
    Require(run['DriverExitCode'] == 0 and run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Unclean driver/Editor exit')
    Require(all(item['Restored'] for item in Read(directory / 'workspace-integrity.json')), 'Workspace restoration failed')
    Require(validation['completed'] and validation['errors'] == 0, 'Native validation errors/incomplete report')
    log = (directory / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
    dispatches = re.findall(r'DlssDispatch camera=(\d+) frame=(\d+) revision=(\d+) reset=(true|false) quality=(\d+) '
                            r'render=(\d+)x(\d+) output=(\d+)x(\d+) jitter=\(([^,]+), ([^)]+)\) result=(\d+)', log)
    scenario = completed['scenario']
    if scenario == 'Normal':
        Require(dispatches and all(int(item[-1]) == 0 for item in dispatches), 'No actual successful DLSS evaluation')
        Require({int(item[4]) for item in dispatches} == {0, 1, 2}, 'Missing DLSS quality evaluations')
        keys = [(item[0], item[1]) for item in dispatches]
        Require(len(keys) == len(set(keys)), 'Duplicate DLSS evaluation for camera/frame')
        Require('DLSS failed for camera' not in log, 'Unexpected DLSS failure')
        scales = re.findall(r'DlssDispatch .*?mvec_scale=\(([^,]+), ([^)]+)\)', log)
        Require(len(scales) == len(dispatches) and all(float(x) == -1 and float(y) == -1 for x, y in scales), 'NGX MV direction conversion missing')
        revisions = defaultdict(list)
        for item in dispatches:
            revisions[(item[0], item[2])].append(item[3] == 'true')
        Require(all(values[0] and sum(values) == 1 for values in revisions.values()), 'History reset was not once per camera/revision')
    elif scenario == 'EvaluateFailure':
        Require('injected pre-evaluate failure' in log and not dispatches, 'Synthetic failure did not execute')
    elif scenario == 'MissingRuntime':
        Require(not (directory / 'runtime/Streamline/sl.interposer.dll').exists() and not dispatches, 'Missing-runtime fixture contains SL')
    report = {'scenario': scenario, 'binaries': run['Binaries'], 'native_validation': validation,
              'dispatch_count': len(dispatches), 'dispatch_results': dict(Counter(item[-1] for item in dispatches)),
              'capture_checks': {}, 'limitations': [
                  'InfoQueue/GBV does not replace native PIX/replay inspection.',
                  'Pre-evaluate fault injection cannot prove recovery after a vendor partially overwrites output.',
                  'Static PNG metrics apply to this fixture only; animated/skinned/transparent coverage is separate.',
                  'Raw MV direction plus logged SDK scale do not certify every material/animation or temporal image artifact.'
              ]}
    tiles = []
    for manifest_path in sorted(directory.glob('*/session_*/capture.json')):
        data = Read(manifest_path)
        frames = sorted(data['frames'], key=lambda item: item['capture_index'])
        Require(data['state'] == 'completed' and len(frames) == data['frame_count'], 'Incomplete capture')
        Require(all(b['engine_frame'] == a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])), 'Frame gap')
        name = manifest_path.parent.parent.name
        arrays = []
        for frame in frames:
            file = manifest_path.parent / frame['file']
            if file.suffix.lower() == '.png':
                array = np.asarray(Image.open(file).convert('RGB'), dtype=np.float32)
            elif data['format'] in (2, 41):
                channels = 4 if data['format'] == 2 else 1
                array = np.frombuffer(file.read_bytes(), dtype='<f4', offset=file.stat().st_size - data['width'] * data['height'] * channels * 4)
                array = array.reshape(data['height'], data['width'], channels)
            else:
                array = Decode(file, data['format'], data['width'], data['height'])
            Require(np.isfinite(array).all(), 'Nonfinite capture: ' + str(file))
            arrays.append(array)
        item = {'frames': len(frames), 'size': [data['width'], data['height']], 'format': data['format'], 'finite': True,
                'engine_frames': [frames[0]['engine_frame'], frames[-1]['engine_frame']]}
        if name.endswith('_depth'):
            Require(all(array.min() >= 0 and array.max() <= 1 for array in arrays), 'Depth outside device-depth range')
            item['range'] = [float(min(array.min() for array in arrays)), float(max(array.max() for array in arrays))]
        if name == 'failure_frame_vendor':
            Require(len(frames) == 1 and np.max(arrays[0][..., :3]) > .01 and np.std(arrays[0][..., :3]) > .001,
                    'Failure-frame fallback was not populated')
        motion_cases = {'camera_right_mv': (0, -1), 'camera_up_mv': (1, 1), 'object_right_mv': (0, 1)}
        if name in motion_cases:
            axis, expected_sign = motion_cases[name]
            values = np.concatenate([array[..., axis].ravel() for array in arrays[4:]])
            values = values[(abs(values) > 1e-5) & (abs(values) < .1)]
            item['signal_pixels'] = int(values.size)
            item['expected_uv_sign'] = expected_sign
            item['expected_sign_fraction'] = float(np.mean(values * expected_sign > 0)) if values.size else 0
            Require(values.size > 100 and item['expected_sign_fraction'] > .98, 'Independent raw MV direction failed: ' + name)
        if frames[0]['file'].endswith('.png'):
            Require(all(array.mean() > 1 and array.max() > 32 for array in arrays), 'Black/empty final capture')
            if name.startswith('quality_'):
                height, width = arrays[0].shape[:2]
                diffs = [b[height // 8:height // 2, width // 4:width * 3 // 4] - a[height // 8:height // 2, width // 4:width * 3 // 4]
                         for a, b in zip(arrays, arrays[1:])]
                item['static_roi_max_rms'] = max(float(np.sqrt(np.mean(diff ** 2))) for diff in diffs)
                item['static_roi_max_p99'] = max(float(np.percentile(np.abs(diff), 99)) for diff in diffs)
                Require(item['static_roi_max_rms'] <= 1 and item['static_roi_max_p99'] <= 2, 'Static ROI instability: ' + name)
            indices = [0, len(frames) // 2, len(frames) - 1] if name == 'motion_final' else [len(frames) - 1]
            for index in indices:
                thumbnail = Image.fromarray(arrays[index].astype(np.uint8))
                thumbnail.thumbnail((480, 280))
                tile = Image.new('RGB', (480, 304), '#202020')
                tile.paste(thumbnail, (0, 24))
                ImageDraw.Draw(tile).text((4, 4), f'{name} [{index}]', fill='white')
                tiles.append(tile)
        report['capture_checks'][name] = item
    Require(report['capture_checks'], 'No captures')
    if scenario == 'Normal':
        Require(all(name in report['capture_checks'] for name in ['camera_right_mv', 'camera_up_mv', 'object_right_mv', 'bloom_output']),
                'Required motion/Bloom capture missing')
        before, after = Read(directory / 'moving_entity_before.json'), Read(directory / 'moving_entity_after.json')
        Require(before['entity_guid'] == after['entity_guid'] and np.allclose(before['world_matrix'], after['world_matrix'], atol=1e-5),
                'Moving fixture entity was not restored')
        bloom_camera = Read(directory / 'bloom_camera.json')
        Require(report['capture_checks']['bloom_output']['size'] == [bloom_camera['width'], bloom_camera['height']], 'Bloom output size mismatch')
        for quality in range(3):
            camera = Read(directory / f'main_quality_{quality}_camera.json')
            Require(camera['temporal_mode'] == 2 and camera['sr_quality'] == quality, 'Main mode mismatch')
            Require(report['capture_checks'][f'main_quality_{quality}_vendor']['size'] == [camera['output_width'], camera['output_height']],
                    'Main output size mismatch')
            Require(any(int(item[0]) == camera['camera_id'] and int(item[4]) == quality for item in dispatches), 'Main SDK dispatch missing')
        for quality in range(3):
            camera = Read(directory / f'quality_{quality}_camera.json')
            expected_input = [camera['render_width'], camera['render_height']]
            expected_output = [camera['width'], camera['height']]
            for kind in ['input', 'depth', 'mv']:
                Require(report['capture_checks'][f'quality_{quality}_{kind}']['size'] == expected_input, 'Input size mismatch')
            for kind in ['vendor', 'final']:
                Require(report['capture_checks'][f'quality_{quality}_{kind}']['size'] == expected_output, 'Output size mismatch')
            Require(any(int(item[4]) == quality and list(map(int, item[5:9])) == expected_input + expected_output for item in dispatches),
                    'SDK log dimensions do not match capture/camera')
    if tiles:
        sheet = Image.new('RGB', (480 * 3, 304 * ((len(tiles) + 2) // 3)), '#202020')
        for index, tile in enumerate(tiles):
            sheet.paste(tile, ((index % 3) * 480, (index // 3) * 304))
        sheet.save(directory / 'm2-review.png')
    report['passed_bounded_checks'] = True
    (directory / 'm2-analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({'scenario': scenario, 'dispatches': len(dispatches), 'native': validation,
                      'captures': len(report['capture_checks']), 'passed_bounded_checks': True}))


if __name__ == '__main__':
    Analyze(Path(sys.argv[1]))
