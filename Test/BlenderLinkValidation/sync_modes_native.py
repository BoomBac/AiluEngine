"""Owned native Preview/Full mode acceptance; exercises real export, incremental updates and Engine Apply."""
import argparse
import json
import os
from pathlib import Path
import sys
import time
import uuid

import runner as lifecycle
from control_window_native import ControlNativeInput
sys.path.insert(0, str(lifecycle.ROOT / 'Test'))
import BlenderLinkPerformance as performance
from WidgetAuthoringEditorAcceptance import RpcClient, AllElements, Capture
from windows_debug_output import start_editor


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists() or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        parser.error('Fresh F: artifact directory required')
    lifecycle.acquire_run_lock(output)
    editor = blender = native = rpc = None
    backups, logs = {}, []
    actor = output / 'actor'
    report = {'status': 'FAIL', 'checks': [], 'captures': [], 'owned_pids': [], 'phases': [],
              'scope': 'Native Preview/Full selection and real small-scene export/Apply; material bake forbidden in preview; World bake retained.'}

    def Write(name, value):
        (output / name).write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')

    def Read(path):
        try:
            return json.loads(path.read_text(encoding='utf-8-sig'))
        except (FileNotFoundError, PermissionError, json.JSONDecodeError):
            return None

    def Wait(predicate, label, timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            value = predicate()
            if value:
                return value
            for process, name in ((editor, 'Editor'), (blender, 'Blender')):
                if process is not None and process.poll() is not None:
                    raise RuntimeError(name + ' exited while waiting for ' + label)
            time.sleep(.1)
        raise TimeoutError(label)

    def Check(name, passed, **details):
        report['checks'].append(dict(name=name, passed=bool(passed), **details))
        if not passed:
            raise AssertionError(name)

    def Command(op):
        token = uuid.uuid4().hex
        path = actor / 'command.json'
        temporary = path.with_suffix('.writing')
        temporary.write_text(json.dumps(dict(token=token, op=op)), encoding='utf-8')
        temporary.replace(path)
        return Wait(lambda: Read(actor / ('ack_' + token + '.json')), 'fixture command ' + op)

    def Status():
        return rpc.Call('blender_link.status')

    def Element(name=None, text=None, contains=None, popup=False):
        for value in reversed(AllElements(rpc.Call('editor.chrome'), popup)):
            if name is not None and value.get('name') == name or text is not None and value.get('text') == text:
                return value
            if contains is not None and contains in value.get('text', ''):
                return value
        return None

    def Find(**selector):
        return Wait(lambda: Element(**selector), 'UI element ' + str(selector), 10)

    def Select(mode):
        native.Click(Find(name='BlenderLink.SyncMode')['rect'])
        native.Click(Find(text='Quick Preview' if mode == 'preview' else 'Full Transfer', popup=True)['rect'])
        Find(text='Quick Preview' if mode == 'preview' else 'Full Transfer')

    def Inspect(name):
        entities = rpc.Call('scene.query_entities', {'offset': 0, 'limit': 128})['items']
        entity = next((item for item in entities if item['name'] == name), None)
        if entity is None:
            return None
        return rpc.Call('scene.inspect_entity', {'entity_guid': entity['entity_guid'], 'include_components': False, 'include_mesh_data': True})

    def Analyze():
        previous = Status()['analysis_revision']
        native.Click(Find(name='BlenderLink.Analyze')['rect'])
        state = Wait(lambda: (lambda value: value if value['state'] == 'ready' and value['analysis_revision'] != previous else None)(Status()), 'Analyze')
        Check('analysis_retains_full_bake_routes_' + str(previous), state['bake_count'] >= 1)
        return state

    def Sync(mode, label):
        Select(mode)
        before = Command('snapshot')
        started = time.monotonic()
        native.Click(Find(name='BlenderLink.Sync')['rect'])

        def Complete():
            state = Status()
            if state['state'] == 'failed':
                raise AssertionError(state.get('error'))
            return state if state['sync_mode'] == mode and state['sync_mode_state'] == 'last_successful' and 'End applied successfully' in state['message'] else None

        status = Wait(Complete, 'Engine-applied matching ' + mode + ' End', 90)
        snapshot = Command('snapshot')
        Check(label + '_one_fullsync_with_selected_mode', snapshot['full_sync_calls'] == before['full_sync_calls'] + 1 and snapshot['sync_mode'] == mode)
        direct, complex_mesh = Inspect('Sync Modes Direct Mesh'), Inspect('Sync Modes Bake Mesh')
        Check(label + '_actual_geometry_and_nonfallback_materials', all(value and value['mesh_data']['triangle_count'] > 0 and
              value['mesh_data']['material_slots'] and all(not slot.get('is_fallback', True) for slot in value['mesh_data']['material_slots'])
              for value in (direct, complex_mesh)))
        phase = dict(label=label, mode=mode, seconds=time.monotonic() - started, status=status, source=snapshot, direct=direct, complex=complex_mesh)
        report['phases'].append(phase)
        Write('phases.json', report['phases'])
        return phase

    try:
        lifecycle.reject_existing_interactive_processes()
        output.mkdir(parents=True)
        actor.mkdir()
        temporary = output / 'tmp'
        temporary.mkdir()
        shared = list(lifecycle.SHARED_STATE) + [lifecycle.ROOT / 'Engine/Res/Materials/M_Default.alasset',
                                               lifecycle.ROOT / 'Engine/Res/Materials/StandardPBR.alasset']
        backups = {path: path.read_bytes() if path.exists() else None for path in shared}
        project = performance.create_project(lifecycle.DEFAULT_TEMPLATE, output / 'project')
        executable = Path('F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe')
        report['binaries'] = {str(path): lifecycle.sha256(path) for path in
            (executable, executable.parent / 'Engine_d.dll', lifecycle.ROOT / 'Plugins/BlenderLiveLink/bin/debug/AiluBlenderLiveLink.dll')}
        report['addon_sources'] = {path.name: lifecycle.sha256(path) for path in (lifecycle.ROOT / 'Tools/Blender/ailu_live_link').glob('*.py')}
        port = lifecycle.find_free_port()
        env = dict(os.environ, TEMP=str(temporary), TMP=str(temporary), PYTHONDONTWRITEBYTECODE='1',
                   AILU_BLENDER_LIVE_LINK_PORT=str(port), AILU_BLENDER_DIAGNOSTICS_DIR=str(output / 'diagnostics'))
        log = (output / 'editor_stdout.log').open('wb')
        logs.append(log)
        editor = start_editor([str(executable), str(project), '--automation-grant=safe_write,external_effect'],
                              lifecycle.ROOT, log, env, output / 'engine_debug.log')
        report['owned_pids'].append(editor.pid)
        Wait(lambda: lifecycle.has_editor_session(project.parent, editor.pid), 'owned Editor session', 120)
        rpc = RpcClient(Read(project.parent / '.ailu/editor_session.json'), output, caller='BlenderSyncModesAcceptance')
        Wait(lambda: Status().get('state') == 'disconnected', 'disconnected plugin')
        native = ControlNativeInput(editor.pid, report)
        native.Foreground()
        native.Click(Find(text='Menu')['rect'])
        native.Move(Find(text='Window', popup=True)['rect'])
        native.Move(Find(text='Plugins', popup=True)['rect'])
        native.Click(Find(text='BlenderLink', popup=True)['rect'])
        Find(name='BlenderLink.SyncMode')
        Find(text='Full Transfer')
        Check('native_default_preserves_full_transfer', not Find(name='BlenderLink.Sync')['enabled'])
        log = (output / 'blender.log').open('wb')
        logs.append(log)
        blender = lifecycle.start_hidden(['D:/blender5.0/blender.exe', '--factory-startup', '--background', '--python-exit-code', '1',
            '--python', str(Path(__file__).with_name('sync_modes_fixture.py')), '--', str(actor), str(lifecycle.ROOT), str(port)],
            lifecycle.ROOT, log, env)
        report['owned_pids'].append(blender.pid)
        Wait(lambda: Read(actor / 'ready.json'), 'owned mode fixture')
        Wait(lambda: Status().get('sync_modes_supported') and (Element(name='BlenderLink.Sync') or {}).get('enabled'), 'mode handshake')
        Check('connection_does_not_auto_sync', Command('snapshot')['full_sync_calls'] == 0)
        Analyze()
        preview = Sync('preview', 'preview_first')
        Check('preview_material_bakes_zero', preview['source']['bake_calls']['preview'] == 0)
        preview_materials = [value for value in preview['source']['material_packets'] if value['mode'] == 'preview']
        Check('preview_uses_original_source_texture_paths', preview_materials and all(value['base_color_path'] == str(actor / 'source.png')
              for value in preview_materials))
        # Merely selecting Full must not alter the live Preview incremental policy.
        Select('full')
        Command('material_edit')
        Command('mesh_edit')
        Command('move')
        expected = Command('snapshot')
        target_x = expected['source_positions']['Sync Modes Direct Mesh'][0]
        Wait(lambda: (lambda value: value if value and abs(value['world_transform']['position'][0] - target_x) < .001 else None)(Inspect('Sync Modes Direct Mesh')),
             'preview incremental transform')
        Wait(lambda: (lambda value: value if value and any(abs(v[0] + .75) < .001 and abs(v[1] + 1) < .001
            for v in value['mesh_data']['vertices']) else None)(Inspect('Sync Modes Bake Mesh')),
             'preview incremental geometry')
        Wait(lambda: (lambda value: value if value and abs(value['mesh_data']['material_slots'][0]['roughness'] - .65) < .001 else None)(
            Inspect('Sync Modes Bake Mesh')), 'preview incremental material parameter')
        Command('world_edit')
        world = Wait(lambda: (lambda value: value if value.get('world_calls', {}).get('preview', 0) > 0 else None)(Read(actor / 'snapshot.json') or {}),
                     'retained Preview World bake', 90)
        # A source World receipt alone is not proof the receiver applied it: wait for the root's Environment component.
        def WorldApplied():
            return any('Ailu.ECS.EnvironmentComponent' in item['component_types'] for item in rpc.Call('scene.query_entities', {'offset': 0, 'limit': 128})['items'])
        Wait(WorldApplied, 'Engine-applied Preview World environment', 30)
        Check('preview_incremental_policy_unchanged_by_dropdown', Command('snapshot')['sync_mode'] == 'preview' and
              Command('snapshot')['bake_calls']['preview'] == 0 and Command('snapshot')['full_sync_calls'] == 1)
        report['world_preview'] = world
        Analyze()
        Command('clear_world')
        full = Sync('full', 'full_after_preview')
        Check('full_executes_default_resolution_material_bake', full['source']['bake_calls']['full'] > 0 and
              full['source']['bake_resolutions'] and all(value == 2048 for value in full['source']['bake_resolutions']))
        Check('full_publishes_actual_2048_baked_image', any(facts.get('png_size') == [2048, 2048] for material in full['source']['material_packets']
              if material['mode'] == 'full' for facts in material['paths'].values()))
        preview_again = Sync('preview', 'preview_after_full')
        Check('preview_again_does_not_bake', preview_again['source']['bake_calls']['preview'] == 0)
        full_again = Sync('full', 'full_after_preview_again')
        Check('return_to_full_invalidates_old_bake_cache', full_again['source']['bake_calls']['full'] > full['source']['bake_calls']['full'])
        Check('preview_full_material_identities_are_isolated', preview['complex']['mesh_data']['material_slots'][0]['source_guid'] !=
              full['complex']['mesh_data']['material_slots'][0]['source_guid'] and preview_again['complex']['mesh_data']['material_slots'][0]['source_guid'] ==
              preview['complex']['mesh_data']['material_slots'][0]['source_guid'])
        Select('preview')
        Find(contains='no material baking')
        for preset in ('Dark', 'Light'):
            rpc.Call('editor.theme', {'preset': preset})
            time.sleep(.3)
            report['captures'].append(Capture(rpc, output, preset.lower() + '_modes'))
        snapshot = Command('snapshot')
        Check('all_preview_forbidden_entry_guards_zero', not any(snapshot['guard_counts']['preview'].values()))
        Command('quit')
        blender.wait(timeout=15)
        Check('source_fixture_exits_cleanly', blender.returncode == 0 and Read(actor / 'result.json')['status'] == 'PASS')
        report['status'] = 'PASS'
    except Exception as error:
        report['error'] = repr(error)
        if rpc is not None:
            try:
                report['captures'].append(Capture(rpc, output, 'failure'))
                Write('failure_chrome.json', rpc.Call('editor.chrome'))
            except Exception as capture_error:
                report['failure_capture_error'] = repr(capture_error)
    finally:
        errors = []
        if blender is not None and blender.poll() is None and (actor / 'ready.json').exists():
            try:
                Command('quit')
                blender.wait(timeout=15)
            except Exception as error:
                errors.append('Blender graceful close: ' + repr(error))
        if native is not None:
            try:
                native.Restore()
            except Exception as error:
                errors.append('Native restore: ' + repr(error))
        lifecycle.stop_owned(blender)
        try:
            lifecycle.close_owned_editor(editor)
        except Exception as error:
            errors.append('Editor close: ' + repr(error))
        for log in logs:
            log.close()
        conflict = any(p['ProcessName'].lower() == 'editor' and p['Id'] not in report['owned_pids'] for p in lifecycle.active_interactive_processes())
        restoration = []
        for path, data in backups.items():
            try:
                if conflict:
                    raise RuntimeError('External Editor appeared; shared state preserved')
                if data is None:
                    path.unlink(missing_ok=True)
                else:
                    path.write_bytes(data)
                restoration.append(dict(path=str(path), restored=path.read_bytes() == data if data is not None else not path.exists()))
            except Exception as error:
                errors.append(str(path) + ': ' + repr(error))
        report.update(restoration=restoration, cleanup_errors=errors, owned_processes_exited=all(p is None or p.poll() is not None for p in (editor, blender)),
                      exit_codes=dict(Editor=editor.returncode if editor else None, Blender=blender.returncode if blender else None), actor_result=Read(actor / 'result.json'))
        if errors or not report['owned_processes_exited'] or editor is not None and editor.returncode != 0:
            report['status'] = 'FAIL'
        if output.exists():
            Write('summary.json', report)
        lifecycle.release_run_lock()
    print(json.dumps(dict(status=report['status'], checks=len(report['checks']), error=report.get('error'), output=str(output))))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
