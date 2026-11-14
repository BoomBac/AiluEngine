"""Compare the exact PIX-captured frame's live SR GPU readback with the replayed seed and SR output."""
import hashlib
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


def Require(valid, message):
    if not valid:
        raise RuntimeError(message)


def Dds(path):
    data = path.read_bytes()
    Require(data[:4] == b'DDS ', 'Missing DDS header')
    height, width = int.from_bytes(data[12:16], 'little'), int.from_bytes(data[16:20], 'little')
    fourcc = int.from_bytes(data[84:88], 'little')
    fmt = {113: 10, 116: 2}.get(fourcc)
    header = 128
    if data[84:88] == b'DX10':
        fmt = int.from_bytes(data[128:132], 'little')
        header = 148
        Require(int.from_bytes(data[140:144], 'little') == 1, 'Expected a single DDS array slice')
    Require(fmt in [2, 10, 26], 'Unsupported native DDS format')
    Require(len(data) == header + width * height * {2: 16, 10: 8, 26: 4}[fmt], 'Unexpected DDS byte extent')
    if fmt == 2:
        result = np.frombuffer(data, dtype='<f4', offset=header).reshape(height, width, 4).astype(np.float32)
    else:
        if fmt == 26:
            packed = np.frombuffer(data, dtype='<u4', offset=header)
            Require(all(np.all(((packed >> shift) & 31) != 31) for shift in [6, 17, 27]), 'Nonfinite packed R11G11B10 resource')
        result = Decode(path, fmt, width, height)
    Require(np.isfinite(result).all(), 'Nonfinite native resource')
    return result


def Difference(first, second):
    Require(first.shape[:2] == second.shape[:2], 'Resource dimensions differ')
    difference = first[..., :3].astype(np.float64) - second[..., :3].astype(np.float64)
    return {'rgb_rms': float(np.sqrt(np.mean(difference ** 2))), 'rgb_p99': float(np.percentile(abs(difference), 99)),
            'rgb_max': float(abs(difference).max()), 'rgb_exact_fraction': float(np.mean(difference == 0))}


def Display(linear):
    mapped = np.maximum(linear[..., :3], 0) / (1 + np.maximum(linear[..., :3], 0))
    encoded = np.where(mapped <= .0031308, mapped * 12.92, 1.055 * mapped ** (1 / 2.4) - .055)
    return np.clip(np.floor(encoded * 255 + .5), 0, 255).astype(np.uint8)


