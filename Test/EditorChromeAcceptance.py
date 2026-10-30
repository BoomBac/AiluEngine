"""Live M3 chrome geometry and capture checks; outputs go to a fresh evidence directory."""
import argparse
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
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    session = json.loads((args.project / '.ailu/editor_session.json').read_text())
    records = []
    user32 = ctypes.windll.user32
    handles = []
    callback_type = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)

    def Find(handle, _):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
        rect = wintypes.RECT()
        user32.GetClientRect(handle, ctypes.byref(rect))
        if pid.value == session['pid'] and rect.right > 400 and rect.bottom > 300:
            handles.append(handle)
        return True

    user32.EnumWindows(callback_type(Find), 0)
    assert handles, 'Visible Editor main window required'
    handle = handles[0]
    user32.SetWindowPos(handle, 1, -20000, -20000, 0, 0, 0x0011)
    user32.ShowWindow(handle, 8) # Keep rendering offscreen without activation.
    time.sleep(1)
    initial_rect = wintypes.RECT()
    user32.GetWindowRect(handle, ctypes.byref(initial_rect))

    def Rpc(method, arguments=None):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='M3ChromeAcceptance'))
        for attempt in range(20):
            try:
                connection = open(session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if attempt == 19:
                    raise
                time.sleep(0.1)
        with connection as pipe:
            data = json.dumps(request).encode()
            pipe.write(struct.pack('<I', len(data)) + data)

            def Read(size):
                data = b''
                while len(data) < size:
                    chunk = pipe.read(size - len(data))
                    if not chunk:
                        raise RuntimeError('Disconnected')
                    data += chunk
                return data

            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        records.append(dict(request=request, result=result))
        (args.output / 'rpc.json').write_text(json.dumps(records, indent=2))
        assert result['success'], result
        return result['data']

    def Resize(width, height):
        assert user32.SetWindowPos(handle, 1, -20000, -20000, width, height, 0x0010)
        time.sleep(2)

    def Capture(label):
        window_rect = wintypes.RECT()
        user32.GetWindowRect(handle, ctypes.byref(window_rect))
        assert window_rect.right < 0 and window_rect.bottom < 0, 'Capture must stay offscreen'
        assert user32.GetForegroundWindow() != handle, 'Capture must not activate the Editor'
        directory = args.output / label
        Rpc('render.capture_window', dict(output_directory=str(directory)))
        for _ in range(100):
            result = Rpc('render.capture_status')
            if result['state'] == 'completed':
                from PIL import Image
                path = next(directory.rglob('*.png'))
                with Image.open(path) as image:
                    image.verify()
                return str(path)
            assert result['state'] not in ['failed', 'cancelled'], result
            time.sleep(0.2)
        raise RuntimeError('Capture timeout')

    initial = Rpc('editor.theme')
    report = dict(pid=session['pid'], dpi=user32.GetDpiForWindow(handle), background_offscreen=True, screenshots={}, geometries={})
    try:
        report['initial_state'] = Rpc('editor.get_state')
        Rpc('editor.theme', dict(preset='Light'))
        for width, height in [(1920, 1080), (1600, 900), (1280, 720)]:
            Resize(width, height)
            label = f'b1_{width}x{height}'
            geometry = Rpc('editor.chrome')
            report['geometries'][label] = geometry
            widgets = geometry['widgets']
            toolbar = next(w for w in widgets if w['name'] == 'EditorToolbar')
            status = next(w for w in widgets if w['name'] == 'EditorStatusBar')
            assert toolbar['rect'] == [0, 0, width, 40], toolbar['rect']
            assert status['rect'] == [0, height - 24, width, 24], status['rect']
            root_tabs = [w for w in widgets if w['name'] == 'DockTab' and w['rect'][1] == 40]
            assert root_tabs and root_tabs[0]['rect'][3] == 34, root_tabs
            for tab in [w for w in widgets if w['name'] == 'DockTab']:
                inner = tab['elements'][2]['rect']
                assert abs(inner[3] - (tab['rect'][3] - 1)) < 0.01, (tab['rect'], inner)
            titles = [w for w in widgets if w['name'].endswith('_title')]
            assert titles and all(w['rect'][3] == 32 for w in titles), titles
            scene_view = next(w for w in widgets if w['name'] == 'SceneView_content')
            source = next(e for e in scene_view['elements'] if e['name'] == 'Image')['rect']
            content = scene_view['rect']
            expected_source = [content[0] + 1, content[1], content[2] - 2, content[3] - 1]
            assert all(abs(a - b) < 0.01 for a, b in zip(source, expected_source)), (source, expected_source)
            play = next(e for e in toolbar['elements'] if e.get('text') == 'Play')
            assert abs(play['rect'][0] - (width / 2 - 84)) < 3, play
            report['screenshots'][label] = Capture(label)
        for preset, label in [('Dark', 'dark'), ('Light', 'b1_restored')]:
            Rpc('editor.theme', dict(preset=preset))
            time.sleep(1)
            report['geometries'][label] = Rpc('editor.chrome')
            report['screenshots'][label] = Capture(label)
        for type_name, label in [('Ailu::Editor::GameView', 'gameview'), ('Ailu::Editor::SceneView', 'sceneview')]:
            Rpc('editor.activate_panel', dict(type_name=type_name))
            time.sleep(1)
            report['geometries'][label] = Rpc('editor.chrome')
            report['screenshots'][label] = Capture(label)
        report['final_state'] = Rpc('editor.get_state')
        assert report['initial_state']['entity_count'] == report['final_state']['entity_count']
        assert report['initial_state']['scene_guid'] == report['final_state']['scene_guid']
        report['status'] = 'PASS'
    finally:
        Rpc('editor.theme', dict(preset=initial['preset'], style_path=initial['style_path'], ui_path=initial['ui_path']))
        user32.SetWindowPos(handle, 1, -20000, -20000, initial_rect.right - initial_rect.left,
                            initial_rect.bottom - initial_rect.top, 0x0010)
        (args.output / 'result.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(dict(status=report['status'], screenshots=report['screenshots']), indent=2))


if __name__ == '__main__':
    Main()

