"""S3 M1 public Automation acceptance. Launch only through PeripheralWorkspace Invoke -resource Desktop.

Uses only the supplied native-ui manifest's project, runtime, Editor and session. Artifact paths must be new and task-private.
The authoring phase does not certify the independent Scene HUD / graph gate, layout readiness, or packaged Player.
"""
import argparse
import copy
import ctypes
from ctypes import wintypes
import json
import hashlib
import math
import os
from pathlib import Path
import subprocess
import time
import traceback
import uuid
import sys

sys.dont_write_bytecode = True

from WidgetAuthoringEditorAcceptance import RpcClient, NativeInput, AllElements, WaitText, Capture, SaveJson, Fingerprint


def Wait(predicate, label, seconds=30):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(0.1)
    raise TimeoutError(label)


def StopOwnedEditor(process):
    user32 = ctypes.WinDLL('user32', use_last_error=True)
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]

    @callback_type
    def Close(handle, _):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
        if pid.value == process.pid:
            user32.PostMessageW(handle, 0x0010, 0, 0)
        return True

    user32.EnumWindows(Close, 0)
    process.wait(timeout=20)
    assert process.returncode == 0, ('Owned Editor exit', process.returncode)


def ResetGuids(node):
    node['_guid'] = str(uuid.uuid4())
    for child in node.get('_children', []):
        ResetGuids(child)


def Node(schema, kind, name, parent=None, size=(240, 40), position=(0, 0)):
    node = copy.deepcopy(schema[kind]['defaults'])
    ResetGuids(node)
    node['_name'] = name
    if parent:
        node['_slot_obj'] = copy.deepcopy(schema[parent]['child_slot'])
        node['_slot_obj']['_size'] = list(size)
        if '_size_policy_v' in node['_slot_obj']:
            node['_slot_obj']['_size_policy_v'] = 'kFixed'
        if '_position' in node['_slot_obj']:
            node['_slot_obj']['_position'] = list(position)
    return node


def Equivalent(actual, expected):
    if isinstance(actual, dict) and isinstance(expected, dict):
        assert actual.keys() == expected.keys(), (actual.keys() ^ expected.keys())
        for key in actual:
            Equivalent(actual[key], expected[key])
    elif isinstance(actual, list) and isinstance(expected, list):
        assert len(actual) == len(expected)
        for left, right in zip(actual, expected):
            Equivalent(left, right)
    elif isinstance(actual, (float, int)) and not isinstance(actual, bool) and isinstance(expected, (float, int)) and not isinstance(expected, bool):
        assert math.isclose(actual, expected, rel_tol=0.0, abs_tol=1e-6), (actual, expected)
    else:
        assert actual == expected, (actual, expected)


def NormalizeChildReferences(node):
    for child in node.get('_children', []):
        child.pop('_has_value', None)  # UIElement serializes children as inline elements, not Ref fields.
        NormalizeChildReferences(child)


def ByName(body, name):
    def Visit(node):
        if node['_name'] == name:
            return node
        return next((found for child in node.get('_children', []) if (found := Visit(child))), None)
    result = Visit(body['_root'])
    assert result, name
    return result


def Snapshot(rpc, guid):
    return rpc.Call('ui.inspect_asset', dict(asset_guid=guid))


def SaveAsset(rpc, guid):
    current = Snapshot(rpc, guid)
    return rpc.Call('asset.save', dict(asset_guid=guid, expected_revision=current['revision']))


def Failure(rpc, method, arguments, code):
    result = rpc.Call(method, arguments, expect_success=False)
    assert result['error']['code'] == code, result


