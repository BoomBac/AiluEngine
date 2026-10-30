"""Background M6 AssetBrowser and viewport acceptance."""
import argparse
import ctypes
from ctypes import wintypes
import json
import struct
import time
from pathlib import Path

PANEL_TYPES = {
    'asset': 'Ailu::Editor::AssetBrowser',
    'scene': 'Ailu::Editor::SceneView',
    'game': 'Ailu::Editor::GameView',
}


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expect-mode', choices=('grid', 'list'), default='grid')
    parser.add_argument('--persist-write', action='store_true')
    parser.add_argument('--viewport-only', action='store_true')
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
    user32.SetWindowPos(handle, 1, -20000, -20000, 1920, 1080, 0x0010)
    user32.ShowWindow(handle, 8)
    time.sleep(1.0)
    cursor = wintypes.POINT()
    user32.GetCursorPos(ctypes.byref(cursor))
    records = []
    report = dict(pid=session['pid'], dpi=user32.GetDpiForWindow(handle), screenshots={},
                  interactions={}, geometry={}, state={})

    def RpcOnce(method, arguments=None):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='M6AssetViewportAcceptance'))
        for attempt in range(30):
            try:
                pipe = open(session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if attempt == 29:
                    raise
                time.sleep(0.1)
        with pipe:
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
        if not result['success'] and result.get('error', {}).get('code') == 'editor_not_ready':
            raise TimeoutError(result)
        assert result['success'], result
        return result['data']
    def Rpc(method, arguments=None):
        # Only retry reads: a timed-out write may already have been applied.
        attempts = 4 if method in ('editor.chrome', 'editor.get_state', 'editor.get_scene_camera', 'render.capture_status') else 1
        for attempt in range(attempts):
            try:
                return RpcOnce(method, arguments)
            except TimeoutError:
                if attempt + 1 == attempts:
                    raise
                time.sleep(0.5)

    def Geometry():
        return Rpc('editor.chrome')

    def Widget(geometry, token):
        if token.lower() == 'asset':
            parts = [item for item in geometry['widgets'] if item['name'] in ('AssetBrowser_content', 'AssetBrowser_title')]
            if parts:
                left = min(item['rect'][0] for item in parts)
                top = min(item['rect'][1] for item in parts)
                right = max(item['rect'][0] + item['rect'][2] for item in parts)
                bottom = max(item['rect'][1] + item['rect'][3] for item in parts)
                return dict(name='AssetBrowser_surface', rect=[left, top, right - left, bottom - top],
                            source_widgets=[item['name'] for item in parts],
                            elements=[element for item in parts for element in item['elements']])
        return next((item for item in geometry['widgets'] if token.lower() in item['name'].lower()), None)

    def MoveOffscreen(width=1920, height=1080):
        user32.SetWindowPos(handle, 1, -20000, -20000, width, height, 0x0010)
        user32.ShowWindow(handle, 8)

    def Capture(label, width=1920, height=1080):
        MoveOffscreen(width, height)
        time.sleep(0.4)
        client = wintypes.RECT()
        user32.GetClientRect(handle, ctypes.byref(client))
        client_size = [client.right, client.bottom]
        rect = wintypes.RECT()
        user32.GetWindowRect(handle, ctypes.byref(rect))
        assert rect.right < 0 and rect.bottom < 0
        assert user32.GetForegroundWindow() != handle
        for attempt in range(3):
            output = args.output / label / f'attempt_{attempt + 1}'
            Rpc('render.capture_window', dict(output_directory=str(output)))
            for _ in range(120):
                status = Rpc('render.capture_status')
                if status['state'] == 'completed':
                    paths = list(output.rglob('*.png'))
                    assert paths, label
                    from PIL import Image
                    with Image.open(paths[0]) as image:
                        image.load()
                        size = image.size
                        content_bounds = image.convert("RGB").getbbox()
                    if content_bounds is None or content_bounds[2] < size[0] - 2 or content_bounds[3] < size[1] - 2:
                        raise AssertionError((label, size, client_size, content_bounds))
                    return dict(path=str(paths[0]), size=list(size), client_size=client_size,
                                content_bounds=list(content_bounds), attempts=attempt + 1)
                if status['state'] in ('failed', 'cancelled'):
                    if status.get('error') == 'invalid texture' and attempt < 2:
                        time.sleep(0.8)
                        break
                    raise AssertionError(status)
                time.sleep(0.2)
            else:
                raise TimeoutError(label)
        raise RuntimeError(f'capture retries exhausted: {label}')
    def Click(rect, ctrl=False):
        current_rect = wintypes.RECT()
        user32.GetWindowRect(handle, ctypes.byref(current_rect))
        width = current_rect.right - current_rect.left
        height = current_rect.bottom - current_rect.top
        user32.SetWindowPos(handle, 1, 0, 0, width, height, 0x0050)
        user32.ShowWindow(handle, 8)
        assert user32.GetForegroundWindow() != handle
        x, y = int(rect[0] + rect[2] * 0.5), int(rect[1] + rect[3] * 0.5)
        packed = (y << 16) | (x & 0xFFFF)
        origin = wintypes.POINT(0, 0)
        user32.ClientToScreen(handle, ctypes.byref(origin))
        user32.SetCursorPos(origin.x + x, origin.y + y)
        if ctrl:
            user32.SendMessageW(handle, 0x0100, 0x11, 0)
            time.sleep(0.08)
        actual_cursor = wintypes.POINT()
        user32.GetCursorPos(ctypes.byref(actual_cursor))
        report.setdefault('click_trace', []).append(dict(
            rect=rect, ctrl=ctrl, expected_screen=[origin.x + x, origin.y + y],
            actual_screen=[actual_cursor.x, actual_cursor.y],
            window=[current_rect.left, current_rect.top, width, height]))
        user32.SendMessageW(handle, 0x0200, 0, packed)
        user32.SendMessageW(handle, 0x0201, 1, packed)
        time.sleep(0.08)
        user32.SendMessageW(handle, 0x0202, 0, packed)
        time.sleep(0.12)
        if ctrl:
            user32.SendMessageW(handle, 0x0101, 0x11, 0)
        user32.SetCursorPos(cursor.x, cursor.y)
        time.sleep(0.35)

    def TypeText(rect, value, focus=True):
        if focus:
            Click(rect)
        if value == '':
            for _ in range(32):
                user32.SendMessageW(handle, 0x0100, 0x08, 0)
                user32.SendMessageW(handle, 0x0101, 0x08, 0)
        else:
            user32.SendMessageW(handle, 0x0100, 0x11, 0)
            user32.SendMessageW(handle, 0x0100, ord('A'), 0)
            user32.SendMessageW(handle, 0x0101, ord('A'), 0)
            user32.SendMessageW(handle, 0x0101, 0x11, 0)
            user32.SendMessageW(handle, 0x0100, 0x08, 0)
            user32.SendMessageW(handle, 0x0101, 0x08, 0)
            for char in value:
                user32.SendMessageW(handle, 0x0102, ord(char), 0)
        time.sleep(0.4)
    def DragSlider(rect, ratio):
        user32.SetWindowPos(handle, 1, 0, 0, 1920, 1080, 0x0050)
        user32.ShowWindow(handle, 8)
        assert user32.GetForegroundWindow() != handle
        track_left = rect[0] + 7.0
        track_width = max(1.0, rect[2] - 14.0)
        x = int(track_left + track_width * ratio)
        y = int(rect[1] + rect[3] * 0.5)
        packed = (y << 16) | (x & 0xFFFF)
        origin = wintypes.POINT(0, 0)
        user32.ClientToScreen(handle, ctypes.byref(origin))
        user32.SetCursorPos(origin.x + x, origin.y + y)
        user32.SendMessageW(handle, 0x0200, 0, packed)
        user32.SendMessageW(handle, 0x0201, 1, packed)
        time.sleep(0.08)
        for offset in range(1, 8):
            drag_ratio = ratio + (0.02 if ratio < 0.5 else -0.02) * offset
            drag_x = int(track_left + track_width * drag_ratio)
            drag_packed = (y << 16) | (drag_x & 0xFFFF)
            user32.SendMessageW(handle, 0x0200, 1, drag_packed)
            time.sleep(0.02)
        user32.SendMessageW(handle, 0x0200, 1, packed)
        time.sleep(0.08)
        user32.SendMessageW(handle, 0x0202, 0, packed)
        time.sleep(0.12)
        user32.SetCursorPos(cursor.x, cursor.y)
        time.sleep(0.35)

    def AssetTiles(panel):
        return [item for item in panel['elements'] if abs(item['rect'][2] - 68.0) < 0.2 and 66.0 <= item['rect'][3] <= 84.0 and
                item['name'] != 'Canvas' and not item['name'].startswith('VerticalBox')]

    def Element(panel, name):
        return next((item for item in panel['elements'] if item['name'] == name), None)

    def ImageSizes(panel):
        return [[round(item['rect'][2], 1), round(item['rect'][3], 1)] for item in panel['elements']
                if abs(item['rect'][2] - item['rect'][3]) < 0.2 and 16.0 <= item['rect'][2] <= 130.0]

    try:
        report['state']['initial'] = Rpc('editor.get_state')
        report['theme'] = Rpc('editor.theme', dict(preset='Light'))
        if args.expect_mode == 'grid':
            # Start the default-size checks from the actual B1 template; the runner restores the user's layout.
            previous_revision = Rpc('editor.workspace')['layout_revision']
            Rpc('editor.workspace', dict(action='reset'))
            for _ in range(100):
                workspace = Rpc('editor.workspace')
                if not workspace['reset_pending'] and workspace['layout_revision'] > previous_revision:
                    break
                time.sleep(0.1)
            assert workspace['template_active'] and workspace['layout_revision'] > previous_revision, workspace
            time.sleep(0.4)
        if not args.viewport_only:
            Rpc('editor.activate_panel', dict(type_name=PANEL_TYPES['asset']))
            geometry = Geometry()
            asset_panel = Widget(geometry, 'asset')
            assert asset_panel is not None, 'AssetBrowser not present in Editor chrome'
            grid_button = Element(asset_panel, 'AssetBrowserGridMode')
            list_button = Element(asset_panel, 'AssetBrowserListMode')
            assert grid_button is not None and list_button is not None, (grid_button, list_button)
            mode = args.expect_mode
            report['geometry']['asset_initial'] = asset_panel
            if mode == 'grid':
                click = grid_button
                expected_icon = 44.0
            else:
                click = list_button
                expected_icon = 18.0
            # Layout mode is persisted by DockManager. The button matches the expected state after startup.
            Click(click['rect'])
            asset_panel = Widget(Geometry(), 'asset')
            icon_sizes = ImageSizes(asset_panel)
            assert any(abs(size[0] - expected_icon) <= 1.0 for size in icon_sizes), (mode, icon_sizes)
            report['interactions']['asset_mode'] = dict(mode=mode, expected_icon=expected_icon, image_sizes=icon_sizes)
            report['screenshots']['asset_' + mode] = Capture('asset_' + mode)

            if mode == 'grid':
                Click(list_button['rect'])
                time.sleep(0.25)
                list_panel = Widget(Geometry(), 'asset')
                list_sizes = ImageSizes(list_panel)
                assert any(abs(size[0] - 18.0) <= 1.0 for size in list_sizes), list_sizes
                report['interactions']['grid_to_list'] = dict(image_sizes=list_sizes)
                report['screenshots']['asset_list'] = Capture('asset_list')
                Click(Element(list_panel, 'AssetBrowserGridMode')['rect'])
                time.sleep(0.25)
                grid_panel = Widget(Geometry(), 'asset')
                grid_sizes = ImageSizes(grid_panel)
                assert any(abs(size[0] - 44.0) <= 1.0 for size in grid_sizes), grid_sizes
                report['interactions']['list_to_grid'] = dict(image_sizes=grid_sizes)
                report['screenshots']['asset_grid_restored'] = Capture('asset_grid_restored')
                asset_panel = Widget(Geometry(), 'asset')
                search = Element(asset_panel, 'AssetBrowserSearch')
                size_slider = Element(asset_panel, 'AssetBrowserIconSize')
                assert search is not None and size_slider is not None
                before_entries = AssetTiles(asset_panel)
                Click(Element(asset_panel, 'AssetBrowserSearchFocus')['rect'])
                report['screenshots']['asset_search_focus'] = Capture('asset_search_focus')
                TypeText(search['rect'], 'sprite_c1', focus=False)
                searched_panel = Widget(Geometry(), 'asset')
                searched_entries = AssetTiles(searched_panel)
                assert len(searched_entries) == 1 and searched_entries[0]['name'] == 'sprite_c1', (len(before_entries), [e['name'] for e in searched_entries])
                report['interactions']['asset_search'] = dict(query='sprite_c1', before=len(before_entries), after=len(searched_entries))
                report['screenshots']['asset_search'] = Capture('asset_search')
                TypeText(Element(searched_panel, 'AssetBrowserSearch')['rect'], '')
                asset_panel = Widget(Geometry(), 'asset')
                first_tile = next(item for item in AssetTiles(asset_panel) if item['name'] == 'sprite_c1')
                second_tile = next(item for item in AssetTiles(asset_panel) if item['name'] == 'sprite_c3')
                Click(first_tile['rect'])
                after_first = Widget(Geometry(), 'asset')
                report['interactions']['asset_first_select'] = dict(
                    path_display=Element(after_first, 'AssetBrowserSelectionPath'), tile=first_tile)
                second_tile = next(item for item in AssetTiles(after_first) if item['name'] == 'sprite_c3')
                Click(second_tile['rect'], ctrl=True)
                selected_path = Element(Widget(Geometry(), 'asset'), 'AssetBrowserSelectionPath')
                assert selected_path is not None and selected_path.get('text', '').endswith('...'), selected_path
                report['interactions']['asset_multi_select'] = dict(paths_display=selected_path.get('text'))
                counts = Element(Widget(Geometry(), 'asset'), 'AssetBrowserItemCount')
                assert counts is not None and counts.get('text', '').endswith('2 selected'), counts
                report['interactions']['asset_multi_select']['counts'] = counts.get('text')

                report['screenshots']['asset_multi_select'] = Capture('asset_multi_select')
                DragSlider(Element(Widget(Geometry(), 'asset'), 'AssetBrowserIconSize')['rect'], 0.8)
                zoomed = ImageSizes(Widget(Geometry(), 'asset'))
                assert any(size[0] >= 80.0 for size in zoomed), zoomed
                report['interactions']['asset_zoom_in'] = dict(image_sizes=zoomed)

            # Verify controls remain within the AssetBrowser at compact width.
            user32.SetWindowPos(handle, 1, -20000, -20000, 1280, 720, 0x0010)
            time.sleep(0.5)
            narrow_geometry = Geometry()
            narrow_asset = Widget(narrow_geometry, 'asset')
            controls = [Element(narrow_asset, name) for name in ('AssetBrowserGridMode', 'AssetBrowserListMode', 'AssetBrowserIconSize')]
            assert all(item is not None for item in controls)
            right_edge = narrow_asset['rect'][0] + narrow_asset['rect'][2]
            assert all(item['rect'][0] + item['rect'][2] <= right_edge + 1.0 for item in controls), controls
            report['geometry']['asset_1280x720_controls'] = controls
            report['screenshots']['asset_1280x720'] = Capture('asset_1280x720', 1280, 720)
            title = next(item for item in narrow_geometry['widgets'] if item['name'] == 'AssetBrowser_title')
            header_names = {element['name'] for element in title['elements']}
            assert all(name in header_names for name in ('AssetBrowserSearch', 'AssetBrowserGridMode', 'AssetBrowserListMode'))
            Rpc('editor.workspace', dict(action='open', type_name=PANEL_TYPES['asset']))
            time.sleep(0.6)
            workspace_geometry = Geometry()
            content = next(item for item in workspace_geometry['widgets'] if item['name'] == 'AssetBrowser_content')
            assert Element(content, 'AssetBrowserSearch') is not None and Element(content, 'AssetBrowserIconSize') is not None
            report['screenshots']['asset_workspace_controls'] = Capture('asset_workspace_controls', 1280, 720)
            Rpc('editor.workspace', dict(action='restore', type_name=PANEL_TYPES['asset']))
            time.sleep(0.6)
            Rpc('editor.theme', dict(preset='Dark'))
            time.sleep(0.4)
            content = next(item for item in Geometry()['widgets'] if item['name'] == 'AssetBrowser_content')
            assert Element(content, 'AssetBrowserSearch') is not None
            report['screenshots']['asset_dark_controls'] = Capture('asset_dark_controls', 1280, 720)
            Rpc('editor.theme', dict(preset='Light'))
            time.sleep(0.4)
            title = next(item for item in Geometry()['widgets'] if item['name'] == 'AssetBrowser_title')
            assert Element(title, 'AssetBrowserSearch') is not None
            report['interactions']['asset_header_roundtrip'] = 'header / Workspace content / header / Dark content / B1 header'
            navigation_rect = title['rect']
            # Navigate using the existing directory tree, then the real header Back and ancestor menu.
            def OpenAnimDirectory():
                panel = Widget(Geometry(), 'asset')
                directory = next(element for element in panel['elements']
                                 if element.get('text') == 'AnimTest' and element['rect'][0] < panel['rect'][0] + 130.0)
                Click(directory['rect'])
                current = Element(Widget(Geometry(), 'asset'), 'AssetBrowserCurrentFolder')
                assert current is not None
                assert Element(Widget(Geometry(), 'asset'), 'AssetBrowserAncestorMenu') is not None
                return current

            OpenAnimDirectory()
            Click(Element(Widget(Geometry(), 'asset'), 'AssetBrowserBack')['rect'])
            assert Element(Widget(Geometry(), 'asset'), 'AssetBrowserAncestorMenu') is None
            OpenAnimDirectory()
            Click(Element(Widget(Geometry(), 'asset'), 'AssetBrowserAncestorMenu')['rect'])
            root_entry = next(element for widget in Geometry()['widgets'] if widget['name'].startswith('PopupWidget')
                              for element in widget['elements'] if element.get('text') == 'ProjAssets')
            Click(root_entry['rect'])
            panel = Widget(Geometry(), 'asset')
            assert Element(panel, 'AssetBrowserAncestorMenu') is None
            assert Element(panel, 'AssetBrowserCurrentFolder') is not None
            report['interactions']['asset_header_navigation'] = 'directory tree / Back / directory tree / ancestor menu / root'
            title_after = next(item for item in Geometry()['widgets'] if item['name'] == 'AssetBrowser_title')
            assert all(abs(a - b) < 1.0 for a, b in zip(title_after['rect'], navigation_rect)), (navigation_rect, title_after['rect'])
            report['interactions']['asset_header_preserves_dock_rect'] = True




        MoveOffscreen(1280, 720)
        time.sleep(0.5)
        Rpc('editor.activate_panel', dict(type_name=PANEL_TYPES['scene']))
        time.sleep(0.8)
        camera_before = Rpc('editor.get_scene_camera')
        scene_panel = Widget(Geometry(), 'SceneView_content')
        assert scene_panel is not None, [w['name'] for w in Geometry()['widgets']]
        report['geometry']['scene_1280x720'] = scene_panel
        def CheckSceneInset(view, expected=12.0):
            canvas = Element(view, 'RenderViewportCanvas')['rect']
            image = Element(view, 'RenderViewportImage')['rect']
            insets = [image[0] - canvas[0], image[1] - canvas[1],
                      canvas[0] + canvas[2] - image[0] - image[2],
                      canvas[1] + canvas[3] - image[1] - image[3]]
            assert all(abs(value - expected) < 1.0 for value in insets), (canvas, image, insets)
            assert Element(view, 'SceneViewportStatus') is not None
            return insets
        report['geometry']['scene_1280x720_insets'] = CheckSceneInset(scene_panel)
        report['state']['camera_before'] = {key: camera_before[key] for key in ('projection_type', 'width', 'height', 'render_width', 'render_height')}
        report['screenshots']['scene_1280x720'] = Capture('scene_1280x720', 1280, 720)
        MoveOffscreen(1920, 1080)
        time.sleep(0.4)
        scene_panel = Widget(Geometry(), 'SceneView_content')
        two_d = next((e for e in scene_panel['elements'] if e.get('text') == '2D'), None)
        assert two_d is not None, '2D scene camera control not exposed'
        Click(two_d['rect'])
        camera_2d = Rpc('editor.get_scene_camera')
        assert camera_2d['projection_type'] == 0, camera_2d['projection_type']
        report['interactions']['scene_2d'] = camera_2d['projection_type']
        scene_panel = Widget(Geometry(), 'SceneView_content')
        perspective = next((e for e in scene_panel['elements'] if e.get('text') == 'Persp'), None)
        assert perspective is not None
        Click(perspective['rect'])
        camera_perspective = Rpc('editor.get_scene_camera')
        assert camera_perspective['projection_type'] == 1, camera_perspective['projection_type']
        report['interactions']['scene_perspective'] = camera_perspective['projection_type']
        Rpc('editor.activate_panel', dict(type_name=PANEL_TYPES['game']))
        time.sleep(1.25)
        game_panel = Widget(Geometry(), 'GameView_content')
        assert game_panel is not None, [w['name'] for w in Geometry()['widgets']]
        report['geometry']['game_1280x720'] = game_panel
        report['screenshots']['game_1280x720'] = Capture('game_1280x720', 1280, 720)
        Rpc('editor.activate_panel', dict(type_name=PANEL_TYPES['scene']))
        for width, height in ((1600, 900), (1920, 1080)):
            MoveOffscreen(width, height)
            time.sleep(0.8)
            camera = Rpc('editor.get_scene_camera')
            view = Widget(Geometry(), 'SceneView_content')
            report['geometry'][f'scene_{width}x{height}'] = view
            report['geometry'][f'scene_{width}x{height}_insets'] = CheckSceneInset(view)
            report['state'][f'camera_{width}x{height}'] = {key: camera[key] for key in ('width', 'height', 'render_width', 'render_height')}
            report['screenshots'][f'scene_{width}x{height}'] = Capture(f'scene_{width}x{height}', width, height)
        Rpc('editor.theme', dict(preset='Dark'))
        time.sleep(0.4)
        report['geometry']['scene_dark_insets'] = CheckSceneInset(Widget(Geometry(), 'SceneView_content'), 0.0)
        report['screenshots']['scene_dark'] = Capture('scene_dark')
        Rpc('editor.theme', dict(preset='Light'))
        time.sleep(0.4)
        report['geometry']['scene_b1_restored_insets'] = CheckSceneInset(Widget(Geometry(), 'SceneView_content'))
        report['screenshots']['scene_b1_restored'] = Capture('scene_b1_restored')
        report['state']['final'] = Rpc('editor.get_state')
        if args.persist_write and not args.viewport_only:
            asset_panel = Widget(Geometry(), 'asset')
            Click(Element(asset_panel, 'AssetBrowserListMode')['rect'])
            time.sleep(0.25)
            report['interactions']['persist_write_mode'] = dict(mode='list', image_sizes=ImageSizes(Widget(Geometry(), 'asset')))
            persisted_sizes = report['interactions']['persist_write_mode']['image_sizes']
            assert persisted_sizes and max(size[0] for size in persisted_sizes) <= 22.1, persisted_sizes

        report['scope'] = 'viewport_only' if args.viewport_only else 'assets_and_viewport'
        report['status'] = 'PASS'
    finally:
        (args.output / 'result.json').write_text(json.dumps(report, indent=2))
        user32.SetCursorPos(cursor.x, cursor.y)
        user32.PostMessageW(wintypes.HWND(handle), 0x0010, 0, 0)
    print(json.dumps(dict(status=report.get('status'), screenshots=report.get('screenshots', {})), indent=2))


if __name__ == '__main__':
    Main()
