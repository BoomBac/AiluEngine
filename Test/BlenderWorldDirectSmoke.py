"""Run with Blender --background --factory-startup --python-exit-code 1 --python this_file -- F:/.../world."""
import json
import math
import sys
from pathlib import Path

import bpy
import numpy as np

root = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
if not str(root).replace('\\', '/').startswith('F:/AiluEngine/TestArtifacts/') or root.exists():
    raise RuntimeError('Use a fresh F:/AiluEngine/TestArtifacts directory')
root.mkdir(parents=True)
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'Tools' / 'Blender'))
from ailu_live_link import world_sync

world_sync._temp_dir = lambda: str(root)
scene = bpy.context.scene
world = bpy.data.worlds.new('WorldDirectSmoke')
scene.world = world
world.use_nodes = True
tree = world.node_tree
tree.nodes.clear()
output = tree.nodes.new('ShaderNodeOutputWorld')
background = tree.nodes.new('ShaderNodeBackground')
background.inputs['Color'].default_value = (0.2, 0.4, 0.8, 1.0)
background.inputs['Strength'].default_value = 2.0
tree.links.new(background.outputs[0], output.inputs['Surface'])
checks = []


def check(condition, name):
    checks.append({'name': name, 'pass': bool(condition)})
    if not condition:
        raise AssertionError(name)


branches = world_sync._simple_world_branches(world)
check(branches is not None, 'constant background recognized')
check(np.allclose(world_sync._simple_pixels(branches[0], False)[0, 0, :3], (0.4, 0.8, 1.6)),
      'constant color and strength')

image = bpy.data.images.new('DirectionalWorldFixture', width=256, height=128, float_buffer=True)
image.colorspace_settings.name = 'Linear Rec.709'
u, v = np.meshgrid((np.arange(256) + 0.5) / 256, (np.arange(128) + 0.5) / 128)
pixels = np.ones((128, 256, 4), dtype=np.float32)
pixels[..., 0] = 0.55 + 0.35 * np.cos(2 * math.pi * u)
pixels[..., 1] = 0.55 + 0.35 * np.sin(2 * math.pi * u)
pixels[..., 2] = 0.55 + 0.35 * np.cos(math.pi * v)
image.pixels.foreach_set(pixels.ravel())
texture = tree.nodes.new('ShaderNodeTexEnvironment')
texture.image = image
tree.links.new(texture.outputs['Color'], background.inputs['Color'])
camera_background = tree.nodes.new('ShaderNodeBackground')
camera_background.inputs['Strength'].default_value = 0.7
tree.links.new(texture.outputs['Color'], camera_background.inputs['Color'])
light_path = tree.nodes.new('ShaderNodeLightPath')
mix = tree.nodes.new('ShaderNodeMixShader')
tree.links.new(light_path.outputs['Is Camera Ray'], mix.inputs[0])
tree.links.new(background.outputs[0], mix.inputs[1])
tree.links.new(camera_background.outputs[0], mix.inputs[2])
tree.links.new(mix.outputs[0], output.inputs['Surface'])
branches = world_sync._simple_world_branches(world)
if branches is None:
    for mapping_name in ('texture_mapping', 'color_mapping'):
        mapping_value = getattr(texture, mapping_name, None)
        print('WORLD_MAPPING_DIAGNOSTIC', mapping_name, mapping_value, flush=True)
        if mapping_value is not None:
            for prop in mapping_value.bl_rna.properties:
                if prop.is_readonly or prop.type not in {'BOOLEAN', 'INT', 'FLOAT', 'STRING', 'ENUM'}:
                    continue
                value = getattr(mapping_value, prop.identifier)
                default = prop.default_array if getattr(prop, 'is_array', False) else prop.default
                print('WORLD_MAPPING_PROPERTY', prop.identifier, repr(value[:]) if getattr(prop, 'is_array', False) else repr(value),
                      repr(default[:]) if getattr(prop, 'is_array', False) else repr(default), flush=True)
check(branches is not None and branches[0][2] == 2.0 and abs(branches[1][2] - 0.7) < 1e-5,
      'camera ray split recognized')
