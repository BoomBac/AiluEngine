"""Use inspected world triangles and CPU rays as an oracle for the actual vendor depth/MV inputs."""
import json
import re
import sys
from pathlib import Path

import numpy as np

sys.dont_write_bytecode = True
from AnalyzeTaaSceneAcceptance import Decode


def Read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def Require(value, message):
    if not value:
        raise RuntimeError(message)


def Frames(root, name):
    paths = list((root / name).glob('session_*/capture.json'))
    Require(len(paths) == 1, 'Missing/ambiguous capture: ' + name)
    manifest = Read(paths[0])
    frames = sorted(manifest['frames'], key=lambda value: value['capture_index'])
    Require(manifest['state'] == 'completed' and len(frames) == manifest['frame_count'], 'Incomplete capture')
    Require(all(b['engine_frame'] == a['engine_frame'] + 1 for a, b in zip(frames, frames[1:])), 'Frame gap')
    arrays = []
    for frame in frames:
        path = paths[0].parent / frame['file']
        if manifest['format'] == 41:
            array = np.frombuffer(path.read_bytes(), dtype='<f4', offset=path.stat().st_size - manifest['width'] * manifest['height'] * 4)
            array = array.reshape(manifest['height'], manifest['width'], 1)
        else:
            array = Decode(path, manifest['format'], manifest['width'], manifest['height'])
        Require(np.isfinite(array).all(), 'Nonfinite input')
        arrays.append(array)
    return manifest, frames, arrays


def WorldTriangles(entities):
    triangles = []
    for entity in entities:
        mesh = entity['mesh_data']
        vertices = np.asarray(mesh['vertices'], dtype=np.float64)
        matrix = np.asarray(entity['world_matrix'], dtype=np.float64).reshape(4, 4)
        vertices = np.column_stack([vertices, np.ones(len(vertices))]) @ matrix
        vertices = vertices[:, :3] / vertices[:, 3:]
        for indices in mesh['submeshes']:
            Require(len(indices) % 3 == 0, 'Non-triangle fixture')
            triangles.extend(vertices[np.asarray(indices).reshape(-1, 3)])
    return np.asarray(triangles)


def ProjectUv(points, vp):
    clip = np.column_stack([points, np.ones(len(points))]) @ np.asarray(vp).reshape(4, 4)
    return clip[:, :2] / clip[:, 3:] * [.5, -.5] + .5


def RayOracle(camera, jitter, triangles, width, height):
    # Derive rays from the measured stable VP, then independently intersect CPU mesh triangles.
    # Shader depth and GPU inverse VP are never used to construct this expected surface.
    stable = np.asarray(camera['vp_stable'], dtype=np.float64).reshape(4, 4)
    vp = stable.copy()
    vp[:, 0] += 2 * jitter[0] / width * stable[:, 3]
    vp[:, 1] -= 2 * jitter[1] / height * stable[:, 3]
    yy, xx = np.mgrid[2:height - 2:4, 2:width - 2:4]
    x, y = xx.ravel(), yy.ravel()
    clip = np.column_stack([(x + .5) / width * 2 - 1, 1 - (y + .5) / height * 2, np.zeros(len(x)), np.ones(len(x))])
    far = clip @ np.linalg.inv(vp)
    origin = np.asarray(camera['position'], dtype=np.float64)
    directions = far[:, :3] / far[:, 3:] - origin
    directions /= np.linalg.norm(directions, axis=1)[:, None]
    nearest = np.full(len(x), np.inf)
    interior = np.zeros(len(x), dtype=bool)
    for triangle in triangles:
        a, b, c = triangle
        e1, e2 = b - a, c - a
        p = np.cross(directions, e2)
        determinant = p @ e1
        valid = abs(determinant) > 1e-10
        inverse = np.divide(1., determinant, out=np.zeros_like(determinant), where=valid)
        to_origin = origin - a
        u = (p @ to_origin) * inverse
        q = np.cross(to_origin, e1)
        v = (directions @ q) * inverse
        distance = np.dot(e2, q) * inverse
        hit = valid & (u >= 0) & (v >= 0) & (u + v <= 1) & (distance > 0) & (distance < nearest)
        normal = np.cross(e1, e2)
        normal_length = np.linalg.norm(normal)
        if normal_length < 1e-10:
            continue
        safe = (np.minimum(np.minimum(u, v), 1 - u - v) > .04) & (abs(directions @ (normal / normal_length)) > .1)
        nearest[hit] = distance[hit]
        interior[hit] = safe[hit]
    valid = np.isfinite(nearest) & interior
    points = origin + directions[valid] * nearest[valid, None]
    projected = np.column_stack([points, np.ones(len(points))]) @ vp
    expected_depth = projected[:, 2] / projected[:, 3]
    return x[valid], y[valid], points, expected_depth


