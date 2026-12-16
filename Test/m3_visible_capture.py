"""Offline M3 visible-camera planning and GBuffer1 geometry coverage; never launches or edits the scene."""
import argparse
import hashlib
import itertools
import json
import math
import struct
import sys
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent / 'BlenderLinkValidation'))
import numpy as np
from BlenderLinkPerformance import packet_records


def Read(path):
    return json.loads(Path(path).read_text(encoding='utf-8'))


def Write(path, value):
    Path(path).write_text(json.dumps(value, indent=2, allow_nan=False), encoding='utf-8')


def Hash(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def Corners(bounds):
    return np.asarray(list(itertools.product(*zip(bounds[:3], bounds[3:]))), dtype=np.float64)


def Positions(payload):
    if len(payload) < 76:
        raise ValueError('Incomplete mesh header')
    count = struct.unpack_from('<I', payload, 44)[0]
    if count == 0 or len(payload) < 76 + count * 48:
        raise ValueError('Invalid vertex attribute array size')
    # Wire layout is SoA: positions[count*3], normals[count*3], tangents[count*4], UV[count*2].
    # 48 bytes is the total per-vertex attribute budget, NOT the position stride.
    positions = np.frombuffer(payload, dtype='<f4', count=count * 3, offset=76).reshape(count, 3).astype(np.float64)
    scanned = np.concatenate((positions.min(axis=0), positions.max(axis=0)))
    declared = np.asarray(struct.unpack_from('<6f', payload, 52), dtype=np.float64)
    if not np.isfinite(positions).all() or not np.allclose(scanned, declared, rtol=0, atol=1e-7):
        raise ValueError('Header AABB differs from independently scanned continuous position array')
    return positions, scanned, declared


def WorldBounds(packets, snapshot):
    actual = {item['entity_guid']: item for item in snapshot['inspections']}
    meshes = {}
    for _, kind, sequence, payload in packet_records(packets):
        if kind != 20:
            continue
        guid = payload[:36].decode('ascii')
        if len(payload) < 76 or guid not in actual:
            raise ValueError('A direct MeshUpsert lacks its complete header or actual Engine inspection')
        positions, scanned, declared = Positions(payload)
        count = len(positions)
        item = actual[guid]
        matrix = np.asarray(item['world_matrix'], dtype=np.float64)
        if matrix.shape != (4, 4) or not np.isfinite(matrix).all() or not np.allclose(matrix[:, 3], [0, 0, 0, 1], atol=1e-6):
            raise ValueError('Actual world_matrix is not a finite row-vector affine transform')
        world = np.column_stack((positions, np.ones(count))) @ matrix
        if item.get('visible') is not True or item['mesh_data']['vertex_count'] != count:
            raise ValueError(f'{guid}: actual Engine visibility or vertex count disagrees with wire geometry')
        meshes[guid] = {'guid': guid, 'name': item['name'], 'sequence': sequence, 'vertex_count': count,
                        'local_bounds': scanned.tolist(), 'header_bounds': declared.tolist(), 'world_matrix': matrix.tolist(),
                        'world_bounds': np.concatenate((world[:, :3].min(axis=0), world[:, :3].max(axis=0))).tolist()}
    if set(meshes) != set(actual):
        raise ValueError('This focused oracle requires one direct wire mesh for every inspected Engine mesh')
    return list(meshes.values())


def CameraFor(objects, reference, closeup):
    corners = np.concatenate([Corners(item['world_bounds']) for item in objects])
    center = (corners.min(axis=0) + corners.max(axis=0)) * 0.5
    extent = corners.max(axis=0) - corners.min(axis=0)
    axis = int(np.argmin(extent)) if closeup else 2
    yaw, pitch = ((90.0, 0.0), (0.0, 89.0), (0.0, 0.0))[axis]  # Avoid exact-pole Euler ambiguity for the thin horizontal plank.
    yaw_r, pitch_r = math.radians(yaw), math.radians(pitch)
    forward = np.asarray([math.sin(yaw_r) * math.cos(pitch_r), -math.sin(pitch_r), math.cos(yaw_r) * math.cos(pitch_r)])
    right = np.asarray([math.cos(yaw_r), 0.0, -math.sin(yaw_r)])
    up = np.cross(forward, right)
    relative = corners - center
    x, y, z = relative @ right, relative @ up, relative @ forward
    aspect = float(reference['render_width']) / float(reference['render_height'])
    projection = np.asarray(reference['projection_stable'], dtype=np.float64).reshape(4, 4)
    if int(reference['projection_type']) != 1 or abs(projection[2, 3] - 1) > 1e-5:
        raise ValueError('Camera planner supports the actual perspective projection only')
    near = float(projection[3, 2] / (1 - projection[2, 2]))
    original_fov = float(reference['fov_degrees'])
    fill = 0.75
    tangent = math.tan(math.radians(original_fov) * 0.5)
    distance = max(0.2, near * 2) - float(z.min())
    # FovH is a legacy API name: Camera::FovH calls SetVerticalFov; the projection uses this value as vertical FOV.
    if abs(tangent - 1 / projection[1, 1]) > 1e-5:
        raise ValueError('Reference fov_degrees does not match its actual vertical projection')
    required = max(float(np.max(np.abs(x) / ((z + distance) * aspect))), float(np.max(np.abs(y) / (z + distance)))) / fill
    fov = max(1.1, math.degrees(2 * math.atan(required))) if closeup else original_fov
    if fov > original_fov or not closeup:
        fov = original_fov
        distance = max(distance, float(np.max(np.abs(x) / (tangent * aspect * fill) - z)),
                       float(np.max(np.abs(y) / (tangent * fill) - z)))
    camera = {'position': (center - forward * distance).tolist(), 'pitch_degrees': pitch, 'yaw_degrees': yaw,
              'fov_degrees': fov, 'aa_mode': int(reference['aa_mode']), 'snap': True}
    tx = math.tan(math.radians(fov) * 0.5)
    projected = np.column_stack((x / ((z + distance) * tx * aspect), y / ((z + distance) * tx)))
    return {'camera': camera, 'objects': [item['guid'] for item in objects], 'target_center': center.tolist(),
            'forward': forward.tolist(), 'nearest_bounds_depth': float((z + distance).min()), 'reference_near_clip': near,
            'reference_fov_degrees': original_fov, 'validation_fov_degrees': fov,
            'fov_convention': 'vertical degrees; legacy Camera::FovH API delegates to SetVerticalFov',
            'planned_ndc_bounds': np.concatenate((projected.min(axis=0), projected.max(axis=0))).tolist(),
            'acceptance': 'Per-object closeup is required; common camera is framing context only' if not closeup else 'Requires actual GBuffer coverage'}


def Plan(args):
    args.output.mkdir(parents=True, exist_ok=False)
    reference = Read(args.reference_camera)
    objects = WorldBounds(args.packets, Read(args.snapshot))
    views = {'common': CameraFor(objects, reference, False)}
    for item in objects:
        views[item['guid']] = CameraFor([item], reference, True)
    for key, view in views.items():
        filename = 'camera_common.json' if key == 'common' else 'camera_' + key + '.json'
        Write(args.output / filename, view['camera'])
        view['camera_file'] = str(args.output / filename)
    report = {'status': 'PLANNED_NOT_RENDERED', 'objects': objects, 'views': views,
              'source_files': {name: {'path': str(path), 'sha256': Hash(path)} for name, path in (
                  ('packets', args.packets), ('snapshot', args.snapshot), ('reference_camera', args.reference_camera))},
              'reference_render_size': [reference['render_width'], reference['render_height']],
              'selector': {'pass_name': 'DeferedGeometryPass', 'resource_name': '_GBuffer1', 'access_index': 1},
              'selector_source': ['Engine/Res/Shaders/hlsl/defered_standard_lit.hlsl: GBuffer color_roughness SV_Target1; packed_normal SV_Target0',
                                  'Engine/Src/Render/Features/CommonPasses.cpp: gbuffers[0..3] keep MRT order'],
              'limits': ['Only validation camera pose/FOV changes; original World, assets, bake quality and global settings untouched.',
                         'Tiny screw cannot be certified in the common far view; require both per-object closeups.',
                         'Coverage is necessary, not sufficient, for material fidelity. Existing old background equality remains INCONCLUSIVE.',
                         'Thresholds apply to this known nonblack real-material fixture; a black material needs an identity/depth coverage oracle.']}
    Write(args.output / 'visibility_plan.json', report)
    return report


def Project(bounds, camera, width, height):
    matrix = np.asarray(camera['vp_stable'], dtype=np.float64).reshape(4, 4)
    clip = np.column_stack((Corners(bounds), np.ones(8))) @ matrix
    if not np.isfinite(clip).all() or np.any(clip[:, 3] <= 1e-6):
        return None
    ndc = clip[:, :3] / clip[:, 3, None]
    if np.any(ndc[:, 2] < 0) or np.any(ndc[:, 2] > 1) or np.any(np.abs(ndc[:, :2]) > 1.001):
        return None
    minimum, maximum = ndc[:, :2].min(axis=0), ndc[:, :2].max(axis=0)
    return [max(0, int(math.floor((minimum[0] + 1) * width * 0.5))),
            max(0, int(math.floor((1 - maximum[1]) * height * 0.5))),
            min(width, int(math.ceil((maximum[0] + 1) * width * 0.5))),
            min(height, int(math.ceil((1 - minimum[1]) * height * 0.5)))]


def Coverage(array, rois, epsilon, minimum_pixels, minimum_fraction, minimum_roi_pixels, minimum_roi_fraction):
    if array.ndim != 3 or array.shape[2] < 3 or not np.isfinite(array).all():
        return {'pass': False, 'error': 'Nonfinite or invalid RGB image'}
    mask = np.any(np.abs(array[:, :, :3]) > epsilon, axis=2)
    required = max(minimum_pixels, math.ceil(mask.size * minimum_fraction))
    result = {'pass': int(mask.sum()) >= required, 'nonzero_rgb_pixels': int(mask.sum()), 'required_pixels': required, 'objects': []}
    for guid, roi in rois.items():
        count, area = 0, 0
        if roi is not None:
            x0, y0, x1, y1 = roi
            region = mask[y0:y1, x0:x1]
            count, area = int(region.sum()), int(region.size)
        threshold = max(minimum_roi_pixels, math.ceil(area * minimum_roi_fraction))
        passed = area > 0 and count >= threshold
        result['objects'].append({'guid': guid, 'projected_bounds_roi': roi, 'roi_pixels': area, 'nonzero_rgb_pixels': count,
                                  'required_pixels': threshold, 'pass': passed})
        result['pass'] = result['pass'] and passed
    return result


def Check(args):
    from material_capture_pixels import LoadFrame
    plan, camera, manifest, status = Read(args.plan), Read(args.camera), Read(args.manifest), Read(args.selector_status)
    view = plan['views'][args.view]
    frames = sorted(manifest['frames'], key=lambda item: item['capture_index'])
    valid_transport = manifest['state'] == status['state'] == 'completed' and len(frames) == 3 and all(
        right['capture_index'] == left['capture_index'] + 1 and right['engine_frame'] == left['engine_frame'] + 1
        for left, right in zip(frames, frames[1:]))
    valid_selector = status.get('pass_name') == 'DeferedGeometryPass' and status.get('resource_name') == '_GBuffer1' and (
        Path(status['output_directory']).resolve() == args.manifest.parent.resolve())
    width, height = int(manifest['width']), int(manifest['height'])
    valid_camera = np.allclose(camera['target_position'], view['camera']['position'], rtol=0, atol=1e-4) and all(
        abs(float(camera[key]) - float(view['camera'][key])) <= (1e-4 if key == 'fov_degrees' else 0.01)
        for key in ('fov_degrees', 'pitch_degrees', 'yaw_degrees'))
    valid_camera = bool(valid_camera and camera['aa_mode'] == view['camera']['aa_mode'] and
                        [width, height] == [camera['render_width'], camera['render_height']])
    objects = {item['guid']: item for item in plan['objects']}
    rois = {guid: Project(objects[guid]['world_bounds'], camera, width, height) for guid in view['objects']}
    results = []
    for frame in frames:
        path = args.manifest.parent / frame['file']
        result = Coverage(LoadFrame(path, manifest), rois, args.epsilon, args.min_pixels, args.min_fraction,
                          args.min_roi_pixels, args.min_roi_fraction)
        results.append(dict(result, frame=frame, file=str(path), sha256=Hash(path)))
    passed = valid_transport and valid_selector and valid_camera and all(item['pass'] for item in results)
    return {'status': 'PASS' if passed else 'FAIL', 'scope': 'Actual per-frame GBuffer1 nonblack geometry coverage; no material fidelity verdict',
            'view': args.view, 'transport_valid': valid_transport, 'selector_valid': valid_selector, 'requested_camera_observed': valid_camera,
            'plan_sha256': Hash(args.plan), 'actual_camera_sha256': Hash(args.camera), 'frames': results,
            'limits': ['A shared background cannot pass these nonzero/ROI gates.',
                       'ROI coverage does not independently prove object identity or material fidelity.',
                       'Source binding/native geometry/DDS persistence and matched visible-pixel comparisons remain separate gates.']}


def SelfTest():
    rois = {'left': [10, 10, 30, 30], 'right': [60, 60, 80, 80]}
    image = np.zeros((100, 100, 3), dtype=np.float32)
    image[10:30, 10:30] = 0.2
    image[60:80, 60:80] = 0.7
    args = (rois, 1 / 255, 256, 0.0025, 64, 0.005)
    assert Coverage(image, *args)['pass']
    assert not Coverage(np.zeros_like(image), *args)['pass']
    image[60:80, 60:80] = 0
    assert not Coverage(image, *args)['pass']
    xyz = np.asarray([[0.01, 0.02, 0.03], [0.04, 0.05, 0.06], [-0.01, -0.02, -0.03]], dtype='<f4')
    bounds = np.concatenate((xyz.min(0), xyz.max(0)))
    payload = struct.pack('<36sQII6f', b'a' * 36, 1, 3, 1, *bounds) + xyz.tobytes() + np.ones(3 * 9, dtype='<f4').tobytes()
    assert np.array_equal(Positions(payload)[0], xyz.astype(np.float64))
    corrupted = bytearray(payload)
    struct.pack_into('<f', corrupted, 52, 2.0)
    rejected = False
    try:
        Positions(corrupted)
    except ValueError:
        rejected = True
    assert rejected
    translation = np.eye(4)
    translation[3, :3] = [4, 5, 6]
    assert np.array_equal(np.asarray([1, 2, 3, 1]) @ translation, [5, 7, 9, 1])
    return {'status': 'PASS', 'checks': ['visible two-ROI positive', 'identical black background rejected', 'missing expected ROI rejected',
                                       'SoA positions exclude normal/tangent attributes', 'header mismatch rejected', 'actual row-vector translation'],
            'native_executed': False}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    plan = commands.add_parser('plan')
    for name in ('packets', 'snapshot', 'reference-camera', 'output'):
        plan.add_argument('--' + name, type=Path, required=True)
    check = commands.add_parser('check')
    for name in ('plan', 'camera', 'manifest', 'selector-status', 'output'):
        check.add_argument('--' + name, type=Path, required=True)
    check.add_argument('--view', required=True, help='Object GUID for required closeup; common is framing context only')
    for name, value, kind in (('epsilon', 1 / 255, float), ('min-pixels', 256, int), ('min-fraction', 0.0025, float),
                               ('min-roi-pixels', 64, int), ('min-roi-fraction', 0.005, float)):
        check.add_argument('--' + name, type=kind, default=value)
    test = commands.add_parser('self-test')
    test.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.command == 'check' and (args.epsilon < 0 or min(args.min_pixels, args.min_roi_pixels) < 1 or
                                    not 0 < args.min_fraction <= 1 or not 0 < args.min_roi_fraction <= 1):
        parser.error('Coverage thresholds must remain positive and fractions must be <=1')
    try:
        report = Plan(args) if args.command == 'plan' else Check(args) if args.command == 'check' else SelfTest()
    except Exception as error:
        report = {'status': 'FAIL', 'error': f'{type(error).__name__}: {error}', 'native_executed': False}
    if args.command != 'plan':
        Write(args.output, report)
    elif report['status'] == 'FAIL':
        print(json.dumps(report))
    print(json.dumps({'status': report['status'], 'output': str(args.output)}))
    return 1 if report['status'] == 'FAIL' else 0


if __name__ == '__main__':
    raise SystemExit(Main())
