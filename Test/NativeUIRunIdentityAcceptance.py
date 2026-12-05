"""S3 public MCP repeat-caller-run-id isolation regression.

Invoke only through this native-ui task's Desktop wrapper, with a fresh output. No build/Cook/Player or M2 matrix.
A minimal saved Button asset plus temporary MainCamera/HUD uses actual public routes; Scene changes are undone.
"""
import argparse
import copy
import json
import os
from pathlib import Path
import shutil
import sys
import traceback
import uuid

sys.dont_write_bytecode = True
from NativeUIAuthoringAcceptance import Node, Wait
from NativeUIObservationAcceptance import Assertion
from NativeUIUsabilityAcceptance import (Phase, CreateWidget, Save, RuntimeSnapshot, Widget, Element, BackupMain, VerifyMainRestored)
from WidgetAuthoringEditorAcceptance import NativeInput, SaveJson, Fingerprint
from PlayerDeliverySmoke import RejectLinks


def CheckToken(start, status, snapshot, caller, scene):
    token = status['run_instance']
    assert isinstance(token, str) and uuid.UUID(token).int != 0, status
    assert start['run_instance'] == token == snapshot['status']['run_instance'], (start, status, snapshot['status'])
    assert all(value['run_id'] == caller and value['scene_guid'] == scene for value in (start, status, snapshot['status']))
    return token


def UIAssert(client, assertion, passed, code=None):
    result = client.Call('gameplay.assert', dict(assertions=[assertion]))
    assert result['passed'] is passed, result
    if code:
        assert len(result['failures']) == 1 and result['failures'][0]['code'] == code, result
    return result


def AssociatedCapture(client, snapshot, hud, output, artifact_root, name):
    widget = Widget(snapshot, hud)
    expected = snapshot['status']
    requested = client.Call('gameplay.capture', dict(view_kind='game', widget_handles=[widget['handle']]))
    statuses = []
    def Completed():
        value = client.Call('render.capture_view_status', dict(capture_id=requested['capture_id']))
        statuses.append(value)
        assert value['run_instance'] == expected['run_instance'] and value['run_id'] == expected['run_id'], value
        assert value['scene_guid'] == expected['scene_guid'] and int(value['gameplay_step']) == expected['step_index'], value
        assert value['state'] not in ('failed', 'cancelled'), value
        return value if value['state'] == 'completed' else None
    completed = Wait(Completed, 'actual associated ' + name + ' capture', 60)
    assert completed['ui_metadata']['available'] and len(completed['files']) == 1, completed
    observed = completed['ui_metadata']['widgets']
    assert len(observed) == 1 and observed[0]['widget_handle'] == widget['handle'], observed
    assert observed[0]['asset_guid'] == hud['asset_guid'] and observed[0]['layout_ready'], observed
    source = Path(completed['files'][0]).resolve(strict=True)
    assert source.is_relative_to(artifact_root) and source.suffix.lower() == '.png', source
    archived = output / (name + '-native.png')
    shutil.copy2(source, archived)
    digest = Fingerprint(source)
    assert Fingerprint(archived) == digest
    current = client.Call('gameplay.status')
    assert current['run_instance'] == expected['run_instance'] and current['step_index'] == expected['step_index'], current
    result = dict(request=requested, statuses=statuses, completed=completed, archived_png=str(archived), png_sha256=digest,
                  verification='capture transport and immutable run identity only; no visual acceptance')
    SaveJson(output / (name + '-capture.json'), result)
    return result


