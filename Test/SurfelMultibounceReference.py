"""Independent, explicitly bounded diffuse reference for the native `bounce` fixture.

Outputs scene-linear irradiance, before receiver albedo and camera exposure.
Requires NumPy, like the existing capture analyzers. All artifacts go to --output.
"""

import argparse
import json
from pathlib import Path

import numpy as np


def Trace(origins, directions, alcove=False):
    # Finite analytic quads; no Engine BVH, surfel reconstruction, or shader code is used.
    count = len(origins)
    distances = np.full(count, np.inf)
    indices = np.full(count, -1, dtype=np.int32)
    quads = [(1, 0.0, 0, -4.0, 4.0, 2, -4.0, 4.0),
             (1, 2.0, 0, -2.0, 0.0, 2, -2.0, 2.0),
             (0, 1.5, 1, 0.0, 4.0, 2, -4.0, 4.0)]
    if alcove:
        quads.append((0, 0.5, 1, 0.0, 1.2, 2, -4.0, 4.0))
    for index, (axis, plane, axis_a, min_a, max_a, axis_b, min_b, max_b) in enumerate(quads):
        denominator = directions[:, axis]
        valid = np.abs(denominator) > 1e-12
        distance = np.full(count, np.inf)
        np.divide(plane - origins[:, axis], denominator, out=distance, where=valid)
        position = origins + directions * np.where(np.isfinite(distance), distance, 0.0)[:, None]
        valid &= (distance > 1e-5) & (distance < distances)
        valid &= (position[:, axis_a] >= min_a) & (position[:, axis_a] <= max_a)
        valid &= (position[:, axis_b] >= min_b) & (position[:, axis_b] <= max_b)
        distances[valid] = distance[valid]
        indices[valid] = index
    return indices, distances


def CosineDirections(normals, random_values):
    radius = np.sqrt(random_values[:, 0])
    angle = 2.0 * np.pi * random_values[:, 1]
    axis = np.tile([0.0, 0.0, 1.0], (len(normals), 1))
    axis[np.abs(normals[:, 2]) > 0.9] = [1.0, 0.0, 0.0]
    tangent = np.cross(axis, normals)
    tangent /= np.linalg.norm(tangent, axis=1)[:, None]
    bitangent = np.cross(normals, tangent)
    return (tangent * (radius * np.cos(angle))[:, None] + bitangent * (radius * np.sin(angle))[:, None] +
            normals * np.sqrt(1.0 - random_values[:, 0])[:, None])