def Authoring(rpc, output, prefix):
    described = rpc.Call('ui.describe')
    SaveJson(output / 'schema.json', described)
    schema = {control['type'].split('::')[-1]: control for control in described['controls']}
    assert set(schema) == {'Canvas', 'LinearBox', 'HorizontalBox', 'VerticalBox', 'Border', 'Text', 'Image', 'ProgressBar', 'Button', 'Slider', 'CheckBox'}
    textures = rpc.Call('asset.query', dict(type='Ailu.Render.Texture2D', limit=16))['items']
    assert textures, 'A registered real engine/editor texture is required for this fixture'
    root = Node(schema, 'Canvas', 'S3Root')
    root['_style_override']['_override_mask'] |= 1
    root['_style_override']['_background']['_type'] = 'kColor'
    root['_style_override']['_background']['_tint'] = [0.12, 0.16, 0.22, 1.0]
    box = Node(schema, 'VerticalBox', 'HUDStack', 'Canvas', (640, 180), (32, 32))
    label = Node(schema, 'Text', 'HealthText', 'VerticalBox')
    label['_text'] = '100 / 100'
    label['_style_override']['_override_mask'] = (1 << 8) | (1 << 2)
    label['_style_override']['_content_color'] = [1.0, 1.0, 1.0, 1.0]
    label['_style_override']['_font_size'] = 24.0
    bar = Node(schema, 'ProgressBar', 'HealthBar', 'VerticalBox', (600, 24))
    bar['_value'] = 0.75
    image = Node(schema, 'Image', 'Portrait', 'Canvas', (80, 80), (32, 260))
    image['_texture_guid'] = textures[0]['asset_guid']
    button = Node(schema, 'Button', 'PauseButton', 'Canvas', (180, 44), (900, 32))
    button['_children'][0]['_text'] = 'Pause'
    button['_children'][0]['_style_override']['_override_mask'] |= 1 << 8
    button['_style_override']['_override_mask'] |= 1
    button['_style_override']['_normal']['_content_color'] = [1.0, 1.0, 1.0, 1.0]
    button['_style_override']['_normal']['_background']['_tint'] = [0.15, 0.35, 0.55, 1.0]
    box['_children'] = [label, bar]
    root['_children'] = [box, image, button]
    hud = dict(_design_size=[1280.0, 720.0], _root=root)
    menu_root = Node(schema, 'Canvas', 'MenuRoot')
    panel = Node(schema, 'Border', 'MenuPanel', 'Canvas', (480, 320), (400, 200))
    menu_box = Node(schema, 'VerticalBox', 'Actions', 'Border', (440, 280))
    resume = Node(schema, 'Button', 'ResumeButton', 'VerticalBox')
    resume['_children'][0]['_text'] = 'Resume'
    resume['_children'][0]['_style_override']['_override_mask'] |= 1 << 8
    menu_box['_children'] = [resume]
    panel['_children'] = [menu_box]
    menu_root['_children'] = [panel]
    pause = dict(_design_size=[1280.0, 720.0], _root=menu_root)
    NormalizeChildReferences(hud['_root'])
    NormalizeChildReferences(pause['_root'])
    identities = []
    for name, body in [('HUD', hud), ('PauseMenu', pause)]:
        uri = f'project://{prefix}{name}.alasset'
        assert rpc.Call('ui.validate', dict(widget=body))['valid']
        created = rpc.Call('asset.create', dict(kind='widget', asset_path=uri, widget=body))
        guid = created['asset_guid']
        current = Snapshot(rpc, guid)
        assert current['source'] == 'authored'
        Equivalent(current['widget'], body)
        duplicate = rpc.Call('asset.create', dict(kind='widget', asset_path=uri, widget=body))
        assert duplicate['reused'] and duplicate['asset_guid'] == guid
        registered = rpc.Call('asset.create', dict(kind='widget', asset_path=uri, register_existing=True))
        assert registered['asset_guid'] == guid
        identities.append(dict(asset_guid=guid, asset_path=uri, name=prefix + name))
    identity = identities[0]
    guid = identity['asset_guid']
    before = Snapshot(rpc, guid)
    bad = copy.deepcopy(hud)
    bad['_root']['_unknown'] = True
    Failure(rpc, 'ui.validate', dict(widget=bad), 'ui_validation_failed')
    Failure(rpc, 'asset.create', dict(kind='widget', asset_path=f'project://{prefix}Invalid.alasset', widget=bad), 'widget_validation_failed')
    for forbidden in ['project://../Escape.alasset', 'engine://Escape.alasset']:
        rejected = rpc.Call('asset.create', dict(kind='widget', asset_path=forbidden, widget=hud), expect_success=False)
        assert rejected['error']['code'] in ['path_not_allowed', 'widget_path_invalid'], rejected
    slot = copy.deepcopy(label['_slot_obj'])
    slot['_size'] = [540.0, 44.0]
    operations = [dict(op='set_property', guid=label['_guid'], property='_text', value='90 / 100'),
                  dict(op='set_slot', guid=label['_guid'], slot=slot),
                  dict(op='reorder', guid=button['_guid'], index=0)]
    preview = rpc.Call('ui.validate', dict(asset_guid=guid, expected_revision=before['revision'], operations=operations))
    assert preview['valid'] and Snapshot(rpc, guid) == before
    applied = rpc.Call('ui.patch', dict(asset_guid=guid, expected_revision=before['revision'], operations=operations))
    assert applied['committed'] and not applied['saved'] and applied['dirty']
    assert ByName(applied['widget'], 'HealthText')['_text'] == '90 / 100'
    assert ByName(applied['widget'], 'HealthBar')['_guid'] == bar['_guid']
    Failure(rpc, 'ui.patch', dict(asset_guid=guid, expected_revision=before['revision'], operations=operations), 'asset_revision_conflict')
    rpc.Call('editor.undo')
    Equivalent(Snapshot(rpc, guid)['widget'], before['widget'])
    rpc.Call('editor.redo')
    Equivalent(Snapshot(rpc, guid)['widget'], applied['widget'])
    SaveAsset(rpc, guid)
    saved = Snapshot(rpc, guid)
    assert not saved['dirty']
    Failure(rpc, 'ui.patch', dict(asset_guid=guid, expected_revision=saved['revision'], operations=[
        dict(op='rename', guid=label['_guid'], value='Staged'), dict(op='set_property', guid=bar['_guid'], property='_missing', value=1)]),
        'ui_validation_failed')
    assert Snapshot(rpc, guid) == saved
    rpc.Call('asset.reimport', dict(asset_guid=guid))
    reopened = Snapshot(rpc, guid)
    Equivalent(reopened['widget'], saved['widget'])
    assert reopened['asset_guid'] == guid
    return identities


