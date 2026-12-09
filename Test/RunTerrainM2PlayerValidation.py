"""Actual packaged Terrain M2 Player validation through the existing native run-probe transport.

Keeps normal Player scheduling, packaged settings and module guards. Checks fresh per-instance terrain telemetry,
ordinary falling-body motion and production window captures. Capsule clearance uses a conservative radius lower bound;
exact rotated-pose support/contact/seam acceptance belongs to the separate CPU SDK smoke.
"""

import sys
sys.dont_write_bytecode = True

import argparse
import json
import math
from pathlib import Path
import struct
import time

import PlayerDeliverySmoke as delivery


def CanonicalPayload(run, guid):
    manifest = delivery.ReadJson(run.runtime_directory / run.config['manifest'])
    asset = next(item for item in manifest['assets'] if item['guid'] == guid)
    data_root = (run.runtime_directory / 'Data').resolve()
    document_path = (data_root / asset['payload']).resolve(strict=True)
    document = delivery.ReadJson(document_path)
    payload_path = (document_path.parent / document['_file']).resolve(strict=True)
    if not document_path.is_relative_to(data_root) or not payload_path.is_relative_to(data_root):
        raise ValueError('Terrain document/payload escapes the verified private package')
    payload = payload_path.read_bytes()
    if len(payload) != document['_payload_bytes'] or not 64 <= len(payload) <= 128 * 1024 * 1024 + 64:
        raise ValueError('Terrain payload byte length differs from the packaged manifest metadata')
    magic, version, endian, nx, nz, wx, wz, size_x, size_z, height_count, weight_count, _ = struct.unpack_from('<8s6I2f3Q', payload)
    if (magic, version, endian) != (b'AILUTRN1', 1, 0x01020304) or (nx, nz, wx, wz) != (1025, 1025, 1024, 1024):
        raise ValueError('This driver expects the original 1025-square Terrain M2 fixture')
    if (size_x, size_z) != (1024, 1024) or height_count != nx * nz or weight_count != wx * wz * 4:
        raise ValueError('Terrain fixture header dimensions/counts differ')
    if len(payload) != 64 + height_count * 4 + weight_count:
        raise ValueError('Terrain fixture sections do not cover the exact payload bytes')

    def height(x, z):
        if not math.isfinite(x) or not math.isfinite(z) or not 0 <= x <= size_x or not 0 <= z <= size_z:
            raise ValueError('Observed falling body left the canonical Terrain fixture')
        sx, sz = x * (nx - 1) / size_x, z * (nz - 1) / size_z
        ix, iz = min(math.floor(sx), nx - 2), min(math.floor(sz), nz - 2)
        u, v = sx - ix, sz - iz

        def sample(column, row):
            return struct.unpack_from('<f', payload, 64 + (row * nx + column) * 4)[0]

        a, b, c, d = sample(ix, iz), sample(ix + 1, iz), sample(ix, iz + 1), sample(ix + 1, iz + 1)
        return a + v * (c - a) + u * (d - c) if v >= u else a + u * (b - a) + v * (d - b)

    return height, f"{int(document['_payload_hash']):016x}"


