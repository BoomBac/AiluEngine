"""M3 dynamic hinted UI font acceptance probe.

Requires a Debug Editor launched with an automation session. The probe applies B1 Light,
exercises incremental/multipage glyph generation, theme round-trips, hidden-window restore,
transparent popup composition, invalid-font rollback, and MSDF/hinted reference captures.
It restores the initial theme before exiting; the runner restores Editor config files.
"""
import argparse
import ctypes
import json
import struct
import time
from ctypes import wintypes
from pathlib import Path

SW_HIDE = 0
SW_SHOWNOACTIVATE = 4
SWP_NOACTIVATE = 0x0010
HWND_TOP = 1


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--repo', type=Path, required=True)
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
        title = ctypes.create_unicode_buffer(256)
        user32.GetWindowTextW(handle, title, len(title))
        if pid.value == session['pid'] and title.value.startswith('AiluEngine') and rect.right > 400:
            handles.append(handle)
        return True

    user32.EnumWindows(callback_type(Find), 0)
    assert handles, 'Editor main window not found'
    handle = handles[0]
    user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                    ctypes.c_int, ctypes.c_int, wintypes.UINT]
    user32.SetWindowPos.restype = wintypes.BOOL
    original_rect = wintypes.RECT()
    user32.GetWindowRect(handle, ctypes.byref(original_rect))
    records = []
    report = dict(pid=session['pid'], dpi=user32.GetDpiForWindow(handle), checks=[], stats={}, captures={})

    def Rpc(method, arguments=None, expected_success=True):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='DynamicFontAcceptance'))
        for attempt in range(30):
            try:
                connection = open(session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if attempt == 29:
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
                        raise RuntimeError('automation pipe disconnected')
                    blob += part
                return blob

            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        records.append(dict(request=request, result=result))
        (args.output / 'rpc.json').write_text(json.dumps(records, indent=2))
        assert result['success'] == expected_success, result
        return result['data'] if expected_success else result

    def Resize(width, height):
        assert user32.SetWindowPos(handle, HWND_TOP, -20000, -20000, width, height, SWP_NOACTIVATE)
        time.sleep(1.2)

    def Capture(label):
        rect = wintypes.RECT()
        user32.GetWindowRect(handle, ctypes.byref(rect))
        assert rect.right < 0 and rect.bottom < 0, 'capture must stay offscreen'
        assert user32.GetForegroundWindow() != handle, 'capture must not activate the Editor'
        directory = args.output / label
        Rpc('render.capture_window', dict(output_directory=str(directory)))
        for _ in range(150):
            status = Rpc('render.capture_status')
            if status['state'] == 'completed':
                from PIL import Image
                path = next(directory.rglob('*.png'))
                with Image.open(path) as image:
                    image.verify()
                report['captures'][label] = str(path)
                return str(path)
            assert status['state'] not in ['failed', 'cancelled'], status
            time.sleep(0.1)
        raise RuntimeError('capture timeout')

    def Check(name, condition, detail):
        report['checks'].append(dict(name=name, pass_=bool(condition), detail=detail))
        assert condition, (name, detail)

    def Theme():
        return Rpc('editor.theme')

    def Stats():
        return Rpc('editor.font_preview', dict(stats=True))

    def OpenFixture(text=None, stress=False, transparent=False):
        arguments = {}
        if text is not None:
            arguments['text'] = text
        if stress:
            arguments['stress'] = True
        if transparent:
            arguments['transparent'] = True
        Rpc('editor.font_preview', arguments)
        time.sleep(1.0)
        return Stats()

    def CloseFixture():
        Rpc('editor.font_preview', dict(close=True))
        time.sleep(0.3)

    def WaitStable(label, timeout=6.0, samples=2):
        previous = Stats()
        stable_count = 0
        deadline = time.time() + timeout
        while time.time() < deadline:
            time.sleep(0.35)
            current = Stats()
            same = (current['upload_count'] == previous['upload_count'] and
                    current['published_bytes'] == previous['published_bytes'] and
                    current['pending_bytes'] == previous['pending_bytes'] and
                    current['family_revision'] == previous['family_revision'])
            stable_count = stable_count + 1 if same else 0
            previous = current
            if stable_count >= samples:
                report['stats'][label] = current
                return current
        report['stats'][label] = previous
        report['stats'][label + '_timeout'] = True
        return previous

    def EnableDynamic():
        path = args.repo / 'Editor/Res/UI/EditorStyle_B1Light.json'
        state = Rpc('editor.theme', dict(preset='Light', style_path=str(path),
                                         ui_path=str(args.repo / 'Editor/Res/UI/UITheme_Light.json')))
        return state

    try:
        initial = Theme()
        report['initial'] = initial
        Resize(1600, 1000)
        dynamic = EnableDynamic()
        Check('b1_light_dynamic', dynamic['font_mode'] == 'dynamic_hinted' and dynamic['dynamic_fonts'], dynamic)

        first = OpenFixture()
        first = WaitStable('initial')
        Check('initial_glyphs', first['rasterized_glyphs'] > 0 and first['page_count'] > 0, first)
        Check('initial_upload', first['upload_count'] > 0, first)
        sample_length = len('AV 123.45 path/to/asset')
        Check('input_hit_left', first['input_hit_left'] == 0, first)
        Check('input_hit_right', first['input_hit_right'] == sample_length, first)
        Check('input_hit_text_mid', 6 <= first['input_hit_text_mid'] <= sample_length - 6 and
              first['input_text_width'] > 100.0, first)
        Check('input_selection', first['input_select_start'] == 0 and
              first['input_select_end'] == sample_length and first['input_has_selection'], first)
        stable = WaitStable('stable_initial')
        Check('stable_no_reupload', stable['upload_count'] == first['upload_count'], [first, stable])
        Capture('b1_light_dynamic')

        ascii_text = ''.join(chr(c) for c in range(33, 127))
        after_append = OpenFixture(ascii_text)
        after_append = WaitStable('incremental')
        Check('incremental_glyphs', after_append['rasterized_glyphs'] > first['rasterized_glyphs'], [first, after_append])
        Check('incremental_upload', after_append['upload_count'] > first['upload_count'], [first, after_append])
        stable_append = WaitStable('incremental_stable')
        Check('incremental_no_reupload', stable_append['upload_count'] == after_append['upload_count'],
              [after_append, stable_append])

        stress = OpenFixture(stress=True)
        stress = WaitStable('stress')
        Check('stress_multipage', stress['page_count'] > stable_append['page_count'], [stable_append, stress])
        Check('stress_upload', stress['upload_count'] > stable_append['upload_count'], [stable_append, stress])
        Check('stress_no_failures', stress['raster_failures'] == stable_append['raster_failures'], [stable_append, stress])
        Capture('stress_128px')

        before_roundtrip = Stats()['family_revision']
        dark = Rpc('editor.theme', dict(preset='Dark'))
        Check('dark_is_b1_dynamic', dark['font_mode'] == 'dynamic_hinted' and dark['dynamic_fonts'], dark)
        dark_stats = WaitStable('dark')
        Check('dark_revision', dark_stats['family_revision'] != before_roundtrip,
              [before_roundtrip, dark_stats])
        Resize(1600, 1000)
        light = EnableDynamic()
        Check('roundtrip_revision', light['revision'] != dark['revision'], [dark, light])
        roundtrip_stats = WaitStable('roundtrip')
        Check('roundtrip_input_selection', roundtrip_stats['input_has_selection'], roundtrip_stats)
        Check('roundtrip_input_hit', roundtrip_stats['input_hit_text_mid'] == stress['input_hit_text_mid'] and
              roundtrip_stats['input_hit_left'] == 0 and roundtrip_stats['input_hit_right'] == sample_length,
              [stress, roundtrip_stats])
        Capture('b1_light_roundtrip')

        before_hide = Stats()
        user32.ShowWindow(handle, SW_HIDE)
        time.sleep(0.8)
        user32.ShowWindow(handle, SW_SHOWNOACTIVATE)
        time.sleep(1.0)
        after_show = Stats()
        Check('hidden_restore_stable', after_show['upload_count'] == before_hide['upload_count'],
              [before_hide, after_show])
        Capture('hidden_restored')

        overlay = OpenFixture('Transparent 10.5 overlay 12345', transparent=True)
        overlay = WaitStable('transparent')
        Check('transparent_glyphs', overlay['rasterized_glyphs'] >= after_show['rasterized_glyphs'] and
              overlay['raster_failures'] == after_show['raster_failures'], [after_show, overlay])
        Capture('transparent_overlay')

        invalid_style = args.output / 'invalid_ttf_style.json'
        style_data = json.loads((args.repo / 'Editor/Res/UI/EditorStyle_B1Light.json').read_text())
        style_data['_ui_font_ttf'] = 'editor://Fonts/IBMPlexSans/does-not-exist.ttf'
        invalid_style.write_text(json.dumps(style_data))
        before_invalid = Theme()
        before_invalid_revision = Stats()['family_revision']
        rejected = Rpc('editor.theme', dict(preset='Light', style_path=str(invalid_style),
                                            ui_path=str(args.repo / 'Editor/Res/UI/UITheme_Light.json')),
                       expected_success=False)
        after_invalid = Theme()
        after_invalid_revision = Stats()['family_revision']
        Check('invalid_ttf_rejected', rejected['error'], rejected)
        Check('invalid_ttf_retained', after_invalid['font_mode'] == before_invalid['font_mode'] and
              after_invalid_revision == before_invalid_revision and
              after_invalid['style_path'] == before_invalid['style_path'],
              [before_invalid, after_invalid, before_invalid_revision, after_invalid_revision])

        msdf_style = args.output / 'msdf_style.json'
        style_data = json.loads((args.repo / 'Editor/Res/UI/EditorStyle_B1Light.json').read_text())
        style_data['_ui_font_mode'] = 'atlas'
        msdf_style.write_text(json.dumps(style_data))
        msdf = Rpc('editor.theme', dict(preset='Light', style_path=str(msdf_style),
                                        ui_path=str(args.repo / 'Editor/Res/UI/UITheme_Light.json')))
        Check('msdf_mode', msdf['font_mode'] == 'atlas' and not msdf['dynamic_fonts'], msdf)
        msdf_stats = OpenFixture('AV 0123 path')
        WaitStable('msdf')
        Capture('msdf_10_5')

        hinted = EnableDynamic()
        Check('hinted_restored', hinted['font_mode'] == 'dynamic_hinted', hinted)
        hinted_stats = OpenFixture('AV 0123 path')
        hinted_stats = WaitStable('hinted')
        Capture('hinted_10_5')
        report['comparison'] = dict(msdf=msdf_stats, hinted=hinted_stats)

        base_scale = Rpc('editor.content_scale')
        Check('content_scale_default', abs(base_scale['scale'] - 1.0) < 0.001, base_scale)
        for scale, label in [(1.25, 'scale_125'), (1.5, 'scale_150')]:
            state = Rpc('editor.content_scale', dict(scale=scale))
            Check(f'{label}_applied', abs(state['scale'] - scale) < 0.001, state)
            time.sleep(1.0)
            scaled = WaitStable(label)
            Check(f'{label}_sizes', scaled['size_count'] > hinted_stats['size_count'], [hinted_stats, scaled])
            Check(f'{label}_logical_metrics', abs(scaled['input_text_width'] - hinted_stats['input_text_width']) < 2.0 and
                  scaled['input_hit_text_mid'] == hinted_stats['input_hit_text_mid'], [hinted_stats, scaled])
            Capture(label)
        restored_scale = Rpc('editor.content_scale', dict(scale=1.0))
        Check('content_scale_restored', abs(restored_scale['scale'] - 1.0) < 0.001, restored_scale)
        time.sleep(1.0)
        restored_stats = WaitStable('scale_restored')
        Check('restored_logical_metrics', abs(restored_stats['input_text_width'] - hinted_stats['input_text_width']) < 0.5 and
              restored_stats['input_hit_text_mid'] == hinted_stats['input_hit_text_mid'], [hinted_stats, restored_stats])
        Capture('scale_restored')
        report['status'] = 'PASS'
    finally:
        try:
            CloseFixture()
            Rpc('editor.theme', dict(preset=initial['preset'], style_path=initial['style_path'],
                                     ui_path=initial['ui_path']))
        except Exception as error:
            report['restore_error'] = str(error)
        user32.SetWindowPos(handle, HWND_TOP, -20000, -20000,
                            original_rect.right - original_rect.left,
                            original_rect.bottom - original_rect.top, SWP_NOACTIVATE)
        (args.output / 'result.json').write_text(json.dumps(report, indent=2))
    print(json.dumps(dict(status=report.get('status'), captures=report['captures'],
                          checks=len(report['checks'])), indent=2))


if __name__ == '__main__':
    Main()
