"""Bake World illumination and camera background separately, in the engine's latlong convention."""
import hashlib
import math
import os
from pathlib import Path

import bpy
import numpy as np
from mathutils import Vector

from . import diagnostics, protocol
from .mesh_sync import _temp_dir

_image_revision = 0


def _mapping_properties(mapping):
    """Read writable mapping values and any enabled color ramp for cache invalidation."""
    values = []
    for prop in mapping.bl_rna.properties:
        name = prop.identifier
        if prop.is_readonly or prop.type not in {'BOOLEAN', 'INT', 'FLOAT', 'STRING', 'ENUM'}:
            continue
        value = getattr(mapping, name)
        values.append((name, tuple(value) if getattr(prop, 'is_array', False) else value))
    if getattr(mapping, 'use_color_ramp', False):
        ramp = mapping.color_ramp
        values.append(('color_ramp', ramp.color_mode, ramp.interpolation, ramp.hue_interpolation,
                       tuple((element.position, tuple(element.color)) for element in ramp.elements)))
    return tuple(values)


def _default_mapping(mapping):
    """Accept identity node mappings. RNA defaults can differ from node initialization values."""
    if mapping is None:
        return False
    node_defaults = {
        'scale': (1.0, 1.0, 1.0), 'max': (1.0, 1.0, 1.0),
        'mapping_x': 'X', 'mapping_y': 'Y', 'mapping_z': 'Z',
        'brightness': 1.0, 'contrast': 1.0, 'saturation': 1.0,
        'blend_color': (0.8, 0.8, 0.8),
    }
    try:
        for prop in mapping.bl_rna.properties:
            if prop.is_readonly or prop.type not in {'BOOLEAN', 'INT', 'FLOAT', 'STRING', 'ENUM'}:
                continue
            value = getattr(mapping, prop.identifier)
            if getattr(prop, 'is_array', False):
                expected = node_defaults.get(prop.identifier, tuple(prop.default_array))
                if tuple(value) != tuple(np.float32(v).item() for v in expected):
                    return False
            elif value != node_defaults.get(prop.identifier, prop.default):
                return False
        return not getattr(mapping, 'use_color_ramp', False)
    except (AttributeError, TypeError, ValueError, RuntimeError):
        return False


def invalidate_images():
    global _image_revision
    _image_revision += 1


def world_signature(scene):
    from .dirty_tracker import _tree_signature
    world = scene.world
    if world is None:
        return None
    images, settings = [], []
    visited = set()
    animated = False
    def visit(tree):
        nonlocal animated
        if tree is None or tree.as_pointer() in visited:
            return
        visited.add(tree.as_pointer())
        animated |= tree.animation_data is not None
        for node in tree.nodes:
            image = getattr(node, 'image', None)
            if image is not None:
                path = bpy.path.abspath(image.filepath, library=image.library)
                stamp = os.stat(path).st_mtime_ns if os.path.isfile(path) else 0
                images.append((image.as_pointer(), path, stamp, tuple(image.size), image.colorspace_settings.name))
            values = []
            for prop in node.bl_rna.properties:
                if not prop.is_readonly and prop.type in {'BOOLEAN', 'INT', 'FLOAT', 'STRING', 'ENUM'}:
                    if prop.identifier in {'location', 'width', 'height', 'select', 'hide', 'label', 'name'}:
                        continue
                    value = getattr(node, prop.identifier)
                    values.append((prop.identifier, tuple(value) if getattr(prop, "is_array", False) else value))
            for name in ('texture_mapping', 'color_mapping'):
                mapping = getattr(node, name, None)
                if mapping is not None:
                    values.append((name, _mapping_properties(mapping)))
            settings.append((node.name, tuple(values)))
            if node.type == 'GROUP':
                visit(node.node_tree)
    visit(world.node_tree if world.use_nodes else None)
    animated |= world.animation_data is not None
    return (world.as_pointer(), world.use_nodes, tuple(world.color), _image_revision,
            _tree_signature(world.node_tree, set()) if world.use_nodes else (), tuple(images), tuple(settings),
            scene.frame_current if animated else 0)