def CheckSnapshot(snapshot, fixture, expected_hash):
    if snapshot.get('scene_uri') != 'project://Scenes/Main.almap' or snapshot.get('scene_guid') != fixture['guids']['main'] or not snapshot.get('playing'):
        raise ValueError('Terrain telemetry changed the expected packaged scene or left ordinary Play')
    entities = {item['guid']: item for item in snapshot.get('entities', [])}
    terrain_entities = [entities.get(fixture['guids'][key]) for key in ('terrain_a', 'terrain_b')]
    if not all(terrain_entities):
        raise ValueError('Packaged Main is missing one of its two shared Terrain instances')
    results = []
    for item in terrain_entities:
        physics = item.get('terrain_collision', {})
        render_matches = [status for status in snapshot.get('terrain_render', []) if status.get('entity') == item['entity_id']]
        if len(render_matches) != 1:
            return None
        render = render_matches[0]
        for name, status in (('collision', physics), ('render', render)):
            if status.get('state') in ('failed', 'stale', 'unsupported'):
                raise ValueError(f"Terrain {item['name']} {name}: {status.get('state')} {status.get('error')}")
            if status.get('state') != 'ready':
                return None
            if status.get('asset_guid') != fixture['guids']['terrain'] or status.get('cpu_hash') != expected_hash:
                raise ValueError('Terrain telemetry reports the wrong canonical identity or CPU bytes')
        revision, epoch = int(physics.get('asset_revision', 0)), int(physics.get('instance_epoch', 0))
        if revision <= 0 or physics.get('applied_revision') != revision or epoch <= 0 or physics.get('applied_epoch') != epoch:
            raise ValueError('Collision claims ready without applying its requested revision/epoch')
        if physics.get('tiles') != 64 or not 0 <= float(physics.get('max_height_error', math.inf)) <= .009501:
            raise ValueError('Collision tile count or construction error differs from its actual fixture limits')
        if int(render.get('asset_revision', 0)) <= 0 or render.get('ready_revision') != render.get('asset_revision'):
            raise ValueError('Render claims ready with a different requested/ready revision')
        results.append({'entity': item['guid'], 'runtime_entity': item['entity_id'], 'collision': physics, 'render': render})
    visible = results[0]['render']
    if visible.get('recorded_revision') != visible.get('ready_revision') or int(visible.get('recorded_view', 0)) <= 0 or int(visible.get('patches', 0)) <= 0:
        return None
    return entities, results


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', required=True, type=Path)
    parser.add_argument('--fixture-manifest', required=True, type=Path)
    parser.add_argument('--verify-tool', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--desktop-module', action='append', default=[], type=Path)
    parser.add_argument('--unavailable-source-root', action='append', default=[], type=Path)
    parser.add_argument('--telemetry-timeout', type=float, default=60)
    args = parser.parse_args()
    if not 0 < args.telemetry_timeout <= 600:
        parser.error('--telemetry-timeout must be positive and at most 600 seconds')
    fixture = delivery.ReadJson(args.fixture_manifest)
    if fixture.get('passed') is not True:
        raise ValueError('Use a completed matching TerrainFixtureTool manifest')
    run = delivery.PlayerDeliveryRun(args.package, args.output, args.verify_tool, 'project://Scenes/Main.almap',
                                     unavailable_source_roots=args.unavailable_source_root, desktop_modules=args.desktop_module)
    passed = False
    try:
        run.PrepareRun()
        surface_height, expected_hash = CanonicalPayload(run, fixture['guids']['terrain'])
        run.record['terrain_scope'] = {'fixture_manifest': str(args.fixture_manifest.resolve()),
                                       'fixture_manifest_sha256': delivery.Fingerprint(args.fixture_manifest),
                                       'cpu_payload_hash': expected_hash, 'detailed_pixel_seam_picking': 'not_run',
                                       'native_gbv_error_analysis': 'not_run', 'fixed_step_injection': False,
                                       'capsule_check': 'conservative radius clearance and stable falling body; exact rotated-pose fit not tested here'}
        run.Start()
        run.WaitForPhase('loading', 30)
        run.WaitForPhase('init', 120)
        run.WaitForPhase('first-frame', 60)
        deadline = time.monotonic() + args.telemetry_timeout
        last_sequence = -1
        previous_positions = {}
        stable = 0
        samples = []
        while time.monotonic() < deadline:
            if run.process.poll() is not None:
                raise RuntimeError('Owned Player exited before Terrain readiness and falling-body checks')
            snapshot = run.Snapshot()
            sequence = int(snapshot.get('sequence', -1))
            if sequence <= last_sequence:
                time.sleep(.05)
                continue
            last_sequence = sequence
            delivery.SaveJson(run.output / 'terrain-telemetry' / f'snapshot-{sequence}.json', snapshot)
            checked = CheckSnapshot(snapshot, fixture, expected_hash)
            if checked is None:
                time.sleep(.05)
                continue
            entities, statuses = checked
            bodies = []
            landed = True
            for key, radius in (('sphere', 1.0), ('capsule', .7)):
                body = entities.get(fixture['guids'][key])
                if not body or len(body.get('position', [])) != 3 or not all(
                        isinstance(value, (int, float)) and math.isfinite(value) for value in body['position']):
                    raise ValueError('Falling body telemetry is missing or nonfinite')
                x, y, z = body['position']
                height = surface_height(x, z)
                if y < height + radius - .05:
                    raise ValueError(f'{key} penetrated canonical terrain beyond the contact tolerance')
                previous = previous_positions.get(key)
                landed = landed and y <= height + 4.0 and previous is not None and abs(y - previous[1]) <= .05
                previous_positions[key] = body['position']
                bodies.append({'name': key, 'guid': body['guid'], 'position': body['position'], 'surface_height': height})
            stable = stable + 1 if landed else 0
            samples.append({'sequence': sequence, 'application_frame': snapshot['application_frame'], 'engine_frame': snapshot['engine_frame'],
                            'terrain': statuses, 'bodies': bodies, 'settled_samples': stable})
            delivery.SaveJson(run.output / 'terrain-samples.json', samples)
            if stable >= 3:
                run.record['terrain_validation'] = {'passed': True, 'samples': samples, 'criteria':
                    'both instances ready on exact bytes/versions; visible Terrain recorded; normal gravity bodies above the conservative '
                    'canonical-height-plus-radius lower bound and stable over three fresh samples; no exact capsule pose-fit claim'}
                break
            time.sleep(.05)
        else:
            raise RuntimeError('Timed out waiting for real Terrain render/collision readiness and ordinary falling bodies')
        run.RequestCapture('terrain-ready', 60)
        run.Close(30)
        paths = [path for directory in (run.cwd, run.probe_directory) for pattern in ('*.log', 'FileAppender_log.txt') for path in directory.rglob(pattern)]
        errors = [{'file': str(path), 'line': line} for path in sorted(set(paths))
                  for line in path.read_text(encoding='utf-8-sig', errors='replace').splitlines() if '[ERROR]' in line or '[FATAL]' in line]
        run.record['native_log_errors'] = errors
        if errors:
            raise RuntimeError(f'Completed native Player logs contain {len(errors)} ERROR/FATAL records')
        passed = True
    except Exception as error:
        run.record['error'] = repr(error)
        run.record.setdefault('terrain_validation', {})['passed'] = False
    finally:
        try:
            run.Cleanup()
        except Exception as error:
            passed = False
            run.record['cleanup_error'] = repr(error)
        run.record['passed'] = passed
        if run._owns_output:
            delivery.SaveJson(run.output / 'result.json', run.record)
    print(json.dumps({'passed': passed, 'result': str(run.output / 'result.json'), 'error': run.record.get('error')}, ensure_ascii=False), flush=True)
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(Main())