def Main(root):
    run = Read(root / 'run-summary.json')
    validation = Read(root / 'native-validation.json')
    Require(run['DriverExitCode'] == run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Unclean exit')
    Require(validation['completed'] and validation['gbv'] and validation['errors'] == 0, 'Native errors')
    Require(all(value['Restored'] for value in Read(root / 'workspace-integrity.json')), 'Workspace not restored')
    Read(root / 'completed.json')
    triangles = WorldTriangles(Read(root / 'fixture_geometry.json'))
    log = (root / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
    sdk = {}
    pattern = r'DlssDispatch camera=(\d+) frame=(\d+).*?render=(\d+)x(\d+).*?jitter=\(([^,]+), ([^)]+)\) result=(\d+) mvec_scale=\(([^,]+), ([^)]+)\)'
    for match in re.finditer(pattern, log):
        camera_id, frame, width, height, jx, jy, result, sx, sy = match.groups()
        Require(int(result) == 0 and float(sx) == float(sy) == -1, 'SDK result/scale mismatch')
        sdk[int(frame)] = (float(jx), float(jy), int(width), int(height))
    camera = Read(root / 'static_camera.json')
    report = {'triangles': len(triangles), 'binaries': run['Binaries'], 'native': validation, 'depth': [], 'motion': []}
    manifest, frames, arrays = Frames(root, 'static_depth')
    for frame, array in zip(frames, arrays):
        jitter = sdk[frame['engine_frame']]
        x, y, points, expected = RayOracle(camera, jitter, triangles, manifest['width'], manifest['height'])
        Require(len(points) > 100, 'Insufficient independent depth samples')
        errors = abs(array[y, x, 0] - expected)
        p99 = float(np.percentile(errors, 99))
        report['depth'].append({'frame': frame['engine_frame'], 'samples': len(points), 'p99_abs_device_depth_error': p99,
                                'max_abs_device_depth_error': float(errors.max()),
                                'inverted_depth_negative_control_p99': float(np.percentile(abs(1 - array[y, x, 0] - expected), 99))})
        Require(p99 < 2e-6, 'CPU triangle projection disagrees with device-depth input')
        Require(report['depth'][-1]['inverted_depth_negative_control_p99'] > .1, 'Depth oracle did not reject inverted-depth control')
    manifest, frames, arrays = Frames(root, 'static_mv')
    stationary_pixels = max(float(np.max(abs(array[..., :2]) * [manifest['width'], manifest['height']])) for array in arrays)
    Require(stationary_pixels < .001, 'Stationary MV contains jitter')
    report['stationary_mv_max_pixels'] = stationary_pixels
    for index, transition in enumerate(Read(root / 'transitions.json')):
        manifest, frames, arrays = Frames(root, f'jump_{index}_mv')
        dimensions = [manifest['width'], manifest['height']]
        signals = [int(np.count_nonzero(np.linalg.norm(array[..., :2] * dimensions, axis=-1) > .01)) for array in arrays]
        selected = int(np.argmax(signals))
        Require(signals[selected] > 100, 'Camera step did not produce actual MV')
        frame, array = frames[selected], arrays[selected]
        jitter = sdk[frame['engine_frame']]
        x, y, points, expected_depth = RayOracle(transition['after'], jitter, triangles, *dimensions)
        expected = ProjectUv(points, transition['after']['vp_stable']) - ProjectUv(points, transition['before']['vp_stable'])
        errors = np.linalg.norm((array[y, x, :2] - expected) * dimensions, axis=1)
        p99 = float(np.percentile(errors, 99))
        Require(p99 < .02, 'MV direction/magnitude reprojection failed')
        report['motion'].append({'step': index, 'frame': frame['engine_frame'], 'samples': len(points),
                                 'p99_error_pixels': p99, 'max_error_pixels': float(errors.max()),
                                 'signal_frames': sum(value > 100 for value in signals),
                                 'wrong_sign_negative_control_p99_pixels': float(np.percentile(
                                     np.linalg.norm((-array[y, x, :2] - expected) * dimensions, axis=1), 99))})
        Require(report['motion'][-1]['wrong_sign_negative_control_p99_pixels'] > 1, 'MV oracle did not reject reversed-motion control')
    jitter_errors = []
    pattern = r'Camera temporal debug frame=(\d+).*?aa=2.*?uv_jitter=\(([^,]+), ([^)]+)\) projected_uv_delta=\(([^,]+), ([^)]+)\)'
    for match in re.finditer(pattern, log):
        frame, jx, jy, px, py = match.groups()
        if int(frame) not in sdk:
            continue
        dx, dy, width, height = sdk[int(frame)]
        errors = np.abs(np.array([float(jx) - float(px), float(jy) - float(py), float(jx) - dx / width, float(jy) - dy / height]))
        jitter_errors.append(float(np.max(errors * [width, height, width, height])))
    Require(len(jitter_errors) >= 3 and max(jitter_errors) < .001, 'Jitter SDK pixel offset disagrees with actual projected displacement')
    report['jitter_projected_samples'] = len(jitter_errors)
    report['jitter_max_error_pixels'] = max(jitter_errors)
    report['passed'] = True
    report['scope'] = 'Actual fixed opaque triangle fixture; independent depth rays, stationary MV and bidirectional camera-step reprojection. No skinning/alpha/reactive-mask claim.'
    (root / 'input-analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ['binaries', 'depth']}))


if __name__ == '__main__':
    Main(Path(sys.argv[1]))