def _copy_world(source, camera_ray, groups):
    world = source.copy()
    visited = {}
    def visit(tree):
        for node in list(tree.nodes):
            if node.type == 'GROUP' and node.node_tree is not None:
                pointer = node.node_tree.as_pointer()
                if pointer not in visited:
                    copied = node.node_tree.copy()
                    visited[pointer] = copied
                    groups.append(copied)
                    visit(copied)
                node.node_tree = visited[pointer]
            if node.type == 'LIGHT_PATH':
                for link in list(tree.links):
                    if link.from_node != node:
                        continue
                    if link.from_socket.name != 'Is Camera Ray':
                        raise ValueError('World Light Path supports Is Camera Ray only')
                    socket = link.to_socket
                    tree.links.remove(link)
                    value = tree.nodes.new('ShaderNodeValue')
                    value.outputs[0].default_value = float(camera_ray)
                    tree.links.new(value.outputs[0], socket)
            if node.type == 'OUTPUT_WORLD' and node.is_active_output and node.inputs['Volume'].is_linked:
                raise ValueError('World Volume cannot be represented by an environment texture')
    try:
        if world.use_nodes:
            visit(world.node_tree)
        return world
    except Exception:
        bpy.data.worlds.remove(world)
        raise


def _world_input(socket, frames=(), depth=0):
    """Resolve a socket through group interfaces without evaluating arbitrary shaders."""
    if depth > 64:
        return None
    if not socket.is_linked:
        if not hasattr(socket, 'default_value'):
            return None
        value = socket.default_value
        try:
            value = tuple(value) if not isinstance(value, (str, int, float, bool)) else value
        except TypeError:
            return None
        return None, value, frames
    if len(socket.links) != 1:
        return None
    link = socket.links[0]
    node, output = link.from_node, link.from_socket
    if not link.is_valid or link.is_muted or node.mute or output.type != socket.type:
        return None
    if node.type == 'GROUP':
        tree = node.node_tree
        if tree is None or tree.animation_data is not None or len(frames) >= 16:
            return None
        if any(frame.node_tree == tree for frame in frames):
            return None
        outputs = [item for item in tree.nodes if item.type == 'GROUP_OUTPUT' and item.is_active_output]
        if len(outputs) != 1 or outputs[0].mute:
            return None
        inner = next((item for item in outputs[0].inputs if item.identifier == output.identifier and item.type == output.type), None)
        return _world_input(inner, frames + (node,), depth + 1) if inner is not None else None
    if node.type == 'GROUP_INPUT':
        if not frames:
            return None
        outer = next((item for item in frames[-1].inputs if item.identifier == output.identifier and item.type == output.type), None)
        return _world_input(outer, frames[:-1], depth + 1) if outer is not None else None
    return node, output, frames


def _world_constant(socket, frames=(), depth=0):
    resolved = _world_input(socket, frames, depth)
    if resolved is None:
        return None
    node, value, context = resolved
    if node is None:
        return value
    if node.type in {'VALUE', 'RGB'}:
        value = value.default_value
        return tuple(value) if node.type == 'RGB' else float(value)
    if node.type == 'COMBXYZ' and value.name == 'Vector':
        values = tuple(_world_constant(node.inputs[name], context, depth + 1) for name in ('X', 'Y', 'Z'))
        return values if all(isinstance(item, (int, float)) for item in values) else None
    return None


