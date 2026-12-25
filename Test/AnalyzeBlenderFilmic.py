"""CPU LUT axis/tetrahedral check against the independently generated Blender OCIO processor fixture; no GPU or OCIO runtime needed."""
import json
from pathlib import Path
import sys
import numpy as np

root = Path(__file__).resolve().parents[1]


def Reference(rgb):
    """Reproduce the fixed lookup contract, checked against OCIO oracle samples by Main."""
    data = root / 'Engine/Res/Textures/Filmic'
    cube = np.frombuffer((data / 'filmic_desat.dds').read_bytes(), '<f4', offset=148).reshape(33, 33, 33, 4)[..., :3]
    curve = np.frombuffer((data / 'filmic_curve.dds').read_bytes(), '<f4', offset=148).reshape(2, 4096, 4)[0, :, 0]
    shaped = np.clip(np.log2(np.maximum(np.asarray(rgb, dtype=np.float32), np.float32(1.17549435e-38))) *
                     np.float32(.0399999991) + np.float32(.498957247), 0, 1) * 32
    indices = np.floor(shaped).astype(np.int32)
    fraction = shaped - indices
    order = np.argsort(-fraction, axis=-1, kind='stable')
    ordered = np.take_along_axis(fraction, order, axis=-1)
    weights = np.stack((1-ordered[..., 0], ordered[..., 0]-ordered[..., 1], ordered[..., 1]-ordered[..., 2], ordered[..., 2]), axis=-1)
    result = np.zeros_like(shaped)
    vertex = indices.copy()
    for corner in range(4):
        if corner:
            np.put_along_axis(vertex, order[..., corner-1:corner], np.take_along_axis(vertex, order[..., corner-1:corner], axis=-1)+1, axis=-1)
        sample = np.clip(vertex, 0, 32)
        result += cube[sample[..., 0], sample[..., 1], sample[..., 2]] * weights[..., corner:corner+1]
    encoded = np.interp(np.clip(result * np.float32(1.5151515), 0, 1), np.linspace(0, 1, 4096), curve)
    return np.where(encoded <= .04045, encoded / 12.92, ((encoded + .055) / 1.055)**2.4)


def Main():
    fixture = json.loads((root / 'Test/Fixtures/Filmic/ocio_oracle.json').read_text())
    rgb = np.asarray([row['scene_linear'] for row in fixture['rows']], dtype=np.float32)
    display = np.asarray([row['display_srgb'] for row in fixture['rows']])
    expected = np.where(display <= .04045, display/12.92, ((display+.055)/1.055)**2.4)
    error = float(np.max(np.abs(Reference(rgb) - expected)))
    report = {'status': 'PASS' if error <= 2e-5 else 'FAIL', 'samples': len(rgb), 'max_display_linear_error': error,
              'tolerance': 2e-5, 'scope': 'CPU asset packing, axis order, tetrahedral shaper/curve versus fixed OCIO oracle; not GPU acceptance'}
    print(json.dumps(report))
    return int(report['status'] != 'PASS')


if __name__ == '__main__':
    sys.exit(Main())