def Hud(rpc, identity):
    state = rpc.Call('editor.get_state')
    scene_guid = state['scene_guid']
    def Arguments(**extra):
        current = rpc.Call('editor.get_state')
        return dict(scene_guid=scene_guid, expected_scene_revision=current['scene_edit_revision'], **extra)
    assigned = rpc.Call('scene.set_hud', Arguments(widget_asset_guid=identity['asset_guid']))
    assert assigned['changed'] and assigned['widget_asset_guid'] == identity['asset_guid']
    noop = rpc.Call('scene.set_hud', Arguments(widget_asset_guid=identity['asset_guid']))
    assert not noop['changed'] and noop['scene_revision'] == assigned['scene_revision']
    Failure(rpc, 'scene.set_hud', dict(scene_guid=scene_guid, expected_scene_revision=assigned['scene_revision'] - 1,
                                    clear=True), 'scene_revision_conflict')
    rpc.Call('editor.undo')
    rpc.Call('editor.redo')
    cleared = rpc.Call('scene.set_hud', Arguments(clear=True))
    assert cleared['changed'] and cleared['widget_asset_guid'] == ''
    rpc.Call('editor.undo')
    rpc.Call('scene.save')
    mode = rpc.Call('editor.play_mode', dict(action='play'))
    assert mode['play_mode']
    try:
        Failure(rpc, 'scene.set_hud', Arguments(clear=True), 'editor_in_play_mode')
    finally:
        rpc.Call('editor.play_mode', dict(action='stop'))
    return dict(scene_guid=scene_guid, widget_asset_guid=identity['asset_guid'], checks='set/noop/stale/undo/redo/clear/save/Play-rejection')


