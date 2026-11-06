"""Consolidate final-pair M2 evidence without promoting transport or replay into native validation."""
import json
from collections import Counter
import re
import sys
from pathlib import Path

root = Path(sys.argv[1])
kEngineSha = '559BAE6726B4501E23672E128037F198DBD2D90D6CC9E847BF398372DF4D48A5'
kEditorSha = '9FEEE5C3789D77E90D24318C0DDD3C7AC593F22D9DC1DB0C64D4C1EB2EE81297'
kExpectedBinaries = {'Engine_d.dll': kEngineSha, 'Editor.exe': kEditorSha}
cases = {
    'final_core_gbv_01': 'extended', 'material_no_depth_raster_01': 'extended', 'final_alpha_02': 'extended',
    'final_modes_01': 'modes', 'final_ui_01': 'ui', 'final_missing_02': 'missing',
    'final_fault_01': 'fault', 'final_rdc_01': 'replay', 'final_taa_baseline_01': 'taa_baseline'
}
report = {'binaries': kExpectedBinaries, 'cases': {}, 'limitations': [
    'Only the recorded fixtures and native automation/image review are certified; no general material, animation or performance claim.',
    'Never-FSR TAA reproduces local gizmo-edge flicker; fault fallback is accepted only as PASS_WITH_BASELINE.',
    '22 pre-existing builtin Type allocations (9680 bytes) remain; no global leak-free claim.',
    'Pre-dispatch fault injection does not simulate an SDK failure after partial output writes.'
]}


def Read(directory, name):
    return json.loads((directory / name).read_text(encoding='utf-8-sig'))


def Require(value, message):
    if not value:
        raise RuntimeError(message)