def _simple_world_branches(world):
    """Return lighting/background sources only for graphs whose radiance is unambiguous."""
    if world.animation_data is not None:
        return None
    if not world.use_nodes:
        tint = tuple(world.color)
        return ((None, tint, 1.0, 0.0),) * 2 if all(math.isfinite(value) and value >= 0 for value in tint) else None
    tree = world.node_tree
    if tree is None or tree.animation_data is not None:
        return None
    outputs = [node for node in tree.nodes if node.type == 'OUTPUT_WORLD' and node.is_active_output]
    if len(outputs) != 1 or outputs[0].mute or outputs[0].target not in {'ALL', 'CYCLES'}:
        return None
    output = outputs[0]
    if output.inputs['Volume'].is_linked or not output.inputs['Surface'].is_linked:
        return None

    def background(resolved):
        if resolved is None:
            return None
        node, socket, frames = resolved
        if node is None or node.type != 'BACKGROUND' or socket.name != 'Background':
            return None
        strength = _world_constant(node.inputs['Strength'], frames)
        if not isinstance(strength, (int, float)) or not math.isfinite(strength) or strength < 0:
            return None
        color = _world_input(node.inputs['Color'], frames)
        if color is None:
            return None
        texture, texture_socket, texture_frames = color
        if texture is None or texture.type == 'RGB':
            tint = texture_socket if texture is None else tuple(texture_socket.default_value)
            if not isinstance(tint, tuple) or len(tint) < 3 or not all(math.isfinite(v) and v >= 0 for v in tint[:3]):
                return None
            return None, tint[:3], strength, 0.0
        if (texture.type != 'TEX_ENVIRONMENT' or texture_socket.name != 'Color'
                or texture.projection != 'EQUIRECTANGULAR' or texture.interpolation != 'Linear'
                or texture.image is None
                or not _default_mapping(getattr(texture, 'texture_mapping', None))
                or not _default_mapping(getattr(texture, 'color_mapping', None))):
            return None
        rotation = 0.0
        vector = texture.inputs['Vector']
        if vector.is_linked:
            mapping = _world_input(vector, texture_frames)
            if mapping is None or mapping[0] is None or mapping[0].type != 'MAPPING' or mapping[1].name != 'Vector':
                return None
            mapping_node, _, mapping_frames = mapping
            if mapping_node.vector_type not in {'POINT', 'VECTOR'}:
                return None
            location_socket = mapping_node.inputs.get('Location')
            location = _world_constant(location_socket, mapping_frames) if location_socket is not None else (0.0, 0.0, 0.0)
            scale = _world_constant(mapping_node.inputs['Scale'], mapping_frames)
            angles = _world_constant(mapping_node.inputs['Rotation'], mapping_frames)
            coordinate = _world_input(mapping_node.inputs['Vector'], mapping_frames)
            if (location != (0.0, 0.0, 0.0) or scale != (1.0, 1.0, 1.0)
                    or not isinstance(angles, tuple) or len(angles) != 3 or angles[0] != 0 or angles[1] != 0
                    or not math.isfinite(angles[2]) or coordinate is None or coordinate[0] is None
                    or coordinate[0].type != 'TEX_COORD' or coordinate[1].name != 'Generated'):
                return None
            rotation = angles[2]
        image = texture.image
        # Float scene-linear buffers have an unambiguous radiance interpretation through Image.pixels.
        if (image.source not in {'FILE', 'GENERATED'} or image.colorspace_settings.name != 'Linear Rec.709'
                or getattr(image, 'animation_data', None) is not None):
            return None
        try:
            # Accessing is_float acquires Blender's existing image buffer for lazy FILE images.
            # Never reload the image, which could discard unsaved edits.
            if not image.is_float or image.channels != 4 or min(image.size) < 1 or not image.has_data:
                return None
        except (RuntimeError, ReferenceError):
            return None
        return image, (1.0, 1.0, 1.0), strength, rotation

    surface = _world_input(output.inputs['Surface'])
    if surface is not None and surface[0] is not None and surface[0].type == 'MIX_SHADER':
        mix, _, frames = surface
        factor = _world_input(mix.inputs[0], frames)
        if factor is None or factor[0] is None or factor[0].type != 'LIGHT_PATH' or factor[1].name != 'Is Camera Ray':
            return None
        lighting = background(_world_input(mix.inputs[1], frames))
        camera = background(_world_input(mix.inputs[2], frames))
    else:
        lighting = camera = background(surface)
    return (lighting, camera) if lighting is not None and camera is not None else None


