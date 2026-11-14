"""Validate recorded M3 contracts; native validation, images, timings and replay remain distinct evidence."""
import hashlib
import json
import re
import sys
from collections import Counter, defaultdict
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
sys.dont_write_bytecode = True
from AnalyzeTaaSceneAcceptance import Decode

root = Path(sys.argv[1])
manifest = json.loads((root / 'sealed-hashes.json').read_text(encoding='utf-8-sig'))
kExpectedBinaries = {Path(item['Path']).name: item['Hash'] for item in manifest if Path(item['Path']).name in ['Engine_d.dll', 'Editor.exe']}
if len(kExpectedBinaries) != 2: raise RuntimeError('Sealed binary manifest incomplete')
cases = {'core_gbv_threaded_02': 'core', 'ui_normal_02': 'ui', 'timing_1080p_01': 'timing',
         'views_gbv_threaded_01': 'views', 'visual_water_grass_01': 'visual', 'mode_mv_01': 'modes',
         'ui_missing_loader_02': 'MissingLoader', 'ui_missing_upscaler_01': 'MissingUpscaler',
         'ui_runtime_disabled_01': 'RuntimeDisabled', 'ui_no_provider_01': 'NoProvider',
         'ui_create_failure_01': 'CreateFailure', 'ui_dispatch_failure_01': 'DispatchFailure', 'native_rdc_01': 'replay'}
report = {'binaries': kExpectedBinaries, 'cases': {}, 'limitations': [
    'Native InfoQueue/GBV, transport, numeric/PNG review and replay are independent scopes.',
    'GPU timings are rolling-average pass observations in this Debug binary; no FPS/speedup or sum of inclusive scopes.',
    'The raw timing map can retain inactive scope values without a freshness stamp; interpret only known active passes, never stale zero entries.',
    'No-provider/create/dispatch failure injections are synthetic; no physical unsupported GPU or partial SDK output-write failure tested.',
    'Builtin Type allocations are checked per process. The frozen M2 TAA gizmo-edge baseline was not quantitatively remeasured here; no leak-free or artifact-free claim.',
    'Animated water has no deformation MV/reactive mask; transparency/foliage review records limitations rather than certifying all materials.'
]}

def Read(directory, name):
    return json.loads((directory / name).read_text(encoding='utf-8-sig'))

def Require(value, message):
    if not value:
        raise RuntimeError(message)

