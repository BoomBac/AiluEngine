"""Capture the real Debug control fixture in both themes without activating the Editor."""
import argparse
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import struct
import time
from PIL import Image


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--preset', default='Light')
    parser.add_argument('--compare-preset', default='Dark')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    session = json.loads((args.project / '.ailu/editor_session.json').read_text())
    user32 = ctypes.windll.user32
    user32.GetForegroundWindow.restype = wintypes.HWND
    handles = []
    callback = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)

    def Find(handle, unused):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
        rect = wintypes.RECT()
        user32.GetClientRect(handle, ctypes.byref(rect))
        if pid.value == session['pid'] and rect.right > 400 and rect.bottom > 300:
            handles.append(handle)
        return True

    user32.EnumWindows(callback(Find), 0)
    assert handles
    handle = handles[0]
    user32.SetWindowPos(wintypes.HWND(handle), None, -20000, -20000, 1600, 1000, 0x0014)
    user32.ShowWindow(wintypes.HWND(handle), 8)
    records = []
    report = dict(pid=session['pid'], screenshots={}, status='INCOMPLETE', evidence='programmatic states; offscreen native rendering')

    def Rpc(method, arguments=None):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='UIIconNativeAcceptance'))
        for attempt in range(40):
            try:
                connection = open(session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if attempt == 39:
                    raise
                time.sleep(0.1)
        with connection as pipe:
            data = json.dumps(request).encode()
            pipe.write(struct.pack('<I', len(data)) + data)

            def Read(size):
                blob = b''
                while len(blob) < size:
                    part = pipe.read(size - len(blob))
                    if not part:
                        raise RuntimeError('pipe disconnected')
                    blob += part
                return blob

            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        records.append(dict(request=request, result=result))
        (args.output / 'rpc.json').write_text(json.dumps(records, indent=2))
        assert result['success'], result
        return result.get('data')

    def Capture(label):
        rect = wintypes.RECT()
        user32.GetWindowRect(wintypes.HWND(handle), ctypes.byref(rect))
        assert rect.right < 0 and user32.GetForegroundWindow() != handle
        output = args.output / label
        Rpc('render.capture_window', dict(output_directory=str(output)))
        for attempt in range(150):
            status = Rpc('render.capture_status')
            if status['state'] == 'completed':
                paths = list(output.rglob('*.png'))
                assert len(paths) == 1
                with Image.open(paths[0]) as image:
                    image.verify()
                report['screenshots'][label] = str(paths[0])
                return
            assert status['state'] not in ('failed', 'cancelled'), status
            time.sleep(0.2)
        raise TimeoutError(label)

    original_theme = None
    try:
        original_theme = Rpc('editor.theme')
        for preset in [args.preset, args.compare_preset]:
            Rpc('editor.theme', dict(preset=preset))
            time.sleep(1.5)
            Capture(preset + '_workspace')
            Rpc('editor.theme_preview')
            time.sleep(1.0)
            Capture(preset + '_icons')
            report[preset + '_geometry'] = Rpc('editor.chrome')
            fixture = next(widget for widget in report[preset + '_geometry']['widgets'] if widget['name'] == 'AutomationThemePreview')
            assert not any(element.get('text') == 'button' for element in fixture['elements'])
            icons = [element for element in fixture['elements'] if element['name'].startswith('UIIcon_')]
            assert len(icons) == 12 and all(element['name'].endswith('_512') for element in icons), icons
            atlas_path = Path(__file__).resolve().parents[1] / 'Engine/Res/Icons/UIControls.png'
            comparisons = []
            with Image.open(atlas_path) as atlas, Image.open(report['screenshots'][preset + '_icons']) as capture:
                plus = next(element for element in icons if element['name'].startswith('UIIcon_4_'))
                px, py, pw, ph = plus['rect']
                foreground = capture.convert('RGB').getpixel((round(px + pw * 0.5), round(py + ph * 0.5)))

                def Linear(value):
                    value /= 255
                    return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4

                def Coverage(color, background):
                    channels = [(Linear(value) - Linear(base)) / (Linear(tint) - Linear(base))
                                for value, base, tint in zip(color, background, foreground) if abs(Linear(tint) - Linear(base)) > 0.01]
                    return sum(channels) / max(1, len(channels))

                for ordinal, element in enumerate(icons):
                    index = int(element['name'].split('_')[1])
                    x, y, width, height = element['rect']
                    size = 12 if ordinal < 2 else 16
                    left, top = round(x + (width - size) * 0.5), round(y + (height - size) * 0.5)
                    tile_x, tile_y = index % 8 * 64 + 8, index // 8 * 64 + 8
                    expected = atlas.getchannel('A').crop((tile_x, tile_y, tile_x + 48, tile_y + 48))
                    # GPU bilinear sampling has no downsampling prefilter (unlike Pillow.resize).
                    scale = 48 / size
                    expected = expected.transform((size, size), Image.Transform.AFFINE,
                                                  (scale, 0, 0, 0, scale, 0), Image.Resampling.BILINEAR)
                    expected_mask = {pixel for pixel, alpha in enumerate(expected.get_flattened_data()) if alpha > 64}
                    best_iou = 0.0
                    for dy in [-1, 0, 1]:
                        for dx in [-1, 0, 1]:
                            roi = capture.crop((left + dx, top + dy, left + dx + size, top + dy + size)).convert('RGB')
                            background = roi.getpixel((0, 0))
                            observed = {pixel for pixel, color in enumerate(roi.get_flattened_data())
                                        if Coverage(color, background) > 64 / 255}
                            union = expected_mask | observed
                            iou = len(expected_mask & observed) / max(1, len(union))
                            best_iou = max(best_iou, iou)
                    comparisons.append(dict(icon=index, rect=element['rect'], mask_iou=best_iou))
                    assert best_iou >= 0.65, comparisons[-1]
            report[preset + '_pixel_comparisons'] = comparisons
            Rpc('editor.theme_preview', dict(close=True))
        report['status'] = 'CAPTURED'
    finally:
        if original_theme:
            try:
                Rpc('editor.theme', dict(preset=original_theme['preset']))
            except Exception as error:
                report['theme_restore_error'] = str(error)
        (args.output / 'result.json').write_text(json.dumps(report, indent=2))
        user32.PostMessageW(wintypes.HWND(handle), 0x0010, 0, 0)
    print(json.dumps(dict(status=report['status'], screenshots=report['screenshots']), indent=2))


if __name__ == '__main__':
    Main()