def _simple_pixels(branch, camera_ray, width=512, height=256):
    image, tint, strength, rotation = branch
    if not math.isfinite(strength) or not all(math.isfinite(value) for value in tint):
        raise ValueError('Nonfinite simple World')
    result = np.ones((height, width, 4), dtype=np.float32)
    if image is None:
        result[..., :3] = np.asarray(tint, dtype=np.float32) * strength
    else:
        source_width, source_height = image.size[:]
        pixels = np.empty(source_width * source_height * 4, dtype=np.float32)
        image.pixels.foreach_get(pixels)
        pixels = pixels.reshape(source_height, source_width, 4)
        u, v = np.meshgrid((np.arange(width) + .5) / width, (np.arange(height) + .5) / height)
        longitude, latitude = (u - .5) * (2 * math.pi), (v - .5) * math.pi
        # Convert Engine latlong directions to Blender world directions, as in the Cycles bake.
        sign = 1.0 if camera_ray else -1.0
        x = sign * np.sin(longitude) * np.cos(latitude)
        y = -sign * np.cos(longitude) * np.cos(latitude)
        z = sign * np.sin(latitude)
        cosine, sine = math.cos(rotation), math.sin(rotation)
        x, y = cosine * x - sine * y, sine * x + cosine * y
        # Cycles equirectangular environment coordinates, with Blender pixel rows bottom-up.
        src_u = (.5 - np.arctan2(y, x) / (2 * math.pi)) * source_width - .5
        src_v = np.clip((.5 + np.arcsin(np.clip(z, -1, 1)) / math.pi) * source_height - .5, 0, source_height - 1)
        x0, y0 = np.floor(src_u).astype(np.int64), np.floor(src_v).astype(np.int64)
        fx, fy = (src_u - x0)[..., None], (src_v - y0)[..., None]
        x1, y1 = (x0 + 1) % source_width, np.minimum(y0 + 1, source_height - 1)
        x0 %= source_width
        sampled = ((pixels[y0, x0, :3] * (1 - fx) + pixels[y0, x1, :3] * fx) * (1 - fy)
                   + (pixels[y1, x0, :3] * (1 - fx) + pixels[y1, x1, :3] * fx) * fy)
        result[..., :3] = sampled * np.asarray(tint, dtype=np.float32) * strength
    if not np.isfinite(result).all():
        raise ValueError('World image contains nonfinite radiance')
    return result


def _bake_simple(branches, signature):
    revision = hashlib.sha256(repr(('direct-v1', signature)).encode()).hexdigest()
    output = Path(_temp_dir()) / ('world_' + revision)
    output.mkdir(exist_ok=True)
    paths = [output / 'lighting.exr', output / 'background.exr']
    if all(path.is_file() for path in paths):
        return revision, paths
    scene = bpy.data.scenes.new('AiluLiveLinkWorldImage')
    try:
        scene.view_settings.view_transform = 'Raw'
        scene.view_settings.exposure, scene.view_settings.gamma = 0, 1
        scene.render.image_settings.file_format = 'OPEN_EXR'
        scene.render.image_settings.color_depth = '32'
        scene.render.image_settings.exr_codec = 'NONE'
        scene.render.image_settings.color_management = 'FOLLOW_SCENE'
        for camera_ray, (branch, path) in enumerate(zip(branches, paths)):
            pixels = _simple_pixels(branch, camera_ray)
            image = bpy.data.images.new('AiluWorldLatlong', width=512, height=256, float_buffer=True)
            try:
                image.colorspace_settings.name = 'Linear Rec.709'
                image.pixels.foreach_set(pixels[::-1].copy().ravel())
                image.save_render(str(path), scene=scene)
            finally:
                bpy.data.images.remove(image)
        return revision, paths
    finally:
        bpy.data.scenes.remove(scene)


