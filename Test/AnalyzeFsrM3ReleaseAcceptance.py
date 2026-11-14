"""Validate optimized Release rendering separately from Debug-only native diagnostics and injected faults."""
import hashlib
import json
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
sys.dont_write_bytecode = True
from AnalyzeTaaSceneAcceptance import Decode

root = Path(sys.argv[1])
manifest = json.loads((root / 'sealed-hashes.json').read_text(encoding='utf-8-sig'))
kBinaries = {Path(item['Path']).name: item['Hash'] for item in manifest if Path(item['Path']).name in ['Engine.dll', 'Editor.exe']}
cases = {'core_threaded_02': 'core', 'ui_normal_02': 'ui', 'ui_missing_loader_01': 'MissingLoader',
         'ui_missing_upscaler_01': 'MissingUpscaler', 'visual_water_grass_02': 'visual'}
report = {'binaries': kBinaries, 'cases': {}, 'native_validation': 'NOT RUN: preservation/GBV diagnostics are Debug-only',
          'limitations': ['Release never inherits Debug binary evidence or diagnostics counts.',
                         'No synthetic SDK failures, FPS claim, live user or all-material artifact-free certification.']}


def Read(directory, name):
    return json.loads((directory / name).read_text(encoding='utf-8-sig'))


def Require(condition, message):
    if not condition:
        raise RuntimeError(message)


