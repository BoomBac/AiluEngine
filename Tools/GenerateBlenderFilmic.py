"""Regenerate fixed Blender Filmic DDS LUTs and a CPU oracle; requires the selected Blender's PyOpenColorIO/numpy, no GPU."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import struct

import numpy as np
import PyOpenColorIO as ocio

root = Path(__file__).resolve().parents[1]


def Dds(path, pixels):
    height, width, _ = pixels.shape
    header = [124, 0x100F, height, width, width * 16, 0, 1] + [0] * 11 + [32, 4, 0x30315844, 0, 0, 0, 0, 0, 0x1000, 0, 0, 0, 0]
    path.write_bytes(b'DDS ' + struct.pack('<31I', *header) + struct.pack('<5I', 2, 3, 0, 1, 0) + pixels.astype('<f4').tobytes())


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--config', type=Path, required=True)
    parser.add_argument('--license', type=Path, required=True)
    args = parser.parse_args()
    config = ocio.Config.CreateFromFile(str(args.config))
    processor = config.getProcessor(ocio.DisplayViewTransform(src='Linear Rec.709', display='sRGB', view='Filmic'))
    shader = ocio.GpuShaderDesc.CreateShaderDesc()
    shader.setLanguage(ocio.GPU_LANGUAGE_HLSL_DX11)
    processor.getDefaultGPUProcessor().extractGpuShaderInfo(shader)
    cubes, curves = list(shader.get3DTextures()), list(shader.getTextures())
    if len(cubes) != 1 or cubes[0].edgeLen != 33 or len(curves) != 1 or (curves[0].width, curves[0].height) != (4096, 2):
        raise ValueError('Selected OCIO config does not match the fixed Filmic texture contract')
    output = root / 'Engine/Res/Textures/Filmic'
    output.mkdir(parents=True, exist_ok=True)
    cube = np.asarray(cubes[0].getValues(), dtype=np.float32).reshape(33, 33, 33, 3)
    desat = np.ones((33, 1089, 4), dtype=np.float32)
    desat[:, :, :3] = cube.reshape(33, 1089, 3)
    curve = np.asarray(curves[0].getValues(), dtype=np.float32).reshape(2, 4096)
    curve_rgba = np.ones((2, 4096, 4), dtype=np.float32)
    curve_rgba[:, :, :3] = curve[:, :, None]
    Dds(output / 'filmic_desat.dds', desat)
    Dds(output / 'filmic_curve.dds', curve_rgba)
    for name, guid in [('filmic_desat', 'AC40A1D1-AB10-49EF-A648-0C60D43C8001'), ('filmic_curve', 'AC40A1D1-AB10-49EF-A648-0C60D43C8002')]:
        document = {'_header': {'_format_version': 1, '_guid': guid, '_asset_type': 'Ailu::Render::Texture2D', '_asset_name': name,
                                '_dependencies': []}, '_file': name + '.dds', '_import_setting': {'_content': 'kHdr', '_is_srgb': False,
            '_generate_mipmap': False, '_is_readable': False, '_max_size': 'k4096x4096', '_compression': 'kNone', '_compression_quality': 'kFast'}}
        (output / (name + '.alasset')).write_text(json.dumps(document, indent=4) + '\n', encoding='utf-8')
    shutil.copyfile(args.license, output / 'LICENSE.txt')
    sources = [args.config, args.config.parent / 'filmic/filmic_desat_33.cube', args.config.parent / 'filmic/filmic_to_0-70_1-03.spi1d', args.license]
    provenance = {'source': 'Blender 5.0.1 color management / Filmic by Troy James Sobotka and contributors', 'ocio': ocio.__version__,
        'processor_cache_id': processor.getCacheID(), 'display': 'sRGB', 'view': 'Filmic', 'look': 'None',
        'files': [{'name': path.name, 'sha256': hashlib.sha256(path.read_bytes()).hexdigest()} for path in sources],
        'textures': {path.name: hashlib.sha256(path.read_bytes()).hexdigest() for path in output.glob('*.dds')}}
    (output / 'provenance.json').write_text(json.dumps(provenance, indent=2) + '\n', encoding='utf-8')
    cpu = processor.getDefaultCPUProcessor()
    samples = [[v, v, v] for v in [0, .001, .01, .18, 1, 4, 8, 16, 50]] + [[4, 0, 0], [0, 4, 0], [0, 0, 4], [-.1, .18, 1]]
    gpu_samples = [[0, 0, 0], [.001]*3, [.18]*3, [1]*3, [4]*3, [4, 0, 0], [0, 4, 0], [0, 0, 4]]
    samples += [[v * exposure for v in rgb] for exposure in (0., .5, 1., 2.) for rgb in gpu_samples]
    samples += np.exp2(np.random.default_rng(20261224).uniform(-14, 10, (4096, 3))).tolist()
    rows = [{'scene_linear': rgb, 'display_srgb': cpu.applyRGB(rgb)} for rgb in samples]
    fixture = root / 'Test/Fixtures/Filmic'
    fixture.mkdir(parents=True, exist_ok=True)
    (fixture / 'ocio_oracle.json').write_text(json.dumps({'source_sha': provenance['files'], 'rows': rows}, separators=(',', ':')), encoding='utf-8')
    print(json.dumps(provenance, indent=2))


if __name__ == '__main__':
    Main()