def _bake(scene, signature):
    width, height, face_size = 512, 256, 128
    revision = hashlib.sha256(repr(signature).encode()).hexdigest()
    output = Path(_temp_dir()) / ('world_' + revision)
    output.mkdir(exist_ok=True)
    paths = [output / 'lighting.exr', output / 'background.exr']
    if all(path.is_file() for path in paths):
        return revision, paths
    bake = bpy.data.scenes.new('AiluLiveLinkBakeWorld')
    data = bpy.data.cameras.new('AiluWorldCamera')
    camera = bpy.data.objects.new('AiluWorldCamera', data)
    bake.collection.objects.link(camera)
    bake.camera = camera
    data.type, data.angle = 'PERSP', math.pi / 2
    bake.render.engine = 'CYCLES'
    bake.cycles.device, bake.cycles.samples = 'CPU', 1
    bake.cycles.use_denoising = False
    bake.render.threads_mode, bake.render.threads = 'FIXED', 2
    bake.render.resolution_x = bake.render.resolution_y = face_size
    bake.render.resolution_percentage = 100
    bake.render.use_compositing = bake.render.use_sequencer = False
    bake.render.film_transparent = False
    bake.render.dither_intensity = 0
    bake.view_settings.view_transform = 'Raw'
    bake.view_settings.exposure, bake.view_settings.gamma = 0, 1
    bake.render.image_settings.file_format = 'OPEN_EXR'
    bake.render.image_settings.color_depth = '32'
    bake.render.image_settings.exr_codec = 'NONE'
    bake.render.image_settings.color_management = 'FOLLOW_SCENE'
    u, v = np.meshgrid((np.arange(width) + .5) / width, (np.arange(height) + .5) / height)
    longitude, latitude = (u - .5) * (2 * math.pi), (v - .5) * math.pi
    engine_dirs = np.stack([np.sin(longitude) * np.cos(latitude), np.sin(latitude),
                            np.cos(longitude) * np.cos(latitude)], axis=-1)
    # Lighting conversion samples -direction in the existing CubeMapGen shader; camera sky samples +direction.
    worlds, groups, images = [], [], []
    # bpy.ops.render.render always publishes a global "Render Result" image; it is not part of the source scene.
    render_result_existed = bpy.data.images.get("Render Result") is not None
    try:
        for camera_ray, destination in enumerate(paths):
            world = _copy_world(scene.world, camera_ray, groups)
            worlds.append(world)
            bake.world = world
            target = engine_dirs * (1 if camera_ray else -1)
            blender_dirs = np.stack([target[..., 0], -target[..., 2], target[..., 1]], axis=-1)
            major = np.argmax(abs(blender_dirs), axis=-1)
            result = np.ones((height, width, 4), dtype=np.float32)
            for axis in range(3):
                for sign in [-1, 1]:
                    direction = Vector(tuple(sign if i == axis else 0 for i in range(3)))
                    camera.rotation_euler = direction.to_track_quat('-Z', 'Y').to_euler()
                    face_path = output / 'face.exr'
                    bake.render.filepath = str(face_path)
                    bpy.ops.render.render(scene=bake.name, write_still=True)
                    image = bpy.data.images.load(str(face_path), check_existing=False)
                    images.append(image)
                    pixels = np.asarray(image.pixels[:], dtype=np.float32).reshape(face_size, face_size, 4)
                    inverse = np.asarray(camera.rotation_euler.to_matrix().transposed(), dtype=float)
                    local = blender_dirs @ inverse.T
                    mask = (major == axis) & (blender_dirs[..., axis] * sign > 0)
                    view = local[mask]
                    x = np.clip((view[:, 0] / -view[:, 2] * .5 + .5) * face_size, 0, face_size - 1).astype(int)
                    y = np.clip((view[:, 1] / -view[:, 2] * .5 + .5) * face_size, 0, face_size - 1).astype(int)
                    result[mask] = pixels[y, x]
                    bpy.data.images.remove(image)
                    images.remove(image)
            if not np.isfinite(result).all():
                raise ValueError('World bake produced nonfinite radiance')
            image = bpy.data.images.new('AiluWorldLatlong', width=width, height=height, float_buffer=True)
            images.append(image)
            image.colorspace_settings.name = 'Linear Rec.709'
            image.pixels.foreach_set(result[::-1].copy().ravel())
            image.save_render(str(destination), scene=bake)
            bpy.data.images.remove(image)
            images.remove(image)
        return revision, paths
    finally:
        for image in images:
            bpy.data.images.remove(image)
        if not render_result_existed:
            render_result = bpy.data.images.get("Render Result")
            if render_result is not None:
                bpy.data.images.remove(render_result)
        bpy.data.objects.remove(camera, do_unlink=True)
        bpy.data.cameras.remove(data)
        bpy.data.scenes.remove(bake)
        for world in worlds:
            bpy.data.worlds.remove(world)
        for tree in reversed(groups):
            bpy.data.node_groups.remove(tree)


def export_world(context, link):
    from . import dirty_tracker
    signature = world_signature(context.scene)
    if signature is None:
        link.send_json(protocol.WORLD_UPSERT, {'enabled': False})
        return
    try:
        with dirty_tracker.export_scope(context):
            branches = _simple_world_branches(context.scene.world)
            if branches is not None:
                diagnostics.Count('world_direct_exports')
                with diagnostics.Measure('world_direct_conversion'):
                    revision, paths = _bake_simple(branches, signature)
            else:
                diagnostics.Count('world_cycles_exports')
                with diagnostics.Measure('world_cycles_bake'):
                    revision, paths = _bake(context.scene, signature)
        link.send_json(protocol.WORLD_UPSERT, {'enabled': True, 'revision': revision,
            'lighting_path': str(paths[0]), 'background_path': str(paths[1])})
    except ValueError as error:
        print('[BlenderLiveLink] World approximation unavailable:', error, flush=True)
        link.send_json(protocol.WORLD_UPSERT, {'enabled': False, 'diagnostic': str(error)})