def AllocationSignature(directory):
    log = (directory / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
    lines = [line for line in log.splitlines() if '] Leak ' in line]
    Require(all('Type.cpp:' in line for line in lines), 'New tracked allocation source')
    return sorted(int(re.search(r'\] Leak (\d+) bytes', line)[1]) for line in lines)


try:
    allocation_baseline = AllocationSignature(root / 'ui_missing_loader_01')
except OSError:
    allocation_baseline = None
report['cpu_allocation_control'] = {'source': 'same-pair MissingLoader process', 'reported_sizes': allocation_baseline,
                                    'scope': 'Absent Release tracking is unavailable evidence, not leak-free proof.'}
for name, kind in cases.items():
    directory = root / name
    result = {'passed': False, 'scope': kind}; report['cases'][name] = result
    try:
        Require(len(kBinaries) == 2, 'Release sealed manifest incomplete')
        run, options = Read(directory, 'run-summary.json'), Read(directory, 'acceptance-options.json')
        Require({item['Name']: item['SHA256'] for item in run['Binaries']} == kBinaries, 'Wrong Release binary pair')
        Require(options['Configuration'] == 'Release' and not options['GpuValidation'], 'Wrong configuration/diagnostic claim')
        Require(run['DriverExitCode'] == 0 and run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Driver/editor failed')
        Require((directory / 'completed.json').is_file(), 'Driver incomplete')
        Require(all(item['Restored'] for item in Read(directory, 'workspace-integrity.json')), 'Workspace not restored')
        original, restored = Read(directory, 'original_camera.json'), Read(directory, 'restored_camera.json')
        Require(all(original[key] == restored[key] for key in ['sr_mode', 'aa_mode', 'sr_quality', 'render_scale']), 'Camera settings not restored')
        Require(np.allclose(original['target_position'], restored['target_position'], atol=1e-4), 'Camera pose not restored')
        Require(all(abs(original[key] - restored[key]) < 1e-4 for key in ['pitch_degrees', 'yaw_degrees', 'fov_degrees']), 'Camera lens not restored')
        Require(allocation_baseline is not None and AllocationSignature(directory) == allocation_baseline, 'Release allocation control mismatch')
        result['cpu_tracking_available'] = bool(allocation_baseline)
        log = (directory / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
        Require(not any(text in log for text in ['FSR: context destruction failed', 'FSR: context creation failed',
                                                'FSR: dispatch failed']), 'Unexpected SDK failure in Release')
        sdk_names = ['amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_upscaler_dx12.dll']
        for sdk_name in sdk_names:
            path = directory / 'runtime/FSR' / sdk_name
            missing = (kind == 'MissingLoader' and sdk_name == sdk_names[0]) or (kind == 'MissingUpscaler' and sdk_name == sdk_names[1])
            if missing:
                Require(not path.exists(), 'Missing DLL still present')
            else:
                expected = next(item['Hash'] for item in manifest if Path(item['Path']).name == sdk_name)
                Require(hashlib.sha256(path.read_bytes()).hexdigest().upper() == expected, 'SDK manifest mismatch')
        captures, tiles, stationary = {}, [], {}
        for path in sorted(directory.glob('*/session_*/capture.json')):
            data = Read(path.parent, 'capture.json'); frames = sorted(data['frames'], key=lambda frame: frame['capture_index'])
            Require(data['state'] == 'completed' and len(frames) == data['frame_count'], 'Capture incomplete')
            Require(all(b['engine_frame'] == a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])), 'Frame gap')
            files = [path.parent / frame['file'] for frame in frames]
            Require(all(file.is_file() for file in files), 'Missing frame')
            capture_name = path.parent.parent.name
            captures[capture_name] = {'frames': len(frames), 'dimensions': [data['width'], data['height']],
                                      'range': [frames[0]['engine_frame'], frames[-1]['engine_frame']]}
            if files[0].suffix.lower() == '.dds':
                Require(all(np.isfinite(Decode(file, data['format'], data['width'], data['height'])).all() for file in files), 'Nonfinite DDS')
                captures[capture_name]['finite'] = True
                continue
            if kind == 'core' and 'static' in capture_name:
                arrays = [np.asarray(Image.open(file).convert('RGB'), dtype=np.float32) for file in files]
                height, width = arrays[0].shape[:2]
                deltas = [abs(b - a)[int(height * .3):int(height * .8), int(width * .3):int(width * .75)]
                          for a, b in zip(arrays, arrays[1:])]
                rms = max(float(np.sqrt(np.mean(delta ** 2))) for delta in deltas)
                p99 = max(float(np.percentile(delta, 99)) for delta in deltas)
                Require(rms <= 1 and p99 <= 2, 'Stationary ROI gate failed')
                stationary[capture_name] = {'max_roi_rms_8bit': rms, 'max_roi_p99_8bit': p99}
            indices = [0, len(files) // 4, len(files) // 2, len(files) - 1] if 'rotation' in capture_name else [len(files) - 1]
            for index in indices:
                image = Image.open(files[index]).convert('RGB'); image.thumbnail((480, 280))
                tile = Image.new('RGB', (480, 304), '#202020'); tile.paste(image, (0, 24))
                ImageDraw.Draw(tile).text((4, 4), f'{capture_name} [{index}]', fill='white'); tiles.append(tile)
        Require(captures, 'No captures')
        if tiles:
            sheet = Image.new('RGB', (1920, 304 * ((len(tiles) + 3) // 4)), '#202020')
            for index, tile in enumerate(tiles): sheet.paste(tile, ((index % 4) * 480, (index // 4) * 304))
            sheet.save(directory / 'release-review.png')
        result.update(captures=captures, stationary=stationary)
        if kind == 'core':
            switches = Read(directory, 'switch-observations.json')
            Require(len(switches) == 40, 'Release switch/resize matrix incomplete')
            Require(all([item['window']['width'], item['window']['height']] == item['requested_window'] for item in switches), 'Wrong window')
            for quality, ratio in enumerate([1.5, 1.7, 2, 3]):
                camera = Read(directory, f'quality_{quality}_camera.json')
                Require(camera['fsr_active'] and camera['render_width'] == int(camera['width'] / ratio)
                        and camera['render_height'] == int(camera['height'] / ratio), 'Wrong Release quality resolution')
                Require(captures[f'quality_{quality}_input']['dimensions'] == [camera['render_width'], camera['render_height']], 'Wrong input')
                Require(captures[f'quality_{quality}_vendor']['dimensions'] == [camera['width'], camera['height']], 'Wrong output')
            for quality in range(3):
                camera = Read(directory, f'main_quality_{quality}.json')
                Require(camera['fsr_active'] and camera['sr_quality'] == quality, 'Release Main quality failed')
                Require(captures[f'main_quality_{quality}']['dimensions'] == [camera['output_width'], camera['output_height']], 'Main output mismatch')
        elif kind == 'visual':
            Require(len(Read(directory, 'fixture_entities.json')['items']) == 3, 'Water/grass missing')
            for mode in ['off', 'quality', 'balanced', 'performance']:
                capture = captures[mode + '_rotation']; controls = Read(directory, mode + '_rotation_observations.json')
                Require(capture['range'][0] <= controls[0]['frame'] and capture['range'][1] > controls[-1]['frame'] + 32, 'Motion coverage incomplete')
            review = Read(directory, 'image-review.json')
            Require(review['review_complete'] and review['water_visible'] and review['foliage_visible'], 'Release visual review incomplete')
        else:
            values = Read(directory, 'ui-results.json')
            Require(all(all(item['camera'][key] == value for key, value in item['expected'].items()) for item in values), 'Native UI mismatch')
            if kind != 'ui':
                reason = 'Missing FSR loader DLL' if kind == 'MissingLoader' else 'Missing FSR upscaler DLL'
                Require(all(item['camera']['status_reason'] == reason for item in values if item['name'].endswith('_status')), 'Wrong missing DLL reason')
            Require(Read(directory, 'image-review.json')['review_complete'], 'Release UI images not reviewed')
        result['passed'] = True
    except (OSError, ValueError, KeyError, RuntimeError) as error:
        result['error'] = str(error)
report['release_contract_passed'] = all(item['passed'] for item in report['cases'].values())
(root / 'release-acceptance-matrix.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps({key: {'passed': value['passed'], 'error': value.get('error')} for key, value in report['cases'].items()}, indent=2))
sys.exit(0 if report['release_contract_passed'] else 1)
