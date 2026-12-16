"""Focused native Full Sync staging and explicit asset save validation.

Run on Windows after building Debug. All scene inputs are generated under a fresh F: directory.
The existing validation runner owns the lock, Editor process, RPC observer and restoration helpers.
"""
import argparse
import json
import os
from pathlib import Path
import socket
import struct
import sys
import time
import uuid
import zlib

import runner as lifecycle
sys.path.insert(0, str(lifecycle.ROOT / 'Test'))
import BlenderLinkPerformance as performance
from m3_native_failures import ReadJson, Write


def Json(value):
    return json.dumps(value, separators=(',', ':')).encode('utf-8')


def Fixture(output):
    """Create one actual PNG and a valid three-vertex wire mesh without Blender startup."""
    namespace = uuid.uuid4()
    ids = {name: str(uuid.uuid5(namespace, name)) for name in ('scene', 'object', 'material', 'light', 'camera')}
    source = output / 'source.png'

    def Chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)

    source.write_bytes(b'\x89PNG\r\n\x1a\n' + Chunk(b'IHDR', struct.pack('>IIBBBBB', 2, 2, 8, 6, 0, 0, 0))
                       + Chunk(b'IDAT', zlib.compress((b'\0' + bytes([180, 90, 30, 255]) * 2) * 2)) + Chunk(b'IEND', b''))
    obj = {'guid': ids['object'], 'name': 'Staged Sync Triangle', 'parent_guid': '', 'object_type': 'MESH',
           'position': [1.0, 0.0, 0.0], 'rotation': [0.0, 0.0, 0.0, 1.0], 'scale': [1.0, 1.0, 1.0],
           'visible': True, 'material_guids': [ids['material']]}
    material = {'material_guid': ids['material'], 'name': 'Staged Sync Material', 'base_color': [1.0, 1.0, 1.0, 1.0],
                'roughness': 0.5, 'metallic': 0.0, 'base_color_path': str(source), 'normal_path': '',
                'emission_path': '', 'roughness_path': '', 'metallic_path': '', 'emission': [0.0, 0.0, 0.0]}
    positions = [(0., 0., 0.), (1., 0., 0.), (0., 1., 0.)]
    streams = (positions, [(0., 0., 1.)] * 3, [(1., 0., 0., 1.)] * 3, [(0., 0.), (1., 0.), (0., 1.)])
    mesh = ids['object'].encode('ascii') + struct.pack('<QII6f', 1, 3, 1, 0., 0., 0., 1., 1., 0.)
    mesh += b''.join(struct.pack('<' + 'f' * len(row), *row) for stream in streams for row in stream)
    mesh += struct.pack('<IIIII', 0, 3, 0, 1, 2)
    return ids, source, obj, material, mesh


