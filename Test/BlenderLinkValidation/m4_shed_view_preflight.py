"""Match old representative camera labels to unique independently captured full-scene source names and geometry; never opens native apps."""
import argparse
import hashlib
import itertools
import json
import math
from pathlib import Path
import struct
import sys

import numpy as np

from m4_texture_duplicates import HashFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from prepare_blender_link_prefix import Records


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('reference', 'audit', 'plan', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        raise ValueError('Do not overwrite evidence')
    reference, audit, plan = [json.loads(path.read_text()) for path in (args.reference, args.audit, args.plan)]
    objects, checks = [], []
    def Check(name, wanted, actual):
        checks.append({'name': name, 'expected': wanted, 'actual': actual, 'pass': wanted == actual})
    Check('same_reference_audit_source_sha', reference['source_sha256'], audit['source_sha256'])
    old_wire = Path(plan['source_files']['packets']['path'])
    Check('old_plan_wire_sha', plan['source_files']['packets']['sha256'], HashFile(old_wire))
    old_meshes = {}
    wanted_guids = {row['guid'] for row in plan['objects']}
    for kind, _, payload in Records(old_wire):
        if kind == 20 and payload[:36].decode('ascii') in wanted_guids:
            count, submeshes = struct.unpack_from('<II', payload, 44)
            old_meshes[payload[:36].decode('ascii')] = {'loop_vertices': count,
                'positions_sha256': hashlib.sha256(payload[76:76 + count * 12]).hexdigest(), 'submeshes': submeshes}
    basis = np.asarray(((1, 0, 0), (0, 0, 1), (0, -1, 0)), dtype=np.float64)
    aspect = plan['reference_render_size'][0] / plan['reference_render_size'][1]
    for old in plan['objects']:
        name, label = old['name'], old['guid']
        found = [row for row in reference['objects'] if row['name'] == name]
        audited = [row for row in audit['objects'] if row['name'] == name]
        Check('unique_full_source_name:' + name, 1, len(found))
        Check('unique_audit_name:' + name, 1, len(audited))
        if len(found) != 1 or len(audited) != 1:
            continue
        current, source = found[0], audited[0]
        shape = current['geometry']
        matrix = np.asarray(current['world_matrix'], dtype=np.float64)
        local = np.asarray(source['bound_box'], dtype=np.float64) @ basis.T
        local_bounds = np.concatenate((local.min(axis=0), local.max(axis=0)))
        world = np.column_stack((local, np.ones(8))) @ matrix
        bounds = np.concatenate((world[:, :3].min(axis=0), world[:, :3].max(axis=0)))
        matrix_error = float(np.max(np.abs(matrix - old['world_matrix'])))
        local_error = float(np.max(np.abs(local_bounds - old['local_bounds'])))
        world_error = float(np.max(np.abs(bounds - old['world_bounds'])))
        Check('matrix_max_abs_le_1e_6:' + name, True, matrix_error <= 1e-6)
        Check('local_bounds_max_abs_le_1e_7:' + name, True, local_error <= 1e-7)
        Check('world_bounds_max_abs_le_1e_6:' + name, True, world_error <= 1e-6)
        Check('source_is_direct_mesh:' + name, 'MESH', current['source_type'])
        Check('source_visible:' + name, True, current['visible'])
        Check('old_wire_full_source_position_sha:' + name, old_meshes[label]['positions_sha256'], shape['positions_sha256'])
        Check('old_wire_full_source_loop_count:' + name, old_meshes[label]['loop_vertices'], shape['loop_vertices'])
        view = plan['views'][label]
        camera = view['camera']
        yaw, pitch = map(math.radians, (camera['yaw_degrees'], camera['pitch_degrees']))
        forward = np.asarray((math.sin(yaw) * math.cos(pitch), -math.sin(pitch), math.cos(yaw) * math.cos(pitch)))
        right = np.asarray((math.cos(yaw), 0, -math.sin(yaw)))
        up = np.cross(forward, right)
        world_corners = np.asarray(list(itertools.product(*zip(bounds[:3], bounds[3:]))))
        relative = world_corners - camera['position']
        x, y, z = relative @ right, relative @ up, relative @ forward
        tangent = math.tan(math.radians(camera['fov_degrees']) * .5)
        projected = np.column_stack((x / (z * tangent * aspect), y / (z * tangent)))
        ndc_bounds = np.concatenate((projected.min(axis=0), projected.max(axis=0)))
        ndc_error = float(np.max(np.abs(ndc_bounds - view['planned_ndc_bounds'])))
        Check('planned_closeup_ndc_bounds_max_abs_le_1e_5:' + name, True, ndc_error <= 1e-5)
        Check('source_bounds_in_front_and_beyond_near:' + name, True, bool(np.all(z > view['reference_near_clip'])))
        Check('source_bounds_inside_closeup_frustum:' + name, True, bool(np.all(np.abs(projected) < 1)))
        objects.append({'name': name, 'old_plan_label_only': label, 'actual_full_source_guid': current['guid'] or None,
            'source_geometry_positions_sha256': shape['positions_sha256'], 'loop_vertices': shape['loop_vertices'], 'triangles': shape['triangles'],
            'material_names': [row['name'] if row else '' for row in shape['materials']],
            'world_matrix_max_error': matrix_error, 'local_bounds_max_error': local_error, 'world_bounds_max_error': world_error,
            'full_source_world_bounds': bounds.tolist(), 'source04_matrix_world': source['matrix_world'],
            'camera': camera, 'source_ndc_bounds': ndc_bounds.tolist(), 'planned_ndc_max_error': ndc_error,
            'minimum_depth': float(z.min()), 'audit_material_routes': source['routes']})
    report = {'status': 'PASS' if all(row['pass'] for row in checks) else 'FAIL',
        'scope': 'Static representative camera/source association and framing only, not full-scene visibility or rendering acceptance',
        'reference_sha256': HashFile(args.reference), 'audit_sha256': HashFile(args.audit), 'plan_sha256': HashFile(args.plan),
        'source_sha256': reference['source_sha256'], 'objects': objects, 'checks': checks, 'failures': [row for row in checks if not row['pass']],
        'offline_missing_transient_effect': {'status': 'INCONCLUSIVE',
            'reason': 'Targets are ordinary direct source meshes, but this static local-framing test does not establish actual reopened Engine bindings, '
                'full-scene occlusion, or transient scatter/tree contributions to shadows, GI, reflections, emission or background. '
                'Missing transient geometry can change closeup final lighting even if the camera still targets the same durable source object.'},
        'identity_contract': 'Old plan GUID keys are output labels only. Source names are unique associations in this frozen reference; '
            'actual current FullSync GUIDs must come from its successful independent reference/Engine snapshot.',
        'limits': ['No original plan or production state changed. No Blender/Editor/build was started.',
            'Source04 bound boxes are independently evaluated bpy geometry; source loop positions match the complete old wire SHA.',
            'A source AABB within the camera frustum does not prove that full-scene pixels belong to that object; actual GBuffer/depth/identity coverage remains necessary.']}
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ('checks', 'limits')}))


if __name__ == '__main__':
    Main()
