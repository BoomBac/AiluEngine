"""Static numeric preflight of a previously captured independent evaluated source; never opens Blender or assigns identities."""
import argparse
from collections import Counter
import json
from pathlib import Path

import numpy as np

from m4_texture_duplicates import HashFile


def MatrixFacts(rows):
    facts, invalid = [], []
    for row in rows:
        matrix = np.asarray(row.get('world_matrix'), dtype=np.float64)
        if matrix.shape != (4, 4) or not np.isfinite(matrix).all():
            invalid.append({'name': row.get('name'), 'prototype_key': row.get('prototype_key'), 'reason': 'missing/nonfinite matrix'})
            continue
        linear = matrix[:3, :3]
        determinant = float(np.linalg.det(linear))
        singular_values = np.linalg.svd(linear, compute_uv=False)
        facts.append({'name': row['name'], 'prototype_key': row.get('prototype_key'), 'persistent_id': row.get('persistent_id'),
            'determinant': determinant, 'abs_determinant': abs(determinant), 'min_singular_value': float(singular_values[-1]),
            'condition_number': float(singular_values[0] / singular_values[-1]) if singular_values[-1] else None})
    dets = np.asarray([row['abs_determinant'] for row in facts])
    return {'row_count': len(rows), 'finite_matrix_count': len(facts), 'invalid': invalid,
        'production_rejected_abs_det_lt_1e_12': [row for row in facts if row['abs_determinant'] < 1e-12],
        'abs_det_lt_1e_9_count': int(np.sum(dets < 1e-9)), 'abs_det_lt_1e_6_count': int(np.sum(dets < 1e-6)),
        'negative_determinant_count': sum(row['determinant'] < 0 for row in facts),
        'abs_det_min': float(dets.min()) if len(dets) else None, 'abs_det_max': float(dets.max()) if len(dets) else None,
        'abs_det_quantiles': dict(zip(('p0', 'p1', 'p50', 'p99', 'p100'), map(float, np.quantile(dets, (0, .01, .5, .99, 1))))) if len(dets) else {},
        'min_singular_value': min((row['min_singular_value'] for row in facts), default=None),
        'max_condition_number': max((row['condition_number'] for row in facts if row['condition_number'] is not None), default=None),
        'smallest_abs_determinants': sorted(facts, key=lambda row: row['abs_determinant'])[:16]}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--reference', type=Path, required=True)
    parser.add_argument('--audit', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        raise ValueError('Do not overwrite evidence')
    reference = json.loads(args.reference.read_text())
    audit = json.loads(args.audit.read_text())
    instances = reference['instances']
    counts = Counter(row['prototype_key'] for row in instances)
    prototypes, eligible, oversized = [], [], []
    for key, row in reference['prototypes'].items():
        shape = row['geometry']
        merged = shape['loop_vertices'] <= 200000 and shape['triangles'] <= 400000
        item = {'key': key, 'name': row['name'], 'instances': counts[key], 'loop_vertices': shape['loop_vertices'], 'triangles': shape['triangles'],
            'slot_count': len(shape['materials']), 'material_names': [item['name'] if item else '' for item in shape['materials']],
            'eligible_static_merge': merged, 'wire_bytes': shape['wire_bytes']}
        prototypes.append(item)
        (eligible if merged else oversized).append(key)
    eligible_rows = [row for row in instances if row['prototype_key'] in eligible]
    all_facts = MatrixFacts(instances)
    merge_facts = MatrixFacts(eligible_rows)
    direct = [row for row in reference['objects'] if row.get('geometry')]
    direct_facts = MatrixFacts(direct)
    identities, all_routes, baked_routes = set(), set(), set()
    for row in audit['objects']:
        for route in row['routes']:
            material = route['material']
            if not material:
                continue
            key = (row['identity_structural_key'], material) if route['bake'] else ('base', material)
            identities.add(key)
            all_routes.add((row['name'], material))
            if route['bake']:
                baked_routes.add(key)
    loop_total = sum(reference['prototypes'][row['prototype_key']]['geometry']['loop_vertices'] for row in eligible_rows)
    triangle_total = sum(reference['prototypes'][row['prototype_key']]['geometry']['triangles'] for row in eligible_rows)
    bad = merge_facts['invalid'] or merge_facts['production_rejected_abs_det_lt_1e_12']
    report = {'status': 'FAIL' if bad else 'PASS', 'scope': 'Frozen independent source transform/geometry preflight only; no FullSync or Engine acceptance',
        'reference': str(args.reference), 'reference_sha256': HashFile(args.reference), 'reference_original_status': reference['status'],
        'source_sha256': reference['source_sha256'], 'audit': str(args.audit), 'audit_sha256': HashFile(args.audit),
        'source_hash_matches_audit': reference['source_sha256'] == audit['source_sha256'],
        'reference_unsupported': reference['unsupported'], 'reference_missing_guid_count': len(reference['missing_source_guids']),
        'scene_objects': len(reference['objects']), 'direct_nonempty_geometry_objects': len(direct), 'scene_material_datablocks_audit': len(audit['materials']),
        'direct_source_material_routes': len(all_routes), 'direct_structural_material_identities_audit': len(identities),
        'direct_structural_baked_material_identities_audit': len(baked_routes), 'prototypes': prototypes,
        'all_instances': all_facts, 'eligible_merge_instances': merge_facts, 'direct_geometry_transforms': direct_facts,
        'normal_transform_budget': {'eligible_instances': len(eligible_rows), 'oversized_fallback_instances': len(instances) - len(eligible_rows),
            'eligible_total_loop_normal_transforms': loop_total, 'eligible_total_triangles': triangle_total,
            'max_chunk_loop_vertices': 200000, 'max_chunk_triangles': 400000, 'max_chunk_instances': 1024,
            'one_float64_normal_xyz_array_chunk_upper_bytes': 200000 * 3 * 8,
            'eligible_inverse_transpose_matrices': len(eligible_rows),
            'max_inverse_normal_matrix_spectral_norm': 1 / merge_facts['min_singular_value'] if merge_facts['min_singular_value'] else None,
            'encoded_payload_upper_excluding_submesh_headers': 76 + 200000 * 48 + 400000 * 12},
        'limits': ['Engine row-matrix source uses the transpose of the basis-converted world matrix. Determinants and singular values are invariant under this basis/transpose.',
            'Production static merge rejects abs(det)<1e-12 and uses float64 inverse transpose followed by normalization. Near-zero report thresholds are diagnostic, not relaxed production limits.',
            'Normal array estimate is one temporary only, not total peak process memory; other arrays and output coexist. No source normal vectors are serialized, so normals themselves are not independently checked here.',
            'Read-only estimate lacks producer GUID assignments. Audit structural material identities are source-name/data/slots/scale estimates; not a current exact published identity or warm-cache proof.',
            'Audit originally covers scene objects only. Nine evaluated collection/generated prototypes are independently covered by this reference; material analysis for external prototype sources is not present in scene-only audit.',
            'Exact merged grouping/chunk order needs actual assigned material/instance GUIDs and immutable encoded UV layout; limits remain bounds rather than an exact batch prediction.']}
    if not report['source_hash_matches_audit']:
        report['status'] = 'INCONCLUSIVE'
    args.output.write_text(json.dumps(report, indent=2, allow_nan=False), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ('all_instances', 'eligible_merge_instances', 'direct_geometry_transforms', 'limits')}))
    print(json.dumps({'all_instances': {key: value for key, value in all_facts.items() if key != 'smallest_abs_determinants'},
        'eligible_merge_instances': {key: value for key, value in merge_facts.items() if key != 'smallest_abs_determinants'}}))


if __name__ == '__main__':
    Main()