_, direct_paths = world_sync._bake_simple(branches, ('directional-direct',))
for camera_ray, path in enumerate(direct_paths):
    saved = bpy.data.images.load(str(path), check_existing=False)
    actual = np.empty(512 * 256 * 4, dtype=np.float32)
    saved.pixels.foreach_get(actual)
    bpy.data.images.remove(saved)
    expected = world_sync._simple_pixels(branches[camera_ray], camera_ray)[::-1]
    check(np.allclose(actual.reshape(256, 512, 4)[..., :3], expected[..., :3], atol=1e-5),
          f'EXR round trip branch {camera_ray}')
check(world_sync._bake_simple(branches, ('directional-direct',))[1] == direct_paths, 'cached paths reused')
_, paths = world_sync._bake(scene, ('directional-reference',))
errors = []
for camera_ray, path in enumerate(paths):
    reference = bpy.data.images.load(str(path), check_existing=False)
    actual = np.empty(512 * 256 * 4, dtype=np.float32)
    reference.pixels.foreach_get(actual)
    bpy.data.images.remove(reference)
    actual = actual.reshape(256, 512, 4)[::-1, :, :3]
    predicted = world_sync._simple_pixels(branches[camera_ray], camera_ray)[..., :3]
    difference = np.abs(actual - predicted)
    errors.append({'branch': camera_ray, 'mean': float(difference.mean()), 'p95': float(np.percentile(difference, 95))})
    check(difference.mean() < 0.035 and np.percentile(difference, 95) < 0.08,
          f'Cycles direction and strength branch {camera_ray}: {errors[-1]}')

mapping = tree.nodes.new('ShaderNodeTexCoord')
tree.links.new(mapping.outputs['Generated'], texture.inputs['Vector'])
check(world_sync._simple_world_branches(world) is None, 'linked vector falls back')
tree.links.remove(texture.inputs['Vector'].links[0])
alpha = texture.outputs.get('Alpha')
if alpha is not None:
    tree.links.new(alpha, background.inputs['Color'])
    check(world_sync._simple_world_branches(world) is None, 'non-color environment output falls back')
    tree.links.new(texture.outputs['Color'], background.inputs['Color'])
texture.texture_mapping.scale[0] = 2.0
check(world_sync._simple_world_branches(world) is None, 'texture mapping falls back')
texture.texture_mapping.scale[0] = 1.0
texture.color_mapping.brightness = 0.5
check(world_sync._simple_world_branches(world) is None, 'color mapping falls back')
texture.color_mapping.brightness = 1.0
texture.projection = 'MIRROR_BALL'
check(world_sync._simple_world_branches(world) is None, 'non-equirectangular projection falls back')
texture.projection = 'EQUIRECTANGULAR'
texture.interpolation = 'Closest'
check(world_sync._simple_world_branches(world) is None, 'unsupported interpolation falls back')
texture.interpolation = 'Linear'
image.colorspace_settings.name = 'Non-Color'
check(world_sync._simple_world_branches(world) is None, 'nonlinear or data colorspace falls back')
image.colorspace_settings.name = 'Linear Rec.709'
texture.mute = True
check(world_sync._simple_world_branches(world) is None, 'muted texture falls back')
texture.mute = False
volume = tree.nodes.new('ShaderNodeVolumeAbsorption')
tree.links.new(volume.outputs[0], output.inputs['Volume'])
check(world_sync._simple_world_branches(world) is None, 'world volume falls back')
tree.links.remove(output.inputs['Volume'].links[0])
world.keyframe_insert(data_path='color', frame=1)
check(world_sync._simple_world_branches(world) is None, 'animated world falls back')
world.animation_data_clear()
background.inputs['Strength'].keyframe_insert(data_path='default_value', frame=1)
check(world_sync._simple_world_branches(world) is None, 'animated node tree falls back')
tree.animation_data_clear()
tree.links.new(light_path.outputs['Is Diffuse Ray'], mix.inputs[0])
check(world_sync._simple_world_branches(world) is None, 'unsupported light path falls back')
tree.links.new(light_path.outputs['Is Camera Ray'], mix.inputs[0])
mix.mute = True
check(world_sync._simple_world_branches(world) is None, 'muted mix falls back')
mix.mute = False
file_image = bpy.data.images.load(str(direct_paths[0]), check_existing=False)
texture.image = file_image
check(world_sync._simple_world_branches(world) is not None, 'file-backed linear EXR accepted')
file_image.source = 'SEQUENCE'
check(world_sync._simple_world_branches(world) is None, 'animated image source falls back')