def CaptureImages(directory):
    captures, tiles = {}, []
    for manifest_path in sorted(directory.glob('*/session_*/capture.json')):
        data = Read(manifest_path.parent, 'capture.json')
        frames = sorted(data['frames'], key=lambda item: item['capture_index'])
        Require(data['state'] == 'completed' and len(frames) == data['frame_count'], 'Capture incomplete: ' + str(manifest_path))
        Require(all((manifest_path.parent / frame['file']).is_file() for frame in frames), 'Capture file missing')
        Require(all(b['engine_frame'] == a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])), 'Capture frame gap')
        name = manifest_path.parent.parent.name
        item = {'frames': len(frames), 'dimensions': [data['width'], data['height']],
                'range': [frames[0]['engine_frame'], frames[-1]['engine_frame']]}
        captures[name] = item
        if frames[0]['file'].lower().endswith('.dds'):
            arrays = [Decode(manifest_path.parent / frame['file'], data['format'], data['width'], data['height']) for frame in frames]
            Require(all(np.isfinite(array).all() for array in arrays), 'Nonfinite native capture')
            item['finite'] = True
        else:
            indices = [0, len(frames) // 4, len(frames) // 2, len(frames) - 1] if 'rotation' in name else [len(frames) - 1]
            for index in indices:
                image = Image.open(manifest_path.parent / frames[index]['file']).convert('RGB')
                image.thumbnail((480, 280))
                tile = Image.new('RGB', (480, 304), '#202020')
                tile.paste(image, (0, 24)); ImageDraw.Draw(tile).text((4, 4), f'{name} [{index}]', fill='white'); tiles.append(tile)
    Require(captures, 'No captures')
    if tiles:
        sheet = Image.new('RGB', (480 * 4, 304 * ((len(tiles) + 3) // 4)), '#202020')
        for index, tile in enumerate(tiles): sheet.paste(tile, ((index % 4) * 480, (index // 4) * 304))
        sheet.save(directory / 'm3-review.png')
    return captures

def Lifetime(log):
    creates, destroyed, active, groups = {}, [], {}, defaultdict(list)
    collections = []
    for line in log.splitlines():
        found = re.search(r'FsrLifetime create serial=(\d+) camera=(\d+) frame=(\d+).*? active=(\d+) retired=(\d+)', line)
        if found:
            serial, camera, frame, live, retired = map(int, found.groups())
            Require(serial not in creates, 'Duplicate context serial')
            creates[serial] = {'camera': camera, 'frame': frame, 'active': live, 'retired': retired}; active[camera] = serial
        found = re.search(r'FsrDispatch camera=(\d+) revision=(\d+) reset=(true|false).*? result=(\d+)', line)
        if found:
            camera, revision, reset, result = found.groups(); camera = int(camera)
            Require(camera in active, 'Dispatch has no recorded context')
            groups[(camera, active[camera], int(revision))].append((reset == 'true', int(result)))
        found = re.search(r'FsrLifetime destroy serial=(\d+) last_fence=(\d+) completed=(\d+)', line)
        if found:
            serial, fence, completed = map(int, found.groups())
            Require(serial in creates and serial not in destroyed and fence <= completed, 'Context released before actual fence completion')
            destroyed.append(serial)
        found = re.search(r'FsrLifetime collect frame=(\d+) completed=(\d+) active=(\d+) retired=(\d+) created=(\d+) destroyed=(\d+) local_bytes=(\d+)', line)
        if found: collections.append(dict(zip(['frame', 'completed', 'active', 'retired', 'created', 'destroyed', 'local_bytes'], map(int, found.groups()))))
    shutdown = re.findall(r'FsrLifetime shutdown created=(\d+) destroyed=(\d+) active=0 retired=0 destroy_errors=(\d+)', log)
    Require(shutdown and shutdown[-1][0] == shutdown[-1][1] and int(shutdown[-1][2]) == 0, 'SDK contexts did not close at shutdown')
    Require(all(values[0][0] and sum(value[0] for value in values) == 1 and all(value[1] == 0 for value in values)
                for values in groups.values()), 'Unexpected SDK reset/dispatch result per context/revision')
    return {'created': int(shutdown[-1][0]), 'destroyed_at_shutdown': int(shutdown[-1][1]),
            'fence_verified_runtime_destroys': len(destroyed), 'max_recorded_retired': max((item['retired'] for item in creates.values()), default=0),
            'camera_ids': sorted({item['camera'] for item in creates.values()}), 'dispatch_groups': len(groups), 'memory_samples': collections}

for name, kind in cases.items():
    directory = root / name
    case = {'passed': False, 'scope': kind}; report['cases'][name] = case
    try:
        run = Read(directory, 'run-summary.json')
        Require({item['Name']: item['SHA256'] for item in run['Binaries']} == kExpectedBinaries, 'Wrong binary pair')
        sdk_files = ['amd_fidelityfx_loader_dx12.dll', 'amd_fidelityfx_upscaler_dx12.dll']
        expected_sdk = {Path(item['Path']).name: item['Hash'] for item in manifest if Path(item['Path']).name in sdk_files}
        for sdk_name in sdk_files:
            sdk_path = directory / 'runtime' / 'FSR' / sdk_name
            missing = (kind == 'MissingLoader' and sdk_name == sdk_files[0]) or (kind == 'MissingUpscaler' and sdk_name == sdk_files[1])
            if missing:
                Require(not sdk_path.exists(), 'Missing-runtime scenario still contains its DLL')
            else:
                Require(sdk_path.is_file() and hashlib.sha256(sdk_path.read_bytes()).hexdigest().upper() == expected_sdk[sdk_name],
                        'SDK package differs from the sealed manifest')
        Require(run['DriverExitCode'] == 0 and run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Driver/editor failed or forced exit')
        Require((directory / 'completed.json').is_file(), 'Driver completion missing')
        Require(all(item['Restored'] for item in Read(directory, 'workspace-integrity.json')), 'Workspace restoration failed')
        original, restored = Read(directory, 'original_camera.json'), Read(directory, 'restored_camera.json')
        Require(all(original[key] == restored[key] for key in ['sr_mode', 'aa_mode']), 'Camera mode not restored')
        if kind != 'modes':
            Require(all(original[key] == restored[key] for key in ['sr_quality', 'render_scale']), 'Camera quality/scale not restored')
        log = (directory / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
        leaks = re.findall(r'\] Leak (\d+) bytes[^\n]*', log)
        Require(len(leaks) == 22 and sum(map(int, leaks)) == 9680, 'CPU allocation report differs from builtin Type baseline')
        Require(all('Type.cpp:' in line for line in log.splitlines() if '] Leak ' in line), 'Unexpected allocation source')
        shutdown = re.findall(r'FsrLifetime shutdown created=(\d+) destroyed=(\d+) active=0 retired=0 destroy_errors=(\d+)', log)
        if shutdown:
            created, destroyed, errors = map(int, shutdown[-1])
            Require(created == destroyed and errors == 0, 'SDK shutdown did not successfully release every context')
            case['sdk_shutdown'] = {'created': created, 'successful_destroys': destroyed, 'destroy_errors': errors}
        elif 'FsrLifetime create ' in log:
            raise RuntimeError('Created SDK contexts have no shutdown report')
        case['captures'] = CaptureImages(directory)
        if kind != 'replay':
            native = Read(directory, 'native-validation.json')
            Require(native['completed'] and native['errors'] == 0, 'Native validation incomplete/errors')
            if kind in ['core', 'views', 'visual']: Require(native['gbv'], 'GBV required')
            case['native_validation'] = native
            case['warning_ids'] = dict(Counter(re.findall(r'severity=2 id=(\d+)', (directory / 'native-validation.json.messages.log').read_text())))
        if kind in ['core', 'views', 'visual', 'modes', 'timing']:
            case['lifetime'] = Lifetime(log)
        if kind == 'core':
            Require(Read(directory, 'extended-analysis.json')['passed'], 'Core image/runtime gate failed')
            observations = Read(directory, 'switch-observations.json'); Require(len(observations) >= 40, 'Not enough switch/resize cycles')
            Require({tuple(item['requested_window']) for item in observations} == {(1280, 720), (1920, 1080), (1377, 777)}, 'Window matrix incomplete')
            Require(all([item['window']['width'], item['window']['height']] == item['requested_window'] for item in observations), 'Native window size mismatch')
            for quality, ratio in enumerate([1.5, 1.7, 2, 3]):
                camera = Read(directory, f'quality_{quality}_camera.json')
                Require(camera['render_width'] == int(camera['width'] / ratio) and camera['render_height'] == int(camera['height'] / ratio), 'Quality ratio mismatch')
                Require(case['captures'][f'quality_{quality}_input']['dimensions'] == [camera['render_width'], camera['render_height']], 'SDK input extent mismatch')
                Require(case['captures'][f'quality_{quality}_vendor']['dimensions'] == [camera['width'], camera['height']], 'SDK output extent mismatch')
            begin, end = Read(directory, 'idle_begin_camera.json'), Read(directory, 'idle_end.json')
            idle = [sample for sample in case['lifetime']['memory_samples'] if begin['frame'] <= sample['frame'] <= end['frame']]
            Require(any(sample['active'] == 0 and sample['retired'] == 0 for sample in idle), 'Idle camera SDK context was not reclaimed')
            Require(20 < case['lifetime']['created'] <= 64, 'Context creation grew beyond the bounded switch/resize workload')
            Require(case['lifetime']['fence_verified_runtime_destroys'] > 20 and case['lifetime']['max_recorded_retired'] <= 4,
                    'Context retirement grew unexpectedly')
        elif kind == 'modes': Require(Read(directory, 'mode_mv_analysis.json')['passed'], 'MV/reset/mode regression failed')
        elif kind == 'views':
            observations = Read(directory, 'view-observations.json'); Require(len(observations) == 10, 'View switch matrix incomplete')
            Require(case['lifetime']['created'] <= 40, 'Context creation grew beyond the 10 Scene/Main transitions')
            Require(len({item['main']['camera_id'] for item in observations}) == 10, 'Copied Main Camera runtime history identity was reused')
            for item in observations:
                scene, main = item['scene'], item['main']
                Require(scene['camera_id'] != main['camera_id'] and scene['fsr_active'] and main['fsr_active'], 'Shared/inactive camera history')
                Require(case['captures'][f"view_{item['index']}_scene_vendor"]['dimensions'] == [scene['width'], scene['height']], 'Scene extent mismatch')
                Require(case['captures'][f"view_{item['index']}_main_vendor"]['dimensions'] == [main['output_width'], main['output_height']], 'Main extent mismatch')
            case['scope_limit'] = 'Current RenderPipeline has one primary camera plus an SR-ineligible preview; no simultaneous SR viewport claim'
        elif kind == 'visual':
            Require(len(Read(directory, 'fixture_entities.json')['items']) == 3, 'Water/grass fixture missing')
            for mode in ['off', 'quality', 'balanced', 'performance']:
                capture = case['captures'][mode + '_rotation']; controls = Read(directory, mode + '_rotation_observations.json')
                Require(capture['range'][0] <= controls[0]['frame'] and capture['range'][1] > controls[-1]['frame'] + 32, 'Motion capture missed controls/tail')
            case['visual_scope'] = 'Animated transparency/foliage; no static RMS threshold on intentionally animated water'
            review = Read(directory, 'image-review.json')
            Require(review['water_visible'] and review['foliage_visible'] and review['review_complete'], 'Water/foliage image review incomplete')
            case['image_review'] = review
        elif kind == 'timing':
            values = Read(directory, 'timing-results.json'); Require(len(values) == 4, 'GPU timing modes incomplete')
            for value in values:
                Require(value['camera']['output_width'] == 1920 and value['camera']['output_height'] == 1080 and value['warmup_frames'] >= 350, 'Timing conditions mismatch')
                Require(len(value['samples']) >= 12 and all(sample['timings'] for sample in value['samples']), 'GPU timing samples missing')
            Require(len({(value['window']['width'], value['window']['height'], value['window'].get('foreground')) for value in values}) == 1,
                    'Window/foreground conditions differ')
            names = set.union(*(set(value['samples'][0]['timings']) for value in values))
            case['gpu_pass_median_ms'] = {value['mode']['name']: {key: float(np.median([sample['timings'][key] for sample in value['samples']]))
                                                                for key in sorted(names) if all(key in sample['timings'] for sample in value['samples'])} for value in values}
        elif kind == 'replay':
            replay = Read(directory, 'replay_report.json'); Require(replay['state_inspection_passed'] and all(replay['state_gates'].values()), 'Native replay failed')
            case['state_gates'] = replay['state_gates']
            process = Read(directory, 'replay-process.json')
            Require(process['ExitCode'] == 0 and not process['ForcedTermination'], 'Replay helper did not close normally')
            digest = hashlib.sha256((directory / 'fsr.rdc').read_bytes()).hexdigest()
            Require(digest == Read(directory, 'native_capture.json')['sha256'].lower() == process['CaptureSHA256'].lower(),
                    'Capture changed between transport and replay')
            Require(any(hashlib.sha256(path.read_bytes()).hexdigest() == digest for path in (directory / 'RenderDocCapture').rglob('*.rdc')),
                    'Copied capture differs from the completed native source')
            case['capture_sha256'] = digest
            case['auxiliary_cleanup'] = Read(directory, 'auxiliary-cleanup.json')
        else:
            Require(Read(directory, 'image-review.json')['review_complete'], 'Native UI image review incomplete')
            values = Read(directory, 'ui-results.json')
            for value in values:
                for key, expected in value['expected'].items(): Require(value['camera'][key] == expected, 'Native UI state mismatch')
            if kind != 'ui':
                states = [value['camera'] for value in values if value['name'].endswith('_status')]
                Require(len(states) == 2 and all(state['status_reason'] and not state['fsr_active'] for state in states), 'Inactive reason missing')
                reason_prefixes = {'MissingLoader': 'Missing FSR loader DLL', 'MissingUpscaler': 'Missing FSR upscaler DLL',
                                   'RuntimeDisabled': 'Disabled by runtime request', 'NoProvider': 'FSR 3.1.5 not supported',
                                   'CreateFailure': 'Context creation failed (', 'DispatchFailure': 'Dispatch failed ('}
                Require(all(state['status_reason'].startswith(reason_prefixes[kind]) for state in states), 'Wrong fallback cause')
                if kind in ['MissingLoader', 'MissingUpscaler', 'RuntimeDisabled', 'NoProvider']:
                    Require('FsrDispatch ' not in log, 'Unavailable runtime dispatched FSR')
                elif kind == 'CreateFailure': Require(log.count('context creation failed for camera') == 1 and 'FsrDispatch ' not in log, 'Create failure retry storm')
                elif kind == 'DispatchFailure': Require(log.count('injected pre-dispatch failure') == 1, 'Dispatch failure retry storm')
        case['passed'] = True
    except (OSError, KeyError, ValueError, RuntimeError) as error:
        case['error'] = str(error)
report['mechanical_contract_passed'] = all(case['passed'] for case in report['cases'].values())
(root / 'm3-acceptance-matrix.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps({name: {'passed': case['passed'], 'error': case.get('error')} for name, case in report['cases'].items()}, indent=2))
sys.exit(0 if report['mechanical_contract_passed'] else 1)
