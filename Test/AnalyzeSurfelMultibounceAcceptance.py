"""Verify native Surfel captures against a frozen independent bounded-bounce reference."""

import argparse
import csv
import json
from pathlib import Path

import numpy as np

from AnalyzeTaaSceneAcceptance import Decode


def DecodeHdr(path, fmt, width, height):
    image = Decode(path, fmt, width, height)
    if fmt == 26:
        # R11G11B10_FLOAT exponent 31 denotes Inf/NaN; the historical TAA helper treats it as a large finite value.
        raw = path.read_bytes()
        packed = np.frombuffer(raw, dtype='<u4', offset=len(raw) - width * height * 4).reshape(height, width)
        for channel, (shift, bits) in enumerate([(0, 6), (11, 6), (22, 5)]):
            value = (packed >> shift) & ((1 << (bits + 5)) - 1)
            exponent = value >> bits
            image[:, :, channel][exponent == 31] = np.nan
    return image


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--run', required=True, type=Path)
    parser.add_argument('--reference', type=Path)
    parser.add_argument('--black', action='store_true')
    parser.add_argument('--consecutive-frames', type=int, default=0)
    args = parser.parse_args()
    if not args.black and args.reference is None:
        parser.error('--reference is required unless --black is selected')
    reference = np.load(args.reference / 'reference.npz') if args.reference else None
    pixels = reference['pixels'] if reference else np.stack(np.meshgrid(np.arange(136, 320, 16), np.arange(72, 192, 16)), axis=-1)
    records = []
    final = []
    maximum = 0.0
    finite = True
    final_image = None
    last_image_frame = -1
    manifests = sorted(args.run.glob('*/session_*/capture.json'))
    for path in manifests:
        manifest = json.loads(path.read_text())
        if manifest['state'] != 'completed' or len(manifest['frames']) != 1:
            raise ValueError(f'Incomplete manifest: {path}')
        frame = manifest['frames'][0]
        image = DecodeHdr(path.parent / frame['file'], manifest['format'], manifest['width'], manifest['height'])[:, :, :3]
        finite &= bool(np.isfinite(image).all())
        maximum = max(maximum, float(np.max(np.abs(image))))
        samples = image[pixels[:, :, 1], pixels[:, :, 0]].reshape(-1, 3)
        records.append((frame['engine_frame'], samples.mean(axis=0)))
        if path.parent.parent.name.startswith('blocked_'):
            final.append((frame['engine_frame'], samples))
            if frame['engine_frame'] > last_image_frame:
                final_image = image
                last_image_frame = frame['engine_frame']
    records.sort(key=lambda item: item[0])
    final.sort(key=lambda item: item[0])
    if len(final) < 32:
        raise ValueError('Missing final 32-frame window')
    final = final[-32:]
    frame_ids = np.array([item[0] for item in final])
    if not np.all(np.diff(frame_ids) == 1):
        raise ValueError('Final window is not consecutive')
    actual = np.mean([item[1] for item in final], axis=0)
    timeline = list(csv.DictReader((args.run / 'timeline.csv').open()))
    last_frame = max(int(row['local_frame']) for row in timeline)
    steady = [row for row in timeline if int(row['local_frame']) > last_frame - 32]
    active = all(int(row['updated']) > 0 and float(row['gpu_lighting_filtered_ms']) > 0 and
                 float(row['gpu_gather_filtered_ms']) > 0 for row in steady)
    result = {'captures': len(records), 'finite': finite, 'active_lighting_and_gather': active,
              'final_engine_frames': frame_ids.tolist(), 'native_mean_rgb': actual.mean(axis=0).tolist(),
              'maximum_absolute_hdr': maximum, 'energy_gate': False}
    if args.black:
        result['energy_gate'] = maximum <= 1e-6
    else:
        expected = reference['total']
        error = np.abs(actual.mean(axis=0) - expected.mean(axis=0)) / np.maximum(expected.mean(axis=0), 1e-8)
        result.update(reference_mean_rgb=expected.mean(axis=0).tolist(), relative_mean_error_rgb=error.tolist(),
                      energy_gate=bool((error <= 0.10).all()))
        np.savez(args.run / 'comparison.npz', actual=actual, expected=expected, pixels=pixels)
    if args.consecutive_frames:
        selected = records[-args.consecutive_frames:]
        dense = len(selected) == args.consecutive_frames and np.all(np.diff([item[0] for item in selected]) == 1)
        result['consecutive_frames_pass'] = bool(dense)
        values = np.array([item[1] for item in selected[-2000:]])
        scale = np.maximum(values.mean(axis=0), 0.01)
        drift = (values[-200:].mean(axis=0) - values[:200].mean(axis=0)) / scale
        time = np.arange(len(values))
        trend = np.polyfit(time, values, 1)
        residual = values - (time[:, None] * trend[0] + trend[1])
        amplitudes = 2 * np.abs(np.fft.rfft(residual, axis=0)) / len(values) / scale
        frequencies = np.fft.rfftfreq(len(values))
        periodic = amplitudes[(frequencies >= 1 / 500) & (frequencies <= 1 / 4)].max(axis=0)
        result.update(steady_window_drift_rgb=drift.tolist(), maximum_periodic_relative_amplitude_rgb=periodic.tolist(),
                      stability_pass=bool(dense and (np.abs(drift) <= 0.05).all() and (periodic <= 0.05).all()))
    result['pass'] = bool(finite and active and result['energy_gate'] and result.get('stability_pass', True))
    (args.run / 'multibounce-analysis.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    np.savez(args.run / 'temporal-means.npz', frames=[item[0] for item in records], means=[item[1] for item in records])
    if final_image is not None:
        from PIL import Image
        display = np.maximum(final_image, 0)
        display = np.power(display / (1 + display), 1 / 2.2)
        Image.fromarray(np.uint8(np.clip(display * 255, 0, 255))).save(args.run / 'native-preview.png')
    print(json.dumps(result, indent=2))
    return 0 if result['pass'] else 1


if __name__ == '__main__':
    raise SystemExit(Main())