def Exercise(client, process, manifest, output, report):
    caller = 'S3RunIdentity' + uuid.uuid4().hex[:12]
    schema = {item['type'].split('::')[-1]: item for item in client.Call('ui.describe')['controls']}
    root = Node(schema, 'Canvas', 'IdentityRoot')
    button = Node(schema, 'Button', 'IdentityButton', 'Canvas', (260, 64), (32, 32))
    button['_children'][0]['_text'] = 'Run identity probe'
    root['_children'] = [button]
    hud = CreateWidget(client, caller, 'RunIdentityHUD', root)
    Save(client, hud)
    report['asset'] = hud
    backup = BackupMain(client, manifest, output, report)
    scene = backup['scene_guid']
    undo_count, started, native = 0, False, None
    try:
        client.Call('scene.create_entity', dict(name=caller + 'Camera'))
        undo_count += 1
        cameras = client.Call('scene.query_entities', dict(name=caller + 'Camera', name_match='exact', limit=2))['items']
        assert len(cameras) == 1, cameras
        camera_guid = cameras[0]['entity_guid']
        client.Call('scene.add_component', dict(entity_guid=camera_guid, component_type='Ailu.ECS.CCamera'))
        undo_count += 1
        client.Call('scene.set_property', dict(target=dict(kind='component', scene_guid=scene, entity_guid=camera_guid,
                    component_type='Ailu.ECS.TagComponent'), property_path='_tag', value='MainCamera'))
        undo_count += 1
        state = client.Call('editor.get_state')
        assigned = client.Call('scene.set_hud', dict(scene_guid=scene, expected_scene_revision=state['scene_edit_revision'],
                               widget_asset_guid=hud['asset_guid']))
        undo_count += int(assigned['changed'])
        native = NativeInput(process.pid, report)
        runs = []
        for index in range(2):
            start = client.Call('gameplay.start', dict(scene_guid=scene, run_id=caller, observe_domains=['ui']))
            started = True
            client.Call('editor.activate_panel', dict(type_name='Ailu::Editor::GameView'))
            native.Foreground(resize=index == 0)
            mapped = RuntimeSnapshot(client, hud)
            host = Widget(mapped, hud)['layout']['host_window_rect']
            assert host and host[2] > 0 and host[3] > 0, mapped
            # Focus the real GameView away from the only button; this is preparation, not click acceptance evidence.
            native.Click([host[0] + host[2] - 4, host[1] + host[3] - 4, 2, 2])
            snapshot = RuntimeSnapshot(client, hud, True)
            status = client.Call('gameplay.status')
            token = CheckToken(start, status, snapshot, caller, scene)
            assert status['step_index'] == snapshot['status']['step_index'] == 0, status
            runs.append(dict(start=start, status=status, snapshot=snapshot, run_instance=token))
            report['runs'] = runs
            SaveJson(output / 'report.json', report)
            if index == 0:
                first_widget = Widget(snapshot, hud)
                old_assertion = Assertion(snapshot, first_widget, 'ui_widget_visible', visible=True)
                assert old_assertion['run_instance'] == token, 'Shared Assertion helper must propagate the actual opaque token'
                report['first_assertion'] = dict(assertion=old_assertion, response=UIAssert(client, old_assertion, True))
                first_capture = AssociatedCapture(client, snapshot, hud, output, Path(manifest['tests']).resolve(), 'first-run')
                report['first_capture'] = first_capture
                SaveJson(output / 'report.json', report)
                client.Call('gameplay.stop')
                started = False
        before, current = runs
        assert before['run_instance'] != current['run_instance'], runs
        for field in ('run_id', 'scene_guid', 'step_index', 'scene_revision'):
            assert before['status'][field] == current['status'][field], (field, before['status'], current['status'])
        # The first request was observed completed before Stop. Re-reading it must preserve its original run and PNG.
        # This intentionally makes no claim that a pending job was invalidated across the restart.
        old_job = client.Call('render.capture_view_status', dict(capture_id=first_capture['completed']['capture_id']))
        assert old_job['state'] == 'completed' and old_job['run_instance'] == before['run_instance'] != current['run_instance'], old_job
        assert old_job['ui_metadata'] == first_capture['completed']['ui_metadata'] and old_job['files'] == first_capture['completed']['files']
        assert Fingerprint(Path(old_job['files'][0])) == first_capture['png_sha256']
        report['old_capture_after_restart'] = old_job
        snapshot = current['snapshot']
        widget = Widget(snapshot, hud)
        target = Element(widget, 'IdentityButton')
        fresh_assertion = Assertion(snapshot, widget, 'ui_widget_visible', visible=True)
        # Isolate only the opaque token: every other field, including the live widget handle, is current and valid.
        stale_assertion = copy.deepcopy(fresh_assertion)
        stale_assertion['run_instance'] = before['run_instance']
        assert {key for key in fresh_assertion if fresh_assertion[key] != stale_assertion[key]} == {'run_instance'}
        rejected_assert = UIAssert(client, stale_assertion, False, 'stale_state')
        valid_assert = UIAssert(client, fresh_assertion, True)
        request = dict(widget_handle=widget['handle'], element_guid=target['guid'], action='pointer_click', run_id=caller,
                       run_instance=before['run_instance'], expected_layout_revision=widget['layout']['layout_revision'])
        rejected_interact = client.Call('ui.interact', request, expect_success=False)
        assert rejected_interact['code'] == 'run_identity_conflict', rejected_interact
        after_rejection = RuntimeSnapshot(client, hud, True)
        assert after_rejection['status']['run_instance'] == current['run_instance']
        clicks = [event for event in after_rejection['events'] if event.get('domain') == 'ui' and event['type'] == 'click']
        assert not clicks and not after_rejection['events_truncated'], clicks
        # Also require event absence through the native UI assertion adapter, rather than trusting only JSON filtering.
        widget = Widget(after_rejection, hud)
        no_click = UIAssert(client, Assertion(after_rejection, widget, 'ui_event_occurred', element_guid=target['guid'],
                                            event_type='click', after_sequence=0), False, 'ui_event_missing')
        focus_request = dict(widget_handle=widget['handle'], element_guid=target['guid'], action='focus', run_id=caller,
                             run_instance=current['run_instance'], expected_layout_revision=widget['layout']['layout_revision'])
        focused = client.Call('ui.interact', focus_request)
        assert focused['applied'] and not focused['clicked'], focused
        final = RuntimeSnapshot(client, hud, True)
        final_widget = Widget(final, hud)
        focus_assert = UIAssert(client, Assertion(final, final_widget, 'ui_focus', element_guid=target['guid'], focused=True), True)
        final_assert = UIAssert(client, Assertion(final, final_widget, 'ui_widget_visible', visible=True), True)
        second_capture = AssociatedCapture(client, final, hud, output, Path(manifest['tests']).resolve(), 'second-run')
        report['second_capture'] = second_capture
        report['identity'] = dict(result='PASS', current_identity_except_old_token=stale_assertion, old_assertion_rejected=rejected_assert,
                                  current_assertion_passed=valid_assert, old_interaction=request, old_interaction_rejected=rejected_interact,
                                  after_rejection=after_rejection, no_old_click=no_click, current_focus_request=focus_request,
                                  current_focus=focused, current_focus_assert=focus_assert, current_widget_assert=final_assert,
                                  capture_metadata=dict(result='PASS', first_token=before['run_instance'], second_token=current['run_instance'],
                                                        old_completed_job_preserved=True, pending_invalidation='NOT_VERIFIED'))
        SaveJson(output / 'report.json', report)
    finally:
        errors = []
        if started:
            try:
                client.Call('gameplay.stop')
            except Exception:
                errors.append(traceback.format_exc())
        if native:
            try:
                native.Restore()
            except Exception:
                errors.append(traceback.format_exc())
        for _ in range(undo_count):
            try:
                client.Call('editor.undo')
            except Exception:
                errors.append(traceback.format_exc())
                break
        try:
            VerifyMainRestored(client, output, report)
        except Exception:
            errors.append(traceback.format_exc())
        report['scene_restoration'] = dict(result='PASS' if not errors else 'FAIL', errors=errors)
        SaveJson(output / 'report.json', report)
        assert not errors, errors


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    manifest = json.loads(args.manifest.read_text(encoding='utf-8-sig'))
    assert manifest['task'] == 'native-ui'
    RejectLinks(args.output)
    output, root = args.output.resolve(), Path(manifest['tests']).resolve(strict=True)
    assert output != root and output.is_relative_to(root) and not output.exists()
    assert Path(os.environ['TEMP']).resolve() == root / 'temp', 'Run through native-ui Desktop wrapper/resource locks'
    output.mkdir(parents=True)
    runtime = Path(manifest['runtime'])
    backups = {path: path.read_bytes() if path.exists() else None for path in
               (runtime / 'EditorConfig.json', runtime / 'EngineConfig.json', runtime / 'dock_layout.json')}
    editor = Path(manifest['binaries']) / 'out/editor/bin/x64/debug/Editor.exe'
    report = dict(result='FAIL', scope='S3 public MCP same-caller-run-id distinct run_instance; approved_glue',
                  editor_sha256=Fingerprint(editor), engine_sha256=Fingerprint(editor.parent / 'Engine_d.dll'),
                  mcp_sha256=Fingerprint(Path(manifest['binaries']) / 'mcp/AiluMcpServer.dll'), project=manifest['project'])
    try:
        Phase(manifest, output, report, 'repeat-id', lambda client, process: Exercise(client, process, manifest, output, report))
        phase = report['phases']['repeat-id']
        assert phase['result'] == 'PASS' and phase['exit_code'] == 0 and not phase.get('forced_exit', False), phase
        assert report['identity']['result'] == 'PASS' and report['scene_restoration']['result'] == 'PASS'
        report['result'] = 'PASS'
    except Exception:
        report['error'] = traceback.format_exc()
        raise
    finally:
        backup = report.get('main_backup')
        if backup and not backup.get('restored'):
            # Phase has joined its owned Editor. Emergency bytes never count as native restoration PASS.
            emergency = []
            try:
                for item in backup['files']:
                    target, original = Path(item['path']), Path(item['backup'])
                    assert target.resolve().is_relative_to(Path(manifest['project']).resolve()) and Fingerprint(original) == item['sha256']
                    shutil.copy2(original, target)
                    assert Fingerprint(target) == item['sha256']
                    emergency.append(dict(path=str(target), restored_sha256=item['sha256']))
                backup['emergency_restored'] = emergency
            except Exception:
                report['emergency_restore_error'] = traceback.format_exc()
            report['result'] = 'FAIL'
        for path, before in backups.items():
            if before is not None:
                path.write_bytes(before)
            elif path.exists():
                path.unlink()
            assert (path.read_bytes() if path.exists() else None) == before
        report['runtime_restored'] = True
        SaveJson(output / 'report.json', report)
    print(json.dumps(dict(result=report['result'], output=str(output))))


if __name__ == '__main__':
    Main()
