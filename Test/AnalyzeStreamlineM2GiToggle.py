"""Bounded active-GI binding transition regression, not a GI visual-quality oracle."""
import json
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image

sys.dont_write_bytecode = True
from AnalyzeTaaSceneAcceptance import Decode


def Main(root):
    def Read(name):
        return json.loads((root / name).read_text(encoding='utf-8-sig'))

    def Require(valid, message):
        if not valid:
            raise RuntimeError(message)

    run, validation, completed = Read('run-summary.json'), Read('native-validation.json'), Read('completed.json')
    Require(run['DriverExitCode'] == run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Unclean GI toggle run')
    Require(validation['completed'] and validation['gbv'] and validation['errors'] == 0, 'Incomplete or failed GBV evidence')
    Require(all(item['Restored'] for item in Read('workspace-integrity.json')), 'Workspace restoration failed')
    Require(completed['surfel_cycles'] == 2 and completed['ddgi_add_remove'], 'GI transition sequence incomplete')
    log = (root / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
    dispatches = {}
    for vendor in ['Dlss', 'Fsr']:
        results = re.findall(vendor + r'Dispatch .*?result=(\d+)', log)
        Require(results and all(int(result) == 0 for result in results), 'Missing or failed real ' + vendor + ' dispatch')
        dispatches[vendor] = len(results)
    expected = {'surfel_active': 'Surfel Coverage', 'surfel_lighting': 'DeferredLightingPass',
                'ddgi_active': 'DDGI Probe Border', 'ddgi_lighting': 'DeferredLightingPass'}
    for cycle in range(2):
        expected['surfel_disabled_' + str(cycle)] = 'DeferredLightingPass'
        expected['surfel_restored_' + str(cycle)] = 'Surfel Coverage'
    for mode, sr_mode in [('taa', 0), ('dlss', 1), ('fsr', 2)]:
        camera = Read(mode + '_camera.json')
        Require(camera['sr_mode'] == sr_mode and camera['dlss_active'] == (sr_mode == 1) and camera['fsr_active'] == (sr_mode == 2),
                'GI-off resolved temporal mode mismatch')
        expected[mode + '_final'] = 'FinalBlit'
    captures = {}
    for name, pass_name in expected.items():
        manifests = list((root / name).glob('session_*/capture.json'))
        Require(len(manifests) == 1, 'Expected one capture session: ' + name)
        manifest = json.loads(manifests[0].read_text(encoding='utf-8-sig'))
        frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
        count = 8 if name.endswith('_final') else 4
        status = Read(name + '_status.json')
        Require(manifest['state'] == status['state'] == 'completed' and status['pass_name'] == pass_name and
                len(frames) == manifest['frame_count'] == count, 'Incomplete or wrong pass capture')
        Require(all(b['engine_frame'] == a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])), 'GI frame gap')
        maximum = 0.
        for frame in frames:
            file = manifests[0].parent / frame['file']
            if file.suffix == '.png':
                array = np.asarray(Image.open(file).convert('RGB'))
            elif manifest['format'] == 41:
                data = file.read_bytes()
                legacy_r32 = int.from_bytes(data[84:88], 'little') == 114  # D3DFMT_R32F
                Require(data[:4] == b'DDS ' and (legacy_r32 or
                        data[84:88] == b'DX10' and int.from_bytes(data[128:132], 'little') == 41), 'Coverage DDS must declare R32_FLOAT')
                header_size = 128 if legacy_r32 else 148
                Require(len(data) == header_size + manifest['width'] * manifest['height'] * 4, 'Coverage DDS extent mismatch')
                array = np.frombuffer(data, dtype='<f4', offset=header_size).reshape(manifest['height'], manifest['width'], 1)
            else:
                array = Decode(file, manifest['format'], manifest['width'], manifest['height'])
            Require(np.isfinite(array).all(), 'Nonfinite GI transition image')
            maximum = max(maximum, float(array.max()))
            if name.endswith('_final'):
                Require(array.mean() > 1 and array.max() > 32, 'Black GI-off final output')
        captures[name] = {'pass': pass_name, 'frames': count, 'finite': True, 'maximum': maximum}
    report = {'bounded_passed': True, 'native': validation, 'binaries': run['Binaries'], 'sequence': completed, 'dispatches': dispatches, 'captures': captures,
              'limitations': ['Active pass execution, finite output, temporal modes and binding transitions only; no GI quality certification.']}
    (root / 'gi-toggle-analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key != 'captures'}))


if __name__ == '__main__':
    Main(Path(sys.argv[1]))
