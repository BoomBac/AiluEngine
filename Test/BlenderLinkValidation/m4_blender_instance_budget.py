"""Native production FullSync: oversized prototypes retain instancing while eligible instances keep bounded static merging."""
import hashlib
import json
import os
from pathlib import Path
import sys

import bpy
import numpy as np
from mathutils import Matrix, Quaternion, Vector

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / 'Tools/Blender'))
sys.path.insert(0, str(Path(__file__).resolve().parent))
from ailu_live_link import diagnostics, material_bake, mesh_sync, object_sync, protocol
from m4_blender_bake_cache import Recorder
from m4_shed_reference import Capture, Guid
import runner


class Wire(Recorder):
    def __init__(self):
        super().__init__()
        self.payloads, self.batches = {}, []
    def send(self, kind, payload=b''):
        super().send(kind, payload)
        if kind in (protocol.MESH_UPSERT, protocol.MESH_PROTOTYPE_UPSERT, protocol.MESH_STATIC_BATCH_UPSERT):
            self.payloads[payload[:36].decode('ascii')] = (kind, payload)
        return True
    def send_json(self, kind, value):
        super().send_json(kind, value)
        if kind == protocol.INSTANCE_BATCH_UPSERT:
            self.batches.append(json.loads(json.dumps(value)))
        return True


