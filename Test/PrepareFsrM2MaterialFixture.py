"""Alter only a runner-owned cloned Engine resource tree for material branch acceptance."""
import json
import sys
from pathlib import Path

import numpy as np
from PIL import Image

root, variant = Path(sys.argv[1]).resolve(), sys.argv[2]
if not str(root).lower().startswith('f:\\ailuengine\\testartifacts\\'):
    raise RuntimeError('Requires an isolated artifact project')
resources = root / 'Engine/Res'
if variant in ('NoDepthOnly', 'NoDepthOnlyConservative', 'NoDepthOnlyLinear'):
    shader = resources / 'Shaders/hlsl/defered_standard_lit.hlsl'
    text = shader.read_text(encoding='utf-8-sig')
    if text.count('//name: DepthOnly') != 1:
        raise RuntimeError('Unexpected depth pass metadata')
    shader.write_text(text.replace('//name: DepthOnly', '//name: FixtureUnsupportedDepth'), encoding='utf-8')
    if variant == 'NoDepthOnlyLinear':
        overlay = resources / 'Shaders/hlsl/postprocess_overlay_depth.hlsl'
        source = overlay.read_text(encoding='utf-8-sig')
        if source.count('g_PointClampSampler') != 1:
            raise RuntimeError('Unexpected overlay depth sampler')
        overlay.write_text(source.replace('g_PointClampSampler', 'g_LinearClampSampler'), encoding='utf-8')
    if variant == 'NoDepthOnlyConservative':
        overlay = resources / 'Shaders/hlsl/postprocess_overlay_depth.hlsl'
        source = overlay.read_text(encoding='utf-8-sig')
        point_sample = 'return SAMPLE_TEXTURE2D_LOD(_BlitSourceTex, g_PointClampSampler, source_uv, 0).r;'
        if source.count(point_sample) != 1:
            raise RuntimeError('Unexpected overlay depth source')
        conservative = '''uint width, height;
    _BlitSourceTex.GetDimensions(width, height);
    int2 extent = int2(width, height);
    int2 center = int2(source_uv * float2(width, height));
    float depth = kZFar;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            int2 pixel = clamp(center + int2(x, y), int2(0, 0), extent - 1);
            float sample_depth = _BlitSourceTex.Load(int3(pixel, 0)).r;
#if defined(_REVERSED_Z)
            depth = max(depth, sample_depth);
#else
            depth = min(depth, sample_depth);
#endif
        }
    }
    return depth;'''
        overlay.write_text(source.replace(point_sample, conservative), encoding='utf-8')
elif variant == 'AlphaTest':
    metadata = json.loads((resources / 'Textures/weather_map.alasset').read_text(encoding='utf-8-sig'))
    texture_guid = metadata['_header']['_guid']
    yy, xx = np.indices((512, 512))
    pixels = np.full((512, 512, 4), 230, dtype=np.uint8)
    pixels[:, :, 3] = (((xx // 64 + yy // 64) % 2) * 255).astype(np.uint8)
    Image.fromarray(pixels).save(resources / 'Textures/weather_map.png')
    material_path = resources / 'Materials/StandardPBR.alasset'
    material = json.loads(material_path.read_text(encoding='utf-8-sig'))
    material['_keywords'] = ['ALPHA_TEST']
    material['_float_properties'] = [prop for prop in material['_float_properties'] if prop['_name'] != '_SamplerMask']
    material['_float_properties'] = [prop for prop in material['_float_properties'] if prop['_name'] != '_SamplerMask']
    material['_header']['_dependencies'].append({'_guid': texture_guid, '_type': 'kRuntime'})
    for prop in material['_uint_properties']:
        if prop['_name'] == '_SamplerMask':
            prop['_value'] = 1
    for prop in material['_float_properties']:
        if prop['_name'] == '_AlphaCulloff':
            prop['_value'] = .5
    for prop in material['_vector_properties']:
        if prop['_name'] == '_AlbedoValue':
            prop['_value'] = [1, 1, 1, 1]
        if prop['_name'] == '_EmissionValue':
            prop['_value'] = [4, 2, 1, 0]
    for prop in material['_texture_properties']:
        if prop['_name'] == '_AlbedoTex':
            prop['_texture_guid'] = texture_guid
    material_path.write_text(json.dumps(material, indent=2), encoding='utf-8')
else:
    raise RuntimeError('Unknown variant')
(root.parent / 'material-fixture.json').write_text(json.dumps({'variant': variant, 'resource_root': str(resources)}), encoding='utf-8')
