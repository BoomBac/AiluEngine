"""Background M5 panel acceptance for the B1 Light Editor."""
import argparse
import ctypes
from ctypes import wintypes
import json
import struct
import time
from pathlib import Path


PANEL_TYPES = {
    'WorldOutline': 'Ailu::Editor::WorldOutline',
    'PlaceActor': 'Ailu::Editor::PlaceActor',
    'OutputWindow': 'Ailu::Editor::OutputWindow',
    'ObjectDetail': 'Ailu::Editor::ObjectDetail',
}


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--toolbar-states-only', action='store_true')
    parser.add_argument('--preset', default='Light')
    parser.add_argument('--compare-preset', default='Dark')
    parser.add_argument('--activate-for-hover', action='store_true')
    parser.add_argument('--tolerate-state-gaps', action='store_true')
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    session = json.loads((args.project / '.ailu/editor_session.json').read_text())
    user32 = ctypes.windll.user32
    user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                   ctypes.c_int, ctypes.c_int, wintypes.UINT]
    user32.SetWindowPos.restype = wintypes.BOOL
    user32.GetForegroundWindow.restype = wintypes.HWND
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
    user32.SetWindowPos(handle, 1, -20000, -20000, 1920, 1080, 0x0010)
    user32.ShowWindow(handle, 8)
    time.sleep(1.0)
    original_rect = wintypes.RECT()
    user32.GetWindowRect(handle, ctypes.byref(original_rect))
    original_cursor = wintypes.POINT()
    user32.GetCursorPos(ctypes.byref(original_cursor))
    records = []
    report = dict(pid=session['pid'], dpi=user32.GetDpiForWindow(handle), screenshots={},
                  panels={}, rows={}, layout={}, interactions={}, state={}, state_gaps=False)

    def Rpc(method, arguments=None, expected_success=True):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='M5PanelAcceptance'))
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
        return result.get('data')

    def Geometry():
        return Rpc('editor.chrome')

    def MoveOffscreen():
        window_rect = wintypes.RECT()
        user32.GetWindowRect(handle, ctypes.byref(window_rect))
        width = window_rect.right - window_rect.left
        height = window_rect.bottom - window_rect.top
        user32.SetWindowPos(handle, 1, -20000, -20000, width, height, 0x0010)
        user32.ShowWindow(handle, 8)

    def CapturePresented(label):
        from PIL import ImageGrab
        foreground = user32.GetForegroundWindow()
        was_topmost = bool(user32.GetWindowLongW(handle, -20) & 0x8)
        try:
            assert user32.SetWindowPos(handle, -1, 0, 0, 1920, 1080, 0x0050), ctypes.get_last_error()
            time.sleep(0.7)
            rect = wintypes.RECT()
            user32.GetWindowRect(handle, ctypes.byref(rect))
            for attempt in range(3):
                user32.GetWindowRect(handle, ctypes.byref(rect))
                path = args.output / (label + f'_attempt_{attempt + 1}.png')
                assert rect.left >= 0 and rect.top >= 0, 'Presented capture window remained offscreen'
                capture_state = dict(window_rect=[rect.left, rect.top, rect.right, rect.bottom],
                                     visible=bool(user32.IsWindowVisible(handle)),
                                     iconic=bool(user32.IsIconic(handle)), foreground=user32.GetForegroundWindow(),
                                     editor_handle=handle, ex_style=user32.GetWindowLongW(handle, -20))
                path.with_suffix('.json').write_text(json.dumps(capture_state, indent=2))
                image = ImageGrab.grab(bbox=(rect.left, rect.top, rect.right, rect.bottom),
                                       include_layered_windows=True)
                image.save(path)
                if image.convert('RGB').getbbox() is not None:
                    break
                user32.ShowWindow(handle, 9)
                user32.SetForegroundWindow(handle)
                ctypes.windll.dwmapi.DwmFlush()
                time.sleep(0.7)
            else:
                raise AssertionError('Presented desktop capture remained black: ' + label)
            return dict(path=str(path), attempts=attempt + 1, scope='presented desktop window including ImGui',
                        activated=user32.GetForegroundWindow() == handle)
        finally:
            user32.SetWindowPos(handle, -1 if was_topmost else -2, -20000, -20000, 1920, 1080, 0x0010)
            if user32.GetForegroundWindow() != foreground:
                user32.SetForegroundWindow(wintypes.HWND(foreground))

    def MoveOnscreen():
        user32.SetWindowPos(handle, 1, 0, 0, 0, 0, 0x0051)  # Preserve size during narrow-window input.
        user32.ShowWindow(handle, 8)
        if args.activate_for_hover:
            user32.SetForegroundWindow(handle)
        else:
            assert user32.GetForegroundWindow() != handle, 'interaction must not activate Editor'

    def RowChildren(elements, index):
        for element in elements[index + 1:]:
            if element['name'].startswith('TreeRow_'):
                return
            yield element

    def Widget(geometry, name):
        return next((item for item in geometry['widgets'] if item['name'] == name), None)

    def Capture(label):
        rect = wintypes.RECT()
        for attempt in range(10):
            MoveOffscreen()
            time.sleep(0.05)
            user32.GetWindowRect(handle, ctypes.byref(rect))
            if rect.right < 0 and rect.bottom < 0:
                break
        assert rect.right < 0 and rect.bottom < 0, 'capture window must remain offscreen'
        assert user32.GetForegroundWindow() != handle, 'capture must not activate Editor'
        output = args.output / label
        Rpc('render.capture_window', dict(output_directory=str(output)))
        for _ in range(120):
            status = Rpc('render.capture_status')
            if status['state'] == 'completed':
                paths = list(output.rglob('*.png'))
                assert paths, label
                from PIL import Image
                with Image.open(paths[0]) as image:
                    image.verify()
                    size = image.size
                return dict(path=str(paths[0]), size=list(size))
            assert status['state'] not in ('failed', 'cancelled'), status
            time.sleep(0.2)
        raise TimeoutError(label)

    def SendKey(message, key, value=0):
        return user32.SendMessageW(handle, message, key, value)

    def Click(rect, ctrl=False, right=False):
        MoveOnscreen()
        x = int(rect[0] + rect[2] * 0.5)
        y = int(rect[1] + rect[3] * 0.5)
        packed = (y << 16) | (x & 0xFFFF)
        client_origin = wintypes.POINT(0, 0)
        user32.ClientToScreen(handle, ctypes.byref(client_origin))
        user32.SetCursorPos(client_origin.x + x, client_origin.y + y)
        if ctrl:
            SendKey(0x0100, 0x11)  # WM_KEYDOWN / VK_CONTROL
            time.sleep(0.08)  # Let the Editor input frame consume the modifier transition.
        SendKey(0x0200, 0, packed)  # WM_MOUSEMOVE
        time.sleep(0.08)  # Let ImGui/native hover routing consume the move before the press.
        SendKey(0x0204 if right else 0x0201, 2 if right else 1, packed)
        time.sleep(0.08)  # Keep the real cursor/input state until an Editor frame consumes the press.
        SendKey(0x0205 if right else 0x0202, 0, packed)
        time.sleep(0.12)
        if ctrl:
            SendKey(0x0101, 0x11)  # WM_KEYUP / VK_CONTROL
        user32.SetCursorPos(original_cursor.x, original_cursor.y)
        time.sleep(0.25)

    def TypeText(rect, value):
        Click(rect)
        SendKey(0x0100, 0x11)
        SendKey(0x0100, ord('A'))
        SendKey(0x0101, ord('A'))
        SendKey(0x0101, 0x11)
        SendKey(0x0100, 0x08)
        SendKey(0x0101, 0x08)
        for char in value:
            SendKey(0x0102, ord(char))  # WM_CHAR
        time.sleep(0.4)

    def CheckProjectMenu(width, height):
        def Popups(geometry):
            return [widget for widget in geometry['widgets'] if widget['name'].startswith('PopupWidget')]

        def WaitForWidget(name, present=True):
            for _ in range(40):
                geometry = Geometry()
                found = Widget(geometry, name)
                if (found is not None) == present:
                    return geometry
                time.sleep(0.1)
            raise AssertionError('Project Settings visibility did not change: ' + str(present))

        geometry = Geometry()
        toolbar = Widget(geometry, 'EditorToolbar')
        project_button = next(element for element in toolbar['elements'] if element['name'] == 'ToolbarProject')
        assert 0 <= project_button['rect'][0] and project_button['rect'][0] + project_button['rect'][2] <= width
        assert Widget(geometry, 'Project Settings_content') is None
        Click(project_button['rect'])
        geometry = Geometry()
        project_item = next(element for widget in Popups(geometry) for element in widget['elements']
                            if element.get('text') == 'Project Settings')
        report['screenshots'][f'project_menu_{width}x{height}'] = Capture(f'project_menu_{width}x{height}')
        Click(project_item['rect'])
        geometry = WaitForWidget('Project Settings_content')
        assert len([widget for widget in geometry['widgets'] if widget['name'] == 'Project Settings_content']) == 1
        settings = Widget(geometry, 'Project Settings_content')
        assert any(element.get('text') == 'Layers' for element in settings['elements'])
        report['screenshots'][f'project_settings_{width}x{height}'] = Capture(f'project_settings_{width}x{height}')
        title = Widget(geometry, 'Project Settings_title')
        close = [element for element in title['elements'] if element.get('name') == 'button'][-1]
        Click(close['rect'])
        geometry = WaitForWidget('Project Settings_content', False)
        toolbar = Widget(geometry, 'EditorToolbar')
        menu = next(element for element in toolbar['elements'] if element.get('text') == 'Menu')
        Click(menu['rect'])
        geometry = Geometry()
        assert any(element.get('text') == 'Window' for widget in Popups(geometry) for element in widget['elements'])
        Click([width * 0.5, height - 20.0, 60.0, 16.0])
        assert not Popups(Geometry()), 'Project/menu popup intercepted subsequent input'
        client = wintypes.RECT()
        user32.GetClientRect(handle, ctypes.byref(client))
        assert [client.right, client.bottom] == [width, height], [client.right, client.bottom]
        report['interactions'][f'project_menu_{width}x{height}'] = dict(opened=True, closed=True, input_restored=True,
                                                                     project_button=project_button['rect'])

    def CheckToolbarStates():
        from PIL import Image
        def Button(name):
            return next(e for e in Widget(Geometry(), 'EditorToolbar')['elements'] if e['name'] == name)

        def Move(x, y):
            MoveOnscreen()
            user32.SetWindowPos(handle, -1, 0, 0, 0, 0, 0x0051)  # Native hover needs an unobscured window, without activation.
            user32.SetCursorPos(int(x), int(y))
            time.sleep(0.18)

        def Shot(label, rect):
            # Keep hover/pressed/capture intact: do not move the window or cursor during capture.
            output = args.output / label
            Rpc('render.capture_window', dict(output_directory=str(output)))
            for _ in range(120):
                status = Rpc('render.capture_status')
                if status['state'] == 'completed':
                    path = max(output.rglob('*.png'), key=lambda item: item.stat().st_mtime_ns)
                    with Image.open(path) as image:
                        image.convert('RGB').crop((int(rect[0])-5, 0, int(rect[0]+rect[2])+5, 40)).save(args.output / (label+'.png'))
                    report['screenshots'][label] = str(path)
                    return
                assert status['state'] not in ('failed', 'cancelled'), status
                time.sleep(0.1)
            raise TimeoutError(label)

        def States(name, suffix=''):
            label = name + suffix
            button = Button(name)
            rect = button['rect']; x = rect[0]+rect[2]*0.5; y = rect[1]+rect[3]*0.5
            Move(440, 705)
            SendKey(0x0201, 1, (705 << 16) | 440);time.sleep(0.1)
            SendKey(0x0202, 0, (705 << 16) | 440);time.sleep(0.15)
            assert not Button(name)['focused']
            Shot(label+'_normal', rect)
            Move(x, y)
            pt = wintypes.POINT()
            user32.GetCursorPos(ctypes.byref(pt))
            client_origin = wintypes.POINT(0, 0)
            user32.ClientToScreen(handle, ctypes.byref(client_origin))
            window_rect = wintypes.RECT()
            user32.GetWindowRect(handle, ctypes.byref(window_rect))
            report.setdefault('hover_probe', {})[name] = dict(
                requested=[x, y], cursor=[pt.x, pt.y], client_origin=[client_origin.x, client_origin.y],
                window_rect=[window_rect.left, window_rect.top, window_rect.right, window_rect.bottom],
                foreground=user32.GetForegroundWindow(), editor=handle,
                at_point=user32.WindowFromPoint(pt), topmost=bool(user32.GetWindowLongW(handle, -20) & 0x8))
            hover_ok = Button(name)['hovered'] == button['enabled']
            if not hover_ok:
                report['state_gaps'] = True
                if not args.tolerate_state_gaps:
                    assert False, Button(name)
            Shot(label+('_hover' if hover_ok else '_hover_unavailable'), rect)
            if not button['enabled']:
                SendKey(0x0201, 1, (int(y)<<16)|int(x));time.sleep(0.2)
                Shot(label+'_disabled_down', rect)
                Move(440,705);SendKey(0x0202,0,(705<<16)|440)
                report['interactions'][label] = dict(disabled=True, hover=hover_ok)
                return
            SendKey(0x0201, 1, (int(y)<<16)|int(x));time.sleep(0.2)
            pressed_ok = Button(name)['pressed']
            if not pressed_ok:
                report['state_gaps'] = True
                if not args.tolerate_state_gaps:
                    assert False, Button(name)
            Shot(label+('_pressed' if pressed_ok else '_pressed_unavailable'), rect)
            Move(440,705)
            SendKey(0x0202,0,(705<<16)|440);time.sleep(0.2)
            current=Button(name)
            focus_ok = current['focused'] and not current['pressed'] and not current['hovered']
            if not focus_ok:
                report['state_gaps'] = True
                if not args.tolerate_state_gaps:
                    assert False, current
            Shot(label+('_focus' if focus_ok else '_focus_unavailable'), rect)
            report['interactions'][label] = dict(hover=hover_ok, pressed=pressed_ok, focused=focus_ok,
                                                 cancelled_without_action=True)

        Rpc('editor.theme', dict(preset=args.preset));time.sleep(1)
        user32.SetWindowPos(handle, 1, 0, 0, 1280, 720, 0x0050);time.sleep(0.5)
        names=[e['name'] for e in Widget(Geometry(),'EditorToolbar')['elements']
               if e['name'].startswith('Toolbar')]
        report['toolbar_names']=names
        for name in names:
            States(name)
        play=Button('ToolbarPlay')
        Click(play['rect']);time.sleep(1)
        assert Button('ToolbarStop')['enabled']
        States('ToolbarStop', '_playing')
        Click(Button('ToolbarStop')['rect']);time.sleep(0.7)
        assert not Button('ToolbarStop')['enabled']
        CheckProjectMenu(1280,720)
        for preset, label in [(args.compare_preset, 'toolbar_dark'), (args.preset, 'toolbar_b1_restored')]:
            Rpc('editor.theme', dict(preset=preset));time.sleep(1)
            Shot(label, [5, 0, 1270, 40])
        report['status'] = 'PASS_WITH_UNTESTED_STATES' if report.get('state_gaps') else 'PASS'

    def InspectEntity(entity_guid):
        return Rpc('scene.inspect_entity', dict(entity_guid=entity_guid, include_components=True,
                                                 include_properties=True))

    try:
        if args.toolbar_states_only:
            CheckToolbarStates()
            return
        initial = Rpc('editor.get_state')
        report['state']['initial'] = initial
        report['theme'] = Rpc('editor.theme', dict(preset='Light'))
        before_revision = Rpc('editor.workspace')['layout_revision']
        reset = Rpc('editor.workspace', dict(action='reset'))
        assert reset['reset_pending'], reset
        for _ in range(100):
            workspace = Rpc('editor.workspace')
            if not workspace['reset_pending'] and workspace['layout_revision'] > before_revision:
                break
            time.sleep(0.1)
        assert workspace['template_active'], workspace
        report['layout']['workspace'] = workspace

        reset_button = next(element for widget in Geometry()['widgets'] for element in widget['elements']
                            if element['name'] == 'WorkspaceResetLayout')
        native_reset_revision = workspace['layout_revision']
        previous_backup = workspace['last_backup_path']
        Click(reset_button['rect'])
        for _ in range(100):
            workspace = Rpc('editor.workspace')
            if not workspace['reset_pending'] and workspace['layout_revision'] > native_reset_revision:
                break
            time.sleep(0.1)
        assert workspace['layout_revision'] > native_reset_revision and workspace['template_active'], workspace
        assert workspace['last_backup_path'] != previous_backup, workspace
        report['interactions']['workspace_reset_button'] = workspace

        user32.SetWindowPos(handle, 1, -20000, -20000, 1920, 1080, 0x0010)
        time.sleep(0.4)
        geometry = Geometry()
        report['layout']['default_1920x1080'] = geometry
        for name in ('WorldOutline_content', 'Place Actor_content', 'Output_content', 'ObjectDetail_content'):
            report['panels'][name] = Widget(geometry, name)
        assert report['panels']['WorldOutline_content'] is not None
        assert report['panels']['ObjectDetail_content'] is not None
        outline_numbers = [element['text'] for element in report['panels']['WorldOutline_content']['elements']
                           if element['name'] == 'TreeRowNumber']
        assert outline_numbers == [f'{index:02}' for index in range(1, len(outline_numbers) + 1)] and outline_numbers
        report['interactions']['outline_row_numbers'] = outline_numbers
        report['screenshots']['no_selection_1920x1080'] = Capture('no_selection_1920x1080')

        entities = Rpc('scene.query_entities', dict(limit=128))['items']
        assert entities, 'test scene has no entities'
        entity_by_name = {item['name']: item for item in entities}
        row_elements = report['panels']['WorldOutline_content']['elements']
        row_by_name = {}
        for index, element in enumerate(row_elements):
            if not element['name'].startswith('TreeRow_'):
                continue
            row_rect = element['rect']
            label = next((child.get('text') for child in RowChildren(row_elements, index)
                          if child.get('name') == 'Text' and child.get('text', '').strip()), None)
            if label:
                row_by_name.setdefault(label, row_rect)
        report['rows'] = {name: {'guid': item['entity_guid'], 'components': item['component_types'],
                                 'rect': row_by_name.get(name)} for name, item in entity_by_name.items()}

        search_widget = next((item for item in report['panels']['WorldOutline_content']['elements']
                              if item['name'] == 'WorldOutlineSearch'), None)
        assert search_widget is not None
        TypeText(search_widget['rect'], 'Light')
        searched = Geometry()
        searched_panel = Widget(searched, 'WorldOutline_content')
        visible_names = [child.get('text') for child in searched_panel['elements'] if child.get('name', '').startswith('TreeRow_')]
        report['interactions']['world_outline_search'] = dict(query='Light', visible_row_count=len(visible_names),
                                                              rows=[child.get('text') for child in searched_panel['elements']
                                                                    if child.get('name') == 'Text'])
        assert len([child for child in searched_panel['elements'] if child.get('name', '').startswith('TreeRow_')]) < len(row_by_name)
        report['screenshots']['world_outline_search'] = Capture('world_outline_search')

        # Clear the active query and click the richest visible object through the native window message path.
        search_widget = next(item for item in searched_panel['elements'] if item['name'] == 'WorldOutlineSearch')
        Click(search_widget['rect'])
        for _ in range(16):
            SendKey(0x0100, 0x08)
            SendKey(0x0101, 0x08)
        time.sleep(0.3)
        reset_geometry = Geometry()
        outline = Widget(reset_geometry, 'WorldOutline_content')
        rows = []
        for index, element in enumerate(outline['elements']):
            if not element['name'].startswith('TreeRow_'):
                continue
            label = next((child.get('text') for child in RowChildren(outline['elements'], index)
                          if child.get('name') == 'Text' and child.get('text', '').strip()), None)
            match = entity_by_name.get(label)
            if match is not None:
                rows.append((len(match['component_types']), label, element['rect'], match))
        rows.sort(reverse=True, key=lambda row: row[0])
        rows.sort(key=lambda row: ("Ailu.ECS.LightComponent" not in row[3]['component_types'], -row[0]))
        assert rows, 'no scene entity row matched the scene query'
        assert "Ailu.ECS.LightComponent" in rows[0][3]['component_types'], rows[0]
        Click(rows[0][2])
        selected = Rpc('editor.get_state')
        if not selected['selection']:
            # Tree drag tracking can suppress a synthesized left click. Exercise the
            # existing context-selection path and close its real menu before capturing.
            Click(rows[0][2], right=True)
            SendKey(0x0100, 0x1B)
            SendKey(0x0101, 0x1B)
            time.sleep(0.25)
            selected = Rpc('editor.get_state')
            report['interactions']['selection_capture_path'] = 'native_context_selection'
        assert selected['selection'], 'Inspector visual coverage requires an actual selected entity'
        report['state']['single_selection'] = selected
        report['interactions']['single_selection'] = dict(name=rows[0][1], component_types=rows[0][3]['component_types'],
                                                           selected_count=len(selected['selection']))
        if selected['selection']:
            Rpc('editor.activate_panel', dict(type_name=PANEL_TYPES['ObjectDetail']))
            single_geometry = Geometry()
            inspector = Widget(single_geometry, 'ObjectDetail_content')
            object_tag = next(element for element in inspector['elements'] if element.get('name') == 'ObjectTag')
            object_layer = next(element for element in inspector['elements'] if element.get('name') == 'ObjectLayer')
            transform_title = next(element for element in inspector['elements']
                                   if element.get('text', '').casefold() == 'transform')
            assert abs(object_tag['rect'][1] - object_layer['rect'][1]) < 1.0
            assert object_tag['rect'][1] < transform_title['rect'][1]
            report['panels']['inspector_single'] = inspector
            report['screenshots']['inspector_single'] = Capture('inspector_single')
            assert inspector is not None
            assert any(element.get('name', '').startswith('CollapsibleView') or
                       element.get('text', '').casefold() == 'transform' for element in inspector['elements'])

            def SelectObjectTag(value):
                tag_control = next(element for element in Widget(Geometry(), 'ObjectDetail_content')['elements']
                                   if element.get('name') == 'ObjectTag')
                Click(tag_control['rect'])
                option = next(element for widget in Geometry()['widgets'] for element in widget['elements']
                              if element.get('text') == value)
                Click(option['rect'])
            metadata_revision = Rpc('editor.get_state')['scene_edit_revision']
            SelectObjectTag('MainCamera')
            assert Rpc('editor.get_state')['scene_edit_revision'] > metadata_revision
            dark_theme = Rpc('editor.theme', dict(preset='Dark'))
            time.sleep(1.0)  # Let the paired font/style cache fully settle before visual capture.
            report['screenshots']['inspector_dark_theme'] = Capture('inspector_dark_theme')
            b1_theme = Rpc('editor.theme', dict(preset='Light'))
            time.sleep(1.0)
            rebuilt_inspector = Widget(Geometry(), 'ObjectDetail_content')
            assert any(element.get('text') == 'MainCamera' for element in rebuilt_inspector['elements'])
            SelectObjectTag('Untagged')
            report['interactions']['object_metadata_edit_survives_theme_rebuild'] = True
            report['screenshots']['inspector_b1_theme_restored'] = Capture('inspector_b1_theme_restored')
            report['interactions']['theme_switch_with_inspector_open'] = dict(
                dark_revision=dark_theme.get('revision'), b1_revision=b1_theme.get('revision'))
            assert b1_theme['revision'] > dark_theme['revision'], report['interactions']['theme_switch_with_inspector_open']
            assert 'IBMPlexSans/atlas.png'.lower() in b1_theme['font_atlas_uri'].lower(), b1_theme
            assert 'Open_Sans/atlas.png'.lower() in dark_theme['font_atlas_uri'].lower(), dark_theme
            assert abs(b1_theme['font_sample_width'] - dark_theme['font_sample_width']) > 0.1
            assert 'IBMPlexSansSemiBold/atlas.png'.lower() in b1_theme['emphasis_font_atlas_uri'].lower()
            assert 'IBMPlexMono/atlas.png'.lower() in b1_theme['monospace_font_atlas_uri'].lower()
            assert abs(b1_theme['monospace_narrow_advance'] - b1_theme['monospace_wide_advance']) < 0.0001
            for key in ('emphasis_font_atlas_uri', 'monospace_font_atlas_uri'):
                assert dark_theme[key] == dark_theme['font_atlas_uri'], dark_theme
            for field in ('_ui_font_atlas', '_ui_monospace_font_atlas'):
                invalid_font = json.loads(Path(b1_theme['style_path']).read_text(encoding='utf-8-sig'))
                invalid_font[field] = 'editor://Fonts/MissingB1Font/atlas.png'
                invalid_path = args.output / ('invalid-font-style' + field + '.json')
                invalid_path.write_text(json.dumps(invalid_font))
                Rpc('editor.theme', dict(style_path=str(invalid_path)), expected_success=False)
                retained_font = Rpc('editor.theme')
                for key in ('revision', 'style_path', 'font_atlas_uri', 'emphasis_font_atlas_uri', 'monospace_font_atlas_uri'):
                    assert retained_font[key] == b1_theme[key], (field, key, retained_font)
            report['interactions']['font_roles_and_transactional_rejection'] = True
            report['screenshots']['presented_b1_inspector'] = CapturePresented('presented_b1_inspector')
            def DismissMenus():
                for _ in range(3):
                    if not any(widget['name'].startswith('PopupWidget') for widget in Geometry()['widgets']):
                        return
                    Click([1100.0, 1058.0, 100.0, 16.0])
                assert not any(widget['name'].startswith('PopupWidget') for widget in Geometry()['widgets'])

            def ToggleCommonDebug():
                DismissMenus()
                menu = next(element for widget in Geometry()['widgets'] for element in widget['elements']
                            if widget['name'] == 'EditorToolbar' and element.get('text') == 'Menu')
                Click(menu['rect'])
                window_entry = next(element for widget in Geometry()['widgets'] for element in widget['elements']
                                    if element.get('text') == 'Window')
                Click(window_entry['rect'])
                common_entry = next(element for widget in Geometry()['widgets'] for element in widget['elements']
                                    if element.get('text') == 'Common Debug')
                Click(common_entry['rect'])

            ToggleCommonDebug()
            report['screenshots']['presented_common_open'] = CapturePresented('presented_common_open')
            ToggleCommonDebug()
            report['screenshots']['presented_common_closed'] = CapturePresented('presented_common_closed')
            report['interactions']['common_debug_menu'] = 'native menu open/close; presented screenshots require image review'




            DismissMenus()
            # Theme rebuilds replace controls; query their current geometry before native input.
            inspector = Widget(Geometry(), 'ObjectDetail_content')
            # Collapse/expand Transform, then edit one axis and verify the Undo/Redo command path.
            transform_header = next(element for element in inspector['elements'] if element.get('text', '').casefold() == 'transform')
            input_count_before = sum(element['name'] == 'InputBlock' for element in inspector['elements'])
            disclosure = next(element for element in inspector['elements']
                              if element.get('name') == 'ComponentDisclosure')
            Click(disclosure['rect'])
            collapsed_inspector = Widget(Geometry(), 'ObjectDetail_content')
            input_count_collapsed = sum(element['name'] == 'InputBlock' for element in collapsed_inspector['elements'])
            report['interactions']['component_collapse'] = dict(input_count_before=input_count_before,
                                                                 input_count_collapsed=input_count_collapsed)
            assert input_count_collapsed < input_count_before, report['interactions']['component_collapse']
            if input_count_collapsed < input_count_before:
                Capture('inspector_transform_collapsed')
                transform_header = next(element for element in collapsed_inspector['elements']
                                         if element.get('text', '').casefold() == 'transform')
                Click(transform_header['rect'])
            expanded_inspector = Widget(Geometry(), 'ObjectDetail_content')
            position_input = next(element for element in expanded_inspector['elements']
                                   if element['name'] == 'InputBlock')
            original_entity = InspectEntity(selected['selection'][0])
            original_position = original_entity['world_transform']['position']
            changed_x = float(original_position[0]) + 1.0
            Rpc('scene.set_property', dict(
                target=dict(kind='component', scene_guid=initial['scene_guid'],
                            entity_guid=selected['selection'][0], component_type='Ailu.ECS.TransformComponent'),
                property_path='_local_transform._position',
                value=[changed_x, original_position[1], original_position[2]]))
            time.sleep(0.3)
            after_edit = InspectEntity(selected['selection'][0])['world_transform']['position']
            Rpc('editor.undo')
            after_undo = InspectEntity(selected['selection'][0])['world_transform']['position']
            Rpc('editor.redo')
            after_redo = InspectEntity(selected['selection'][0])['world_transform']['position']
            Rpc('editor.undo')
            report['interactions']['transform_undo_redo'] = dict(before=original_position, edited=after_edit,
                                                                  undone=after_undo, redone=after_redo)
            report['interactions']['transform_undo_redo']['ui_input'] = 'deferred under D010/D015'
            assert abs(float(after_edit[0]) - changed_x) < 0.02, report['interactions']['transform_undo_redo']
            assert abs(float(after_undo[0]) - float(original_position[0])) < 0.02, report['interactions']['transform_undo_redo']
            assert abs(float(after_redo[0]) - changed_x) < 0.02, report['interactions']['transform_undo_redo']

            # Exercise the real component enable checkbox, restore it, then remove Light in this unsaved session.
            inspector = Widget(Geometry(), 'ObjectDetail_content')
            light_title = next(element for element in inspector['elements']
                               if element.get('text', '').casefold() == 'light')
            light_checkbox = next(element for element in inspector['elements']
                                  if element['name'] == 'CheckBox' and abs(element['rect'][1] - light_title['rect'][1]) < 14.0)
            Click(light_checkbox['rect'])
            toggle_state = Rpc('editor.get_state')
            Click(light_checkbox['rect'])
            report['interactions']['component_enabled_toggle'] = dict(
                revision_before=selected['scene_edit_revision'],
                revision_toggled=toggle_state['scene_edit_revision'],
                revision_restored=Rpc('editor.get_state')['scene_edit_revision'])
            inspector = Widget(Geometry(), 'ObjectDetail_content')
            remove_button = next(element for element in inspector['elements'] if element.get('name') == 'ComponentActions')
            Click(remove_button['rect'])
            report['screenshots']['inspector_component_menu'] = Capture('inspector_component_menu')
            menu_geometry = Geometry()
            menu_item = next(element for widget in menu_geometry['widgets'] for element in widget['elements']
                             if element.get('text') == 'Remove Component')
            Click(menu_item['rect'])
            time.sleep(0.3)
            after_remove = Rpc('scene.query_entities', dict(name=rows[0][1], name_match='exact', limit=4))['items']
            report['interactions']['component_remove'] = dict(
                remaining_components=next(item['component_types'] for item in after_remove
                                          if item['entity_guid'] == selected['selection'][0]))
            assert 'Ailu.ECS.LightComponent' not in report['interactions']['component_remove']['remaining_components']
            report['screenshots']['inspector_component_removed'] = Capture('inspector_component_removed')

            other = next((row for row in rows if row[3]['entity_guid'] != selected['selection'][0]), None)
            if other is not None:
                Click(other[2], ctrl=True)
                multi = Rpc('editor.get_state')
                report['state']['multi_selection'] = multi
                report['interactions']['multi_selection'] = dict(name=other[1], count=len(multi['selection']))
                if len(multi['selection']) > 1:
                    multi_geometry = Geometry()
                    report['panels']['inspector_multi'] = Widget(multi_geometry, 'ObjectDetail_content')
                    report['screenshots']['inspector_multi'] = Capture('inspector_multi')
        else:
            report['interactions']['single_selection']['input_delivered'] = False

        Rpc('editor.activate_panel', dict(type_name=PANEL_TYPES['PlaceActor']))
        place_geometry = Geometry()
        place_panel = Widget(place_geometry, 'Place Actor_content')
        place_search = next((item for item in place_panel['elements'] if item['name'] == 'PlaceActorSearch'), None)
        assert place_search is not None
        TypeText(place_search['rect'], 'cube')
        filtered_place = Widget(Geometry(), 'Place Actor_content')
        place_texts = [item.get('text') for item in filtered_place['elements'] if item.get('text')]
        report['interactions']['place_actor_search'] = dict(query='cube', texts=place_texts)
        assert any(text.lower() == 'cube' for text in place_texts)
        report['screenshots']['place_actor_search'] = Capture('place_actor_search')

        Rpc('editor.activate_panel', dict(type_name=PANEL_TYPES['OutputWindow']))
        output_geometry = Geometry()
        output_panel = Widget(output_geometry, 'Output_content')
        report['panels']['output'] = output_panel
        report['screenshots']['output_1920x1080'] = Capture('output_1920x1080')
        output_actions = next(element for element in output_panel['elements'] if element['name'] == 'OutputActions')
        Click(output_actions['rect'])
        report['screenshots']['output_actions'] = Capture('output_actions')
        SendKey(0x0100, 0x1B)
        SendKey(0x0101, 0x1B)
        warning_filter = next((element for element in output_panel['elements']
                               if element.get('text', '').startswith('W ')), None)
        if warning_filter is not None:
            Click(warning_filter['rect'])
            report['screenshots']['output_warning_filter'] = Capture('output_warning_filter')
            Click(warning_filter['rect'])
        output_search = next((element for element in output_panel['elements'] if element['name'] == 'OutputSearch'), None)
        if output_search is not None:
            TypeText(output_search['rect'], 'ImageCap')
            report['interactions']['output_search'] = dict(query='ImageCap', field_found=True)
            report['screenshots']['output_search'] = Capture('output_search')

        CheckProjectMenu(1920, 1080)
        client = wintypes.RECT()
        user32.GetClientRect(handle, ctypes.byref(client))
        user32.SetWindowPos(handle, 1, -20000, -20000, 1280, 720, 0x0010)
        time.sleep(0.5)
        narrow = Geometry()
        report['layout']['default_1280x720'] = narrow
        report['screenshots']['all_panels_1280x720'] = Capture('all_panels_1280x720')
        CheckProjectMenu(1280, 720)
        final = Rpc('editor.get_state')
        assert final['scene_guid'] == initial['scene_guid'], (initial, final)
        assert final['entity_count'] == initial['entity_count'], (initial, final)
        report['state']['final'] = final
        report['status'] = 'PASS'
    finally:
        (args.output / 'result.json').write_text(json.dumps(report, indent=2))
        user32.SetCursorPos(original_cursor.x, original_cursor.y)
        user32.PostMessageW(wintypes.HWND(handle), 0x0010, 0, 0)
    print(json.dumps(dict(status=report.get('status'), screenshots=report.get('screenshots', {})), indent=2))


if __name__ == '__main__':
    Main()
