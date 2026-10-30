"""Run against a windowed Debug Editor; writes only to a fresh evidence directory.

python Test/EditorThemeAcceptance.py --project F:/AiluEngine/AiluTestProj --output F:/AiluEngine/TestArtifacts/<run>
"""
import argparse
import copy
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import struct
import time


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-preset', default='Dark', choices=['Dark', 'Light'])
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    session = json.loads((args.project / '.ailu/editor_session.json').read_text())
    records = []
    user32 = ctypes.windll.user32
    handles = []
    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def FindWindow(handle, _):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
        title = ctypes.create_unicode_buffer(256)
        user32.GetWindowTextW(handle, title, len(title))
        if pid.value == session['pid'] and title.value.startswith('AiluEngine'):
            handles.append(handle)
        return True
    user32.EnumWindows(FindWindow, 0)
    assert handles, 'Editor window not found'
    def ReloadOnFocus():
        # FileWatchService is polled by the existing WindowFocusEvent path.
        user32.PostMessageW(wintypes.HWND(handles[0]), 0x0007, 0, 0)
        time.sleep(0.3)


    def Rpc(method, arguments=None, expected=True):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='ThemeAcceptance'))
        with open(session['pipe_name'], 'r+b', buffering=0) as pipe:
            payload = json.dumps(request).encode()
            pipe.write(struct.pack('<I', len(payload)) + payload)

            def Read(size):
                data = b''
                while len(data) < size:
                    chunk = pipe.read(size - len(data))
                    if not chunk:
                        raise RuntimeError('Editor pipe disconnected')
                    data += chunk
                return data

            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        records.append(dict(request=request, result=result))
        (args.output / 'rpc.json').write_text(json.dumps(records, indent=2))
        assert result['success'] == expected, result
        return result.get('data')

    def State(**arguments):
        return Rpc('editor.theme', arguments)

    def Snapshot(label):
        directory = args.output / label
        directory.mkdir()
        state = State(snapshot_directory=str(directory.resolve()))
        assert all(state[key] for key in ('primary', 'popup_button', 'popup_input', 'popup_border', 'dropdown_popup', 'popup_blur'))
        return directory, state

    def Capture(label):
        time.sleep(0.4)
        Rpc('render.capture_window', dict(output_directory=str((args.output / label).resolve())))
        for _ in range(60):
            status = Rpc('render.capture_status')
            if status['state'] == 'completed':
                return
            assert status['state'] not in ('failed', 'cancelled'), status
            time.sleep(0.25)
        raise RuntimeError('Capture timeout')

    def Equivalent(a, b):
        if isinstance(a, dict):
            return a.keys() == b.keys() and all(Equivalent(a[k], b[k]) for k in a)
        if isinstance(a, list):
            if a and isinstance(a[0], dict) and 'key' in a[0]:
                return Equivalent({x['key']: x['value'] for x in a}, {x['key']: x['value'] for x in b})
            return len(a) == len(b) and all(Equivalent(x, y) for x, y in zip(a, b))
        if isinstance(a, (int, float)):
            return abs(a - b) <= 0.00011
        return a == b

    initial = State()
    try:
        assert initial['preset'] == args.expected_preset, initial
        Capture('startup_' + initial['preset'].lower())
        retained = State()
        for unsupported in ('B1 Light', 'B1 Dark'):
            Rpc('editor.theme', dict(preset=unsupported), expected=False)
            assert State() == retained
        for preset in ('Dark', 'Light'):
            State(preset=preset)
            before, _ = Snapshot(preset + '_before')
            State(preset=preset, ui_path=str(before / 'UITheme.json'), style_path=str(before / 'EditorStyle.json'))
            after, _ = Snapshot(preset + '_after')
            for name in ('UITheme.json', 'EditorStyle.json'):
                assert Equivalent(json.loads((before / name).read_text()), json.loads((after / name).read_text())), (preset, name)
        State(preset='Light')
        Capture('light')
        previous_revision = State()['revision']
        for _ in range(10):
            for preset in ('Dark', 'Light'):
                current = State(preset=preset)
                assert current['revision'] > previous_revision
                previous_revision = current['revision']
        active, baseline = Snapshot('active')
        inactive, _ = Snapshot('inactive')
        State(preset='Light', ui_path=str(inactive / 'UITheme.json'), style_path=str(inactive / 'EditorStyle.json'))
        State(preset='Light', ui_path=str(active / 'UITheme.json'), style_path=str(active / 'EditorStyle.json'))
        ReloadOnFocus()
        document = json.loads((active / 'UITheme.json').read_text())
        changed = copy.deepcopy(document)
        changed['_button_style']['_min_size'][0] = 117
        changed['_button_style']['_normal']['_background']['_tint'] = [0.9, 0.2, 0.1, 1]
        (active / 'UITheme.json').write_text(json.dumps(changed))
        ReloadOnFocus()
        for _ in range(30):
            if State()['button_min_width'] == 117:
                break
            time.sleep(0.2)
        else:
            raise AssertionError('Active hot reload did not apply')
        shell = json.loads((active / 'EditorStyle.json').read_text())
        original_shell = copy.deepcopy(shell)
        shell['_toolbar_bg_color'] = [0.8, 0.2, 0.1, 1]
        shell['_toolbar_height'] = 42
        (active / 'EditorStyle.json').write_text(json.dumps(shell))
        ReloadOnFocus()
        for _ in range(30):
            if State()['toolbar_height'] == 42:
                break
            time.sleep(0.2)
        else:
            raise AssertionError('Shell hot reload did not apply')
        Capture('active_hot_reload')
        (inactive / 'UITheme.json').write_text(json.dumps(document))
        ReloadOnFocus()
        time.sleep(1)
        assert State()['button_min_width'] == 117
        retained = State()
        for label, text in [('syntax', '{broken'), ('type', '{"_typography":{"_normal_font_size":"bad"}}'),
                            ('root', '[]'), ('empty', '{}'), ('unknown', '{"unrelated":1}'), ('size', '{"_typography":{"_normal_font_size":0}}'),
                            ('named', '{"_button_styles":[{"key":"Popup","value":7}]}')]:
            path = args.output / (label + '.json')
            path.write_text(text)
            Rpc('editor.theme', dict(ui_path=str(path)), expected=False)
            assert State() == retained
        Rpc('editor.theme', dict(style_path=str(args.output / 'syntax.json')), expected=False)
        assert State() == retained
        Rpc('editor.theme', dict(ui_path=str(args.output / 'missing.json')), expected=False)
        assert State()['button_min_width'] == 117
        (active / 'UITheme.json').write_text('{broken')
        ReloadOnFocus()
        time.sleep(1)
        assert State()['button_min_width'] == 117
        (active / 'UITheme.json').write_text(json.dumps(document))
        (active / 'EditorStyle.json').write_text(json.dumps(original_shell))
        ReloadOnFocus()
        for _ in range(30):
            state = State()
            if state['button_min_width'] == baseline['button_min_width'] and state['toolbar_height'] == baseline['toolbar_height']:
                break
            time.sleep(0.2)
        else:
            raise AssertionError('Recovery failed')
        State(preset='Dark')
        Capture('restored_dark')
        (args.output / 'result.json').write_text(json.dumps(dict(result='PASS', cycles=10, initial=initial, final=State()), indent=2))
    finally:
        State(preset=initial['preset'], ui_path=initial['ui_path'], style_path=initial['style_path'])


if __name__ == '__main__':
    Main()
