"""Run isolated Debug Editor with real Win32 mouse input and read-only Dock state assertions.

Requires an interactive desktop. Never attaches to an existing Editor. Restores backed-up files in finally.
All evidence, including the replayable layout fixture, is stored under --output on F:/AiluEngine/TestArtifacts.
"""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import msvcrt
from pathlib import Path
import struct
import subprocess
import time
import traceback


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--editor', type=Path, required=True)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--restore-fixture', type=Path)
    parser.add_argument('--toolbar-focus-only', action='store_true')
    parser.add_argument('--modal-loop-only', action='store_true')
    parser.add_argument('--debug-monitor', type=Path)
    parser.add_argument('--quick-center', action='store_true', help='Run docking cases without repeating split/resize cases')
    parser.add_argument('--render-mode', choices=['current', 'single', 'multi'], default='current')
    args = parser.parse_args()
    repo = Path(__file__).resolve().parents[1]
    output = args.output.resolve()
    assert output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve())
    output.mkdir(parents=True, exist_ok=False)
    profile = output / 'profile'
    profile.mkdir()
    project = args.project.resolve()
    user32 = ctypes.windll.user32
    kernel32 = ctypes.windll.kernel32
    kernel32.PeekNamedPipe.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p,
                                       ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.WindowFromPoint.argtypes = [wintypes.POINT]
    user32.WindowFromPoint.restype = wintypes.HWND
    user32.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    user32.SendMessageW.restype = wintypes.LPARAM
    user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                    ctypes.c_int, ctypes.c_int, wintypes.UINT]
    session_path = project.parent / '.ailu/editor_session.json'
    originals = {}
    paths = [repo / p for p in ['Editor/dock_layout.json', 'Editor/EditorConfig.json', 'Editor/EngineConfig.json', 'Editor/Res/UI/main_widget.json',
             'FileAppender_log.txt', 'imgui.ini', 'ObjectDetailLayout.json', 'render_graph.dot', 'render_graph_timeline.dot',
             'Engine/Res/Materials/M_Default.alasset', 'Engine/Res/Materials/StandardPBR.alasset']]
    paths += [project.parent / 'Assets/scene/empty.almap', session_path, project, args.editor.parent / 'EditorConfig.json', args.editor.parent / 'EngineConfig.json']
    for index, path in enumerate(dict.fromkeys(paths)):
        originals[path] = path.read_bytes() if path.exists() else None
        if originals[path] is not None:
            (output / f'backup_{index}.bin').write_bytes(originals[path])
    def Hash(blob):
        return hashlib.sha256(blob).hexdigest() if blob is not None else None
    (output / 'backups.json').write_text(json.dumps({str(p): Hash(b) for p, b in originals.items()}, indent=2))
    engine_dll = args.editor.parent / 'Engine_d.dll'
    (output / 'binary.json').write_text(json.dumps({
        'editor': str(args.editor), 'sha256': Hash(args.editor.read_bytes()),
        'engine_dll': str(engine_dll), 'engine_sha256': Hash(engine_dll.read_bytes()) if engine_dll.exists() else None,
    }, indent=2))
    report = {'cases': [], 'status': 'RUNNING', 'mode': 'modal_loop' if args.modal_loop_only else 'docking' if args.quick_center else 'full'}
    records = []
    process = None
    main_handle = None
    mouse_down = False
    minimized_blockers = {}
    previous_cursor = wintypes.POINT()
    user32.GetCursorPos(ctypes.byref(previous_cursor))
    previous_foreground = user32.GetForegroundWindow()
    previous_minimized = user32.IsIconic(previous_foreground) if previous_foreground else False
    if previous_foreground and not previous_minimized:
        user32.ShowWindowAsync(previous_foreground, 6)
        user32.PostMessageW(previous_foreground, 0x0112, 0xF020, 0)
        time.sleep(0.8)

    def Save():
        (output / 'result.json').write_text(json.dumps(report, indent=2))

    def FixtureNode(node_id, parent, kind, title='', window=0, vertical=True, ratio=0.5):
        return dict(_id=node_id, _parent_id=parent, _type=kind, _type_id='Ailu::Editor::' + title if title else 'null',
                    _title=title, _window_id=window, _position=[0, 0], _size=[800, 480], _window_state='',
                    _window_position=[200, 200], _window_size=[800, 480], _tab_id='', _flags=16 if parent == 4294967295 else 0,
                    _is_vertical_split=vertical, _split_ratio=ratio)

    def Rpc(method='editor.chrome', arguments=None):
        request = dict(request_id=len(records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='NativeDockAcceptance'))
        for attempt in range(30):
            try:
                pipe = open('\\\\.\\pipe\\' + session['session_id'], 'r+b', buffering=0)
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
                deadline = time.monotonic() + 20
                while len(data) < size:
                    available = wintypes.DWORD()
                    if not kernel32.PeekNamedPipe(msvcrt.get_osfhandle(pipe.fileno()), None, 0, None,
                                                  ctypes.byref(available), None):
                        raise RuntimeError('Editor pipe disconnected')
                    if not available.value:
                        if time.monotonic() >= deadline:
                            raise TimeoutError('Editor RPC response exceeded 20 seconds')
                        time.sleep(0.03)
                        continue
                    chunk = pipe.read(min(size - len(data), available.value))
                    if not chunk:
                        raise RuntimeError('Editor disconnected')
                    data += chunk
                return data
            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        records.append({'request': request, 'result': result})
        (output / 'rpc.json').write_text(json.dumps(records, indent=2))
        assert result['success'], result
        return result['data']

    def Case(name, detail):
        report['cases'].append(dict(name=name, status='PASS', detail=detail))
        Save()

    def Handles():
        handles = []
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
        def Visit(handle, _):
            pid = wintypes.DWORD()
            user32.GetWindowThreadProcessId(handle, ctypes.byref(pid))
            if pid.value == process.pid and user32.IsWindowVisible(handle):
                handles.append(handle)
            return True
        user32.EnumWindows(callback_type(Visit), 0)
        return handles

    def WindowRect(handle):
        rect = wintypes.RECT()
        assert user32.GetWindowRect(handle, ctypes.byref(rect))
        return [rect.left, rect.top, rect.right, rect.bottom]

    def Screen(handle, x, y):
        point = wintypes.POINT(round(x), round(y))
        assert user32.ClientToScreen(handle, ctypes.byref(point))
        return point.x, point.y

    def Front(handle):
        blocker = user32.GetForegroundWindow()
        if blocker and blocker not in Handles():
            minimized_blockers.setdefault(blocker, bool(user32.IsIconic(blocker)))
            user32.ShowWindowAsync(blocker, 6)
            user32.PostMessageW(blocker, 0x0112, 0xF020, 0)
            time.sleep(0.7)
        user32.ShowWindow(handle, 5)
        current_thread = ctypes.windll.kernel32.GetCurrentThreadId()
        target_thread = user32.GetWindowThreadProcessId(handle, None)
        foreground = user32.GetForegroundWindow()
        foreground_thread = user32.GetWindowThreadProcessId(foreground, None) if foreground else 0
        attached = []
        try:
            for thread in {target_thread, foreground_thread} - {0, current_thread}:
                if user32.AttachThreadInput(current_thread, thread, True):
                    attached.append(thread)
            user32.BringWindowToTop(handle)
            user32.SetActiveWindow(handle)
            user32.SetForegroundWindow(handle)
        finally:
            for thread in attached:
                user32.AttachThreadInput(current_thread, thread, False)
        time.sleep(0.4)
        for _ in range(3):
            if user32.GetForegroundWindow() == handle:
                break
            user32.keybd_event(0x12, 0, 0, 0)
            user32.keybd_event(0x12, 0, 2, 0)
            user32.SetForegroundWindow(handle)
            time.sleep(0.4)
        if user32.GetForegroundWindow() != handle:
            # A real click on this test host's inert lower margin handles foreground-lock restrictions.
            user32.SetWindowPos(handle, wintypes.HWND(-1), 0, 0, 0, 0, 0x0043)
            rect = WindowRect(handle)
            user32.SetCursorPos(rect[0] + 12, rect[3] - 14)
            time.sleep(0.2)
            user32.mouse_event(2, 0, 0, 0, 0)
            user32.mouse_event(4, 0, 0, 0, 0)
            time.sleep(0.4)
            user32.SetWindowPos(handle, wintypes.HWND(-2), 0, 0, 0, 0, 0x0003)
        assert user32.GetForegroundWindow() == handle, ('Native input requires foreground Editor', handle,
                                                       user32.GetForegroundWindow())

    def Capture(label, handle=None):
        from PIL import ImageGrab
        path = output / f'{label}.png'
        handle = handle or user32.GetForegroundWindow()
        if handle not in Handles():
            handle = main_handle
        ImageGrab.grab(bbox=tuple(WindowRect(handle)), all_screens=True).save(path)
        return str(path)

    def Topology(state):
        return sorted((n['id'], n['parent_id'], n['type'], n['native_handle'], tuple(n['tabs'])) for n in state['dock_nodes'])

    def Drag(start, end, during=None):
        nonlocal mouse_down
        assert user32.SetCursorPos(*map(round, start))
        time.sleep(0.3)
        user32.mouse_event(2, 0, 0, 0, 0)
        mouse_down = True
        time.sleep(0.3)
        try:
            # Let the title/grip receive its initial local move before crossing the panel boundary.
            user32.SetCursorPos(round(start[0] + 4), round(start[1] + 2))
            time.sleep(0.15)
            user32.SetCursorPos(round(start[0] + 12), round(start[1] + 3))
            time.sleep(0.2)
            for i in range(1, 13):
                point = [round(start[k] + (end[k] - start[k]) * i / 12) for k in (0, 1)]
                assert user32.SetCursorPos(*point)
                time.sleep(0.07)
            time.sleep(0.4)
            if during:
                during()
        finally:
            user32.mouse_event(4, 0, 0, 0, 0)
            mouse_down = False
        time.sleep(0.8)

    def Node(title):
        state = Rpc()
        candidates = [n for n in state['dock_nodes'] if n['title'] == title or title in n['tabs']]
        assert candidates, (title, state['dock_nodes'])
        return candidates[-1]

    def Grip(node, title=None):
        if node['tabs'] and title:
            state = Rpc()
            for widget in state['widgets']:
                if widget['name'] != 'DockTab' or widget.get('native_handle') != node['native_handle']:
                    continue
                if abs(widget['rect'][0] - node['rect'][0]) > 2 or abs(widget['rect'][1] - node['rect'][1]) > 2:
                    continue
                for element in widget['elements']:
                    if element.get('text') == title:
                        x, y, w, h = element['rect']
                        return Screen(int(node['native_handle']), x + w * 0.5, y + h * 0.5)
            raise AssertionError(('Visible source Tab label not found', title, node))
        x, y, _, _ = node['rect']
        return Screen(int(node['native_handle']), x + 12, y + 16)

    def Dock(title, target_title, area, label):
        source = Node(title)
        target = Node(target_title)
        host = int(source['native_handle'])
        Front(host)
        x, y, w, h = target['rect']
        fractions = {'center': (0.5, 0.5), 'left': (0.03, 0.5), 'right': (0.97, 0.5),
                     'top': (0.5, 0.03), 'bottom': (0.5, 0.97)}
        fx, fy = fractions[area]
        def Preview():
            state = Rpc()
            assert state['dock_drag_active'], (label, 'Dock gesture did not start')
            Capture(label + '_held', int(target['native_handle']))
        Drag(Grip(source, title), Screen(int(target['native_handle']), x + w * fx, y + h * fy), Preview)
        state = Rpc()
        assert not state['dock_drag_active']
        moved = Node(title)
        assert moved['native_handle'] == target['native_handle'], (label, moved, target)
        if area == 'center':
            assert title in moved['tabs'] and target_title in moved['tabs'], moved
        else:
            assert any(n['type'] == 0 and n['native_handle'] == moved['native_handle'] for n in state['dock_nodes'])
        Front(int(moved['native_handle']))
        Case(label, {'source': source, 'target': target, 'result': moved, 'screenshot': Capture(label)})

    def Detach(title, label):
        source = Node(title)
        Front(int(source['native_handle']))
        # Main and test hosts are kept left of x=1300. Release on the visible desktop to their right.
        Drag(Grip(source, title), (user32.GetSystemMetrics(0) - 60, 180), lambda: Capture(label + '_held'))
        moved = Node(title)
        assert moved['native_handle'] != source['native_handle'], (label, source, moved)
        handle = int(moved['native_handle'])
        assert user32.IsWindow(handle)
        assert user32.SetWindowPos(handle, None, 1050, 650, 650, 420, 0x0040)
        time.sleep(0.8)
        Case(label, {'before': source, 'after': Node(title), 'screenshot': Capture(label)})
        return handle

    try:
        # Start in one host; create every external host through real Dock input (not mutation RPCs).
        fixture = {'_node_data': [FixtureNode(1005, 4294967295, 0, vertical=False, ratio=0.5),
                   FixtureNode(1007, 1005, 1), FixtureNode(1000, 1007, 2, 'SceneView'),
                   FixtureNode(1008, 1007, 2, 'PlaceActor'),
                   FixtureNode(1006, 1005, 0, ratio=0.7), FixtureNode(1001, 1006, 0),
                   FixtureNode(1002, 1001, 2, 'OutputWindow'),
                   FixtureNode(1003, 1001, 2, 'ObjectDetail'), FixtureNode(1004, 1006, 2, 'AssetBrowser')]}
        fixture['_node_data'][1]['_tab_id'] = '0'
        fixture['_node_data'][6]['_title'] = 'Output'
        if args.restore_fixture:
            fixture = json.loads(args.restore_fixture.read_text(encoding='utf-8-sig'))
        (output / 'fixture.json').write_text(json.dumps(fixture, indent=2))
        (profile / 'dock_layout.json').write_text(json.dumps(fixture))
        config_path = profile / 'EditorConfig.json'
        config = json.loads((repo / 'Editor/EditorConfig.json').read_text(encoding='utf-8-sig'))
        config['_scene_path'] = 'project://scene/empty.almap'
        config['_window_size'] = [1000, 720]
        config_path.write_text(json.dumps(config))
        if args.render_mode != 'current':
            engine_config = json.loads((repo / 'Editor/EngineConfig.json').read_text(encoding='utf-8-sig'))
            engine_config['isMultiThreadRender'] = args.render_mode == 'multi'
            (profile / 'EngineConfig.json').write_text(json.dumps(engine_config))
        report['render_mode'] = args.render_mode
        stdout = open(output / 'editor.stdout.log', 'w')
        stderr = open(output / 'editor.stderr.log', 'w')
        process = subprocess.Popen([str(args.editor.resolve()), str(project), '--editor-user-dir', str(profile)], cwd=profile, stdout=stdout, stderr=stderr)
        for _ in range(180):
            assert process.poll() is None, 'Editor exited during startup'
            if session_path.exists():
                session = json.loads(session_path.read_text())
                if session['pid'] == process.pid:
                    break
            time.sleep(1)
        else:
            raise TimeoutError('Editor automation startup')
        if args.debug_monitor:
            subprocess.Popen([str(args.debug_monitor), str(process.pid), str(output / 'native_stack.log')])
        time.sleep(3)
        state = Rpc()
        main_handle = int(Node('SceneView')['native_handle'])
        if args.modal_loop_only:
            class GuiThreadInfo(ctypes.Structure):
                _fields_ = [('size', wintypes.DWORD), ('flags', wintypes.DWORD),
                            ('active', wintypes.HWND), ('focus', wintypes.HWND), ('capture', wintypes.HWND),
                            ('menu', wintypes.HWND), ('move_size', wintypes.HWND), ('caret', wintypes.HWND),
                            ('caret_rect', wintypes.RECT)]

            def CheckModal(handle, resize, label):
                nonlocal mouse_down
                Front(handle)
                before = WindowRect(handle)
                if resize:
                    start = (before[2] - 2, before[3] - 2)
                else:
                    start = None
                    for y in range(before[1] + 6, before[1] + 65, 4):
                        for x in range(before[0] + 70, before[2] - 100, 20):
                            if user32.SendMessageW(handle, 0x0084, 0, (y & 65535) << 16 | (x & 65535)) == 2:
                                start = (x, y)
                                break
                        if start:
                            break
                    assert start, ('No native caption', before)
                user32.SetCursorPos(*start)
                time.sleep(0.2)
                user32.mouse_event(2, 0, 0, 0, 0)
                mouse_down = True
                try:
                    time.sleep(0.2)
                    user32.SetCursorPos(start[0] + 60, start[1] + 40)
                    time.sleep(0.4)
                    info = GuiThreadInfo()
                    info.size = ctypes.sizeof(info)
                    thread = user32.GetWindowThreadProcessId(handle, None)
                    assert user32.GetGUIThreadInfo(thread, ctypes.byref(info))
                    assert info.flags & 2 and info.move_size == handle, ('Not in native move/size loop', info.flags)
                    frames = []
                    for _ in range(3):
                        frames.append(Rpc('editor.get_scene_camera')['frame'])
                        time.sleep(0.3)
                    assert all(b > a for a, b in zip(frames, frames[1:])), frames
                    assert WindowRect(handle) != before, (before, WindowRect(handle))
                    Case(label, {'frames_while_held': frames, 'before': before, 'held': WindowRect(handle),
                                 'native_modal_flags': info.flags, 'screenshot': Capture(label, handle)})
                finally:
                    user32.mouse_event(4, 0, 0, 0, 0)
                    mouse_down = False
                time.sleep(0.5)
                assert Rpc('editor.get_scene_camera')['frame'] > frames[-1]

            for index in range(2):
                CheckModal(main_handle, False, 'main_move_' + str(index))
            CheckModal(main_handle, True, 'main_resize')
            external = Detach('AssetBrowser', 'modal_detach')
            CheckModal(external, False, 'floating_move')
            CheckModal(external, True, 'floating_resize')
            user32.PostMessageW(external, 0x0010, 0, 0)
            time.sleep(0.8)
            assert not user32.IsWindow(external)
            assert Rpc('editor.get_scene_camera')['frame'] > 0
            report['status'] = 'PASS'
            return
        if args.toolbar_focus_only:
            from PIL import ImageGrab
            report['mode'] = 'toolbar_focus'
            Front(main_handle)
            def MaxButton():
                return next(e for w in Rpc()['widgets'] for e in w['elements']
                            if e['name'] == 'ToolbarWindow17')
            def ClickMax():
                rect = MaxButton()['rect']
                assert user32.SetCursorPos(*Screen(main_handle, rect[0] + rect[2] / 2, rect[1] + rect[3] / 2))
                time.sleep(0.2)
                zoomed = bool(user32.IsZoomed(main_handle))
                user32.mouse_event(2, 0, 0, 0, 0)
                time.sleep(0.15)
                user32.mouse_event(4, 0, 0, 0, 0)
                time.sleep(0.8)
                assert bool(user32.IsZoomed(main_handle)) != zoomed
                user32.SetCursorPos(*Screen(main_handle, 400, 20))
                time.sleep(0.2)
                user32.SetCursorPos(*Screen(main_handle, 400, 500))
                time.sleep(0.4)
            def RingPixels(preset, label):
                button = MaxButton()
                assert button['focused'] and not button['pressed'], button
                pointer = wintypes.POINT()
                user32.GetCursorPos(ctypes.byref(pointer))
                user32.ScreenToClient(main_handle, ctypes.byref(pointer))
                bx, by, bw, bh = button['rect']
                assert not (bx <= pointer.x < bx + bw and by <= pointer.y < by + bh), (button, pointer.x, pointer.y)
                x, y, w, h = button['rect']
                left, top = Screen(main_handle, x - 4, y - 4)
                image = ImageGrab.grab(bbox=(left, top, left + round(w) + 8, top + round(h) + 8)).convert('RGB')
                image.save(output / (label + '.png'))
                count = 0
                for py in range(image.height):
                    for px in range(image.width):
                        if 4 <= px < 4 + round(w) and 4 <= py < 4 + round(h):
                            continue
                        r, g, b = image.getpixel((px, py))
                        accent = r < 140 and g > 140 and b > 140 if preset == 'Dark' else r > 150 and g < 130 and b < 110
                        count += int(accent)
                return count
            for preset in ['Dark', 'Light']:
                Rpc('editor.theme', {'preset': preset})
                time.sleep(1)
                ClickMax()
                mouse_pixels = RingPixels(preset, preset + '_mouse')
                assert mouse_pixels <= 4, (preset, mouse_pixels)
                time.sleep(1)
                assert RingPixels(preset, preset + '_mouse_settled') <= 4
                Case(preset + '_mouse_focus_hidden', {'accent_border_pixels': mouse_pixels, 'focus_retained': True})
                user32.keybd_event(0x75, 0, 0, 0)
                user32.keybd_event(0x75, 0, 2, 0)
                time.sleep(0.5)
                keyboard_pixels = RingPixels(preset, preset + '_keyboard')
                assert keyboard_pixels > mouse_pixels + 20, (preset, mouse_pixels, keyboard_pixels)
                Case(preset + '_keyboard_focus_visible', {'accent_border_pixels': keyboard_pixels})
                ClickMax()
                assert RingPixels(preset, preset + '_mouse_again') <= 4
                Case(preset + '_mouse_clears_keyboard_ring', {'focus_retained': True})
            report['status'] = 'PASS'
            return
        if args.restore_fixture:
            assert len({n['native_handle'] for n in state['dock_nodes']}) > 1, state
            assert not state['dock_drag_active']
            Front(main_handle)
            Case('restore_native_layout', {'nodes': state['dock_nodes'], 'screenshot': Capture('restored')})
            report['status'] = 'PASS'
            return
        assert user32.SetWindowPos(main_handle, None, 30, 30, 1000, 720, 0x0040)
        time.sleep(1)
        external = Detach('Output', 'initial_output_to_native')
        assert user32.SetWindowPos(external, None, 1050, 80, 1100, 480, 0x0040)
        time.sleep(1)
        Dock('ObjectDetail', 'Output', 'right', 'main_to_external_split')
        browser = Detach('AssetBrowser', 'initial_browser_to_native')
        if not args.quick_center:
            user32.SetWindowPos(external, None, 150, 160, 1100, 480, 0x0040)
            time.sleep(1)
            Front(external)
            state = Rpc()
            widget = next(w for w in state['widgets'] if w['name'] == 'Output_content')
            split = next(e for e in widget['elements'] if 'split_ratio' in e)
            x, y, w, h = split['rect']
            ratio = split['split_ratio']
            horizontal = split['split_horizontal']
            start = Screen(external, x + w * ratio if horizontal else x + w * 0.5,
                           y + h * 0.5 if horizontal else y + h * ratio)
            topology = Topology(state)
            def ContentHeld(label="content_split_held"):
                live = Rpc()
                assert not live['dock_drag_active'], 'Content SplitView started docking'
                assert Topology(live) == topology
                Capture(label)
            Drag(start, (start[0] + (45 if horizontal else 0), start[1] + (0 if horizontal else -45)), ContentHeld)
            after = Rpc()
            changed = next(e for w in after['widgets'] if w['name'] == 'Output_content'
                           for e in w['elements'] if 'split_ratio' in e)
            assert abs(changed['split_ratio'] - ratio) > 0.02, (split, changed)
            assert Topology(after) == topology
            Case('content_split_no_docking', {'before': ratio, 'after': changed['split_ratio']})

            # The screenshot's column divider is another client-owned drag, independent of SplitView.
            from PIL import ImageChops, ImageGrab, ImageStat
            table = next(e for w in after['widgets'] if w['name'] == 'Output_content'
                         for e in w['elements'] if e['name'] == 'UITableElement')
            tx, ty, tw, th = table['rect']
            def HeaderCrop(shift):
                left, top = Screen(external, tx + 92 + shift, ty + 3)
                return ImageGrab.grab(bbox=(left, top, left + 60, top + 16), all_screens=True).convert('RGB')
            baseline_header = HeaderCrop(0)
            baseline_header.save(output / 'table_header_before.png')
            column_start = Screen(external, tx + 88, ty + 12)
            Drag(column_start, (column_start[0] + 32, column_start[1]), lambda: ContentHeld("table_column_held"))
            user32.SetCursorPos(*Screen(external, tx + 20, ty + 80))
            time.sleep(0.4)
            shifted_header = HeaderCrop(32)
            unshifted_header = HeaderCrop(0)
            shifted_header.save(output / 'table_header_after.png')
            aligned_error = sum(ImageStat.Stat(ImageChops.difference(baseline_header, shifted_header)).mean) / 3
            unaligned_error = sum(ImageStat.Stat(ImageChops.difference(baseline_header, unshifted_header)).mean) / 3
            assert aligned_error < unaligned_error and aligned_error < 5, (aligned_error, unaligned_error)
            assert Topology(Rpc()) == topology and not Rpc()['dock_drag_active']
            Case('table_column_no_docking', {'column_delta': 32, 'aligned_pixel_error': aligned_error,
                                             'unshifted_pixel_error': unaligned_error})

            split_node = next(n for n in after['dock_nodes'] if n['type'] == 0 and int(n['native_handle']) == external)
            x, y, w, h = split_node['rect']
            start = Screen(external, x + w * split_node['split_ratio'], y + h * 0.5)
            Drag(start, (start[0] + 50, start[1]), lambda: ContentHeld("dock_split_held"))
            after = Rpc()
            changed = next(n for n in after['dock_nodes'] if n['id'] == split_node['id'])
            assert abs(changed['split_ratio'] - split_node['split_ratio']) > 0.02
            Case('dock_split_no_docking', {'before': split_node['split_ratio'], 'after': changed['split_ratio']})

            source = Node('Output')
            x, y, w, h = source['drag_rect']
            start = Screen(external, x + w * 0.5, y + h * 0.5)
            before = WindowRect(external)
            Drag(start, (start[0] + 40, start[1] + 30))
            after = WindowRect(external)
            assert after[0] - before[0] == 40 and after[1] - before[1] == 30, (before, after)
            assert not Rpc()['dock_drag_active']
            Case('native_move_no_docking', {'before': before, 'after': after})

            for name, point, delta in [('right', (0.999, 0.5), (35, 0)), ('bottom', (0.5, 0.999), (0, 30)),
                                       ('left', (0.001, 0.5), (-25, 0)), ('top', (0.5, 0.001), (0, -25)),
                                       ('top_left', (0.001, 0.001), (-20, -20)),
                                       ('top_right', (0.999, 0.001), (20, -20)),
                                       ('bottom_left', (0.001, 0.999), (-20, 20)),
                                       ('bottom_right', (0.999, 0.999), (20, 20))]:
                if args.quick_center:
                    continue
                before = WindowRect(external)
                start = tuple(min(before[k + 2] - 1, max(before[k], round(before[k] + (before[k + 2] - before[k]) * point[k]))) for k in (0, 1))
                Drag(start, (start[0] + delta[0], start[1] + delta[1]))
                after = WindowRect(external)
                assert before != after and not Rpc()['dock_drag_active'], (name, before, after)
                size_delta = [(after[k + 2] - after[k]) - (before[k + 2] - before[k]) for k in (0, 1)]
                assert size_delta == [abs(delta[0]), abs(delta[1])], (name, before, after, size_delta)
                Case('native_resize_' + name, {'before': before, 'after': after})

        source = Node('Output')
        Front(int(source['native_handle']))
        topology = Topology(Rpc())
        start = Grip(source)
        Drag(start, (start[0] + 45, start[1]), lambda: Capture('cancel_held'))
        assert Topology(Rpc()) == topology and not Rpc()['dock_drag_active']
        Case('cancel_on_source_title', {'screenshot': Capture('cancel')})
        user32.SetWindowPos(external, None, 1050, 80, 1100, 480, 0x0040)
        time.sleep(1)
        Dock('AssetBrowser', 'Output', 'center', 'external_center_tab')
        Detach('AssetBrowser', 'tab_extract_to_native')
        for area in ['left', 'right', 'top', 'bottom']:
            Dock('AssetBrowser', 'ObjectDetail', area, 'external_edge_' + area)
            Detach('AssetBrowser', 'external_redetach_' + area)
        Dock('AssetBrowser', 'SceneView', 'center', 'external_to_main')
        Detach('AssetBrowser', 'main_to_native')
        close_handle = int(Node('AssetBrowser')['native_handle'])
        user32.PostMessageW(close_handle, 0x0010, 0, 0)
        time.sleep(2)
        assert not user32.IsWindow(close_handle) and process.poll() is None
        assert not Rpc()['dock_drag_active']
        Case('native_close', {'closed_handle': close_handle, 'editor_alive': True})
        report['status'] = 'PASS'
    except Exception:
        report['status'] = 'FAIL'
        report['error'] = traceback.format_exc()
        try:
            report['failure_screenshot'] = Capture('failure')
        except Exception:
            pass
        raise
    finally:
        if mouse_down:
            user32.mouse_event(4, 0, 0, 0, 0)
        if process is not None and process.poll() is None:
            if main_handle:
                user32.PostMessageW(main_handle, 0x0010, 0, 0)
            try:
                process.wait(timeout=20)
            except subprocess.TimeoutExpired:
                process.terminate()
                process.wait(timeout=10)
                report['forced_test_process_stop'] = True
        if process is not None:
            report['editor_exit_code'] = process.poll()
        saved_layout = profile / 'dock_layout.json'
        if saved_layout.exists():
            (output / 'dock_layout.saved.json').write_bytes(saved_layout.read_bytes())
        log = profile / 'FileAppender_log.txt'
        if log.exists():
            runtime_log = log.read_bytes()
            (output / 'engine.log').write_bytes(runtime_log)
            if args.render_mode == 'single' and b'Exit RenderThread' in runtime_log:
                report['status'] = 'FAIL'
                report['render_mode_mismatch'] = True
            if b'ASSERT FAILED' in runtime_log:
                report['status'] = 'FAIL'
                report['runtime_assertion'] = True
        restoration = {}
        for path, blob in originals.items():
            if path in (session_path, project, project.parent / 'Assets/scene/empty.almap') and (path.read_bytes() if path.exists() else None) != blob:
                if blob is None:
                    path.unlink(missing_ok=True)
                else:
                    path.write_bytes(blob)
            restoration[str(path)] = Hash(path.read_bytes() if path.exists() else None) == Hash(blob)
        report['restoration'] = restoration
        user32.SetCursorPos(previous_cursor.x, previous_cursor.y)
        for blocker, was_minimized in minimized_blockers.items():
            if not was_minimized and user32.IsWindow(blocker):
                user32.ShowWindowAsync(blocker, 9)
        if previous_foreground:
            if not previous_minimized:
                user32.ShowWindow(previous_foreground, 9)
            user32.SetForegroundWindow(previous_foreground)
        if report['status'] == 'PASS' and report.get('editor_exit_code') != 0:
            report['status'] = 'FAIL'
            report['error'] = 'Editor did not exit cleanly: ' + str(report.get('editor_exit_code'))
        Save()
        assert all(restoration.values()), restoration
        assert report['status'] == 'PASS', report.get('error', report)
    print(json.dumps({'status': report['status'], 'cases': len(report['cases']), 'output': str(output)}))


if __name__ == '__main__':
    Main()