# Changing the image color space may discard the generated buffer.
image.pixels.foreach_set(pixels.ravel())
image.update()
group = bpy.data.node_groups.new('WorldRotationFixture', 'ShaderNodeTree')
group.interface.new_socket(name='Rotation', in_out='INPUT', socket_type='NodeSocketFloat')
group.interface.new_socket(name='Strength', in_out='INPUT', socket_type='NodeSocketFloat')
group.interface.new_socket(name='Background', in_out='OUTPUT', socket_type='NodeSocketShader')
group_in = group.nodes.new('NodeGroupInput')
group_out = group.nodes.new('NodeGroupOutput')
coord = group.nodes.new('ShaderNodeTexCoord')
transform = group.nodes.new('ShaderNodeMapping')
transform.vector_type = 'VECTOR'
rotation = group.nodes.new('ShaderNodeCombineXYZ')
environment = group.nodes.new('ShaderNodeTexEnvironment')
environment.image = image
shader = group.nodes.new('ShaderNodeBackground')
group.links.new(coord.outputs['Generated'], transform.inputs['Vector'])
group.links.new(group_in.outputs['Rotation'], rotation.inputs['Z'])
group.links.new(rotation.outputs['Vector'], transform.inputs['Rotation'])
group.links.new(transform.outputs['Vector'], environment.inputs['Vector'])
group.links.new(environment.outputs['Color'], shader.inputs['Color'])
group.links.new(group_in.outputs['Strength'], shader.inputs['Strength'])
group.links.new(shader.outputs['Background'], group_out.inputs['Background'])
tree.nodes.clear()
output = tree.nodes.new('ShaderNodeOutputWorld')
instance = tree.nodes.new('ShaderNodeGroup')
instance.node_tree = group
tree.links.new(instance.outputs['Background'], output.inputs['Surface'])
instance.inputs['Strength'].default_value = 2.0
for angle in (-0.8, 1.1):
    instance.inputs['Rotation'].default_value = angle
    branches = world_sync._simple_world_branches(world)
    check(branches is not None and abs(branches[0][3] - angle) < 1e-5, f'group rotation {angle} recognized')
    _, reference_paths = world_sync._bake(scene, ('group-reference', angle))
    for camera_ray, path in enumerate(reference_paths):
        reference = bpy.data.images.load(str(path), check_existing=False)
        actual = np.empty(512 * 256 * 4, dtype=np.float32)
        reference.pixels.foreach_get(actual)
        bpy.data.images.remove(reference)
        actual = actual.reshape(256, 512, 4)[::-1, :, :3]
        predicted = world_sync._simple_pixels(branches[camera_ray], camera_ray)[..., :3]
        check(float(predicted.max() - predicted.min()) > 0.3, 'directional fixture contains varying radiance')
        error = float(np.abs(actual - predicted).mean())
        check(error < 0.035, f'group rotation {angle} branch {camera_ray} Cycles error {error}')
transform.vector_type = 'POINT'
transform.inputs['Location'].default_value[0] = 1.0
check(world_sync._simple_world_branches(world) is None, 'translation falls back')
transform.inputs['Location'].default_value[0] = 0.0
transform.vector_type = 'VECTOR'
transform.inputs['Scale'].default_value[0] = 2.0
check(world_sync._simple_world_branches(world) is None, 'nonuniform scale falls back')
transform.inputs['Scale'].default_value[0] = 1.0
transform.inputs['Rotation'].links[0].is_muted = True
check(world_sync._simple_world_branches(world) is None, 'muted link falls back')
(root / 'result.json').write_text(json.dumps({'checks': checks, 'errors': errors}, indent=2), encoding='utf-8')
print('BlenderWorldDirectSmoke PASS', json.dumps(errors))
