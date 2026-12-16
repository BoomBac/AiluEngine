"""Reopen only a saved disposable Performance Runner project with the existing validation lifecycle."""
import argparse
import json
import os
from pathlib import Path
import shutil
import sys

import runner as lifecycle
from windows_debug_output import start_editor


def Read(path):
    return json.loads(path.read_text(encoding='utf-8'))


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--timeout', type=int, default=120)
    parser.add_argument('--durable-only', action='store_true', help='Explicitly exclude only independently proven wire type32 transient geometry')
    parser.add_argument('--source-reference', type=Path)
    parser.add_argument('--packets', type=Path)
    parser.add_argument('--sync-index', type=int, default=-1)
    args = parser.parse_args()
    if args.durable_only != bool(args.source_reference and args.packets) or (not args.durable_only and (args.source_reference or args.packets)):
        parser.error('--durable-only requires both --source-reference and --packets; strict mode accepts neither')
    stage, output = args.stage.resolve(), args.output.resolve()
    artifact_root = Path('F:/AiluEngine/TestArtifacts').resolve()
    if not stage.is_relative_to(artifact_root) or not output.is_relative_to(artifact_root) or output.exists():
        parser.error('Existing stage and new output must be under the F: artifact root')
    original = Read(stage / 'summary.json')
    saved = Read(stage / 'capture/persistence.json')
    if original['status'] != 'PASS' or not original['owned_processes_exited'] or saved['status'] != 'PASS':
        parser.error('Requires completed, saved, cleaned-up isolated Performance Runner stage')
    project = Path(original['project'])
    if not project.resolve().is_relative_to(stage):
        parser.error('Project must belong to the supplied isolated stage')
    editor = Path(original['editor'])
    lifecycle.acquire_run_lock(output)
    lifecycle.reject_existing_interactive_processes()
    output.mkdir(parents=True)
    temporary = output / 'tmp'
    temporary.mkdir()
    snapshots = {path: (path.exists(), path.read_bytes() if path.is_file() else None) for path in lifecycle.shared_state_paths(editor)}
    summary = {'status': 'FAIL', 'stage': str(stage), 'project': str(project), 'owned_pids': [],
               'scope': 'Fresh Editor persistent scene/geometry/material acceptance; no Blender producer or performance timing.'}
    editor_process = node_process = None
    logs = []
    try:
        from m4_reopen_durable import CompareMeshContent, MeshFingerprints
        baseline_snapshot = Read(stage / 'capture/engine_snapshot.json')
        MeshFingerprints(baseline_snapshot)
        resource_proof = None
        if args.durable_only:
            from m4_reopen_durable import Classify, ResourceProof
            from m4_validate_shed import ReadWire
            benchmark = original.get('benchmark_recording', original.get('recording', {}))
            packet_sha = lifecycle.sha256(args.packets)
            accepted_hashes = {row.get('sha256') for row in (benchmark, original.get('recording', {}))}
            wire = ReadWire(args.packets, args.sync_index, include_content_fingerprints=True)
            if not benchmark.get('full_sync_complete') or packet_sha not in accepted_hashes or wire['end_sequence'] not in benchmark.get('ends', []):
                raise RuntimeError('Durable-only exclusions require the original accepted complete benchmark recording/sync')
            classification = Classify(Read(args.source_reference), wire, baseline_snapshot)
            classification['provenance'] = {'reference': str(args.source_reference), 'reference_sha256': lifecycle.sha256(args.source_reference),
                'packets': str(args.packets), 'packets_sha256': packet_sha, 'sync_index': args.sync_index,
                'baseline_snapshot_sha256': lifecycle.sha256(stage / 'capture/engine_snapshot.json')}
            (output / 'durable_classification.json').write_text(json.dumps(classification, indent=2), encoding='utf-8')
            resource_proof = ResourceProof(project)
            (output / 'durable_resource_proof.json').write_text(json.dumps(resource_proof, indent=2), encoding='utf-8')
            summary.update(scope='Explicit durable-only fresh reopen; all entity state mandatory, only proven type32 geometry excluded.',
                full_scene_offline_geometry='UNSUPPORTED', offline_full_scene_visual_parity='INCONCLUSIVE',
                excluded_transient_geometry=classification['excluded_transient_geometry'],
                classification_sha256=lifecycle.sha256(output / 'durable_classification.json'))
        for label, path in (('editor', editor), ('engine', editor.parent / 'Engine_d.dll'),
                            ('plugin', lifecycle.ROOT / 'Plugins/BlenderLiveLink/bin/debug/AiluBlenderLiveLink.dll')):
            summary[label + '_sha256'] = lifecycle.sha256(path)
            if summary[label + '_sha256'] != original[label + '_sha256']:
                raise RuntimeError('Reopen requires the same accepted binary: ' + label)
        env = dict(os.environ, TEMP=str(temporary), TMP=str(temporary),
                   AILU_BLENDER_LIVE_LINK_PORT=str(lifecycle.find_free_port()))
        env.pop('AILU_BLENDER_CAPTURE_SAVE_SCENE', None)
        env.pop('AILU_BLENDER_CAPTURE_SNAPSHOT_ONLY', None)
        env.pop('AILU_BLENDER_REOPEN_DURABLE_ONLY', None)
        env['AILU_BLENDER_CAPTURE_MESH_FINGERPRINTS'] = '1'
        if args.durable_only:
            env['AILU_BLENDER_REOPEN_DURABLE_ONLY'] = '1'
            env['AILU_BLENDER_CAPTURE_ALL_ENTITIES'] = '1'
        if original.get('engine_config_load_verified'):
            config_path = editor.parent / 'EngineConfig.json'
            config_path.write_text(json.dumps(original['engine_config'], indent=2), encoding='utf-8')
            summary['engine_config'] = original['engine_config']
            summary['engine_config_path'] = str(config_path)
        editor_state = output / 'editor-state'
        editor_state.mkdir()
        log = (output / 'editor_stdout.log').open('wb')
        logs.append(log)
        editor_process = start_editor([str(editor), str(project), '--editor-user-dir', str(editor_state),
                                      '--automation-grant=safe_write,external_effect'],
                                      lifecycle.ROOT, log, env, output / 'engine_debug.log')
        summary['owned_pids'].append(editor_process.pid)
        lifecycle.wait_for(lambda: lifecycle.has_editor_session(project.parent, editor_process.pid), args.timeout,
                           'fresh owned Editor session', {'Editor': editor_process})
        shutil.copy2(stage / 'capture/camera.json', output / 'camera.json')
        log = (output / 'observer.log').open('wb')
        logs.append(log)
        node_process = lifecycle.start_hidden(['node', str(Path(__file__).with_suffix('.mjs')), str(project.parent), str(output), str(stage)],
            lifecycle.ROOT, log, dict(env, AILU_BLENDER_CAPTURE_EDITOR_PID=str(editor_process.pid)))
        summary['owned_pids'].append(node_process.pid)
        lifecycle.wait_for(lambda: node_process.poll() is not None, args.timeout, 'fresh scene render/binding assertions', {'Editor': editor_process})
        expected_status = 'PASS_DURABLE_ONLY' if args.durable_only else 'PASS'
        if node_process.returncode or Read(output / 'reopen_assertions.json')['status'] != expected_status:
            raise RuntimeError('Reopen observer failed; see observer.log')
        mesh_content = CompareMeshContent(baseline_snapshot, Read(output / 'engine_snapshot.json'),
            [row['entity_guid'] for row in summary.get('excluded_transient_geometry', [])])
        (output / 'mesh_content_assertions.json').write_text(json.dumps(mesh_content, indent=2), encoding='utf-8')
        summary['mesh_content_assertions'] = mesh_content
        if mesh_content['status'] != 'PASS':
            raise RuntimeError('Reopened durable CPU mesh streams or topology differ from the accepted actual baseline')
        if resource_proof is not None:
            from m4_reopen_durable import CheckResources
            resource_check = CheckResources(project, resource_proof)
            (output / 'durable_resource_assertions.json').write_text(json.dumps(resource_check, indent=2), encoding='utf-8')
            summary['durable_resource_assertions'] = resource_check
            if resource_check['status'] != 'PASS':
                raise RuntimeError('Durable document/source bytes or catalog identity changed during reopen')
        summary['status'] = expected_status
    except Exception as error:
        summary['error'] = f'{type(error).__name__}: {error}'
    finally:
        cleanup_errors = []
        def Cleanup(name, action):
            try:
                return action()
            except Exception as error:
                cleanup_errors.append({'step': name, 'error': str(error)})
        Cleanup('stop observer', lambda: lifecycle.stop_owned(node_process))
        Cleanup('close owned Editor', lambda: lifecycle.close_owned_editor(editor_process))
        for log in logs:
            Cleanup('close log', log.close)
        owned = set(summary['owned_pids'])
        external = Cleanup('inventory', lifecycle.active_interactive_processes)
        conflict = external is None or any(item['Id'] not in owned for item in external)
        restored = []
        for path, (existed, content) in snapshots.items():
            def Restore():
                if conflict:
                    raise RuntimeError('External Editor/Blender appeared; preserving shared state')
                if existed:
                    path.write_bytes(content)
                    return path.read_bytes() == content
                path.unlink(missing_ok=True)
                return not path.exists()
            restored.append({'path': str(path), 'restored': Cleanup('restore ' + str(path), Restore) is True})
        summary.update(restoration=restored, cleanup_errors=cleanup_errors,
            exit_codes={'Editor': editor_process.returncode if editor_process else None, 'Node': node_process.returncode if node_process else None},
            owned_processes_exited=all(item is None or item.poll() is not None for item in (editor_process, node_process)))
        if cleanup_errors or not summary['owned_processes_exited'] or summary['exit_codes']['Editor'] != 0:
            summary['status'] = 'FAIL'
        (output / 'summary.json').write_text(json.dumps(summary, indent=2), encoding='utf-8')
        lifecycle.release_run_lock()
    print(json.dumps({'status': summary['status'], 'report': str(output / 'summary.json'), 'error': summary.get('error')}))
    return 0 if summary['status'] in ('PASS', 'PASS_DURABLE_ONLY') else 1


if __name__ == '__main__':
    sys.exit(Main())
