"""Exercise two authored M4 projects in owned hidden Editors, then package and play the park."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import time
import traceback

sys.dont_write_bytecode = True
from acceptance import Fixture, RunEditor, Write


def Digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('repo', 'editor', 'mcp', 'build-tool', 'player-suite', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    repo, output = args.repo.resolve(), args.output.resolve()
    sys.path.insert(0, str(repo / 'Tools/GameCreation'))
    sys.path.insert(0, str(repo / 'Tools/GameCreation/examples'))
    sys.path.insert(0, str(repo / 'Test'))
    from ailu import connect
    from gameplay_kit.author import Build
    from gameplay_kit_player import RunPark

    runner = ['dotnet', str(args.mcp.resolve())]
    report = dict(result='FAIL', projects={}, player='NOT_RUN', command=sys.argv,
                  editor_sha256=Digest(args.editor), mcp_sha256=Digest(args.mcp),
                  engine_sha256=Digest(args.editor.parent / 'Engine_d.dll'))
    diff = subprocess.check_output(['git', '-C', str(repo), 'diff', '--binary'])
    (output / 'source.diff').write_bytes(diff)
    report['source_diff_sha256'] = hashlib.sha256(diff).hexdigest()

    def Audit(project, label, row):
        import ctypes
        from ctypes import wintypes
        session = json.loads((project / '.ailu/editor_session.json').read_text(encoding='utf-8-sig'))
        user32 = ctypes.WinDLL('user32', use_last_error=True)
        user32.GetForegroundWindow.restype = wintypes.HWND
        user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        user32.IsWindowVisible.argtypes = [wintypes.HWND]
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        windows = []

        def Owner(handle):
            pid = wintypes.DWORD()
            user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
            return pid.value

        @callback_type
        def Visit(handle, _):
            if Owner(handle) == session['pid']:
                windows.append(dict(handle=int(handle), visible=bool(user32.IsWindowVisible(handle))))
            return True

        user32.EnumWindows(Visit, 0)
        sample = dict(label=label, pid=session['pid'], foreground_pid=Owner(user32.GetForegroundWindow()), windows=windows)
        row.setdefault('desktop', []).append(sample)
        assert sample['foreground_pid'] != session['pid'] and windows and not any(w['visible'] for w in windows), sample

    def Step(game, count):
        before = game.Call('gameplay.status')
        target = before['steps_completed'] + count
        game.Call('gameplay.step', dict(steps=count))
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            status = game.Call('gameplay.status')
            assert status['active'] and status['run_instance'] == before['run_instance'] and not status.get('error_code'), status
            if status['steps_completed'] >= target:
                assert status['steps_completed'] == target, status
                return status
            time.sleep(.03)
        raise TimeoutError(f'Gameplay step {target} did not complete')

    def Snapshot(game):
        return game.Call('gameplay.snapshot', dict(max_entities=128, max_events=128, domains=['ui'], max_items=32))

    def Events(snapshot):
        result = []
        for event in snapshot['events']:
            if event['type'] == 'M4Kit':
                result.append(json.loads(event['payload']))
        return result

    def Exercise(game, kind, scene_guid, authored, project, row):
        actions = [dict(name=name, type='axis1d' if name in ('MoveX', 'MoveY') else 'button') for name in
                   ('Place', 'Remove', 'Cancel', 'Interact', 'Invalid', 'Fail', 'Expensive', 'NextCell', 'MoveX', 'MoveY', 'OrbitLeft', 'Zoom')]

        def Input(name, value=True, hold=1):
            input_type = 'axis1d' if name in ('MoveX', 'MoveY') else 'button'
            game.Call('gameplay.input', dict(action=name, value=dict(type=input_type, value=value), hold_steps=hold))

        def Read(label):
            snapshot = Snapshot(game)
            events = Events(snapshot)
            assert events and not snapshot['events_truncated'], (label, snapshot['events'])
            row.setdefault('checkpoints', {})[label] = dict(status=snapshot['status'], events=events)
            return events

        def Position(guid):
            snapshot = game.Call('gameplay.snapshot', dict(entity_guids=[guid], max_entities=1))
            assert len(snapshot['entities']) == 1 and snapshot['entities'][0]['entity_guid'] == guid, snapshot
            return snapshot['entities'][0]['position']

        def HudReady(balance, count):
            deadline = time.monotonic() + 45
            last = None
            while time.monotonic() < deadline:
                snapshot = Snapshot(game)
                domain = snapshot['domains']['ui']
                widgets = [w for w in domain['widgets'] if w['asset_guid'] == authored['assets']['hud']]
                if domain['available'] and not domain['truncated'] and len(widgets) == 1:
                    layout = widgets[0]['layout']
                    texts = {element['name']: element.get('text') for element in layout['elements']}
                    last = dict(layout_ready=layout['layout_ready'], texts=texts, handle=widgets[0]['handle'])
                    expected = f'Balance: {balance} | ' + (f'Facilities: {count}' if kind == 'park' else f'Tokens: {count}')
                    title = 'GARDEN WORKSHOP' if kind == 'park' else 'TRAINING GARDEN'
                    if layout['layout_ready'] and texts.get('BalanceText') == expected and texts.get('TitleText') == title:
                        return last
                time.sleep(.1)
            raise TimeoutError(('Native HUD layout did not become ready', last))

        def Check(events, phase, ok, balance=None, count=None, reason=None):
            candidates = [event for event in events if event['kind'] == kind and event['phase'] == phase]
            assert candidates, (kind, phase, events)
            event = candidates[-1]
            assert event['ok'] == ok, event
            if balance is not None:
                assert event['balance'] == balance, event
            if count is not None:
                assert event['count'] == count, event
            if reason is not None:
                assert event['reason'] == reason, event
            return event

        started = False
        try:
            start = game.Call('gameplay.start', dict(scene_guid=scene_guid, run_id='M4' + kind, input_actions=actions,
                                                      fixed_delta_time=1 / 60, observe_domains=['ui']))
            started = True
            row['start'] = start
            assert start['active'] and start['play_mode'], start
            row['game_view'] = game.Call('editor.activate_panel', dict(type_name='Ailu::Editor::GameView'))
            Step(game, 2)
            row['initial_hud'] = HudReady(100, 0)
            events = Read('ready')
            Check(events, 'ready', True, 100, 0)
            camera = authored['entities']['camera']
            camera_before = Position(camera)
            if kind == 'park':
                Input('Cancel')
                Step(game, 2)
                Check(Read('cancel'), 'cancel', True, 100, 0)
                Input('Invalid')
                Step(game, 2)
                Check(Read('invalid'), 'place', False, 100, 0)
                Input('Fail')
                Step(game, 2)
                Check(Read('spawn_failure'), 'place', False, 100, 0)
                Input('Expensive')
                Step(game, 2)
                Check(Read('insufficient'), 'place', False, 100, 0)
                Input('Place')
                Step(game, 2)
                placed = Check(Read('placed'), 'place', True, 75, 1)
                assert placed['entity_guid'], placed
                Input('Place')
                Step(game, 2)
                Check(Read('occupied'), 'place', False, 75, 1)
                Input('Remove')
                Step(game, 2)
                Check(Read('removed'), 'remove', True, 75, 0)
                Input('Place')
                Step(game, 2)
                Check(Read('reused_cell'), 'place', True, 50, 1)
                Input('Interact')
                Step(game, 2)
                Check(Read('interact'), 'interact', True, 50, 1)
                Input('OrbitLeft', hold=10)
                Input('Zoom', hold=10)
                Step(game, 10)
                Check(Read('camera'), 'camera', True)
            else:
                Input('MoveX', 1.0, 30)
                Step(game, 30)
                movement = Check(Read('movement'), 'move', True)
                assert movement['x'] >= -2, movement
                player = authored['entities']['player']
                moved = Position(player)
                assert moved[0] > -1.5, moved
                Input('Interact')
                Step(game, 2)
                Check(Read('purchase'), 'interact', True, 90, 1)
                Input('Expensive')
                Step(game, 2)
                Check(Read('insufficient'), 'interact', False, 90, 1, 'insufficient_funds')
                Input('Zoom', hold=10)
                Step(game, 10)
                Check(Read('camera'), 'camera', True)
            camera_after = Position(camera)
            assert math.dist(camera_before, camera_after) > .05, (camera_before, camera_after)
            row['camera_motion'] = dict(before=camera_before, after=camera_after)
            row['assertions'] = game.Call('gameplay.assert', dict(assertions=[dict(type='scene_error_count', max=0)]))
            assert row['assertions']['passed'], row['assertions']
            widgets = Snapshot(game)['domains']['ui']['widgets']
            huds = [widget for widget in widgets if widget['asset_guid'] == authored['assets']['hud']]
            assert len(huds) == 1, widgets
            old_hud = huds[0]['handle']
            row['capture_hud'] = HudReady(50 if kind == 'park' else 90, 1)
            row['capture'] = game.Capture(view='game', output=output / (kind + '-game.png'), width=0, height=0)
        finally:
            if started:
                row['stop'] = game.Call('gameplay.stop', dict(cancel=False))
                assert not row['stop']['active'] and not row['stop']['play_mode'], row['stop']

        restarted = False
        changed = False
        controller_uri = 'project://Scripts/Controller.alasset'
        controller_source = (project / 'Assets/Scripts/Controller.lua').read_text(encoding='utf-8')
        try:
            second = game.Call('gameplay.start', dict(scene_guid=scene_guid, run_id='M4Restart' + kind, input_actions=actions,
                                                       fixed_delta_time=1 / 60, observe_domains=['ui']))
            restarted = True
            assert second['run_instance'] != start['run_instance'], second
            Step(game, 2)
            Check(Read('restarted'), 'ready', True, 100, 0)
            widgets = Snapshot(game)['domains']['ui']['widgets']
            huds = [widget for widget in widgets if widget['asset_guid'] == authored['assets']['hud']]
            assert len(huds) == 1 and huds[0]['handle'] != old_hud, (old_hud, widgets)
            from ailu.transport import McpError
            try:
                stale = game.Call('ui.inspect', dict(widget_handles=[old_hud], max_items=8, max_elements=64))
            except McpError as error:
                assert error.code == 'invalid_handle', error
                stale = dict(rejected=error.code)
            else:
                assert not stale['widgets'], stale
            row['hud_lifetime'] = dict(old=old_hud, new=huds[0]['handle'], stale=stale)
            row['restart'] = second
            status = game.ScriptStatus(controller_uri)
            assert status['asset_guid'] == authored['assets']['controller'], status
            game.ScriptUpdate(controller_uri, controller_source + '\n-- M4 reload probe\n', status['source_hash'],
                              expected_asset_guid=status['asset_guid'])
            changed = True
            deadline = time.monotonic() + 45
            while time.monotonic() < deadline:
                status = game.ScriptStatus(controller_uri)
                if status['status'] == 'restart_required':
                    break
                Step(game, 1)
                time.sleep(.2)
            else:
                raise TimeoutError(('Controller did not require restart after reload', status))
            row['reload_policy'] = status
        finally:
            if restarted:
                row['restart_stop'] = game.Call('gameplay.stop', dict(cancel=False))
                assert not row['restart_stop']['active'] and not row['restart_stop']['play_mode'], row['restart_stop']
            if changed:
                status = game.ScriptStatus(controller_uri)
                game.ScriptUpdate(controller_uri, controller_source, status['source_hash'], expected_asset_guid=status['asset_guid'])

    def Probe():
        root = output / 'probe'
        root.mkdir()
        project, descriptor, runtime = Fixture(repo, root)
        row = report['probe'] = dict(result='FAIL')
        authored = {}

        def AuthorProbe():
            Audit(project, 'probe-author', row)
            with connect(project=project, runner=runner, allow_write=True) as game:
                authored.update(Build(game, repo, 'training'))
                source = (repo / 'Tools/GameCreation/kits/gameplay-1.0.0/tests/runtime_checks.lua').read_text(encoding='utf-8-sig')
                game.ScriptCreate('project://Scripts/RuntimeChecks.alasset', source)
                probe_source = '''local checks = require("RuntimeChecks")
local prefab = Prefab("project://Prefabs/Facility.alasset")
local actions = InputAction("project://Input/KitInput.alasset")
local script = {}
function script:on_create()
    assert(input:load_action_asset(actions))
    assert(input:push_context("KitTraining"))
    assert(input:pop_context("KitTraining"))
    assert(not input:pop_context("KitTraining"))
    assert(input:push_context("KitTraining"))
    self._checked = false
end
function script:on_update()
    if self._checked then return end
    self._checked = true
    local count = checks.run(self.scene, self.scene:find_entity_by_name("Player"), self.scene:get_main_camera(), prefab)
    gameplay.emit_event("M4Checks", tostring(count))
end
function script:on_destroy() input:pop_context("KitTraining") end
return script
'''
                probe = game.ScriptCreate('project://Scripts/ChecksProbe.alasset', probe_source)
                plan = game.Scene().Plan()
                entity = plan.CreateEntity('ChecksProbe')
                plan.AddComponent(entity, 'Ailu.ECS.ScriptComponent')
                plan.SetProperty(entity, 'Ailu.ECS.ScriptComponent', '_script_asset', probe['asset_guid'])
                row['probe_entity'] = plan.Apply()['entity_guids']
                game.Scene().Save()

        def RunProbe():
            Audit(project, 'probe-run', row)
            with connect(project=project, runner=runner, allow_write=True) as game:
                scene_guid = game.Call('editor.get_state')['scene_guid']
                started = False
                try:
                    row['start'] = game.Call('gameplay.start', dict(scene_guid=scene_guid, run_id='M4Probe'))
                    started = True
                    Step(game, 2)
                    snapshot = Snapshot(game)
                    results = [event for event in snapshot['events'] if event['type'] == 'M4Checks']
                    assert len(results) == 1 and int(results[0]['payload']) == 26, (results, snapshot['events'])
                    row['checks'] = results[0]
                    assertion = game.Call('gameplay.assert', dict(assertions=[dict(type='scene_error_count', max=0)]))
                    assert assertion['passed'], assertion
                    row['assertions'] = assertion
                finally:
                    if started:
                        row['stop'] = game.Call('gameplay.stop', dict(cancel=False))
                        assert not row['stop']['active'] and not row['stop']['play_mode'], row['stop']
        RunEditor(args.editor, descriptor, runtime, True, 'author', root, AuthorProbe)
        RunEditor(args.editor, descriptor, runtime, True, 'probe', root, RunProbe)
        row['result'] = 'PASS'
        Write(root / 'report.json', row)

    try:
        Probe()
        for kind in ('park', 'training'):
            root = output / kind
            root.mkdir()
            project, descriptor, runtime = Fixture(repo, root)
            row = report['projects'][kind] = dict(result='FAIL', project=str(project))
            authored = {}

            def Author():
                Audit(project, 'author', row)
                with connect(project=project, runner=runner, allow_write=True, trace_path=root / 'author.trace.jsonl') as game:
                    single = game.Kit().Install(['economy'])
                    repeated = game.Kit().Install(['economy'])
                    assert single['created'] == ['economy'] and repeated['reused'] == ['economy'], (single, repeated)
                    try:
                        game.Kit().Install(['missing_module'])
                    except ValueError as error:
                        invalid = str(error)
                    else:
                        raise AssertionError('Unknown kit dependency was accepted')
                    authored.update(Build(game, repo, kind))
                    row['authored'] = authored
                    assert set(authored['install']['created']) == {'movement', 'camera', 'interaction', 'placement'}, authored['install']
                    assert authored['install']['reused'] == ['economy'], authored['install']
                    combined = game.Kit().Install(['movement', 'camera', 'interaction', 'economy', 'placement'])
                    assert not combined['created'] and len(combined['reused']) == 5, combined
                    source = project / 'Assets/Scripts/gameplay/economy.lua'
                    original = source.read_bytes()
                    manifest = project / '.ailu/game-creation/gameplay-kit.json'
                    manifest_before = manifest.read_bytes()
                    try:
                        source.write_bytes(original + b'\n-- user edit\n')
                        try:
                            game.Kit().Install(['economy'])
                        except ValueError as error:
                            conflict = str(error)
                        else:
                            raise AssertionError('Modified module was silently overwritten')
                        assert source.read_bytes() == original + b'\n-- user edit\n'
                        assert manifest.read_bytes() == manifest_before
                    finally:
                        source.write_bytes(original)
                    row['install_checks'] = dict(single=single, repeated=repeated, combined=combined, invalid=invalid, conflict=conflict,
                                                 restored_sha256=hashlib.sha256(original).hexdigest())
                    game.Scene().Save()

            def Reopen():
                Audit(project, 'reopen', row)
                with connect(project=project, runner=runner, allow_write=True, trace_path=root / 'reopen.trace.jsonl') as game:
                    state = game.Call('editor.get_state')
                    scene_guid = state['scene_guid']
                    row['scene_guid'] = scene_guid
                    for entity_guid in authored['entities'].values():
                        item = game.Call('scene.inspect_entity', dict(entity_guid=entity_guid))
                        assert item['entity_guid'] == entity_guid, item
                    for asset in authored['assets'].values():
                        assert asset, authored
                    Exercise(game, kind, scene_guid, authored, project, row)
                    Audit(project, 'stopped', row)

            RunEditor(args.editor, descriptor, runtime, True, 'author', root, Author)
            RunEditor(args.editor, descriptor, runtime, True, 'reopen', root, Reopen)
            row['result'] = 'PASS'
            Write(root / 'report.json', row)
        installs = {kind: report['projects'][kind]['install_checks']['combined']['modules'] for kind in ('park', 'training')}
        assert set(installs['park']) == set(installs['training']) == {'movement', 'camera', 'interaction', 'economy', 'placement'}
        assert all(installs['park'][name]['sha256'] == installs['training'][name]['sha256'] for name in installs['park'])
        counts = {}
        for kind in ('park', 'training'):
            scripts = output / kind / 'project/Assets/Scripts'
            counts[kind] = {}
            for path in sorted(scripts.rglob('*.lua')):
                lines = path.read_text(encoding='utf-8-sig').splitlines()
                counts[kind][path.relative_to(scripts).as_posix()] = dict(physical=len(lines),
                    nonblank=sum(bool(line.strip()) and not line.lstrip().startswith('--') for line in lines))
        report['reuse'] = dict(shared_modules=sorted(installs['park']), identical_source_hashes=True,
                               line_counts=counts, counting='Lua physical lines and nonblank non-comment lines')
        report['player'] = RunPark(repo, output / 'park/project', output / 'park-player', args.build_tool.resolve(),
                                   args.player_suite.resolve(), dict(scene_guid=report['projects']['park']['scene_guid'],
                                   controller_guid=report['projects']['park']['authored']['entities']['controller']))
        report['result'] = 'AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED'
    except BaseException:
        report['error'] = traceback.format_exc()
        raise
    finally:
        Write(output / 'report.json', report)


if __name__ == '__main__':
    Main()