def Run(project, output, port, editor_pid, diagnostics, timeout=90, env=None):
    """Run inside an owned validation Editor, with the same machine lock as the existing runner."""
    project, output, diagnostics = (Path(path).resolve() for path in (project, output, diagnostics))
    if project.is_file():
        project = project.parent
    if lifecycle.RUN_LOCK is None or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()) or output.exists():
        raise ValueError('A held validation lock and fresh F: output are required')
    if not project.is_relative_to(output.parent) or not diagnostics.is_relative_to(output.parent):
        raise ValueError('Project and diagnostics must belong to the same owned run directory')
    if ReadJson(project / '.ailu/editor_session.json').get('pid') != editor_pid:
        raise ValueError('Editor PID does not match the owned project')
    output.mkdir(parents=True)
    report = {'status': 'FAIL', 'checks': [], 'receipts': [], 'scope': 'Native wire replay and Editor RPC; no Blender UI or GPU readback.'}
    peer = observer = log = None
    sequence = 1
    command_index = 0
    owner_env = dict(os.environ if env is None else env)

    def Check(name, condition, **details):
        report['checks'].append({'name': name, 'pass': bool(condition), **details})
        if not condition:
            raise AssertionError(name)

    def Wait(predicate, label):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            result = predicate()
            if result:
                return result
            if observer is not None and observer.poll() is not None:
                raise RuntimeError('Observer exited while waiting for ' + label)
            time.sleep(.05)
        raise TimeoutError(label)

    def Observe(op='snapshot'):
        nonlocal command_index
        command_index += 1
        token = f'{command_index:03d}_{op}'
        Write(output / 'observer_command.json', {'token': token, 'op': op})
        ack = Wait(lambda: ReadJson(output / ('observer_ack_' + token + '.json')), 'observer ' + token)
        if ack.get('token') != token or ack.get('status') != 'PASS':
            raise RuntimeError('Observer rejected command: ' + json.dumps(ack))
        if op == 'snapshot':
            # M4 inspects meshes. Capture the remaining entities at the same checkpoint for hierarchy and world checks.
            ack['actual']['other_inspections'] = [
                Rpc('scene.inspect_entity', {'entity_guid': item['entity_guid'], 'include_components': True,
                    'components': [{'type': 'Ailu.ECS.EnvironmentComponent',
                                    'property_paths': ['_source', '_texture', '_background_texture', '_intensity',
                                                       '_rotation', '_render_sky', '_enable_ibl']}]})
                for item in ack['actual']['queried_entities']
                if not any('StaticMeshComponent' in name for name in item['component_types'])]
        Write(output / ('snapshot_' + token + '.json'), ack['actual'])
        return ack['actual']

    def Send(kind, value):
        nonlocal sequence
        payload = value if isinstance(value, bytes) else Json(value)
        sequence += 1
        peer.sendall(performance.HEADER.pack(0x4B4C4C41, 1, kind, len(payload), sequence) + payload)

    def Connect():
        nonlocal peer, sequence
        deadline = time.monotonic() + min(timeout, 20)
        while time.monotonic() < deadline:
            try:
                peer = socket.create_connection(('127.0.0.1', int(port)), timeout=5)
                peer.settimeout(timeout)
                sequence = 0
                Send(1, {'client': 'BlenderLinkStagedSync', 'features': performance.FEATURES})
                header = performance.HEADER.unpack(performance.receive_exact(peer, performance.HEADER.size))
                reply = json.loads(performance.receive_exact(peer, header[3]))
                if header[:3] == (0x4B4C4C41, 1, 2) and reply.get('accepted'):
                    return
            except (OSError, ConnectionError):
                pass
            if peer:
                peer.close()
                peer = None
            time.sleep(.1)
        raise TimeoutError('Owned Editor did not accept replay peer')

    def Receipt(run_id, complete):
        def Current():
            value = ReadJson(diagnostics / run_id / 'engine_summary.json')
            if not value or value.get('run_id') != run_id or value.get('host_pid') != editor_pid:
                return None
            if value.get('apply_failure_observed') or value.get('status') == 'failed':
                raise RuntimeError('Engine Apply failed: ' + json.dumps(value))
            if complete:
                return value if value.get('status') == 'completed' and value.get('boundaries', {}).get('end_applied') else None
            return value if value.get('current_sequence', 0) >= sequence and value.get('boundaries', {}).get('begin_applied') \
                and not value['boundaries'].get('end_applied') else None
        return Wait(Current, 'applied End' if complete else 'applied prefix')

    def Rpc(method, arguments=None):
        # Use the existing RPC client. This child only makes a single requested call.
        client = (lifecycle.ROOT / 'Test/TaaEditorAcceptanceClient.mjs').as_uri()
        script = """
import fs from 'node:fs';
import path from 'node:path';
const [project, output, pid, method, argumentsJson] = process.argv.slice(1);
if (JSON.parse(fs.readFileSync(path.join(project, '.ailu/editor_session.json'), 'utf8')).pid !== Number(pid)) throw Error('Editor PID mismatch');
process.argv = [process.execPath, 'rpc', project, output];
const {Rpc} = await import(CLIENT);
let result;
if (method === '__save_and_check__') {
  const accepted = await Rpc('blender_link.save_assets');
  let observed = null, rejection = null;
  for (let i = 0; i < 10; ++i) {
    const status = await Rpc('blender_link.status');
    if (!status.saving) break;
    observed = status;
    try { rejection = {unexpected_result: await Rpc('blender_link.save_assets')}; }
    catch (error) { rejection = {error: String(error)}; }
    break;
  }
  result = {accepted, observed, rejection};
} else {
  result = await Rpc(method, JSON.parse(argumentsJson));
}
fs.writeFileSync(path.join(output, 'rpc_result.json'), JSON.stringify(result));
""".replace('CLIENT', json.dumps(client))
        result_path = output / 'rpc_result.json'
        result_path.unlink(missing_ok=True)
        with (output / 'rpc.log').open('ab') as rpc_log:
            process = lifecycle.start_hidden(['node', '--input-type=module', '-e', script, str(project), str(output),
                                              str(editor_pid), method, json.dumps(arguments or {})], lifecycle.ROOT, rpc_log, owner_env)
            try:
                process.wait(timeout=timeout)
            finally:
                lifecycle.stop_owned(process)
        if process.returncode or not result_path.is_file():
            raise RuntimeError('RPC failed for ' + method)
        return ReadJson(result_path)

    def Disk():
        files = [project / 'Library/AssetDatabase.json']
        scope = project / 'Assets/BlenderLiveLink'
        if scope.exists():
            files.extend(path for path in scope.rglob('*') if path.is_file())
        return {str(path.relative_to(project)): lifecycle.sha256(path) for path in files if path.is_file()}

    def Signature(snapshot):
        entities = sorted((item['entity_guid'], item['name'], tuple(sorted(item['component_types'])))
                          for item in snapshot['queried_entities'])
        meshes = []
        for item in snapshot['inspections']:
            data = item.get('mesh_data') or {}
            meshes.append((item['entity_guid'], item.get('parent_guid'), item.get('visible'), item.get('world_transform'),
                           data.get('mesh_guid'), data.get('vertices'), data.get('normals'), data.get('tangents'),
                           data.get('uv0'), data.get('submeshes'), data.get('material_slots')))
        others = sorted((item['entity_guid'], item.get('parent_guid'), item.get('visible'), item.get('world_transform'),
                         item.get('components')) for item in snapshot['other_inspections'])
        return entities, sorted(meshes, key=lambda row: row[0]), others

    def Sync(label, x, end=True):
        run_id = str(uuid.uuid4())
        Send(10, {'session_guid': ids['scene'], 'run_id': run_id, 'mode': 'staged_' + label, 'sync_mode': 'preview'})
        Send(12, dict(obj, position=[x, 0., 0.]))
        for kind, name, position in (('LIGHT', 'light', [0., 2., 0.]), ('CAMERA', 'camera', [0., 0., 3.])):
            Send(12, dict(obj, guid=ids[name], name='Staged Sync ' + name, object_type=kind, position=position, material_guids=[]))
        Send(21, material)
        Send(20, mesh)
        Send(22, {'guid': ids['light'], 'type': 'POINT', 'color': [1., 0.5, 0.25], 'energy': 100., 'radius': 0.05})
        Send(23, {'guid': ids['camera'], 'type': 'PERSP', 'fov_y_degrees': 60., 'aspect': 1.5,
                  'near_clip': 0.1, 'far_clip': 100.})
        Send(25, {'view_transform': 'Standard', 'display_device': 'sRGB', 'look': 'None', 'exposure_ev': 0., 'gamma': 1.})
        Send(26, {'enabled': True, 'revision': 'staged_fixture_world', 'lighting_path': str(source), 'background_path': str(source)})
        prefix = Receipt(run_id, False)
        actual = Observe()
        if end:
            Send(11, {})
            receipt = Receipt(run_id, True)
            report['receipts'].append({'label': label, 'prefix': prefix, 'end': receipt})
        else:
            report['receipts'].append({'label': label, 'prefix': prefix})
        return actual

    try:
        ids, source, obj, material, mesh = Fixture(output)
        source_hash = lifecycle.sha256(source)
        log = (output / 'observer.log').open('wb')
        observer = lifecycle.start_hidden(['node', str(Path(__file__).with_name('m4_native_reuse.mjs')),
                                           str(project), str(output), str(editor_pid)], lifecycle.ROOT, log, owner_env)
        Wait(lambda: ReadJson(output / 'observer_ready.json'), 'observer startup')
        Connect()
        initial = Observe()
        initial_disk = Disk()
        prefix = Sync('initial', 1.)
        initial_receipt = report['receipts'][-1]
        prefix_rebuilds = initial_receipt['prefix'].get('counters', {}).get('scene.gpu_scene_rebuilds', 0)
        end_rebuilds = initial_receipt['end'].get('counters', {}).get('scene.gpu_scene_rebuilds', 0)
        Check('initial_prefix_no_gpu_scene_rebuild', prefix_rebuilds == 0, rebuilds=prefix_rebuilds)
        Check('initial_end_at_most_one_gpu_scene_rebuild', end_rebuilds <= 1, rebuilds=end_rebuilds)
        Check('initial_prefix_keeps_active_scene', Signature(prefix) == Signature(initial))
        Check('initial_prefix_no_asset_writes', Disk() == initial_disk)
        committed = Observe()
        rows = [item for item in committed['inspections'] if item['entity_guid'] == ids['object']]
        Check('end_publishes_triangle', len(rows) == 1 and rows[0]['mesh_data']['triangle_count'] == 1
              and rows[0]['mesh_data']['material_slots'][0].get('is_fallback') is False)
        entities = {item['entity_guid']: item for item in committed['queried_entities']}
        root = next(item for item in entities.values() if item['name'] == '__BlenderLiveLink_' + ids['scene'][:8])
        Check('end_publishes_light_camera_settings_world',
              'Ailu.ECS.LightComponent' in entities[ids['light']]['component_types']
              and 'Ailu.ECS.CCamera' in entities[ids['camera']]['component_types']
              and any('PostprocessVolumeComponent' in name for name in root['component_types'])
              and any('EnvironmentComponent' in name for name in root['component_types']))
        Check('completed_sync_no_asset_writes', Disk() == initial_disk)
        status = Rpc('blender_link.status')
        Check('pending_assets_after_sync', status['pending_assets'] > 0 and status['can_save_assets'])
        baseline = Signature(committed)

        prefix = Sync('aborted', 7., end=False)
        Check('changed_prefix_keeps_active_scene', Signature(prefix) == baseline)
        Check('pending_count_unchanged_during_staging', Rpc('blender_link.status')['pending_assets'] == status['pending_assets'])
        peer.close()
        peer = None
        # A new handshake establishes that the old connection has retired.
        Connect()
        Check('disconnect_keeps_committed_scene', Signature(Observe()) == baseline)
        Check('disconnect_no_asset_writes', Disk() == initial_disk)
        Check('disconnect_keeps_only_committed_pending_count', Rpc('blender_link.status')['pending_assets'] == status['pending_assets'])
        prefix = Sync('changed', 7.)
        Check('replacement_prefix_keeps_active_scene', Signature(prefix) == baseline)
        changed = Observe()
        changed_rows = [item for item in changed['inspections'] if item['entity_guid'] == ids['object']]
        Check('completed_replacement_keeps_guid_and_changes_pose', len(changed_rows) == 1
              and changed_rows[0]['world_transform']['position'][0] == 7.0)
        Check('replacement_no_asset_writes', Disk() == initial_disk)
        Send(12, dict(obj, position=[9., 0., 0.]))

        def IncrementalApplied():
            snapshot = Observe()
            return snapshot if any(item['entity_guid'] == ids['object']
                and item['world_transform']['position'][0] == 9.0 for item in snapshot['inspections']) else None

        changed = Wait(IncrementalApplied, 'incremental transform applied')
        changed_rows = [item for item in changed['inspections'] if item['entity_guid'] == ids['object']]
        Check('incremental_keeps_guid_without_save', len(changed_rows) == 1 and Disk() == initial_disk)
        before_save = Rpc('blender_link.status')
        Check('save_available', before_save['can_save_assets'] and before_save['pending_assets'] > 0)
        save_check = Rpc('__save_and_check__')
        report['save_accepted'] = save_check['accepted']
        Check('save_request_accepted', save_check['accepted'].get('accepted') is True)
        if save_check['observed'] is not None:
            Check('save_excludes_second_request', save_check['observed']['can_save_assets'] is False
                  and 'error' in (save_check['rejection'] or {})
                  and ('busy' in save_check['rejection']['error'].lower()
                       or 'finish' in save_check['rejection']['error'].lower()), evidence=save_check)
        else:
            report['save_mutex_observation'] = 'INCONCLUSIVE: all small assets saved before the next status response'

        def Saved():
            status = Rpc('blender_link.status')
            if status.get('save_error'):
                raise RuntimeError(status['save_error'])
            return status if not status['saving'] and status['pending_assets'] == 0 else None
        report['save_status'] = Wait(Saved, 'explicit save completion')
        index = ReadJson(project / 'Library/AssetDatabase.json')
        mesh_guid = changed_rows[0]['mesh_data']['mesh_guid']
        material_guid = changed_rows[0]['mesh_data']['material_slots'][0]['asset_guid']
        records = {row['guid']: row for row in index['assets']}
        Check('saved_mesh_and_material_keep_guids', mesh_guid in records and material_guid in records)
        documents = {}
        for guid, row in records.items():
            if not row['path'].startswith('project://BlenderLiveLink/'):
                continue
            path = project / 'Assets' / row['path'][len('project://'):]
            document = ReadJson(path)
            Check('saved_document_' + guid, document is not None and document['_header']['_guid'] == guid)
            documents[guid] = document
        Check('saved_resource_documents', mesh_guid in documents and material_guid in documents and len(documents) >= 3)
        copied_sources = [path for path in (project / 'Assets/BlenderLiveLink').rglob('*')
                          if path.is_file() and path.suffix.lower() == '.png']
        Check('saved_texture_source_matches', any(lifecycle.sha256(path) == source_hash for path in copied_sources))
        Check('save_preserves_live_bindings', Signature(Observe()) == Signature(changed))
        Check('source_unchanged', lifecycle.sha256(source) == source_hash)
        report['status'] = 'PASS'
    except Exception as error:
        report['error'] = f'{type(error).__name__}: {error}'
    finally:
        cleanup = []
        if peer is not None:
            peer.close()
        if observer is not None and observer.poll() is None:
            try:
                Observe('exit')
                observer.wait(timeout=10)
            except Exception as error:
                cleanup.append(str(error))
            lifecycle.stop_owned(observer)
        if log is not None:
            log.close()
        report['cleanup_errors'] = cleanup
        if cleanup:
            report['status'] = 'FAIL'
        Write(output / 'staged_sync_native.json', report)
    return report


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True, help='Fresh directory under F:/AiluEngine/TestArtifacts')
    parser.add_argument('--editor', type=Path, default=Path('F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe'))
    parser.add_argument('--timeout', type=int, default=120)
    args = parser.parse_args()
    output, editor = args.output.resolve(), args.editor.resolve()
    if output.exists() or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        parser.error('A fresh F: artifact directory is required')
    if not editor.is_file() or args.timeout < 1:
        parser.error('An existing Editor and positive timeout are required')
    lifecycle.acquire_run_lock(output)
    editor_process = log = None
    snapshots = {}
    summary = {'status': 'FAIL', 'editor': str(editor), 'owned_pids': [], 'restoration': []}
    try:
        lifecycle.reject_existing_interactive_processes()
        output.mkdir(parents=True)
        snapshots = {path: (path.exists(), path.read_bytes() if path.is_file() else None)
                     for path in lifecycle.shared_state_paths(editor)}
        template_hash = lifecycle.sha256(lifecycle.DEFAULT_TEMPLATE)
        summary['template_sha256'] = template_hash
        summary['binary_sha256'] = {str(path): lifecycle.sha256(path) for path in
            (editor, editor.parent / 'Engine_d.dll', lifecycle.ROOT / 'Plugins/BlenderLiveLink/bin/debug/AiluBlenderLiveLink.dll')}
        project = performance.create_project(lifecycle.DEFAULT_TEMPLATE, output / 'project')
        temporary = output / 'tmp'
        temporary.mkdir()
        state = output / 'editor-state'
        state.mkdir()
        diagnostics = output / 'diagnostics'
        port = lifecycle.find_free_port()
        env = dict(os.environ, TEMP=str(temporary), TMP=str(temporary), PYTHONDONTWRITEBYTECODE='1',
                   AILU_BLENDER_LIVE_LINK_PORT=str(port), AILU_BLENDER_DIAGNOSTICS_DIR=str(diagnostics),
                   AILU_BLENDER_DIAGNOSTICS='1')
        log = (output / 'editor_stdout.log').open('wb')
        editor_process = lifecycle.start_hidden([str(editor), str(project), '--editor-user-dir', str(state),
            '--automation-grant=safe_write,external_effect'], lifecycle.ROOT, log, env)
        summary['owned_pids'].append(editor_process.pid)
        log_path = state / 'FileAppender_log.txt'
        lifecycle.wait_for(lambda: log_path.is_file() and f'Server listening on 127.0.0.1:{port}' in
            log_path.read_text(encoding='utf-8', errors='replace'), args.timeout, 'owned Editor listener', {'Editor': editor_process})
        lifecycle.wait_for(lambda: lifecycle.has_editor_session(project.parent, editor_process.pid),
            args.timeout, 'owned Editor automation session', {'Editor': editor_process})
        result = Run(project, output / 'checks', port, editor_process.pid, diagnostics, args.timeout, env)
        summary['status'] = result['status']
        summary['result'] = str(output / 'checks/staged_sync_native.json')
        summary['template_unchanged'] = lifecycle.sha256(lifecycle.DEFAULT_TEMPLATE) == template_hash
    except Exception as error:
        summary['error'] = f'{type(error).__name__}: {error}'
    finally:
        cleanup_errors = []
        try:
            lifecycle.close_owned_editor(editor_process)
        except Exception as error:
            cleanup_errors.append(str(error))
        if log is not None:
            log.close()
        try:
            external = lifecycle.active_interactive_processes()
            conflict = any(item['Id'] not in summary['owned_pids'] for item in external)
        except Exception as error:
            conflict = True
            cleanup_errors.append(str(error))
        for path, (existed, content) in snapshots.items():
            try:
                if conflict:
                    raise RuntimeError('External Editor or Blender detected, shared state preserved')
                if existed:
                    if not path.exists() or path.read_bytes() != content:
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_bytes(content)
                    restored = path.read_bytes() == content
                else:
                    if path.exists():
                        path.unlink()
                    restored = not path.exists()
                summary['restoration'].append({'path': str(path), 'restored': restored})
            except Exception as error:
                summary['restoration'].append({'path': str(path), 'restored': False, 'error': str(error)})
        summary['owned_processes_exited'] = editor_process is None or editor_process.poll() is not None
        summary['cleanup_errors'] = cleanup_errors
        summary['editor_exit_code'] = editor_process.returncode if editor_process else None
        if cleanup_errors or not summary['owned_processes_exited'] or any(not item['restored'] for item in summary['restoration']) \
                or summary.get('template_unchanged') is not True or summary['editor_exit_code'] != 0:
            summary['status'] = 'FAIL'
        if output.is_dir():
            Write(output / 'summary.json', summary)
        lifecycle.release_run_lock()
    print(json.dumps({'status': summary['status'], 'output': str(output), 'error': summary.get('error')}))
    return 0 if summary['status'] == 'PASS' else 1


if __name__ == '__main__':
    sys.exit(Main())
