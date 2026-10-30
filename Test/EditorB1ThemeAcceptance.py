"""Static B1 contract checks and optional live Editor capture. Outputs require a fresh F-drive directory."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
from pathlib import Path
import struct
import time


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    resources = Path(__file__).resolve().parents[1] / 'Editor/Res/UI'
    theme = json.loads((resources / 'UITheme_Light.json').read_text())
    shell = json.loads((resources / 'EditorStyle_Light.json').read_text())
    expected = dict(_accent='D63D14', _surface='F7F6F2', _border='D3CFC4', _surface_pressed='F6E2D9', _text_primary='1C1B18')

    def Hex(value):
        return ''.join(f'{round(channel * 255):02X}' for channel in value[:3])

    for key, value in expected.items():
        assert Hex(theme['_colors'][key]) == value, key
    assert theme['_tree_view_style']['_row_height'] == 26
    assert theme['_input_style']['_min_size'][1] == 24
    assert theme['_input_style']['_focused']['_border_width'] == [0, 0, 0, 1]
    assert theme['_collapsible_view_style']['_header_height'] == 20
    assert theme['_typography']['_normal_font_size'] == 12
    button_styles = {entry['key']: entry['value'] for entry in theme['_button_styles']}
    assert button_styles['Editor.IconButton']['_min_size'] == [22, 22]
    assert button_styles['Editor.ToolbarButton']['_min_size'][1] == 26
    assert button_styles['Popup']['_normal']['_background']['_type'] == 'kBackdropBlur'
    assert Hex(button_styles['Primary']['_normal']['_background']['_tint']) == 'D63D14'
    assert button_styles['Primary']['_normal']['_content_color'] == [1, 1, 1, 1]
    assert shell['_toolbar_height'] == 40
    assert shell['_editor_rail_width'] == 44
    assert [shell[key] for key in ['_window_title_height', '_panel_tab_height', '_workspace_tab_height', '_status_bar_height']] == [32, 32, 34, 24]
    for style_name, ui_name in [('EditorStyle.json', 'UITheme_Dark.json'), ('EditorStyle_Light.json', 'UITheme_Light.json')]:
        default_style = json.loads((resources / style_name).read_text())
        default_ui = json.loads((resources / ui_name).read_text())
        assert default_style['_toolbar_height'] == 40
        assert default_style['_window_title_height'] == 32
        assert 'IBMPlexSans' in default_style['_ui_font_atlas']
        assert default_ui['_typography']['_normal_font_size'] == 12
    atlas = json.loads((resources.parent / 'Fonts/IBMPlexSans/atlas.json').read_text())
    glyphs = {glyph['unicode'] for glyph in atlas['glyphs']}
    report = dict(static='PASS', palette=expected, font='Bundled IBM Plex Sans MSDF / SIL OFL 1.1',
                  glyph_count=len(glyphs), cjk_glyphs_present=all(ord(c) in glyphs for c in '中文'),
                  canonical_theme_contract=True)
    if not args.project:
        print(json.dumps(report, indent=2))
        return
    assert args.output and args.output.is_absolute()
    args.output.mkdir(parents=True, exist_ok=False)
    session = json.loads((args.project / '.ailu/editor_session.json').read_text())
    records = []

    def Rpc(method, arguments=None):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='B1ThemeAcceptance'))
        for attempt in range(15):
            try:
                connection = open(session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if attempt == 14:
                    raise
                time.sleep(0.05)
        with connection as pipe:
            payload = json.dumps(request).encode()
            pipe.write(struct.pack('<I', len(payload)) + payload)

            def Read(size):
                data = b''
                while len(data) < size:
                    chunk = pipe.read(size - len(data))
                    if not chunk:
                        raise RuntimeError('Editor disconnected')
                    data += chunk
                return data

            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        records.append(dict(request=request, result=result))
        (args.output / 'rpc.json').write_text(json.dumps(records, indent=2))
        assert result['success'], result
        return result['data']

    def Capture(label):
        time.sleep(0.5)
        directory = args.output / label
        Rpc('render.capture_window', dict(output_directory=str(directory)))
        for _ in range(100):
            status = Rpc('render.capture_status')
            if status['state'] == 'completed':
                from PIL import Image
                image_path = next(directory.rglob('*.png'))
                with Image.open(image_path) as image:
                    image.verify()
                return str(image_path)
            assert status['state'] not in ['failed', 'cancelled'], status
            time.sleep(0.2)
        raise RuntimeError('Capture timed out')

    initial = Rpc('editor.theme')
    try:
        shots = {}
        for label, preset in [('b1', 'Light'), ('dark', 'Dark'), ('b1_restored', 'Light')]:
            state = Rpc('editor.theme', dict(preset=preset))
            assert state['preset'] == preset
            metrics = Rpc('editor.theme_preview')
            assert metrics['input_has_selection']
            if preset == 'Light':
                assert (metrics['tree_height'], metrics['input_height'], metrics['section_height']) == (26, 24, 20)
            shots[label] = Capture(label)
            assert Rpc('editor.theme_preview', dict(inspect=True))['input_has_selection']
            Rpc('editor.theme', dict(preset=preset))
            time.sleep(0.25)
            assert Rpc('editor.theme_preview', dict(inspect=True))['input_has_selection']
            Rpc('editor.theme_preview', dict(close=True))
        snapshot = args.output / 'snapshot'
        snapshot.mkdir()
        Rpc('editor.theme', dict(snapshot_directory=str(snapshot)))
        loaded = json.loads((snapshot / 'UITheme.json').read_text())
        for key, value in expected.items():
            assert Hex(loaded['_colors'][key]) == value
        Rpc('editor.theme', dict(preset='Light', ui_path=str(snapshot / 'UITheme.json'), style_path=str(snapshot / 'EditorStyle.json')))
        Rpc('editor.theme_preview')
        shots['roundtrip'] = Capture('roundtrip')
        Rpc('editor.theme_preview', dict(close=True))
        hot = args.output / 'hotreload'
        hot.mkdir()
        for name in ['UITheme', 'EditorStyle']:
            (hot / (name + '.json')).write_bytes((resources / (name + '_B1Light.json')).read_bytes())
        Rpc('editor.theme', dict(preset='Light', ui_path=str(hot / 'UITheme.json'), style_path=str(hot / 'EditorStyle.json')))
        Rpc('editor.theme_preview')
        time.sleep(0.3)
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
        assert handles
        def ReloadOnFocus():
            user32.PostMessageW(wintypes.HWND(handles[0]), 7, 0, 0)
            time.sleep(0.4)
        ReloadOnFocus()
        changed = json.loads((hot / 'UITheme.json').read_text())
        changed['_colors']['_accent'] = [194 / 255, 55 / 255, 15 / 255, 1]
        changed['_tree_view_style']['_row_height'] = 28
        (hot / 'UITheme.json').write_text(json.dumps(changed))
        ReloadOnFocus()
        assert Rpc('editor.theme_preview', dict(inspect=True))['input_has_selection']
        reloaded = hot / 'reloaded'
        reloaded.mkdir()
        Rpc('editor.theme', dict(snapshot_directory=str(reloaded)))
        actual = json.loads((reloaded / 'UITheme.json').read_text())
        assert actual['_tree_view_style']['_row_height'] == 28
        assert Hex(actual['_colors']['_accent']) == 'C2370F'
        # Palette swatches are explicit color samples. Rebuild them after proving the existing input retained selection.
        Rpc('editor.theme_preview', dict(close=True))
        assert Rpc('editor.theme_preview')['tree_height'] == 28
        shots['hotreload'] = Capture('hotreload_capture')
        Rpc('editor.theme_preview', dict(close=True))
        Rpc('editor.theme', dict(preset='Light'))
        report.update(live='PASS', captures=shots, initial=initial, final=Rpc('editor.theme'), hot_reload_selection_preserved=True)
        from PIL import Image
        for label, path in shots.items():
            report.setdefault('capture_sha256', {})[path] = hashlib.sha256(Path(path).read_bytes()).hexdigest()
            manifest = json.loads((Path(path).parent / 'capture.json').read_text())
            assert manifest['tone_map_hdr'] is False
            with Image.open(path) as image:
                assert image.width >= 1120 and image.height >= 678, 'Fixture pixel checks require an unclipped 100% DPI window'
                pixels = image.convert('RGB')
                samples = {name: pixels.getpixel((x, 170)) for name, x in [('Accent', 300), ('Surface', 520), ('Border', 740), ('Selected', 950)]}
            if label in ['b1', 'b1_restored', 'roundtrip']:
                assert samples == {'Accent': (214, 61, 20), 'Surface': (247, 246, 242), 'Border': (211, 207, 196), 'Selected': (246, 226, 217)}
            if label == 'hotreload':
                assert samples['Accent'] == (194, 55, 15)
            report.setdefault('pixel_samples', {})[label] = samples
        (args.output / 'result.json').write_text(json.dumps(report, indent=2))
        print(json.dumps(report, indent=2))
    finally:
        Rpc('editor.theme_preview', dict(close=True))
        Rpc('editor.theme', dict(preset=initial['preset'], ui_path=initial['ui_path'], style_path=initial['style_path']))


if __name__ == '__main__':
    Main()
