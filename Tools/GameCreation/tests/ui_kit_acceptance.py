"""M5 native Widget authoring, GameView interaction and relocated Player acceptance."""
import argparse
import copy
import ctypes
from ctypes import wintypes
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback
import uuid

sys.dont_write_bytecode = True
from acceptance import Fixture, RunEditor, Write


def Wait(read, label, timeout=45):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = read()
        if value:
            return value
        time.sleep(.1)
    raise TimeoutError(label)


def Digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


class HiddenWindow:
    """Resize only the owned hidden host. Never activate it or move the cursor."""
    def __init__(self, pid, report):
        self.pid, self.report = pid, report
        self.user = ctypes.WinDLL('user32', use_last_error=True)
        self.user.GetForegroundWindow.restype = wintypes.HWND
        self.user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        self.user.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
        self.user.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
        self.user.IsWindowVisible.argtypes = [wintypes.HWND]
        self.user.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                           ctypes.c_int, ctypes.c_int, wintypes.UINT]
        self.size = None
        self.handles = []
        callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        @callback
        def Visit(handle, _):
            owner, rect = wintypes.DWORD(), wintypes.RECT()
            self.user.GetWindowThreadProcessId(handle, ctypes.byref(owner))
            self.user.GetClientRect(handle, ctypes.byref(rect))
            if owner.value == pid and rect.right >= 400 and rect.bottom >= 300:
                self.handles.append((rect.right * rect.bottom, handle))
            return True
        self.user.EnumWindows(Visit, 0)
        assert self.handles, ('No owned host', pid)
        self.handle = max(self.handles)[1]
        rect = wintypes.RECT()
        assert self.user.GetWindowRect(self.handle, ctypes.byref(rect))
        self.size = (rect.right - rect.left, rect.bottom - rect.top)
        self.Guard()

    def Guard(self):
        owner = wintypes.DWORD()
        self.user.GetWindowThreadProcessId(self.handle, ctypes.byref(owner))
        foreground = self.user.GetForegroundWindow()
        foreground_owner = wintypes.DWORD()
        self.user.GetWindowThreadProcessId(foreground, ctypes.byref(foreground_owner))
        assert owner.value == self.pid and foreground_owner.value != self.pid
        assert not self.user.IsWindowVisible(self.handle), 'Owned window became visible'
        return int(foreground_owner.value)

    def Resize(self, width, height):
        foreground = self.Guard()
        assert self.user.SetWindowPos(self.handle, None, 0, 0, width, height, 0x0016), ctypes.get_last_error()
        rect = wintypes.RECT()
        assert self.user.GetClientRect(self.handle, ctypes.byref(rect))
        self.report.setdefault('resizes', []).append(dict(outer=[width, height], client=[rect.right, rect.bottom],
                                                          foreground_pid=foreground))
        outer = wintypes.RECT()
        assert self.user.GetWindowRect(self.handle, ctypes.byref(outer))
        self.size = (outer.right - outer.left, outer.bottom - outer.top)
        self.report['resizes'][-1]['effective_outer'] = list(self.size)
        self.Guard()


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('repo', 'editor', 'mcp', 'build-tool', 'player-suite', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    repo, output = args.repo.resolve(), args.output.resolve()
    assert output.is_relative_to(Path('F:/AiluEngine/TestArtifacts/game-creation-toolkit/m5').resolve())
    sys.path.insert(0, str(repo / 'Tools/GameCreation'))
    sys.path.insert(0, str(repo / 'Tools/GameCreation/examples'))
    sys.path.insert(0, str(repo / 'Test'))
    from ailu import connect
    from ailu.transport import McpError
    from ui_kit.author import Build, Layouts
    project, descriptor, runtime = Fixture(repo, output)
    runner = ['dotnet', str(args.mcp.resolve())]
    report = dict(result='FAIL', project=str(project), editor_sha256=Digest(args.editor), mcp_sha256=Digest(args.mcp),
                  engine_sha256=Digest(args.editor.parent / 'Engine_d.dll'), checks={}, visual_acceptance='NOT_RUN',
                  native_preview='NOT_RUN', runtime='NOT_RUN', player='NOT_RUN')
    (output / 'source.diff').write_bytes(subprocess.check_output(['git', '-C', str(repo), 'diff', '--binary']))
    hashes = {str(path.relative_to(repo)): Digest(path) for path in (repo / 'Tools/GameCreation').rglob('*')
              if path.is_file() and '__pycache__' not in path.parts}
    Write(output / 'tool-source-hashes.json', hashes)
    report['commit'] = subprocess.check_output(['git', '-C', str(repo), 'rev-parse', 'HEAD'], text=True).strip()
    authored = {}
    hud_guid = menu_guid = None
    source_uri = 'project://Scripts/Controller.alasset'

    def SnapshotAsset(game):
        return game.Call('ui.inspect_asset', dict(asset_guid=hud_guid))

    def Author():
        nonlocal hud_guid, menu_guid
        with connect(project=project, runner=runner, allow_write=True, trace_path=output / 'author.trace.jsonl') as game:
            authored.update(Build(game, repo))
            hud_guid, menu_guid = authored['assets']['hud'], authored['assets']['menu']
            ui = game.UI()
            layouts = Layouts(ui)
            repeat = {}
            for key, uri in (('hud', 'project://UI/ParkDashboard.alasset'), ('menu', 'project://UI/ParkPause.alasset')):
                before = ui.inspect(uri)
                reused = ui.create(uri, layouts[key], design_size=(1280, 720))
                after = ui.inspect(uri)
                assert reused['reused'] and reused['asset_guid'] == before['asset_guid'] == authored['assets'][key], reused
                before_ids = {node['_name']: node['_guid'] for node in Walk(before['widget']['_root'])}
                after_ids = {node['_name']: node['_guid'] for node in Walk(after['widget']['_root'])}
                assert before_ids == after_ids and len(before_ids) > 1, (before_ids, after_ids)
                repeat[key] = dict(asset_guid=after['asset_guid'], reused=True, element_guids=after_ids)
            report['checks']['idempotent_create'] = repeat
            report['authored'] = authored
            original = SnapshotAsset(game)
            assert original['source'] == 'authored'
            def Find(node, name):
                if node['_name'] == name:
                    return node
                return next((result for child in node.get('_children', []) if (result := Find(child, name))), None)
            title = Find(original['widget']['_root'], 'TitleText')
            assert title
            slot = copy.deepcopy(title['_slot_obj'])
            # Preserve the parent-owned slot type and edit its supported geometry.
            if '_position' in slot:
                slot['_position'][0] += 4
            elif '_margin' in slot:
                slot['_margin'][0] += 4
            else:
                raise AssertionError(('No editable title slot geometry', slot))
            operations = [dict(op='set_property', guid=title['_guid'], property='_text', value='Hand-edited park'),
                          dict(op='set_slot', guid=title['_guid'], slot=slot)]
            edited = game.Call('ui.patch', dict(asset_guid=hud_guid, expected_revision=original['revision'], operations=operations))
            assert edited['committed']
            saved = game.Call('asset.save', dict(asset_guid=hud_guid, expected_revision=edited['revision']))
            current = SnapshotAsset(game)
            try:
                game.Call('ui.patch', dict(asset_guid=hud_guid, expected_revision=original['revision'], operations=operations))
            except McpError as error:
                assert error.code == 'asset_revision_conflict', error
                report['checks']['stale_revision'] = error.code
            else:
                raise AssertionError('Stale revision accepted')
            ui = game.UI()
            uri = 'project://UI/ParkDashboard.alasset'
            child = ui.button('Status', id='ExtraButton', font_size=20, size=(340, 44))
            try:
                ui.add_child(uri, 'Dashboard.stack', child, expected_revision=original['revision'])
            except ValueError as error:
                report['checks']['stale_sdk'] = str(error)
            else:
                raise AssertionError('SDK accepted stale revision')
            ui.save(uri, expected_revision=current['revision'])
            current = SnapshotAsset(game)
            added = ui.add_child(uri, 'Dashboard.stack', child, expected_revision=current['revision'])
            assert added['committed']
            ui.save(uri, expected_revision=added['revision'])
            after = SnapshotAsset(game)
            assert Find(after['widget']['_root'], 'TitleText')['_text'] == 'Hand-edited park'
            assert Find(after['widget']['_root'], 'TitleText')['_slot_obj'] == slot
            assert Find(after['widget']['_root'], 'ExtraButton')
            report['checks']['manual_edit_add'] = dict(before=original['revision'], after=after['revision'],
                                                       title_guid=title['_guid'], slot=slot)
            for label in ('slot', 'duplicate', 'image'):
                body = copy.deepcopy(after['widget'])
                nodes = list(Walk(body['_root']))
                if label == 'slot':
                    target = next(n for n in nodes if n.get('_slot_obj'))
                    target['_slot_obj']['_type_name'] = 'InvalidSlot'
                elif label == 'duplicate':
                    nodes[-1]['_guid'] = nodes[0]['_guid']
                else:
                    image_schema = next(c for c in game.Call('ui.describe')['controls'] if c['type'].endswith('::Image'))
                    image = copy.deepcopy(image_schema['defaults'])
                    image['_guid'], image['_name'] = str(uuid.uuid4()), 'InvalidImage'
                    image['_texture_guid'] = str(uuid.uuid4())
                    target = next(n for n in nodes if n['_name'] == 'Dashboard.stack')
                    image['_slot_obj'] = copy.deepcopy(target['_children'][0]['_slot_obj'])
                    target['_children'].append(image)
                try:
                    game.Call('ui.validate', dict(widget=body))
                except McpError as error:
                    assert error.code == 'ui_validation_failed', (label, error)
                    report['checks']['invalid_' + label] = dict(code=error.code, details=error.details)
                else:
                    raise AssertionError(('Invalid Widget accepted', label))
            game.Scene().Save()

    def Walk(node):
        yield node
        for child in node.get('_children', []):
            yield from Walk(child)

    def Reopen():
        session = json.loads((project / '.ailu/editor_session.json').read_text(encoding='utf-8-sig'))
        host = HiddenWindow(session['pid'], report)
        with connect(project=project, runner=runner, allow_write=True, trace_path=output / 'runtime.trace.jsonl') as game:
            state = game.Call('editor.get_state')
            report['scene_guid'] = state['scene_guid']
            current = SnapshotAsset(game)
            assert any(n['_name'] == 'ExtraButton' for n in Walk(current['widget']['_root']))
            report['checks']['reopened_revision'] = current['revision']
            preview = game.Call('ui.preview', dict(asset_guid=menu_guid, profile=dict(width=1280, height=720)))
            try:
                ready = Wait(lambda: (p if (p := game.Call('ui.preview_inspect', dict(preview_id=preview['preview_id'])))
                                             .get('layout', {}).get('layout_ready') else None), 'Native menu preview')
                capture = game.Call('ui.preview_capture', dict(preview_id=preview['preview_id'],
                    expected_asset_revision=ready['asset_revision'], expected_layout_revision=ready['layout']['layout_revision']))
                def PreviewDone():
                    value = game.Call('ui.preview_capture_status', dict(capture_id=capture['capture_id']))
                    assert value['state'] not in ('failed', 'cancelled'), value
                    return value if value['state'] == 'completed' else None
                completed = Wait(PreviewDone, 'Native menu preview capture', 60)
                assert completed['files'], completed
                shutil.copy2(completed['files'][0], output / 'menu-preview.png')
                report['native_preview'] = dict(layout=ready['layout'], capture=completed)
            finally:
                game.Call('ui.preview_close', dict(preview_id=preview['preview_id']))
            started = False
            source = None
            script_modified = False
            try:
                run_id = 'M5Park'
                start = game.Call('gameplay.start', dict(scene_guid=state['scene_guid'], run_id=run_id,
                                                         fixed_delta_time=1/60, observe_domains=['ui']))
                started = True
                game.Call('editor.activate_panel', dict(type_name='Ailu::Editor::GameView'))

                def Step(count):
                    status = game.Call('gameplay.status')
                    target = status['steps_completed'] + count
                    game.Call('gameplay.step', dict(steps=count))
                    def Done():
                        current = game.Call('gameplay.status')
                        assert current['active'] and not current.get('error_code'), current
                        return current if current['steps_completed'] >= target else None
                    return Wait(Done, 'Gameplay steps')

                def Snap():
                    value = game.Call('gameplay.snapshot', dict(domains=['ui'], max_items=16, max_elements=1024, max_events=128))
                    assert not value['events_truncated'] and not value['domains']['ui']['truncated'], value
                    return value

                def Widget(snapshot, guid):
                    return next((w for w in snapshot['domains']['ui']['widgets'] if w['asset_guid'] == guid), None)

                def Ready(guid, visible=True):
                    def Read():
                        snap = Snap()
                        widget = Widget(snap, guid)
                        if widget and widget['visible'] == visible and (not visible or widget['layout']['layout_ready']):
                            return snap, widget
                    return Wait(Read, 'Widget layout ready')

                def Click(guid, name):
                    snap, widget = Ready(guid)
                    element, = [e for e in widget['layout']['elements'] if e['name'] == name and e['role'] == 'button']
                    assert element['hit_probe']['known'] and element['hit_probe']['reachable_at_point'], element
                    result = game.Call('ui.interact', dict(widget_handle=widget['handle'], element_guid=element['guid'],
                        action='pointer_click', expected_layout_revision=widget['layout']['layout_revision'],
                        run_id=run_id, run_instance=snap['status']['run_instance']))
                    assert result['applied'] and result['clicked'], result
                    return result

                def Events():
                    return [json.loads(e['payload']) for e in Snap()['events'] if e['type'] == 'M5Kit']

                Step(2)
                original_hud = Ready(hud_guid)[1]
                original_menu = Ready(menu_guid, False)[1]
                snap, widget = Ready(hud_guid)
                button, = [e for e in widget['layout']['elements'] if e['name'] == 'BuildButton' and e['role'] == 'button']
                stale = game.Call('ui.interact', dict(widget_handle=widget['handle'], element_guid=button['guid'],
                    action='pointer_click', expected_layout_revision=str(int(widget['layout']['layout_revision']) + 1), run_id=run_id,
                    run_instance=snap['status']['run_instance']))
                assert not stale['applied'] and stale['reason'] == 'layout_revision_conflict', stale
                report['checks']['stale_layout'] = stale
                source = (project / 'Assets/Scripts/Controller.lua').read_text(encoding='utf-8-sig')
                status = game.ScriptStatus(source_uri)
                game.ScriptUpdate(source_uri, source + '\n-- M5 reload probe\n', status['source_hash'],
                                  expected_asset_guid=status['asset_guid'])
                script_modified = True
                def Reloaded():
                    Step(1)
                    return any(e['phase'] == 'reloaded' for e in Events())
                Wait(Reloaded, 'Script reload')
                new_hud = Ready(hud_guid)[1]
                new_menu = Ready(menu_guid, False)[1]
                assert new_hud['handle'] == original_hud['handle'] and new_menu['handle'] != original_menu['handle']
                report['checks']['reload'] = dict(old_menu=original_menu['handle'], new_menu=new_menu['handle'])
                capture_rejections = {}
                handle = new_hud['handle']
                invalid = (
                    ('empty', dict(view_kind='game', widget_handles=[]), 'invalid_argument'),
                    ('duplicate', dict(view_kind='game', widget_handles=[handle, handle]), 'invalid_argument'),
                    ('malformed', dict(view_kind='game', widget_handles=[dict(index=handle['index'], generation=0)]), 'invalid_argument'),
                    ('missing', dict(view_kind='game', widget_handles=[dict(index=handle['index'])]), 'invalid_argument'),
                    ('wrong_view', dict(view_kind='scene', widget_handles=[handle]), 'invalid_argument'),
                    ('stale', dict(view_kind='game', widget_handles=[original_menu['handle']]), 'capture_not_ready'),
                )
                prior = Events()
                for label, arguments, code in invalid:
                    try:
                        game.Call('gameplay.capture', arguments)
                    except McpError as error:
                        assert error.code == code, (label, error)
                        capture_rejections[label] = dict(code=error.code, details=error.details)
                    else:
                        raise AssertionError(('Invalid capture accepted', label))
                assert Events() == prior
                report['checks']['capture_rejections'] = capture_rejections
                before = len(Events())
                build = Click(hud_guid, 'BuildButton')
                Step(2)
                after = Events()
                builds = [e for e in after[before:] if e['phase'] == 'build']
                assert len(builds) == 1 and builds[0]['balance'] == 75 and builds[0]['count'] == 1, builds
                before_status = len(after)
                status_click = Click(hud_guid, 'ExtraButton')
                Step(2)
                status_events = [e for e in Events()[before_status:] if e['phase'] == 'status']
                assert len(status_events) == 1 and status_events[0]['ok'], status_events
                assert status_events[0]['balance'] == 75 and status_events[0]['count'] == 1, status_events
                report['checks']['added_status_button'] = dict(receipt=status_click, events=status_events)
                Step(35)
                paused = Click(hud_guid, 'PauseButton')
                Step(2)
                pause_state = Events()[-1]
                assert pause_state['phase'] == 'pause' and pause_state['paused']
                menu = Ready(menu_guid)[1]
                assert menu['blocking']
                Step(120)
                assert Events()[-1] == pause_state, 'Simulation changed during pause'
                hud = Ready(hud_guid)[1]
                menu = Ready(menu_guid)[1]
                requested = game.Call('gameplay.capture', dict(view_kind='game', width=0, height=0,
                                      widget_handles=[hud['handle'], menu['handle']]))
                def PauseCaptureDone():
                    value = game.Call('render.capture_view_status', dict(capture_id=requested['capture_id']))
                    assert value['state'] not in ('failed', 'cancelled'), value
                    return value if value['state'] == 'completed' else None
                pause_capture = Wait(PauseCaptureDone, 'Native paused GameView capture', 60)
                metadata = pause_capture['ui_metadata']
                assert metadata['available'] and pause_capture['files'], pause_capture
                observed = {item['asset_guid']: item for item in metadata['widgets']}
                assert observed[menu_guid]['widget_handle'] == menu['handle'] and observed[menu_guid]['visible']
                shutil.copy2(pause_capture['files'][0], output / 'pause-menu.png')
                report['checks']['pause_capture'] = pause_capture
                resume = Click(menu_guid, 'ResumeButton')
                Step(45)
                events = Events()
                assert any(e['phase'] == 'resume' for e in events)
                assert events[-1]['visitors'] > pause_state['visitors'], events
                snap, hud = Ready(hud_guid)
                elements = {e['name']: e for e in hud['layout']['elements']}
                assert elements['BalanceText']['text'] == 'Balance: 75'
                assert elements['CapacityBar']['value'] > 0
                report['checks']['interaction'] = dict(build=build, pause=paused, resume=resume, events=events)
                for label, width, height in (('16x9', 1280, 720), ('16x10', 1280, 800), ('narrow', 1000, 800)):
                    # The native window can clamp large requests to the monitor. Keep its effective height
                    # and adjust width from the actual GameView extent, which includes dock geometry.
                    for attempt in range(12):
                        Step(3)
                        snap, hud = Ready(hud_guid)
                        actual = hud['layout']['pixel_size']
                        assert actual[0] > 0 and actual[1] > 0, actual
                        report['checks'].setdefault(label + '_measurements', []).append(
                            dict(view=actual, outer=list(host.size)))
                        ratio = width / height
                        if abs(actual[0] / actual[1] - ratio) < .02:
                            break
                        delta = round(actual[1] * ratio - actual[0])
                        host.Resize(max(800, host.size[0] + delta), host.size[1])
                    else:
                        raise AssertionError(('GameView aspect did not converge', label, actual, host.size))
                    for name in ('BuildButton', 'PauseButton'):
                        element, = [e for e in hud['layout']['elements'] if e['name'] == name and e['role'] == 'button']
                        assert element['hit_probe']['reachable_at_point'], (label, element)
                    requested = game.Call('gameplay.capture', dict(view_kind='game', width=0, height=0, widget_handles=[hud['handle']]))
                    def CaptureDone():
                        value = game.Call('render.capture_view_status', dict(capture_id=requested['capture_id']))
                        assert value['state'] not in ('failed', 'cancelled'), value
                        return value if value['state'] == 'completed' else None
                    completed = Wait(CaptureDone, 'Native GameView capture', 60)
                    metadata = completed['ui_metadata']
                    assert metadata['available'] and completed['files'], completed
                    selected, = metadata['widgets']
                    assert selected['widget_handle'] == hud['handle'] and selected['asset_guid'] == hud_guid, selected
                    assert selected['visible'] and selected['layout_ready'], selected
                    assert int(selected['layout_revision']) == int(hud['layout']['layout_revision']), (selected, hud['layout'])
                    assert int(selected['layout_frame_index']) <= int(metadata['source_application_frame'])
                    destination = output / (label + '.png')
                    shutil.copy2(completed['files'][0], destination)
                    from PIL import Image, ImageStat
                    with Image.open(destination) as image:
                        stats = ImageStat.Stat(image.convert('RGB'))
                        assert max(stats.stddev) > 1, ('Empty capture', label, stats.stddev)
                        assert image.size == (metadata['width'], metadata['height']), (image.size, metadata)
                        assert abs(image.width / image.height - width / height) < .03, (label, image.size)
                        regions = {}
                        for name in ('BalanceText', 'VisitorsText', 'CapacityBar', 'BuildButton', 'PauseButton'):
                            element, = [e for e in hud['layout']['elements'] if e['name'] == name]
                            x, y, w, h = element['geometry']['pixel_rect']
                            rect = (max(0, int(x)), max(0, int(y)), min(image.width, int(x+w)), min(image.height, int(y+h)))
                            assert rect[2] > rect[0] and rect[3] > rect[1], (name, rect)
                            deviation = ImageStat.Stat(image.convert('RGB').crop(rect)).stddev
                            assert max(deviation) > 1, (name, rect, deviation)
                            regions[name] = dict(rect=rect, stddev=deviation)
                        numeric = dict(size=list(image.size), stddev=stats.stddev, regions=regions, sha256=Digest(destination))
                    report['checks'][label] = dict(layout=hud['layout'], capture=completed, numeric=numeric)
                    host.Guard()
                status = game.ScriptStatus(source_uri)
                game.ScriptUpdate(source_uri, source + '\n-- M5 restart-required probe\n', status['source_hash'],
                                  expected_asset_guid=status['asset_guid'])
                def RestartRequired():
                    Step(1)
                    value = game.ScriptStatus(source_uri)
                    return value if value['status'] == 'restart_required' else None
                report['checks']['reload_after_purchase'] = Wait(RestartRequired, 'Reload requires restart after purchase')
                report['runtime'] = 'PASS'
            finally:
                primary_error = sys.exc_info()[0] is not None
                cleanup_errors = []
                if started:
                    try:
                        game.Call('gameplay.stop', dict(cancel=False))
                    except Exception:
                        cleanup_errors.append(traceback.format_exc())
                if script_modified:
                    try:
                        status = game.ScriptStatus(source_uri)
                        game.ScriptUpdate(source_uri, source, status['source_hash'], expected_asset_guid=status['asset_guid'])
                    except Exception:
                        cleanup_errors.append(traceback.format_exc())
                if cleanup_errors:
                    report['cleanup_errors'] = cleanup_errors
                    if not primary_error:
                        raise RuntimeError('M5 cleanup failed')
            host.Guard()

    try:
        RunEditor(args.editor, descriptor, runtime, True, 'author', output, Author)
        RunEditor(args.editor, descriptor, runtime, True, 'reopen', output, Reopen)
        # Player verification is performed after the Editor has fully exited.
        from ui_kit_player import RunPark
        report['player'] = RunPark(repo, project, output / 'player', args.build_tool.resolve(), args.player_suite.resolve(),
                                   authored, report['scene_guid'])
        report['result'] = 'AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED'
    except BaseException:
        report['error'] = traceback.format_exc()
        raise
    finally:
        Write(output / 'report.json', report)


if __name__ == '__main__':
    Main()