def Main():
    output = Path(sys.argv[sys.argv.index('--') + 1]).resolve()
    if output.exists() or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('Requires fresh task artifact directory')
    runner.acquire_run_lock(output)
    if any(row['Id'] != os.getpid() for row in runner.active_interactive_processes()):
        raise RuntimeError('Other Blender/Editor active')
    output.mkdir(parents=True)
    mesh_sync._session_temp_dir = str(output / 'cache')
    Path(mesh_sync._session_temp_dir).mkdir()
    os.environ['AILU_BLENDER_DIAGNOSTICS_DIR'] = str(output / 'diagnostics')
    os.environ['AILU_BLENDER_BAKE_PNG_PROCESS'] = '0'
    before = (object_sync.kStaticMergeInstanceThreshold, mesh_sync.kStaticMergeMaxVertices, mesh_sync.kStaticMergeMaxTriangles)
    report = {'status': 'FAIL', 'checks': [], 'cases': [], 'scope': __doc__, 'pid': os.getpid()}
    def Check(name, value):
        report['checks'].append({'name': name, 'pass': bool(value)})
        if not value:
            raise AssertionError(name)
    try:
        bpy.ops.object.select_all(action='SELECT')
        bpy.ops.object.delete(use_global=False)
        bpy.context.scene.world = None
        collection = bpy.data.collections.new('BudgetPrototypes')
        prototypes = []
        for index in range(2):
            (bpy.ops.mesh.primitive_cube_add if index == 0 else bpy.ops.mesh.primitive_plane_add)()
            obj = bpy.context.object
            obj.name = 'OversizedCube' if index == 0 else 'MergePlane'
            obj.location = (0, index + 1, 0)
            material = bpy.data.materials.new(obj.name + 'Material')
            material.diffuse_color = (1, 0, 0, 1) if index == 0 else (0, 1, 0, 1)
            obj.data.materials.append(material)
            for owner in list(obj.users_collection):
                owner.objects.unlink(obj)
            collection.objects.link(obj)
            prototypes.append(obj)
        instancers = []
        for index in range(6):
            obj = bpy.data.objects.new('BudgetInstance' + str(index), None)
            obj.instance_type, obj.instance_collection = 'COLLECTION', collection
            obj.location = (index * 3, index * 0.1, 0)
            obj.rotation_euler.z = index * 0.17
            obj.scale = (1 + index * 0.03,) * 3
            bpy.context.scene.collection.objects.link(obj)
            instancers.append(obj)
        object_sync.kStaticMergeInstanceThreshold = 4
        mesh_sync.kStaticMergeMaxVertices = 12
        mesh_sync.kStaticMergeMaxTriangles = 100
        signatures = []
        for trial in range(2):
            link = Wire()
            object_sync.full_sync(bpy.context, link)
            reference_path = output / ('source_' + str(trial) + '.json')
            Capture(reference_path)
            reference = json.loads(reference_path.read_text(encoding='utf-8'))
            Check(f'{trial}_source_complete', reference['status'] == 'CAPTURED' and len(reference['instances']) == 12)
            Check(f'{trial}_begin_end', link.messages.count(protocol.FULL_SYNC_BEGIN) == 1 and link.messages.count(protocol.FULL_SYNC_END) == 1)
            cube_guid = Guid(prototypes[0])
            cube_shape = reference['prototypes'][cube_guid]['geometry']
            cube_instances = [row for row in reference['instances'] if row['prototype_key'] == cube_guid]
            regular = [row for batch in link.batches if batch['prototype_guid'] == cube_guid for row in batch['instances']]
            Check(f'{trial}_oversized_regular_identity', {row['guid'] for row in regular} == {row['guid'] for row in cube_instances})
            Check(f'{trial}_one_oversized_prototype', cube_guid in link.payloads and link.payloads[cube_guid][0] == protocol.MESH_PROTOTYPE_UPSERT)
            expected = {row['guid']: row for row in cube_instances}
            for value in regular:
                rotation = value['rotation']
                matrix = Matrix.LocRotScale(Vector(value['position']), Quaternion((rotation[3], *rotation[:3])), Vector(value['scale']))
                Check(f'{trial}_{value["guid"]}_world', np.max(np.abs(np.asarray(matrix.transposed()) - expected[value['guid']]['world_matrix'])) <= 1e-5)
                Check(f'{trial}_{value["guid"]}_material', value['material_guids'] == [item['source_guid'] if item else '' for item in cube_shape['materials']])
            merged = [(guid, payload) for guid, (kind, payload) in link.payloads.items() if kind == protocol.MESH_STATIC_BATCH_UPSERT]
            Check(f'{trial}_eligible_still_merges', len(merged) == 2 and sum(mesh_sync.EncodedMeshCounts(payload)[0] for _, payload in merged) == 24)
            plane_instances = [row for row in reference['instances'] if row['prototype_key'] != cube_guid]
            plane_shape = reference['prototypes'][plane_instances[0]['prototype_key']]['geometry']
            actual_positions = np.concatenate([np.frombuffer(payload, dtype='<f4', offset=76, count=mesh_sync.EncodedMeshCounts(payload)[0] * 3).reshape(-1, 3)
                                               for _, payload in merged])
            local = np.asarray(plane_shape['blender_loop_positions'], dtype=np.float64)
            local = np.column_stack((local[:, 0], local[:, 2], -local[:, 1]))
            expected_positions = np.concatenate([local @ np.asarray(row['world_matrix'])[:3, :3] + np.asarray(row['world_matrix'])[3, :3]
                                                 for row in plane_instances])
            ordered = lambda values: values[np.lexsort((values[:, 2], values[:, 1], values[:, 0]))]
            Check(f'{trial}_merged_world_positions', np.max(np.abs(ordered(actual_positions) - ordered(expected_positions))) <= 1e-5)
            rendered = [row for batch in link.batches for row in batch['instances']]
            Check(f'{trial}_no_double_publish', len(rendered) == 8 and len({row['guid'] for row in rendered}) == 8 and
                  not {row['guid'] for row in plane_instances} & {row['guid'] for row in rendered})
            signatures.append({guid: hashlib.sha256(payload[44:]).hexdigest() for guid, (_, payload) in link.payloads.items()})
            report['cases'].append({'trial': trial, 'geometry_signatures': signatures[-1], 'counters': link.counters,
                                    'source_instances': 12, 'regular_instances': len(regular), 'merged_batches': len(merged)})
        Check('cold_warm_geometry_identical', signatures[0] == signatures[1])
        instancers[0].scale = (0, 0, 0)
        failed = Wire()
        try:
            object_sync.full_sync(bpy.context, failed)
            Check('singular_merge_fails', False)
        except ValueError:
            Check('singular_merge_fails', True)
        Check('genuine_failure_has_no_end', protocol.FULL_SYNC_END not in failed.messages and not failed.connected)
        report['status'] = 'PASS'
    finally:
        object_sync.kStaticMergeInstanceThreshold, mesh_sync.kStaticMergeMaxVertices, mesh_sync.kStaticMergeMaxTriangles = before
        material_bake.invalidate()
        report['cleanup'] = {'defaults_restored': before == (object_sync.kStaticMergeInstanceThreshold, mesh_sync.kStaticMergeMaxVertices,
                                                            mesh_sync.kStaticMergeMaxTriangles), 'source_saved': False, 'preferences_saved': False}
        (output / 'report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        runner.release_run_lock()
    print(json.dumps({'status': report['status'], 'checks': len(report['checks']), 'report': str(output / 'report.json')}))


if __name__ == '__main__':
    Main()
