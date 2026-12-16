"""Blender-only disposable fixture builder. Run with -- --output F:/.../fresh-directory; never opens a user blend."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import uuid
import zlib


def PngBytes(width, height, role):
    """Independent byte-domain source oracle; PNG rows run top to bottom, RGBA8, no color conversion."""
    import numpy as np
    x, y = np.meshgrid(np.arange(width, dtype=np.uint32), np.arange(height, dtype=np.uint32))
    rgba = np.empty((height, width, 4), dtype=np.uint8)
    if role == 'base_color':
        palette = np.array([[224, 32, 16, 255], [24, 208, 48, 224], [32, 64, 224, 192], [208, 176, 32, 160]], dtype=np.uint8)
        rgba[:] = palette[(x >= width // 2).astype(np.uint8) + 2 * (y >= height // 2).astype(np.uint8)]
        # Fine original-resolution detail survives in source proof, while preview deliberately filters it.
        rgba[..., 0] ^= ((x ^ y) & 7).astype(np.uint8)
    elif role == 'normal':
        rgba[:] = [128, 128, 255, 255]
        rgba[..., 0] = 112 + ((x // 64) % 3) * 16
    elif role == 'roughness':
        rgba[:] = [0, 0, 0, 255]
        rgba[..., :3] = (32 + ((x // max(1, width // 4)) % 4) * 64)[..., None]
    else:
        raise ValueError(role)
    def Chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    rows = b''.join(b'\0' + row.tobytes() for row in rgba)
    png = b'\x89PNG\r\n\x1a\n' + Chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0))
    png += Chunk(b'IDAT', zlib.compress(rows, 1)) + Chunk(b'IEND', b'')
    points = [(width // 4, height // 4), (3 * width // 4, height // 4),
              (width // 4, 3 * height // 4), (3 * width // 4, 3 * height // 4), (width // 4 + 1, height // 4)]
    return png, [{'xy_top_left': [x, y], 'rgba8': rgba[y, x].tolist()} for x, y in points]


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--width', type=int, choices=(2048, 4096), default=4096)
    parser.add_argument('--height', type=int, choices=(2048,), default=2048)
    args = parser.parse_args(sys.argv[sys.argv.index('--') + 1:])
    output = args.output.resolve()
    if output.drive.lower() != 'f:' or 'testartifacts' not in [part.lower() for part in output.parts]:
        parser.error('Output must be a fresh F:/.../TestArtifacts/... directory')
    output.mkdir(parents=True, exist_ok=False)
    import bpy
    from mathutils import Vector
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    session_guid, object_guid, material_guid = [str(uuid.uuid4()) for _ in range(3)]
    scene['ailu_live_link_session_guid'] = session_guid
    bpy.ops.mesh.primitive_plane_add(size=3, location=(0, 0, 0))
    obj = bpy.context.object
    obj.name = 'ProgressiveTextureQuad'
    obj['ailu_live_link_guid'] = object_guid
    material = bpy.data.materials.new('ProgressiveTextureMaterial')
    material['ailu_live_link_guid'] = material_guid
    material.use_nodes = True
    obj.data.materials.append(material)
    nodes, links = material.node_tree.nodes, material.node_tree.links
    bsdf = nodes.get('Principled BSDF')
    uv = nodes.new('ShaderNodeTexCoord')
    expected_images = []
    for role, socket in [('base_color', 'Base Color'), ('normal', 'Normal'), ('roughness', 'Roughness')]:
        png, samples = PngBytes(args.width, args.height, role)
        source = output / (role + '.png')
        source.write_bytes(png)
        image = bpy.data.images.load(str(source), check_existing=False)
        image.filepath = '//' + source.name
        image.colorspace_settings.name = 'sRGB' if role == 'base_color' else 'Non-Color'
        texture = nodes.new('ShaderNodeTexImage')
        texture.image = image
        links.new(uv.outputs['UV'], texture.inputs['Vector'])
        if role == 'normal':
            normal = nodes.new('ShaderNodeNormalMap')
            links.new(texture.outputs['Color'], normal.inputs['Color'])
            links.new(normal.outputs['Normal'], bsdf.inputs[socket])
        else:
            links.new(texture.outputs['Color'], bsdf.inputs[socket])
        if role == 'base_color':
            links.new(texture.outputs['Alpha'], bsdf.inputs['Alpha'])
        expected_images.append({'role': role, 'file': source.name, 'width': args.width, 'height': args.height,
            'srgb': role == 'base_color', 'colorspace': image.colorspace_settings.name,
            'sha256': hashlib.sha256(png).hexdigest(), 'rgba8_samples': samples,
            'preview_dimensions': [512, round(args.height * 512 / args.width)], 'uv_transform_engine': [1, 1, 0, 0]})
    # Constant World avoids the separate 12-render environment bake in this focused texture fixture.
    scene.world = None
    bpy.ops.object.camera_add(location=(0, -2.8, 3.5))
    camera = bpy.context.object
    camera.rotation_euler = (Vector((0, 0, 0)) - camera.location).to_track_quat('-Z', 'Y').to_euler()
    camera.data.lens = 42
    scene.camera = camera
    bpy.ops.object.light_add(type='AREA', location=(0, -1, 4))
    bpy.context.object.data.energy = 800
    bpy.context.object.data.shape = 'DISK'
    bpy.context.object.data.size = 4
    scene.render.resolution_x, scene.render.resolution_y, scene.render.resolution_percentage = 640, 480, 100
    scene.view_settings.view_transform = 'Standard'
    bpy.ops.wm.save_as_mainfile(filepath=str(output / 'fixture.blend'), relative_remap=True)
    expected = {'schema_version': 1, 'session_guid': session_guid, 'entity_guid': object_guid, 'entity_name': obj.name,
        'blender_version': bpy.app.version_string, 'generator_sha256': hashlib.sha256(Path(__file__).read_bytes()).hexdigest(),
        'material_guid': material_guid, 'preview_material_guid': str(uuid.uuid5(uuid.NAMESPACE_URL, 'ailu-live-link:preview:' + material_guid)),
        'images': expected_images, 'uv0': [[float(v) for v in item.uv] for item in obj.data.uv_layers.active.data],
        'source_pixel_domain': 'PNG RGBA8 rows from top-left; these bytes are not a GPU sample or a linear-radiance oracle.',
        'blend_sha256': hashlib.sha256((output / 'fixture.blend').read_bytes()).hexdigest()}
    (output / 'expected.json').write_text(json.dumps(expected, indent=2), encoding='utf-8')
    print('PROGRESSIVE_FIXTURE_PREPARED', output / 'fixture.blend', flush=True)


if __name__ == '__main__':
    Main()
