"""Validate native title-bar drag hit testing and movement in two Editor toolbar gaps."""
import argparse
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import struct
import time

WM_NCHITTEST = 0x0084
HTCAPTION = 2


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    session = json.loads((args.project / '.ailu/editor_session.json').read_text())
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
    assert handles, 'Editor main window not found'
    handle = handles[0]
    records = []
    report = {'pid': session['pid'], 'dpi': user32.GetDpiForWindow(handle), 'regions': {}, 'screenshots': {}}

    def Rpc(method, arguments=None):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='WindowDragAcceptance'))
        for attempt in range(30):
            try:
                pipe = open(session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if attempt == 29:
                    raise
                time.sleep(0.1)
        with pipe:
            payload = json.dumps(request).encode()
            pipe.write(struct.pack('<I', len(payload)) + payload)
            def Read(size):
                data = b''
                while len(data) < size:
                    data += pipe.read(size - len(data))
                return data
            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        records.append({'request': request, 'result': result})
        (args.output / 'rpc.json').write_text(json.dumps(records, indent=2))
        assert result['success'], result
        return result['data']

    def WindowRect():
        rect = wintypes.RECT()
        user32.GetWindowRect(handle, ctypes.byref(rect))
        return [rect.left, rect.top, rect.right, rect.bottom]

    def Capture():
        directory = args.output / 'capture'
        Rpc('render.capture_window', {'output_directory': str(directory)})
        for _ in range(120):
            status = Rpc('render.capture_status')
            if status['state'] == 'completed':
                paths = list(directory.rglob('*.png'))
                assert paths, 'Capture completed without PNG'
                report['screenshots']['editor'] = str(paths[0])
                return
            assert status['state'] not in ('failed', 'cancelled'), status
            time.sleep(0.2)
        raise TimeoutError('Editor capture timed out')

    def DragRegion(name, x, y, origin_x, origin_y):
        user32.SetForegroundWindow(handle)
        time.sleep(0.5)
        start = wintypes.POINT(origin_x + x, origin_y + y)
        assert user32.SetCursorPos(start.x, start.y)
        packed = ((start.y & 0xFFFF) << 16) | (start.x & 0xFFFF)
        hit = user32.SendMessageW(handle, WM_NCHITTEST, 0, packed)
        before = WindowRect()
        assert hit == HTCAPTION, f'{name}: WM_NCHITTEST={hit}, expected HTCAPTION'
        user32.mouse_event(0x0002, 0, 0, 0, 0)
        time.sleep(0.4)
        assert user32.SetCursorPos(start.x + 64, start.y + 36)
        user32.mouse_event(0x0001 | 0x0002, 0, 0, 0, 0)
        time.sleep(0.5)
        user32.SetCursorPos(start.x + 64, start.y + 36)
        user32.mouse_event(0x0001 | 0x0002, 0, 0, 0, 0)
        time.sleep(0.5)
        user32.mouse_event(0x0004, 0, 0, 0, 0)
        time.sleep(1.0)
        after = WindowRect()
        moved = (after[0] - before[0], after[1] - before[1])
        report['regions'][name] = {'client_point': [x, y], 'hit_test': hit, 'before': before, 'after': after, 'delta': moved}
        assert moved == (64, 36), f'{name}: window moved {moved}, expected (64, 36); before={before}, after={after}'

    try:
        width, height = 1452, 840
        assert user32.SetWindowPos(handle, 0, 120, 100, width, height, 0x0040)
        user32.ShowWindow(handle, 5)
        target_thread = user32.GetWindowThreadProcessId(handle, None)
        current_thread = ctypes.windll.kernel32.GetCurrentThreadId()
        foreground = user32.GetForegroundWindow()
        foreground_thread = user32.GetWindowThreadProcessId(foreground, None) if foreground else 0
        if foreground_thread:
            user32.AttachThreadInput(current_thread, foreground_thread, True)
        user32.AttachThreadInput(current_thread, target_thread, True)
        user32.BringWindowToTop(handle)
        user32.SetActiveWindow(handle)
        user32.SetForegroundWindow(handle)
        user32.AttachThreadInput(current_thread, target_thread, False)
        if foreground_thread:
            user32.AttachThreadInput(current_thread, foreground_thread, False)
        time.sleep(1.0)
        assert user32.GetForegroundWindow() == handle, 'Editor could not be brought to foreground for native drag input'
        client_origin = wintypes.POINT(0, 0)
        user32.ClientToScreen(handle, ctypes.byref(client_origin))
        center_left, center_width, side_width = width // 2 - 96, 192, 360
        left_group_end = 12 + 360
        right_group_start = width - side_width
        left_x = (left_group_end + center_left) // 2
        right_x = (center_left + center_width + right_group_start) // 2
        DragRegion('left_toolbar_gap', left_x, 20, client_origin.x, client_origin.y)
        time.sleep(1.5)
        client_origin = wintypes.POINT(0, 0)
        user32.ClientToScreen(handle, ctypes.byref(client_origin))
        DragRegion('right_toolbar_gap', right_x, 20, client_origin.x, client_origin.y)
        report['final_window_rect'] = WindowRect()
        Capture()
        report['status'] = 'PASS'
    finally:
        (args.output / 'result.json').write_text(json.dumps(report, indent=2))
        user32.PostMessageW(handle, 0x0010, 0, 0)
    print(json.dumps({'status': report.get('status'), 'regions': report['regions'], 'screenshots': report['screenshots']}, indent=2))


if __name__ == '__main__':
    Main()