def NativeEdit(rpc, native, identity, preset, round_index, report):
    current = Snapshot(rpc, identity['asset_guid'])
    old_name = current['widget']['_root']['_name']
    root_guid = current['widget']['_root']['_guid']
    field = Wait(lambda: next((item for item in AllElements(rpc.Call('editor.chrome'))
                              if item.get('input_text') == old_name and item['rect'][0] > 1250), None), 'Native root name input')
    new_name = old_name + 'X'
    native.Click(field['rect'])
    native.Key(0x23)  # End: preserve the existing text and append exactly one native text input.
    native.Key(0x23, True)
    for flags in (0x0004, 0x0006):
        event = native.Input()
        event.type = 1
        event.payload.ki.wScan = ord('X')
        event.payload.ki.dwFlags = flags
        native.Send([event])
    native.Key(0x0D)
    native.Key(0x0D, True)
    Wait(lambda: Snapshot(rpc, identity['asset_guid'])['widget']['_root']['_name'] == new_name, 'Native Inspector commit')
    edited = Snapshot(rpc, identity['asset_guid'])
    assert edited['dirty'] and edited['widget']['_root']['_guid'] == root_guid
    Failure(rpc, 'ui.patch', dict(asset_guid=identity['asset_guid'], expected_revision=edited['revision'], operations=[
        dict(op='rename', guid=root_guid, value='RejectedDirty')]), 'asset_revision_conflict')
    native.Click(WaitText(rpc, 'Undo')['rect'])
    Wait(lambda: Snapshot(rpc, identity['asset_guid'])['widget']['_root']['_name'] == old_name, 'Native Undo')
    undone = Snapshot(rpc, identity['asset_guid'])
    assert not undone['dirty']
    Equivalent(undone['widget'], current['widget'])
    native.Click(WaitText(rpc, 'Redo')['rect'])
    Wait(lambda: Snapshot(rpc, identity['asset_guid'])['widget']['_root']['_name'] == new_name, 'Native Redo')
    native.Click(WaitText(rpc, 'Save')['rect'])
    Wait(lambda: not Snapshot(rpc, identity['asset_guid'])['dirty'], 'Native save after Inspector edit')
    saved = Snapshot(rpc, identity['asset_guid'])
    rpc.Call('asset.reimport', dict(asset_guid=identity['asset_guid']))
    Equivalent(Snapshot(rpc, identity['asset_guid'])['widget'], saved['widget'])
    report.setdefault('native_edits', []).append(dict(theme=preset, root_guid=root_guid, before=old_name, after=new_name,
                                                   checks='Inspector keyboard/dirty conflict/native Undo/Redo/Save/reimport'))


def ReviewPixels(captures):
    from PIL import Image
    # This fixture uses the NativeInput helper's fixed 1600x1000 window at 96 DPI.
    rois = dict(bar=(529, 454, 894, 466), button=(1026, 429, 1127, 452), icon=(531, 570, 575, 595))
    reviews = []
    for capture in captures:
        with Image.open(capture['capture']['path']) as image:
            assert image.size == (1600, 1000), image.size
            rgba = image.convert('RGBA')
            background = rgba.getpixel((800, 600))
            fields = {}
            for name, rect in rois.items():
                pixels = rgba.crop(rect)
                colors = pixels.getcolors(pixels.width * pixels.height)
                assert any(color != background for _, color in colors), (name, 'Control ROI contains only background')
                fields[name] = dict(rect=rect, sha256=hashlib.sha256(pixels.tobytes()).hexdigest(), distinct_colors=len(colors))
            reviews.append(dict(theme=capture['theme']['preset'], background=background, fields=fields))
    assert all({name: value['sha256'] for name, value in review['fields'].items()} ==
               {name: value['sha256'] for name, value in reviews[0]['fields'].items()} for review in reviews)
    return dict(result='PASS', scope='Raw control presence and identical authored geometry across requested themes', samples=reviews)


def OpenWidget(rpc, native, identity):
    native.Foreground()
    rpc.Call('editor.activate_panel', dict(type_name='Ailu::Editor::AssetBrowser'))
    native.Click(WaitText(rpc, 'ProjAssets')['rect'])
    search = Wait(lambda: next((item for item in AllElements(rpc.Call('editor.chrome')) if item['name'] == 'AssetBrowserSearch'), None), 'Asset search')
    native.TypeText(search['rect'], identity['name'])
    icon = Wait(lambda: next((item for item in AllElements(rpc.Call('editor.chrome')) if item['name'] == identity['name'] and 'text' not in item), None),
                'Created Widget icon')
    native.Move(icon['rect'])
    for flags in (0x0002, 0x0004, 0x0002, 0x0004):
        event = native.Input()
        event.type = 0
        event.payload.mi.dwFlags = flags
        native.Send([event])
        time.sleep(0.05)
    WaitText(rpc, 'Designer')
    Wait(lambda: any(widget['name'].startswith('Widget Editor - ' + identity['name'])
                     for widget in rpc.Call('editor.chrome')['widgets']), 'Native WidgetEditor opened')