for name, kind in cases.items():
    directory = root / name
    result = {'passed': False, 'scope': kind}
    report['cases'][name] = result
    try:
        run = Read(directory, 'run-summary.json')
        actual = {entry['Name']: entry['SHA256'] for entry in run['Binaries']}
        Require(actual == kExpectedBinaries, 'Binary pair does not match the sealed final pair')
        Require(run['DriverExitCode'] == 0 and run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Abnormal driver/editor exit')
        Require(all(entry['Restored'] for entry in Read(directory, 'workspace-integrity.json')), 'Workspace restore failed')
        Require((directory / 'completed.json').is_file(), 'Driver did not publish completion')
        manifests = list(directory.glob('*/session_*/capture.json'))
        Require(bool(manifests), 'No image capture manifests')
        total_frames = 0
        for manifest_path in manifests:
            manifest = json.loads(manifest_path.read_text(encoding='utf-8-sig'))
            frames = sorted(manifest['frames'], key=lambda frame: frame['capture_index'])
            Require(manifest['state'] == 'completed' and len(frames) == manifest['frame_count'], 'Incomplete capture')
            Require(all((manifest_path.parent / frame['file']).is_file() for frame in frames), 'Missing capture image')
            Require(all(b['engine_frame'] - a['engine_frame'] == 1 for a, b in zip(frames, frames[1:])), 'Frame gap')
            total_frames += len(frames)
        image_review = Read(root, 'final-image-review.json')['cases'][name]
        Require(image_review['passed'] and all((directory / image).is_file() for image in image_review['images']), 'Image review missing/failed')
        result['image_review'] = image_review
        result['capture_sessions'] = len(manifests)
        result['captured_frames'] = total_frames
        log = (directory / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
        leaks = re.findall(r'\] Leak (\d+) bytes[^\n]*', log)
        leak_lines = [line for line in log.splitlines() if re.search(r'\] Leak \d+ bytes', line)]
        Require(len(leaks) == 22 and sum(map(int, leaks)) == 9680 and all('Type.cpp' in line for line in leak_lines),
                'CPU allocation report differs from the recorded builtin Type baseline')
        result['baseline_type_allocations'] = len(leaks)
        if kind != 'replay':
            native = Read(directory, 'native-validation.json')
            Require(native['completed'] and native['errors'] == 0, 'Native InfoQueue errors/incomplete report')
            Require(native['transport'] in ['info_queue_callback', 'info_queue_poll'], 'Unknown native message transport')
            if name in ['final_core_gbv_01', 'material_no_depth_raster_01']:
                Require(native['gbv'], 'GBV required for this case')
            result['native_validation'] = native
            messages = (directory / 'native-validation.json.messages.log').read_text(encoding='utf-8-sig', errors='replace')
            result['warning_ids'] = dict(Counter(re.findall(r'severity=2 id=(\d+)', messages)))
        if kind in ['extended', 'fault', 'taa_baseline']:
            analysis = Read(directory, 'extended-analysis.json')
            Require(analysis['transport_and_runtime_passed'], 'Runtime, image integrity or rotation coverage gate failed')
            result['analysis'] = 'extended-analysis.json'
            result['visual_stability_passed'] = analysis['visual_stability_passed']
            if kind == 'extended':
                Require(analysis['passed'], 'FSR static/rotation visual gate failed')
            elif kind == 'taa_baseline':
                Require('FsrDispatch ' not in log, 'TAA baseline unexpectedly dispatched FSR')
                result['outcome'] = 'BASELINE' if not analysis['visual_stability_passed'] else 'PASS'
            elif not analysis['visual_stability_passed']:
                control = root / 'final_taa_baseline_01'
                baseline = Read(control, 'extended-analysis.json')
                contract = Read(root, 'taa-baseline-comparison-contract.json')
                subject_camera, control_camera = Read(directory, 'requested_fsr_camera.json'), Read(control, 'requested_fsr_camera.json')
                Require({entry['Name']: entry['SHA256'] for entry in Read(control, 'run-summary.json')['Binaries']} == kExpectedBinaries,
                        'TAA control binary pair mismatch')
                Require(baseline['transport_and_runtime_passed'] and 'FsrDispatch ' not in
                        (control / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace'), 'Invalid TAA control')
                for key in ['aa_mode', 'temporal_mode', 'fsr_active', 'dlss_active', 'render_width', 'render_height', 'width', 'height']:
                    Require(subject_camera[key] == control_camera[key], 'TAA control camera setting mismatch: ' + key)
                Require(subject_camera['temporal_mode'] == 1 and control_camera['sr_mode'] == 0 and not control_camera['fsr_active'],
                        'TAA control must never request FSR')
                for key in ['pitch_degrees', 'yaw_degrees', 'fov_degrees']:
                    Require(abs(subject_camera[key] - control_camera[key]) < 1e-4, 'TAA control pose mismatch')
                Require(all(abs(a - b) < 1e-4 for a, b in zip(subject_camera['target_position'], control_camera['target_position'])),
                        'TAA control position mismatch')
                measured, reference = analysis['stationary']['fallback_final'], baseline['stationary']['fallback_final']
                Require(reference['max_roi_rms_8bit'] > 1.0, 'TAA control did not reproduce the failing visual threshold')
                Require(measured['max_roi_rms_8bit'] <= reference['max_roi_rms_8bit'] * contract['stationary_max_rms_subject_le_control_times']
                        and measured['max_roi_p99_8bit'] <= reference['max_roi_p99_8bit'] + contract['stationary_max_p99_subject_le_control_plus'],
                        'TAA fallback exceeds the predefined control comparison')
                for item in [analysis, baseline]:
                    spatial = item['stationary']['fallback_spatial_final']
                    Require(spatial['max_roi_rms_8bit'] <= 1 and spatial['max_roi_p99_8bit'] <= 2, 'Spatial fallback visual gate failed')
                result['outcome'] = 'PASS_WITH_BASELINE'
                result['taa_baseline_comparison'] = {'passed': True, 'subject': measured, 'control': reference,
                                                      'contract': 'taa-baseline-comparison-contract.json',
                                                      'limit': 'Both TAA paths fail the unchanged FSR static threshold; existing gizmo-edge flicker remains open.'}
        if kind == 'modes':
            Require(Read(directory, 'mode_mv_analysis.json')['passed'], 'MV/reset/mode oracle failed')
            result['analysis'] = 'mode_mv_analysis.json'
        if kind in ['ui', 'missing']:
            ui = Read(directory, 'ui-results.json')
            checked = 0
            for entry in ui:
                for key, value in entry['action'].get('expect', {}).items():
                    Require(entry['camera'][key] == value, 'Native UI/camera state mismatch')
                    checked += 1
            Require(checked >= 7, 'UI assertions incomplete')
            original, restored = Read(directory, 'original_camera.json'), Read(directory, 'restored_camera.json')
            Require(original['sr_mode'] == restored['sr_mode'] and original['aa_mode'] == restored['aa_mode'], 'UI camera mode restore failed')
            result['native_ui_assertions'] = checked
        if kind == 'missing':
            Require(not (directory / 'runtime/FSR').exists(), 'FSR runtime unexpectedly present')
            Require('FSR: unavailable' in log and 'FsrDispatch ' not in log, 'Missing-runtime did not prevent dispatch')
            result['sdk_dispatch_attempts'] = 0
        if kind == 'fault':
            Require(log.count('injected pre-dispatch failure') == 1, 'Failure injection count is not one')
            attempts = re.findall(r'FsrDispatch [^\n]*result=(\d+)', log)
            Require(len(attempts) == 1 and attempts[0] != '0', 'Failed mode was dispatched again or unexpectedly succeeded')
            result['failed_attempts'] = 1
        if kind == 'replay':
            replay = Read(directory, 'replay_report.json')
            Require(replay['progress'] == 'completed' and replay['state_inspection_passed'], 'Replay state inspection failed')
            Require(len(replay['state_gates']) == 5 and all(replay['state_gates'].values()), 'Missing/failed native state gate')
            result['state_gates'] = replay['state_gates']
            result['native_validation'] = 'Not measured under RenderDoc; use independent GBV cases'
            result['capture'] = Read(directory, 'native_capture.json')
        result.setdefault('outcome', 'PASS')
        result['passed'] = True
    except (OSError, KeyError, ValueError, RuntimeError) as error:
        result['error'] = str(error)
report['passed'] = all(case['passed'] for case in report['cases'].values())
report['acceptance'] = 'PASS_WITH_BASELINE' if report['passed'] else 'INCOMPLETE_OR_FAILED'
(root / 'final-acceptance-matrix.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(json.dumps(report, indent=2))
sys.exit(0 if report['passed'] else 1)
