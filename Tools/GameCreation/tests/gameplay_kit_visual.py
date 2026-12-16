"""Capture saved M4 projects at native GameView size in separate hidden Editors."""
import argparse
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import shutil
import sys
import time
import traceback

sys.dont_write_bytecode = True
from acceptance import RunEditor, Write


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('repo', 'editor', 'mcp', 'output', 'source'):
        parser.add_argument('--' + name, required=True, type=Path)
    args = parser.parse_args()
    repo, output, source = args.repo.resolve(), args.output.resolve(), args.source.resolve(strict=True)
    sys.path[:0] = [str(repo / 'Tools/GameCreation'), str(repo / 'Test')]
    from ailu import connect
    from PlayerDeliverySmoke import Fingerprint, RejectLinks

    artifact_root = Path('F:/AiluEngine/TestArtifacts/game-creation-toolkit/m4').resolve(strict=True)
    assert source.is_relative_to(artifact_root) and output.is_relative_to(artifact_root) and source != output
    source_report = json.loads((source / 'report.json').read_text(encoding='utf-8'))
    assert all(source_report['projects'][kind]['result'] == 'PASS' for kind in ('park', 'training'))
    report = dict(result='FAIL', source=str(source), projects={})
    runner = ['dotnet', str(args.mcp.resolve())]

    def Step(game, count):
        before = game.Call('gameplay.status')
        game.Call('gameplay.step', dict(steps=count))
        deadline = time.monotonic() + 60
        while time.monotonic() < deadline:
            status = game.Call('gameplay.status')
            assert status['active'] and status['run_instance'] == before['run_instance'] and not status.get('error_code'), status
            if status['steps_completed'] >= before['steps_completed'] + count:
                return status
            time.sleep(.05)
        raise TimeoutError('Native visual step did not complete')

    def Audit(project, row):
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
        foreground = Owner(user32.GetForegroundWindow())
        row.setdefault('desktop', []).append(dict(pid=session['pid'], foreground_pid=foreground, windows=windows))
        assert foreground != session['pid'] and windows and not any(w['visible'] for w in windows)

    try:
        for kind in ('park', 'training'):
            root = output / kind
            root.mkdir()
            origin = source / kind / 'project'
            project = root / 'project'
            project.mkdir()
            descriptor, = origin.glob('*.ailuproject')
            paths = [descriptor, origin / 'Library/AssetDatabase.json']
            for folder in ('Assets', 'Config'):
                RejectLinks(origin / folder)
                paths.extend(p for p in (origin / folder).rglob('*') if p.is_file())
            hashes = {}
            for path in paths:
                RejectLinks(path)
                relative = path.relative_to(origin)
                destination = project / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, destination)
                hashes[relative.as_posix()] = Fingerprint(path)
                assert Fingerprint(destination) == hashes[relative.as_posix()]
            runtime = root / 'runtime'
            runtime.mkdir()
            for name in ('EngineConfig.json', 'EditorConfig.json', 'dock_layout.json', 'imgui.ini'):
                shutil.copy2(repo / 'Editor' / name, runtime / name)
            config = runtime / 'EditorConfig.json'
            settings = json.loads(config.read_text(encoding='utf-8-sig'))
            settings['_scene_path'] = ''
            Write(config, settings)
            row = report['projects'][kind] = dict(result='FAIL', source_hashes=hashes)
            authored = source_report['projects'][kind]

            def Capture():
                Audit(project, row)
                with connect(project=project, runner=runner, allow_write=True) as game:
                    started = False
                    try:
                        state = game.Call('editor.get_state')
                        assert state['scene_guid'] == authored['scene_guid'], state
                        actions = [dict(name=name, type='axis1d' if name in ('MoveX', 'MoveY') else 'button') for name in
                                   ('Place', 'Remove', 'Cancel', 'Interact', 'Invalid', 'Fail', 'Expensive', 'NextCell',
                                    'MoveX', 'MoveY', 'OrbitLeft', 'Zoom')]
                        row['start'] = game.Call('gameplay.start', dict(scene_guid=state['scene_guid'], run_id='M4Visual' + kind,
                                                                         input_actions=actions, observe_domains=['ui']))
                        started = True
                        game.Call('editor.activate_panel', dict(type_name='Ailu::Editor::GameView'))
                        Step(game, 2)
                        if kind == 'training':
                            game.Call('gameplay.input', dict(action='MoveX', value=dict(type='axis1d', value=1), hold_steps=30))
                            Step(game, 30)
                        action = 'Place' if kind == 'park' else 'Interact'
                        game.Call('gameplay.input', dict(action=action, value=dict(type='button', value=True), hold_steps=1))
                        Step(game, 2)
                        deadline = time.monotonic() + 45
                        last = None
                        while time.monotonic() < deadline:
                            snapshot = game.Call('gameplay.snapshot', dict(domains=['ui'], max_items=16, max_elements=256))
                            domain = snapshot['domains']['ui']
                            widgets = [w for w in domain['widgets'] if w['asset_guid'] == authored['authored']['assets']['hud']]
                            if domain['available'] and not domain['truncated'] and len(widgets) == 1:
                                layout = widgets[0]['layout']
                                texts = {e['name']: e.get('text') for e in layout['elements']}
                                last = dict(layout_ready=layout['layout_ready'], texts=texts, handle=widgets[0]['handle'])
                                expected = 'Balance: 75 | Facilities: 1' if kind == 'park' else 'Balance: 90 | Tokens: 1'
                                title = 'GARDEN WORKSHOP' if kind == 'park' else 'TRAINING GARDEN'
                                if layout['layout_ready'] and texts.get('BalanceText') == expected and texts.get('TitleText') == title:
                                    break
                            time.sleep(.1)
                        else:
                            raise TimeoutError(('Native HUD not ready', last))
                        row['hud'] = last
                        Audit(project, row)
                        row['capture'] = game.Capture(view='game', output=root / (kind + '-native.png'), width=0, height=0)
                    finally:
                        if started:
                            row['stop'] = game.Call('gameplay.stop', dict(cancel=False))
                            assert not row['stop']['active'] and not row['stop']['play_mode'], row['stop']
            RunEditor(args.editor, project / descriptor.name, runtime, True, 'visual', root, Capture)
            row['result'] = 'CAPTURED_VISUAL_REVIEW_REQUIRED'
    except BaseException:
        report['error'] = traceback.format_exc()
        raise
    finally:
        if all(row['result'] == 'CAPTURED_VISUAL_REVIEW_REQUIRED' for row in report['projects'].values()) and len(report['projects']) == 2:
            report['result'] = 'CAPTURED_VISUAL_REVIEW_REQUIRED'
        Write(output / 'visual-report.json', report)


if __name__ == '__main__':
    Main()