def Visual(rpc, output, identity, pid, report, themes):
    native = NativeInput(pid, report)
    original_theme = rpc.Call('editor.theme')
    captures = []
    try:
        OpenWidget(rpc, native, identity)
        for round_index, preset in enumerate(themes):
            applied_theme = rpc.Call('editor.theme', dict(preset=preset))
            assert applied_theme['preset'] == preset
            time.sleep(0.4)
            theme_capture = Capture(rpc, output, f'widget-editor-{round_index}-{preset.lower()}-theme-only')
            current = Snapshot(rpc, identity['asset_guid'])
            label = ByName(current['widget'], 'HealthText')
            value = f'{preset} refreshed {round_index}'
            patched = rpc.Call('ui.patch', dict(asset_guid=identity['asset_guid'], expected_revision=current['revision'], operations=[
                dict(op='set_property', guid=label['_guid'], property='_text', value=value)]))
            assert patched['committed'] and patched['dirty']
            # The existing open editor must refresh its isolated working and preview copies before saving.
            save = WaitText(rpc, 'Save')
            native.Click(save['rect'])
            Wait(lambda: not Snapshot(rpc, identity['asset_guid'])['dirty'], 'Native WidgetEditor Save')
            rpc.Call('asset.reimport', dict(asset_guid=identity['asset_guid']))
            assert ByName(Snapshot(rpc, identity['asset_guid'])['widget'], 'HealthText')['_text'] == value
            NativeEdit(rpc, native, identity, preset, round_index, report)
            layout = rpc.Call('editor.chrome')
            preview_bar = next(element for widget in layout['widgets'] for element in widget['elements'] if element['name'] == 'HealthBar')
            assert preview_bar['rect'][3] == 24.0, preview_bar
            label = f'widget-editor-{round_index}-{preset.lower()}'
            first = Capture(rpc, output, label)
            time.sleep(0.4)
            capture = Capture(rpc, output, label + '-settled')
            captures.append(dict(theme=applied_theme, theme_capture=theme_capture, layout_bar=preview_bar, first=first, capture=capture))
        report['raw_pixel_review'] = ReviewPixels(captures)
        return captures
    finally:
        rpc.Call('editor.theme', dict(preset=original_theme['preset']))
        native.Restore()