def Estimate(position, samples, seed, white=False, alcove=False, normal=(0.0, 1.0, 0.0)):
    material_albedo = np.array([[0.99, 0.99, 0.99]] * 3 + [[0.0, 0.0, 0.0]]) if white else np.array(
        [[0.8, 0.8, 0.8], [0.8, 0.8, 0.8], [0.8, 0.1, 0.1], [0.0, 0.0, 0.0]])
    random_values = np.random.default_rng(seed).random((samples, 6))
    normals = np.tile(normal, (samples, 1))
    origins = np.tile(position, (samples, 1)) + normals * 1e-4
    directions = CosineDirections(normals, random_values[:, :2])
    hit, distance = Trace(origins, directions, alcove)
    first = np.repeat((hit == 1)[:, None], 3, axis=1).astype(np.float64) * np.pi
    second = np.zeros((samples, 3))
    third = np.zeros((samples, 3))
    accepted = hit >= 0
    if accepted.any():
        hit_indices = hit[accepted]
        positions = origins[accepted] + directions[accepted] * distance[accepted, None]
        surface_normals = np.array([[0.0, 1.0, 0.0], [0.0, -1.0, 0.0], [-1.0, 0.0, 0.0], [-1.0, 0.0, 0.0]])[hit_indices]
        reverse = np.einsum('ij,ij->i', surface_normals, directions[accepted]) > 0.0
        surface_normals[reverse] *= -1.0
        next_directions = CosineDirections(surface_normals, random_values[accepted, 2:4])
        next_origins = positions + surface_normals * 1e-4
        next_hits, next_distances = Trace(next_origins, next_directions, alcove)
        albedo = material_albedo[hit_indices]
        second[accepted] = albedo * ((next_hits == 1) & (next_directions[:, 1] > 0.0))[:, None] * np.pi
        next_accepted = (next_hits >= 0) & (((next_hits == 0) & (next_directions[:, 1] < 0.0)) |
            ((next_hits == 1) & (next_directions[:, 1] > 0.0)) | ((next_hits >= 2) & (next_directions[:, 0] > 0.0)))
        if next_accepted.any():
            next_indices = next_hits[next_accepted]
            next_positions = next_origins[next_accepted] + next_directions[next_accepted] * next_distances[next_accepted, None]
            next_normals = np.array([[0.0, 1.0, 0.0], [0.0, -1.0, 0.0], [-1.0, 0.0, 0.0], [-1.0, 0.0, 0.0]])[next_indices]
            reverse = np.einsum('ij,ij->i', next_normals, next_directions[next_accepted]) > 0.0
            next_normals[reverse] *= -1.0
            third_directions = CosineDirections(next_normals, random_values[accepted][next_accepted, 4:6])
            third_hits, _ = Trace(next_positions + next_normals * 1e-4, third_directions, alcove)
            next_albedo = material_albedo[next_indices]
            emitted = ((third_hits == 1) & (third_directions[:, 1] > 0.0))[:, None]
            third[np.flatnonzero(accepted)[next_accepted]] = albedo[next_accepted] * next_albedo * emitted * np.pi
    # Existing E1 includes mesh-emitter NEE at its first surface hit, so its reference is emission + one reflection.
    # The bounded extension adds only the second reflection, without adding the first reflection a second time.
    baseline = first + second
    coarse = samples // 2
    return baseline.mean(axis=0), third.mean(axis=0), baseline[:coarse].mean(axis=0), third[:coarse].mean(axis=0)


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--samples', type=int, default=262144)
    parser.add_argument('--white', action='store_true')
    parser.add_argument('--alcove', action='store_true')
    args = parser.parse_args()
    if args.samples < 1024:
        parser.error('--samples must be at least 1024')
    args.output.mkdir(parents=True, exist_ok=False)
    # Frozen before observing two-bounce images; native camera is (0.75, 1.5, 0), facing down, 60-degree vertical FOV.
    roi = [128, 64, 320, 192]
    px, py = np.meshgrid(np.arange(136, 320, 16), np.arange(72, 192, 16))
    tangent = np.tan(np.pi / 6.0)
    positions = np.stack([0.75 + ((px + 0.5) / 512.0 * 2.0 - 1.0) * 2.0 * tangent * 1.5,
                          np.zeros_like(px), (1.0 - (py + 0.5) / 256.0 * 2.0) * tangent * 1.5], axis=-1)
    camera_origins = np.tile([0.75, 1.5, 0.0], (positions.size // 3, 1))
    camera_directions = positions.reshape(-1, 3) - camera_origins
    camera_directions /= np.linalg.norm(camera_directions, axis=1)[:, None]
    camera_hits, camera_distances = Trace(camera_origins, camera_directions, args.alcove)
    if (camera_hits < 0).any():
        raise ValueError('Frozen ROI contains camera misses')
    positions = (camera_origins + camera_directions * camera_distances[:, None]).reshape(positions.shape)
    receiver_normals = np.array([[0.0, 1.0, 0.0], [0.0, -1.0, 0.0], [-1.0, 0.0, 0.0], [-1.0, 0.0, 0.0]])[camera_hits]
    reverse = np.einsum('ij,ij->i', receiver_normals, camera_directions) > 0.0
    receiver_normals[reverse] *= -1.0
    values = np.array([Estimate(position, args.samples, 19491 + index, args.white, args.alcove, receiver_normals[index])
                       for index, position in enumerate(positions.reshape(-1, 3))])
    first, second, coarse_first, coarse_second = (values[:, index] for index in range(4))
    total = first + second
    convergence = np.abs(total.mean(axis=0) - (coarse_first + coarse_second).mean(axis=0)) / np.maximum(total.mean(axis=0), 1e-8)
    result = {'reference': ('analytic finite-quad intersections; emission plus exactly one and two diffuse reflections; '
                            'existing E1 includes emissive NEE'),
              'domain': 'scene-linear irradiance; direct lights and environment disabled; no receiver albedo or exposure',
              'white_reflectance_099': args.white, 'alcove': args.alcove, 'samples_per_receiver': args.samples,
              'roi': roi, 'step': 16, 'receiver_count': len(first),
              'first_mean_rgb': first.mean(axis=0).tolist(), 'second_mean_rgb': second.mean(axis=0).tolist(),
              'total_mean_rgb': total.mean(axis=0).tolist(), 'half_sample_relative_change_rgb': convergence.tolist(),
              'reference_convergence_pass': bool((convergence <= 0.005).all()), 'native_acceptance': 'NOT_RUN'}
    np.savez(args.output / 'reference.npz', pixels=np.stack([px, py], axis=-1), world=positions,
             first=first, second=second, total=total, coarse_first=coarse_first, coarse_second=coarse_second,
             camera_hits=camera_hits, receiver_normals=receiver_normals)
    (args.output / 'reference.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
    print(json.dumps(result, indent=2))
    return 0 if result['reference_convergence_pass'] else 1


if __name__ == '__main__':
    raise SystemExit(Main())