def Main(root, replay, conversion_path=None):
    run = Read(root / 'run-summary.json')
    Require(run['DriverExitCode'] == run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Unclean capture run')
    Require(all(item['Restored'] for item in Read(root / 'workspace-integrity.json')), 'Workspace restoration failed')
    launcher_path = root / 'pix-launcher-summary.json'
    if launcher_path.exists():
        launcher = Read(launcher_path)
        Require(launcher['ExitCode'] == 0 and not launcher['ForcedTermination'], 'Unclean explicit PIX launcher')
    module_path = root / 'pix-capturer-module.json'
    capturer = Read(module_path) if module_path.exists() else None
    if capturer:
        Require(hashlib.sha256(Path(capturer['Path']).read_bytes()).hexdigest().upper() == capturer['SHA256'], 'Capturer module changed')
    capture = Read(root / 'native_capture.json')
    digest = hashlib.sha256((root / 'dlss.wpix').read_bytes()).hexdigest().upper()
    playback = Read(replay / 'run-summary.json')
    Require(digest == capture['sha256'].upper() and playback['ExitCode'] == 0, 'Capture/replay failure')
    replay_digest = hashlib.sha256(Path(playback['Capture']).read_bytes()).hexdigest().upper()
    Require(replay_digest == playback['CaptureSHA256'], 'Replay file hash mismatch')
    conversion = Read(conversion_path) if conversion_path else None
    if replay_digest != digest:
        Require(conversion and conversion['ExitCode'] == 0 and conversion['SourceSHA256'] == digest and
                conversion['TargetSHA256'] == replay_digest, 'Converted capture ancestry not verified')
    log = (root / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
    begin, end = log.index('Begin PIX capture...'), log.index('PIX capture ended:')
    evaluations = re.findall(r'DlssDispatch camera=(\d+) frame=(\d+).*?result=(\d+)', log[begin:end])
    camera = Read(root / 'active_camera.json')
    selected = [int(frame) for owner, frame, result in evaluations if int(owner) == camera['camera_id'] and int(result) == 0]
    Require(len(selected) == 1, 'Expected exactly one successful Scene Camera Evaluate inside PIX capture')
    frame_index = selected[0]
    manifest_path = next((root / 'live_vendor').glob('session_*/capture.json'))
    manifest = Read(manifest_path)
    frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
    Require(manifest['state'] == 'completed' and len(frames) == manifest['frame_count'] and len(frames) >= 32, 'Incomplete live readback')
    Require(all(b['engine_frame'] == a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])), 'Readback frame gap')
    selected = [frame for frame in frames if frame['engine_frame'] == frame_index]
    Require(len(selected) == 1, 'Captured native frame not present in live readback sequence')
    live_path = manifest_path.parent / selected[0]['file']
    live, seed, restored = Dds(live_path), Dds(replay / 'seed.dds'), Dds(replay / 'restored.dds')
    adjacent = {}
    for neighbor in [frame_index - 1, frame_index + 1]:
        entry = next((frame for frame in frames if frame['engine_frame'] == neighbor), None)
        Require(entry is not None, 'Captured frame must have adjacent live readbacks on both sides')
        adjacent[str(neighbor)] = Difference(live, Dds(manifest_path.parent / entry['file']))
    live_vs_seed, live_vs_replay, seed_vs_replay = Difference(live, seed), Difference(live, restored), Difference(seed, restored)
    replay_retains_seed = seed_vs_replay['rgb_exact_fraction'] == 1
    live_differs = live_vs_seed['rgb_rms'] > 1e-6 and live_vs_seed['rgb_exact_fraction'] < .99
    classification = 'LIVE_OUTPUT_DIFFERS_BUT_REPLAY_RETAINS_SEED' if replay_retains_seed and live_differs else 'REQUIRES_FURTHER_INSPECTION'
    final = Display(Dds(replay / 'final.dds'))
    comparisons = []
    for name in ['final_before', 'final_after']:
        file = next((root / name).glob('session_*/capture.json'))
        entry = Read(file)
        frame = sorted(entry['frames'], key=lambda item: item['capture_index'])[-1]
        actual = np.asarray(Image.open(file.parent / frame['file']).convert('RGB'))
        metrics = Difference(actual, final)
        comparisons.append({'live': name, **metrics})
    equivalent = all(item['rgb_rms'] <= 1 and item['rgb_p99'] <= 2 for item in comparisons)
    sheet = Image.new('RGB', (480 * 3, 304), '#202020')
    for index, (label, array) in enumerate([('live captured frame', live), ('PIX spatial seed', seed), ('PIX restored output', restored)]):
        thumbnail = Image.fromarray(Display(array)); thumbnail.thumbnail((480, 280))
        sheet.paste(thumbnail, (480 * index, 24)); ImageDraw.Draw(sheet).text((480 * index + 4, 4), label, fill='white')
    sheet.save(replay / 'readback-review.png')
    report = {'classification': classification, 'capture_sha256': digest, 'binaries': run['Binaries'], 'capturer': capturer,
              'replay': playback, 'conversion': conversion,
              'captured_frame': frame_index, 'live_file': str(live_path), 'readback_frames': [frames[0]['engine_frame'], frames[-1]['engine_frame']],
              'live_vs_adjacent': adjacent,
              'live_vs_seed': live_vs_seed, 'live_vs_replay': live_vs_replay, 'seed_vs_replay': seed_vs_replay,
              'final_comparisons': comparisons, 'replay_visual_equivalence': 'PASS' if equivalent else 'FAIL',
              'threshold': 'RGB8 RMS <= 1 and P99 <= 2',
              'limits': ['Attributes loss to the PIX recording/replay path; does not identify a particular undocumented NGX/driver API.',
                         'Same-frame live SR readback is direct GPU evidence; adjacent-frame FinalBlit comparisons retain the prior static-scene gate.']}
    (replay / 'readback-analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps(report))


if __name__ == '__main__':
    Main(Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]) if len(sys.argv) > 3 else None)