def VisualMenu(rpc, output, identity, pid, report, themes):
    native = NativeInput(pid, report)
    original_theme = rpc.Call('editor.theme')
    captures = []
    try:
        OpenWidget(rpc, native, identity)
        for round_index, preset in enumerate(themes):
            applied = rpc.Call('editor.theme', dict(preset=preset))
            assert applied['preset'] == preset
            NativeEdit(rpc, native, identity, preset, round_index, report)
            layout = rpc.Call('editor.chrome')
            resume = next(element for widget in layout['widgets'] for element in widget['elements'] if element['name'] == 'ResumeButton')
            assert resume['rect'][2] > 0 and resume['rect'][3] == 40.0, resume
            capture = Capture(rpc, output, f'pause-menu-{round_index}-{preset.lower()}')
            captures.append(dict(theme=applied, layout_resume=resume, capture=capture))
        return captures
    finally:
        rpc.Call('editor.theme', dict(preset=original_theme['preset']))
        native.Restore()


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--hud', action='store_true')
    parser.add_argument('--visual', action='store_true')
    parser.add_argument('--visual-menu', action='store_true')
    parser.add_argument('--reopen-receipt', type=Path)
    parser.add_argument('--theme-order', nargs='+', choices=['Light', 'Dark'], default=['Light', 'Dark'])
    args = parser.parse_args()
    manifest = json.loads(args.manifest.read_text(encoding='utf-8-sig'))
    assert manifest['task'] == 'native-ui'
    output = args.output.resolve()
    assert output.is_relative_to(Path(manifest['tests']).resolve()) and not output.exists()
    assert Path(os.environ['TEMP']).resolve() == (Path(manifest['tests']) / 'temp').resolve(), 'Use the wrapper Desktop resource lock'
    output.mkdir(parents=True)
    runtime = Path(manifest['runtime'])
    project = Path(manifest['project'])
    editor = Path(manifest['binaries']) / 'out/editor/bin/x64/debug/Editor.exe'
    session_path = project / '.ailu/editor_session.json'
    assert not session_path.exists(), 'Refuse to overwrite or consume an existing Editor session'
    config_paths = [runtime / 'EditorConfig.json', runtime / 'dock_layout.json', runtime / 'EngineConfig.json']
    backups = {path: path.read_bytes() if path.exists() else None for path in config_paths}
    report = dict(result='FAIL', scope='S3 M1 authoring adapter; no layout/runtime/visual/Cook gate claim', editor=str(editor), project=str(project))
    process = None
    session = None
    try:
        with (output / 'editor.stdout.txt').open('wb') as stdout, (output / 'editor.stderr.txt').open('wb') as stderr:
            startup = subprocess.STARTUPINFO()
            startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startup.wShowWindow = 0
            process = subprocess.Popen([str(editor), str(project / 'Peripheral.ailuproject'), '--editor-user-dir', str(runtime),
                                        '--dock-layout', str(runtime / 'dock_layout.json'), '--automation-grant=all'],
                                       cwd=runtime, stdout=stdout, stderr=stderr, startupinfo=startup)
            def Session():
                assert process.poll() is None, ('Editor exited during startup', process.returncode)
                return json.loads(session_path.read_text(encoding='utf-8-sig')) if session_path.exists() else None
            session = Wait(Session, 'Editor session', 150)
            assert session['pid'] == process.pid and Path(session['project_path']).resolve() == project.resolve()
            report.update(pid=process.pid, session_id=session['session_id'], pipe_name=session['pipe_name'])
            SaveJson(output / 'session.json', session)
            rpc = RpcClient(session, output, caller='S3NativeUIAuthoringM1')
            names = {method['name'] for method in rpc.Call('automation.list_methods')['methods']}
            assert {'ui.describe', 'ui.inspect_asset', 'ui.validate', 'ui.patch'} <= names
            if args.reopen_receipt:
                assert args.reopen_receipt.resolve().is_relative_to(Path(manifest['tests']).resolve())
                previous = json.loads(args.reopen_receipt.read_text(encoding='utf-8'))
                assert previous['result'] == 'PASS' and previous['exit_code'] == 0
                report['identities'] = previous['identities']
                for identity, before in zip(report['identities'], previous['final_snapshots'], strict=True):
                    reopened = Snapshot(rpc, identity['asset_guid'])
                    assert not reopened['dirty'] and reopened['asset_guid'] == before['asset_guid']
                    Equivalent(reopened['widget'], before['widget'])
                report['cold_reopen'] = str(args.reopen_receipt)
            else:
                report['identities'] = Authoring(rpc, output, 'S3' + uuid.uuid4().hex[:8])
            if args.visual:
                report['captures'] = Visual(rpc, output, report['identities'][0], process.pid, report, args.theme_order)
            if args.visual_menu:
                assert not args.visual, 'Use separate native processes for HUD and PauseMenu to keep their windows independent'
                report['menu_captures'] = VisualMenu(rpc, output, report['identities'][1], process.pid, report, args.theme_order)
            if args.hud:
                assert 'scene.set_hud' in names, 'IR002-A is not registered'
                report['hud'] = Hud(rpc, report['identities'][0])
            report['final_snapshots'] = [Snapshot(rpc, identity['asset_guid']) for identity in report['identities']]
            report['result'] = 'PASS'
            StopOwnedEditor(process)
    except Exception:
        report['error'] = traceback.format_exc()
        raise
    finally:
        if process and process.poll() is None:
            try:
                StopOwnedEditor(process)
            except Exception:
                process.kill()
                process.wait()
                report['forced_exit'] = True
                report['result'] = 'FAIL'
        if process:
            report['exit_code'] = process.returncode
        if session_path.exists() and session and process and process.returncode == 0:
            actual = json.loads(session_path.read_text(encoding='utf-8-sig'))
            assert all(actual[key] == session[key] for key in ['pid', 'session_id', 'pipe_name', 'project_path'])
            SaveJson(output / 'completed-session.json', actual)
            session_path.unlink()
        for path, before in backups.items():
            if before is not None:
                path.write_bytes(before)
            elif path.exists():
                path.unlink()
            assert (path.read_bytes() if path.exists() else None) == before
        report['runtime_restored'] = True
        SaveJson(output / 'report.json', report)
    print(json.dumps({key: report[key] for key in ['result', 'pid', 'exit_code', 'runtime_restored', 'cold_reopen'] if key in report}))


if __name__ == '__main__':
    Main()