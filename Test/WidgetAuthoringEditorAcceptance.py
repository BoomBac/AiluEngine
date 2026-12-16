"""M3 Widget authoring acceptance against an explicitly supplied, already running Editor.

Run under the task's Desktop wrapper. This script never starts or stops Editor and never writes the asset database.
--fixture-assets points to the WidgetAuthoringSmoke project's Assets/Widgets directory.
After restarting that project, --verify-report <first-run/result.json> checks saved URI/GUID identities without authoring.
"""
import argparse
import copy
import ctypes
from ctypes import wintypes
import hashlib
import json
import msvcrt
from pathlib import Path
import struct
import time
import traceback


def SaveJson(path, value):
    path.write_text(json.dumps(value, indent=2, ensure_ascii=False), encoding='utf-8')


def Fingerprint(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None


class RpcClient:
    def __init__(self, session, output, caller='M3WidgetAuthoringAcceptance', history_limit=None):
        if history_limit is not None and history_limit < 1:
            raise ValueError('history_limit must be positive')
        self.session = session
        self.output = output
        self.records = []
        self.history_limit = history_limit
        self.request_id = 0
        self.caller = caller
        self.kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
        self.kernel32.PeekNamedPipe.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                                               ctypes.c_void_p, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
        self.kernel32.PeekNamedPipe.restype = wintypes.BOOL

    def Call(self, method, arguments=None, expect_success=True):
        self.request_id += 1
        request = dict(request_id=self.request_id, method=method, arguments=arguments or {},
                       context=dict(caller=self.caller))
        record = dict(request=request)
        self.records.append(record)
        if self.history_limit is not None and len(self.records) > self.history_limit:
            del self.records[:-self.history_limit]
        SaveJson(self.output / 'rpc.json', self.records)
        try:
            deadline = time.monotonic() + 30.0
            while True:
                try:
                    pipe = open(self.session['pipe_name'], 'r+b', buffering=0)
                    break
                except OSError:
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(0.1)
            with pipe:
                payload = json.dumps(request).encode('utf-8')
                pipe.write(struct.pack('<I', len(payload)) + payload)
                handle = wintypes.HANDLE(msvcrt.get_osfhandle(pipe.fileno()))

                def Read(size):
                    blob = bytearray()
                    while len(blob) < size:
                        available = wintypes.DWORD()
                        if not self.kernel32.PeekNamedPipe(handle, None, 0, None, ctypes.byref(available), None):
                            raise ctypes.WinError(ctypes.get_last_error())
                        if available.value:
                            part = pipe.read(min(size - len(blob), available.value))
                            if not part:
                                raise RuntimeError('Automation pipe disconnected')
                            blob.extend(part)
                        elif time.monotonic() >= deadline:
                            raise TimeoutError(f'RPC timed out after send; write is not retried: {method}')
                        else:
                            time.sleep(0.01)
                    return bytes(blob)

                length = struct.unpack('<I', Read(4))[0]
                assert 0 < length <= 64 * 1024 * 1024, length
                result = json.loads(Read(length))
            record['result'] = result
            if expect_success:
                assert result.get('success'), result
                return result['data']
            assert not result.get('success'), result
            return result
        except Exception as error:
            record['exception'] = repr(error)
            raise
        finally:
            SaveJson(self.output / 'rpc.json', self.records)


class NativeInput:
    class Mouse(ctypes.Structure):
        _fields_ = [('dx', wintypes.LONG), ('dy', wintypes.LONG), ('mouseData', wintypes.DWORD),
                    ('dwFlags', wintypes.DWORD), ('time', wintypes.DWORD), ('dwExtraInfo', ctypes.c_size_t)]

    class Keyboard(ctypes.Structure):
        _fields_ = [('wVk', wintypes.WORD), ('wScan', wintypes.WORD), ('dwFlags', wintypes.DWORD),
                    ('time', wintypes.DWORD), ('dwExtraInfo', ctypes.c_size_t)]

    class Hardware(ctypes.Structure):
        _fields_ = [('uMsg', wintypes.DWORD), ('wParamL', wintypes.WORD), ('wParamH', wintypes.WORD)]

    def __init__(self, pid, report):
        class Payload(ctypes.Union):
            _fields_ = [('mi', self.Mouse), ('ki', self.Keyboard), ('hi', self.Hardware)]

        class Input(ctypes.Structure):
            _fields_ = [('type', wintypes.DWORD), ('payload', Payload)]

        self.Input = Input
        self.pid = pid
        self.report = report
        self.user32 = ctypes.WinDLL('user32', use_last_error=True)
        self.user32.GetForegroundWindow.restype = wintypes.HWND
        self.user32.SetForegroundWindow.argtypes = [wintypes.HWND]
        self.user32.AttachThreadInput.argtypes = [wintypes.DWORD, wintypes.DWORD, wintypes.BOOL]
        self.user32.AttachThreadInput.restype = wintypes.BOOL
        self.user32.BringWindowToTop.argtypes = [wintypes.HWND]
        self.user32.SetFocus.argtypes = [wintypes.HWND]
        self.user32.SetFocus.restype = wintypes.HWND
        self.user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        self.user32.ClientToScreen.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.POINT)]
        self.user32.GetClientRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
        self.user32.GetDpiForWindow.argtypes = [wintypes.HWND]
        self.user32.GetDpiForWindow.restype = wintypes.UINT
        self.user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
        self.user32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
        self.user32.IsIconic.argtypes = [wintypes.HWND]
        self.user32.IsWindowVisible.argtypes = [wintypes.HWND]
        self.user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                             ctypes.c_int, ctypes.c_int, wintypes.UINT]
        self.user32.WindowFromPoint.argtypes = [wintypes.POINT]
        self.user32.WindowFromPoint.restype = wintypes.HWND
        self.user32.SendInput.argtypes = [wintypes.UINT, ctypes.POINTER(Input), ctypes.c_int]
        self.user32.SendInput.restype = wintypes.UINT
        self.original_foreground = self.user32.GetForegroundWindow()
        self.original_cursor = wintypes.POINT()
        assert self.user32.GetCursorPos(ctypes.byref(self.original_cursor))
        handles = []
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        def Find(handle, _):
            owner = wintypes.DWORD()
            self.user32.GetWindowThreadProcessId(handle, ctypes.byref(owner))
            rect = wintypes.RECT()
            self.user32.GetClientRect(handle, ctypes.byref(rect))
            if owner.value == pid and rect.right >= 400 and rect.bottom >= 300:
                handles.append((rect.right * rect.bottom, handle))
            return True

        self.user32.EnumWindows(callback_type(Find), 0)
        assert handles, 'No matching Editor native host window'
        self.handle = max(handles)[1]
        self.original_rect = wintypes.RECT()
        assert self.user32.GetWindowRect(self.handle, ctypes.byref(self.original_rect))
        self.was_iconic = bool(self.user32.IsIconic(self.handle))
        self.was_visible = bool(self.user32.IsWindowVisible(self.handle))
        self.report['native_input'] = dict(api='SendInput', pid=pid, handle=int(self.handle), dpi=self.user32.GetDpiForWindow(self.handle), trace=[])

    def Foreground(self, resize=True):
        self.user32.ShowWindow(self.handle, 9)
        if resize:
            work = wintypes.RECT()
            assert self.user32.SystemParametersInfoW(0x30, 0, ctypes.byref(work), 0)
            width, height = min(1600, work.right - work.left), min(1000, work.bottom - work.top)
            assert width >= 800 and height >= 600, 'Native desktop is unavailable or too small'
            self.user32.SetWindowPos(self.handle, None, work.left, work.top, width, height, 0x0040)
        for _ in range(6):
            self.user32.SetForegroundWindow(self.handle)
            time.sleep(0.25)
            if self.user32.GetForegroundWindow() == self.handle:
                break
        if self.user32.GetForegroundWindow() != self.handle:
            current_thread = ctypes.WinDLL('kernel32', use_last_error=True).GetCurrentThreadId()
            foreground_thread = self.user32.GetWindowThreadProcessId(self.user32.GetForegroundWindow(), None)
            target_thread = self.user32.GetWindowThreadProcessId(self.handle, None)
            attached_threads = []
            try:
                for thread in dict.fromkeys((foreground_thread, target_thread)):
                    if thread and thread != current_thread and self.user32.AttachThreadInput(current_thread, thread, True):
                        attached_threads.append(thread)
                self.report['native_input']['foreground_queue_attached'] = attached_threads
                self.user32.BringWindowToTop(self.handle)
                self.user32.SetForegroundWindow(self.handle)
                self.user32.SetFocus(self.handle)
                time.sleep(0.25)
            finally:
                for thread in reversed(attached_threads):
                    assert self.user32.AttachThreadInput(current_thread, thread, False), 'Failed to detach foreground input queue'
        self.RequireForeground()

    def RequireForeground(self):
        assert self.user32.GetForegroundWindow() == self.handle, 'Native Editor foreground activation failed'

    def Send(self, inputs):
        self.RequireForeground()
        batch = (self.Input * len(inputs))(*inputs)
        assert self.user32.SendInput(len(batch), batch, ctypes.sizeof(self.Input)) == len(batch), 'SendInput was rejected'

    def Move(self, rect):
        self.RequireForeground()
        x, y = int(rect[0] + rect[2] * 0.5), int(rect[1] + rect[3] * 0.5)
        client = wintypes.RECT()
        assert self.user32.GetClientRect(self.handle, ctypes.byref(client))
        assert 0 <= x < client.right and 0 <= y < client.bottom, ('Target lies outside native client', rect, client.right, client.bottom)
        point = wintypes.POINT(x, y)
        assert self.user32.ClientToScreen(self.handle, ctypes.byref(point))
        assert self.user32.SetCursorPos(point.x, point.y)
        actual = wintypes.POINT()
        assert self.user32.GetCursorPos(ctypes.byref(actual))
        assert abs(actual.x - point.x) <= 1 and abs(actual.y - point.y) <= 1, 'Cursor movement was rejected'
        hit = self.user32.WindowFromPoint(point)
        owner = wintypes.DWORD()
        self.user32.GetWindowThreadProcessId(hit, ctypes.byref(owner))
        assert owner.value == self.pid, ('Native input target is occluded', owner.value, self.pid)
        self.report['native_input']['trace'].append(dict(action='move', rect=rect, screen=[actual.x, actual.y]))
        time.sleep(0.2)

    def Click(self, rect, right=False):
        self.Move(rect)
        down, up = (0x0008, 0x0010) if right else (0x0002, 0x0004)
        for flags in (down, up):
            event = self.Input()
            event.type = 0
            event.payload.mi.dwFlags = flags
            self.Send([event])
            time.sleep(0.07)
        self.report['native_input']['trace'].append(dict(action='right_click' if right else 'click', rect=rect))
        time.sleep(0.25)

    def Key(self, key, up=False):
        event = self.Input()
        event.type = 1
        event.payload.ki.wVk = key
        event.payload.ki.dwFlags = 0x0002 if up else 0
        self.Send([event])
        time.sleep(0.08)

    def Wheel(self, rect, delta):
        self.Move(rect)
        event = self.Input()
        event.type = 0
        event.payload.mi.dwFlags = 0x0800
        event.payload.mi.mouseData = delta & 0xffffffff
        self.Send([event])
        self.report['native_input']['trace'].append(dict(action='wheel', rect=rect, delta=delta))
        time.sleep(0.3)

    def TypeText(self, rect, value):
        self.Click(rect)
        self.Key(0x11)
        try:
            self.Key(ord('A'))
            self.Key(ord('A'), True)
        finally:
            self.Key(0x11, True)
        for code_unit in struct.unpack('<' + 'H' * (len(value.encode('utf-16-le')) // 2), value.encode('utf-16-le')):
            for flags in (0x0004, 0x0006):
                event = self.Input()
                event.type = 1
                event.payload.ki.wScan = code_unit
                event.payload.ki.dwFlags = flags
                self.Send([event])
        time.sleep(0.3)

    def Restore(self):
        rect = self.original_rect
        self.user32.SetWindowPos(self.handle, None, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, 0x0014)
        if self.was_iconic:
            self.user32.ShowWindow(self.handle, 6)
        elif not self.was_visible:
            self.user32.ShowWindow(self.handle, 0)
        self.user32.SetCursorPos(self.original_cursor.x, self.original_cursor.y)
        if self.original_foreground:
            self.user32.SetForegroundWindow(self.original_foreground)


def AllElements(geometry, popup_only=False):
    return [element for widget in geometry['widgets'] if not popup_only or widget['name'].startswith('PopupWidget')
            for element in widget['elements'] if element['rect'][2] > 0 and element['rect'][3] > 0]


def WaitText(rpc, text, popup_only=False):
    for _ in range(30):
        geometry = rpc.Call('editor.chrome')
        matches = [element for element in AllElements(geometry, popup_only) if element.get('text') == text]
        if matches:
            return matches[-1]
        time.sleep(0.1)
    raise AssertionError(f'Arranged text not found: {text}')


def Capture(rpc, output, label):
    directory = output / label
    directory.mkdir()
    rpc.Call('render.capture_window', dict(output_directory=str(directory)))
    for _ in range(150):
        status = rpc.Call('render.capture_status')
        if status['state'] == 'completed':
            paths = list(directory.rglob('*.png'))
            assert paths, ('Capture completed without a PNG', status)
            from PIL import Image
            with Image.open(paths[0]) as image:
                image.load()
                assert image.width > 400 and image.height > 300 and image.convert('RGB').getbbox(), 'Empty screenshot'
                return dict(path=str(paths[0]), size=list(image.size), sha256=Fingerprint(paths[0]))
        assert status['state'] not in ('failed', 'cancelled'), status
        time.sleep(0.1)
    raise TimeoutError(f'Capture did not finish: {label}')


def InspectIdentity(rpc, uri, guid):
    by_path = rpc.Call('asset.inspect', dict(asset_path=uri))
    by_guid = rpc.Call('asset.inspect', dict(asset_guid=guid))
    assert by_path['asset_guid'] == by_guid['asset_guid'] == guid, (by_path, by_guid)
    assert by_path['path'] == by_guid['path'] == uri and by_path['type'].endswith('WidgetAsset'), (by_path, by_guid)
    return dict(asset_path=uri, asset_guid=guid, type=by_path['type'])


def BadButtonSlot(body):
    broken = copy.deepcopy(body)

    def Visit(node, path):
        if isinstance(node, dict):
            if str(node.get('_type_name', '')).endswith('::Button'):
                for index, child in enumerate(node.get('_children', [])):
                    slot = child.get('_slot_obj', {}) if isinstance(child, dict) else {}
                    if str(slot.get('_type_name', '')).endswith('::LinearSlot'):
                        slot['_type_name'] = 'Ailu::UI::CanvasSlot'
                        return f'{path}._children[{index}]._slot_obj'
            for key, value in node.items():
                found = Visit(value, f'{path}.{key}' if path else key)
                if found:
                    return found
        elif isinstance(node, list):
            for index, value in enumerate(node):
                found = Visit(value, f'{path}[{index}]')
                if found:
                    return found
        return None

    control_path = Visit(broken, '')
    assert control_path, 'CPU fixture has no Button child with LinearSlot'
    return broken, control_path


def GuiCreate(rpc, native, output, preset, name):
    theme = rpc.Call('editor.theme', dict(preset=preset))
    assert theme['preset'] == preset, theme
    rpc.Call('editor.activate_panel', dict(type_name='Ailu::Editor::AssetBrowser'))
    time.sleep(0.4)
    native.Click(WaitText(rpc, 'ProjAssets')['rect'])
    geometry = rpc.Call('editor.chrome')
    parts = [widget for widget in geometry['widgets'] if widget['name'] in ('AssetBrowser_content', 'AssetBrowser_title')]
    assert parts, 'AssetBrowser arranged geometry is unavailable'
    elements = [element for part in parts for element in part['elements']]
    footer = next(element for element in elements if element['name'] == 'AssetBrowserItemCount')
    scrolls = [element for element in elements if element['name'].startswith('ScrollView') and
               element['rect'][0] <= footer['rect'][0] <= element['rect'][0] + element['rect'][2] and element['rect'][3] > 40]
    assert scrolls, 'AssetBrowser content ScrollView geometry unavailable'
    scroll = max(scrolls, key=lambda element: element['rect'][2] * element['rect'][3])['rect']
    bottom = min(scroll[1] + scroll[3], footer['rect'][1])
    point = None
    occupied = [element['rect'] for element in elements if 20 <= element['rect'][2] <= 130 and 20 <= element['rect'][3] <= 100
                and element['rect'][1] >= scroll[1]]
    for y_ratio in (0.9, 0.75, 0.6):
        for x_ratio in (0.9, 0.75, 0.6):
            x, y = scroll[0] + scroll[2] * x_ratio, scroll[1] + (bottom - scroll[1]) * y_ratio
            if not any(x0 <= x <= x0 + width and y0 <= y <= y0 + height for x0, y0, width, height in occupied):
                point = [x, y, 1, 1]
                break
        if point:
            break
    assert point, 'No blank AssetBrowser content location found'
    native.Click(point, right=True)
    create = WaitText(rpc, 'Create', popup_only=True)
    native.Move(create['rect'])
    target = None
    for _ in range(5):
        geometry = rpc.Call('editor.chrome')
        menu = next(widget for widget in geometry['widgets']
                    if widget['name'].startswith('PopupWidget') and any(element.get('text') == 'New Widget Asset' for element in widget['elements']))
        candidate = next(element['rect'] for element in menu['elements'] if element.get('text') == 'New Widget Asset')
        viewport = menu['rect']
        if viewport[1] + 2 <= candidate[1] and candidate[1] + candidate[3] <= viewport[1] + viewport[3] - 2:
            target = candidate
            break
        native.Wheel(viewport, -360)
    assert target, 'Widget menu entry could not be scrolled into the visible popup'
    Capture(rpc, output, f'gui-{preset.lower()}-create-menu')
    native.Click(target)
    popup = None
    for _ in range(30):
        popup = next((widget for widget in rpc.Call('editor.chrome')['widgets']
                      if any(element['name'] == 'EditorTextPrompt' for element in widget['elements'])), None)
        if popup:
            break
        time.sleep(0.1)
    if popup is None:
        Capture(rpc, output, f'gui-{preset.lower()}-missing-dialog')
        raise AssertionError('New Widget Asset native click did not open its text prompt')
    field = next(element for element in popup['elements'] if 'input_text' in element)
    native.TypeText(field['rect'], name)
    typed = [element for element in AllElements(rpc.Call('editor.chrome'), True) if element.get('input_text') == name]
    assert typed, 'Native keyboard input did not reach the Widget name field'
    before = Capture(rpc, output, f'gui-{preset.lower()}-create-dialog')
    native.Click(WaitText(rpc, 'OK', popup_only=True)['rect'])
    time.sleep(0.4)
    uri = f'project://{name}.alasset'
    inspected = rpc.Call('asset.inspect', dict(asset_path=uri))
    identity = InspectIdentity(rpc, uri, inspected['asset_guid'])
    after = Capture(rpc, output, f'gui-{preset.lower()}-created')
    return dict(theme=theme, identity=identity, screenshots=dict(dialog=before, created=after), blank_geometry=point)


def PlayInstantiate(rpc, identities, prefix):
    """Actual Editor Play/GameUIService creation, separate from ordinary-input/gameplay acceptance."""
    initial = rpc.Call('gameplay.status')
    assert not initial['active'] and not initial['play_mode'], ('An unrelated Play session is already active', initial)
    entries = ',\n'.join('        {' + json.dumps(name) + ', ' + json.dumps(identity['asset_path']) + '}'
                            for name, identity in zip(('HUD', 'MainMenu', 'Pause', 'Upgrade', 'Result'), identities))
    source = '''local script = {}
function script:on_create()
    self.widgets = {}
    local entries = {
''' + entries + '''
    }
    for _, item in ipairs(entries) do
        local widget = ui.create_widget(item[2])
        assert(widget:is_valid(), "M3 Widget failed to instantiate: " .. item[1])
        self.widgets[#self.widgets + 1] = widget
        gameplay.emit_event("m3_widget_" .. item[1], "created")
    end
end
return script
'''
    script_uri = f'project://Scripts/{prefix}WidgetPlay.alasset'
    created = rpc.Call('asset.create', dict(kind='script', asset_path=script_uri, source=source))
    recipe = dict(id=prefix + 'WidgetPlay', version=1,
                  asset_refs=[dict(id='widget_script', path=script_uri)],
                  entities=[dict(id='widget_actor', name=prefix + 'WidgetRuntime',
                                 components={'Ailu.ECS.ScriptComponent': {'_script_asset': '$widget_script'}})])
    applied = rpc.Call('game.recipe.apply', dict(recipe=recipe))
    assert applied.get('valid'), applied
    result = dict(script=created, recipe=applied, scope='Editor Play instantiation only; no ordinary input, victory or packaged Player checks')
    started = False
    try:
        result['start'] = rpc.Call('gameplay.start', dict(run_id=prefix + 'WidgetInstances', seed=3, fixed_delta_time=1 / 60, max_steps=30))
        started = True
        assert result['start']['active'], result['start']
        rpc.Call('gameplay.step', dict(steps=3))
        for _ in range(100):
            status = rpc.Call('gameplay.status')
            assert not status.get('error_code'), status
            if status['steps_completed'] >= 3:
                break
            time.sleep(0.1)
        else:
            raise TimeoutError('Editor Play did not complete three fixed steps')
        assertions = [dict(type='event_occurred', event_type='m3_widget_' + name)
                      for name in ('HUD', 'MainMenu', 'Pause', 'Upgrade', 'Result')]
        assertions.append(dict(type='scene_error_count', max=0))
        result['assertions'] = rpc.Call('gameplay.assert', dict(assertions=assertions))
        assert result['assertions']['passed'] and result['assertions']['total'] == 6, result['assertions']
        result['snapshot'] = rpc.Call('gameplay.snapshot', dict(max_entities=8, max_events=16))
    finally:
        if started:
            result['stop'] = rpc.Call('gameplay.stop', dict(cancel=False))
            assert not result['stop']['active'] and not result['stop']['play_mode'], result['stop']
    return result


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--session', type=Path, required=True)
    parser.add_argument('--fixture-assets', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--prefix', default='GuiAuto')
    parser.add_argument('--verify-report', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    project_root = args.project.resolve() if args.project.is_dir() else args.project.resolve().parent
    session = json.loads(args.session.read_text(encoding='utf-8'))
    assert Path(session['project_path']).resolve() == project_root, ('Session/project mismatch', session['project_path'], str(project_root))
    assert args.prefix.isalnum(), 'Prefix must contain only letters and digits'
    rpc = RpcClient(session, args.output)
    report = dict(status='FAIL', scope='M3 Widget authoring only; not full theme, rendering or packaged gameplay certification',
                  project=str(project_root), session=str(args.session.resolve()), pid=session['pid'], identities=[], gui={})
    native = None
    original_theme = None
    profiles = project_root / 'Config/BuildProfiles.json'
    profiles_before = Fingerprint(profiles)
    try:
        methods = rpc.Call('automation.list_methods')['methods']
        create = next(method for method in methods if method['name'] == 'asset.create')
        schema = create['input_schema']
        params = schema['params'] if isinstance(schema, dict) else schema
        kind = next(param for param in params if param['name'] == 'kind')
        assert 'widget' in kind['enum_values'], kind
        assert {'widget', 'register_existing'} <= {param['name'] for param in params}, params
        report['discovery'] = create
        if args.verify_report:
            previous = json.loads(args.verify_report.read_text(encoding='utf-8'))
            assert Path(previous['project']).resolve() == project_root, 'Identity report belongs to another project'
            for identity in previous['identities']:
                report['identities'].append(InspectIdentity(rpc, identity['asset_path'], identity['asset_guid']))
            assert len(report['identities']) >= 7, 'Expected five automation and two native GUI assets'
            report['mode'] = 'read-only identities after Editor restart'
        else:
            assert args.fixture_assets and args.fixture_assets.is_dir(), '--fixture-assets is required for authoring'
            bodies = {}
            for name in ('HUD', 'MainMenu', 'Pause', 'Upgrade', 'Result'):
                document = json.loads((args.fixture_assets / f'{name}.alasset').read_text(encoding='utf-8'))
                body = {key: value for key, value in document.items() if key != '_header'}
                bodies[name] = body
                uri = f'project://GuiAutoWidgets/{args.prefix}{name}.alasset'
                arguments = dict(kind='widget', asset_path=uri, widget=body)
                created = rpc.Call('asset.create', arguments)
                assert created['created'] and not created['reused'] and created['action'] == 'created', created
                repeated = rpc.Call('asset.create', arguments)
                assert repeated['reused'] and repeated['asset_guid'] == created['asset_guid'], repeated
                registered = rpc.Call('asset.create', dict(kind='widget', asset_path=uri, register_existing=True))
                assert registered['reused'] and registered['asset_guid'] == created['asset_guid'], registered
                report['identities'].append(InspectIdentity(rpc, uri, created['asset_guid']))
            conflict = copy.deepcopy(bodies['HUD'])
            size = conflict['_design_size']
            if isinstance(size, list):
                size[0] += 1
            else:
                assert isinstance(size, dict) and 'x' in size, size
                size['x'] += 1
            conflicting_uri = report['identities'][0]['asset_path']
            rejected = rpc.Call('asset.create', dict(kind='widget', asset_path=conflicting_uri, widget=conflict), expect_success=False)
            assert rejected['error']['code'] == 'widget_content_conflict', rejected
            broken, control_path = BadButtonSlot(bodies['MainMenu'])
            invalid_uri = f'project://GuiAutoWidgets/{args.prefix}SlotRecovery.alasset'
            rejected = rpc.Call('asset.create', dict(kind='widget', asset_path=invalid_uri, widget=broken), expect_success=False)
            diagnostics = rejected['error'].get('details', {}).get('diagnostics', [])
            assert any(item.get('actual_type') == 'Ailu::UI::CanvasSlot' and item.get('expected_type') == 'Ailu::UI::LinearSlot'
                       and item.get('control_path') == control_path and item.get('asset_path') for item in diagnostics), rejected
            assert not (project_root / 'Assets/GuiAutoWidgets' / f'{args.prefix}SlotRecovery.alasset').exists(), 'Failed creation left a document'
            rpc.Call('automation.ping', dict(after_invalid_slot=True))
            repaired = rpc.Call('asset.create', dict(kind='widget', asset_path=invalid_uri, widget=bodies['MainMenu']))
            assert repaired['created'], repaired
            report['slot_recovery'] = InspectIdentity(rpc, invalid_uri, repaired['asset_guid'])
            original_theme = rpc.Call('editor.theme')
            native = NativeInput(session['pid'], report)
            native.Foreground()
            for preset in ('Light', 'Dark'):
                gui = GuiCreate(rpc, native, args.output, preset, f'{args.prefix}Native{preset}')
                report['gui'][preset] = gui
                report['identities'].append(gui['identity'])
            report['play_instantiation'] = PlayInstantiate(rpc, report['identities'][:5], args.prefix)
            report['mode'] = 'actual Editor RPC plus native foreground SendInput in Light and Dark'
        assert Fingerprint(profiles) == profiles_before, 'Widget creation changed BuildProfiles/additionalAssets'
        report['build_profiles_unchanged'] = True
        report['status'] = 'PASS'
    except Exception:
        report['failure'] = traceback.format_exc()
        raise
    finally:
        restore_errors = []
        if original_theme:
            try:
                restored = rpc.Call('editor.theme', dict(style_path=original_theme['style_path'], ui_path=original_theme['ui_path'],
                                                        preset=original_theme['preset']))
                assert restored['preset'] == original_theme['preset'], restored
                report['theme_restored'] = restored
            except Exception as error:
                restore_errors.append(repr(error))
        if native:
            try:
                native.Restore()
                report['native_state_restored'] = True
            except Exception as error:
                restore_errors.append(repr(error))
        if restore_errors:
            report['restore_errors'] = restore_errors
            report['status'] = 'FAIL'
        SaveJson(args.output / 'result.json', report)
        if restore_errors:
            raise RuntimeError(f'Restoration failed: {restore_errors}')
    print(json.dumps(dict(status=report['status'], identities=report['identities']), indent=2))


if __name__ == '__main__':
    Main()
