"""Native Graphics Analyzer acceptance against one caller-owned private Editor.

The caller holds the machine Desktop/GPU lease and owns the Editor lifecycle. This driver never launches, kills or searches for another session.
Start with --stage probe, then open/capture; each invocation requires a fresh --output. Native PNG transport is separate from visual acceptance.
"""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import time


kArtifactRoot = Path('F:/AiluEngine/TestArtifacts')
kWidget = 'Graphics Analyzer_content'


class Blocked(RuntimeError):
    pass


def WriteJson(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')


def Inside(path, parent):
    return path.resolve().is_relative_to(parent.resolve())


def Center(rect):
    return rect[0] + rect[2] * .5, rect[1] + rect[3] * .5


def Contains(rect, point):
    return rect[0] <= point[0] < rect[0] + rect[2] and rect[1] <= point[1] < rect[1] + rect[3]


class Driver:
    def __init__(self, args):
        if os.name != 'nt':
            raise Blocked('Windows native input is required')
        self._args = args
        self._project = args.project.resolve()
        if self._project.is_file():
            self._project = self._project.parent
        if not Inside(self._project, kArtifactRoot) or not Inside(args.output, kArtifactRoot):
            raise Blocked('Use a private project and fresh output under F:/AiluEngine/TestArtifacts')
        self._output = args.output.resolve()
        self._output.mkdir(parents=True, exist_ok=False)
        self._session_path = self._project / '.ailu/editor_session.json'
        self._session = json.loads(self._session_path.read_text(encoding='utf-8-sig'))
        if Path(self._session.get('project_path', '')).resolve() != self._project:
            raise Blocked('Session project_path does not match --project')
        self._pid = int(self._session['pid'])
        if args.expected_pid is not None and self._pid != args.expected_pid:
            raise Blocked('Session PID differs from --expected-pid')
        if self._session['pipe_name'] != '\\\\.\\pipe\\' + self._session['session_id']:
            raise Blocked('Session pipe_name does not match session_id')
        self._rpc_records, self._actions, self._checks = [], [], []
        self._user = ctypes.WinDLL('user32', use_last_error=True)
        self._kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        self.ConfigureApi()
        self._process = self._kernel.OpenProcess(0x1000 | 0x100000, False, self._pid)
        if not self._process:
            raise Blocked('Cannot inspect the specified Editor process')
        size = wintypes.DWORD(32768)
        buffer = ctypes.create_unicode_buffer(size.value)
        if not self._kernel.QueryFullProcessImageNameW(self._process, 0, buffer, ctypes.byref(size)):
            raise Blocked('Cannot read the specified process executable')
        self._executable = Path(buffer.value).resolve()
        if self._executable.name.lower() != 'editor.exe' or not Inside(self._executable, kArtifactRoot):
            raise Blocked('The selected session is not a private staged Editor executable')
        if args.expected_executable and self._executable != args.expected_executable.resolve():
            raise Blocked('Session executable differs from --expected-executable')
        self._creation = self.CreationTime()
        self._handles = []
        callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        def Visit(hwnd, unused):
            rectangle = wintypes.RECT()
            self._user.GetClientRect(hwnd, ctypes.byref(rectangle))
            if self.WindowPid(hwnd) == self._pid and self._user.IsWindowVisible(hwnd) and rectangle.right > 400 and rectangle.bottom > 300:
                self._handles.append((rectangle.right * rectangle.bottom, int(hwnd)))
            return True

        self._user.EnumWindows(callback_type(Visit), 0)
        if not self._handles:
            raise Blocked('No visible native window belongs to the specified session PID')
        self._hwnd = max(self._handles)[1]
        self._initial_rect = wintypes.RECT()
        self._user.GetWindowRect(self._hwnd, ctypes.byref(self._initial_rect))
        self._cursor = wintypes.POINT()
        self._user.GetCursorPos(ctypes.byref(self._cursor))
        self._scale = 1.0
        self._theme = None
        self._resized = {}
        self._dock_restore = None
        self._split_restore = None
        self._report = dict(status='RUNNING', pid=self._pid, session=self._session, executable=str(self._executable), creation_ticks=self._creation,
                           main_hwnd=self._hwnd, requested_stage=args.stage, checks=self._checks, captures={}, visual_review='NOT_RUN',
                           actions_file='native-actions.json',
                           limitations=['Chrome does not expose table payloads; row routing is checked through the observed selection footer.',
                                        'PNG transport and native state observations do not certify visual quality or GPU numerical correctness.'])
        WriteJson(self._output / 'identity.json', self._report)
        self.Guard()

    def ConfigureApi(self):
        signatures = [
            (self._kernel, 'OpenProcess', [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD], wintypes.HANDLE),
            (self._kernel, 'QueryFullProcessImageNameW', [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)], wintypes.BOOL),
            (self._kernel, 'GetProcessTimes', [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4, wintypes.BOOL),
            (self._kernel, 'GetExitCodeProcess', [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)], wintypes.BOOL),
            (self._kernel, 'CloseHandle', [wintypes.HANDLE], wintypes.BOOL),
            (self._kernel, 'WaitNamedPipeW', [wintypes.LPCWSTR, wintypes.DWORD], wintypes.BOOL),
            (self._kernel, 'GetNamedPipeServerProcessId', [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)], wintypes.BOOL),
            (self._kernel, 'PeekNamedPipe', [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD, ctypes.c_void_p,
                                          ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p], wintypes.BOOL),
            (self._user, 'GetForegroundWindow', [], wintypes.HWND),
            (self._user, 'GetAncestor', [wintypes.HWND, wintypes.UINT], wintypes.HWND),
            (self._user, 'WindowFromPoint', [wintypes.POINT], wintypes.HWND),
            (self._user, 'SetForegroundWindow', [wintypes.HWND], wintypes.BOOL),
            (self._user, 'ShowWindow', [wintypes.HWND, ctypes.c_int], wintypes.BOOL),
            (self._user, 'GetWindowThreadProcessId', [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)], wintypes.DWORD),
            (self._user, 'GetClientRect', [wintypes.HWND, ctypes.POINTER(wintypes.RECT)], wintypes.BOOL),
            (self._user, 'GetWindowRect', [wintypes.HWND, ctypes.POINTER(wintypes.RECT)], wintypes.BOOL),
            (self._user, 'ClientToScreen', [wintypes.HWND, ctypes.POINTER(wintypes.POINT)], wintypes.BOOL),
            (self._user, 'SetWindowPos', [wintypes.HWND, wintypes.HWND] + [ctypes.c_int] * 4 + [wintypes.UINT], wintypes.BOOL),
            (self._user, 'IsWindowVisible', [wintypes.HWND], wintypes.BOOL),
            (self._user, 'IsIconic', [wintypes.HWND], wintypes.BOOL),
            (self._user, 'SetCursorPos', [ctypes.c_int, ctypes.c_int], wintypes.BOOL),
            (self._user, 'GetCursorPos', [ctypes.POINTER(wintypes.POINT)], wintypes.BOOL),
            (self._user, 'SendMessageTimeoutW', [wintypes.HWND, wintypes.UINT, ctypes.c_size_t, ctypes.c_ssize_t,
                                               wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t)], ctypes.c_size_t),
        ]
        for library, name, parameters, result in signatures:
            function = getattr(library, name)
            function.argtypes, function.restype = parameters, result

    def CreationTime(self):
        values = [wintypes.FILETIME() for unused in range(4)]
        if not self._kernel.GetProcessTimes(self._process, *(ctypes.byref(value) for value in values)):
            raise Blocked('Cannot verify process creation time')
        return values[0].dwHighDateTime * 2 ** 32 + values[0].dwLowDateTime

    def WindowPid(self, hwnd):
        value = wintypes.DWORD()
        self._user.GetWindowThreadProcessId(hwnd, ctypes.byref(value))
        return value.value

    def Guard(self):
        current = json.loads(self._session_path.read_text(encoding='utf-8-sig'))
        if any(current.get(name) != self._session.get(name) for name in ('pid', 'session_id', 'pipe_name', 'project_path')):
            raise Blocked('The selected session changed; refusing to attach to another process')
        code = wintypes.DWORD()
        if not self._kernel.GetExitCodeProcess(self._process, ctypes.byref(code)) or code.value != 259 or self.CreationTime() != self._creation:
            raise Blocked('The pinned Editor process exited or changed identity')

    def Rpc(self, method, arguments=None):
        import msvcrt
        self.Guard()
        request = dict(request_id=len(self._rpc_records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=method in ('editor.theme', 'render.capture_window'), allow_destructive=False,
                                    caller='GraphicsAnalyzerAcceptance'))
        record = dict(request=request, started_unix=time.time())
        self._rpc_records.append(record)
        WriteJson(self._output / 'rpc.json', self._rpc_records)
        try:
            deadline = time.monotonic() + 3
            while not self._kernel.WaitNamedPipeW(self._session['pipe_name'], 100):
                if time.monotonic() >= deadline:
                    raise Blocked('The pinned automation pipe is unavailable/busy')
                time.sleep(.05)  # Connection availability only; sent requests are never replayed.
            with open(self._session['pipe_name'], 'r+b', buffering=0) as pipe:
                handle = msvcrt.get_osfhandle(pipe.fileno())
                server = wintypes.DWORD()
                if not self._kernel.GetNamedPipeServerProcessId(handle, ctypes.byref(server)) or server.value != self._pid:
                    raise Blocked('Named pipe server PID does not match the pinned Editor')
                data = json.dumps(request).encode('utf-8')
                packet = struct.pack('<I', len(data)) + data
                if pipe.write(packet) != len(packet):
                    raise Blocked('Incomplete RPC write; the request will not be replayed')
                deadline = time.monotonic() + self._args.rpc_timeout

                def Read(count):
                    blob = bytearray()
                    while len(blob) < count:
                        available = wintypes.DWORD()
                        if not self._kernel.PeekNamedPipe(handle, None, 0, None, ctypes.byref(available), None):
                            raise Blocked('Pinned automation pipe disconnected')
                        if available.value:
                            chunk = pipe.read(min(count - len(blob), available.value))
                            if not chunk:
                                raise Blocked('Pinned automation pipe ended')
                            blob.extend(chunk)
                        elif time.monotonic() >= deadline:
                            raise Blocked('RPC timed out; writes are never retried automatically')
                        else:
                            time.sleep(.03)
                    return bytes(blob)

                length = struct.unpack('<I', Read(4))[0]
                if length > 32 * 1024 * 1024:
                    raise Blocked('Automation response exceeds 32 MiB')
                response = json.loads(Read(length))
            response_path = self._output / ('rpc-%04d.json' % request['request_id'])
            WriteJson(response_path, response)
            record['response_file'] = response_path.name
            if response.get('request_id') != request['request_id'] or not response.get('success'):
                raise Blocked('RPC rejected: ' + json.dumps(response, ensure_ascii=False))
            return response.get('data')
        except Exception as error:
            record['error'] = repr(error)
            raise
        finally:
            record['ended_unix'] = time.time()
            WriteJson(self._output / 'rpc.json', self._rpc_records)

    def Chrome(self, label=None):
        value = self.Rpc('editor.chrome')
        toolbar = [widget for widget in value['widgets'] if widget['name'] == 'EditorToolbar']
        if len(toolbar) == 1:
            main_hwnd = int(toolbar[0]['native_handle'])
            if self.WindowPid(main_hwnd) != self._pid:
                raise Blocked('Toolbar native host is not owned by the pinned process')
            self._hwnd = main_hwnd
            self._report['main_hwnd'] = main_hwnd
        if label:
            WriteJson(self._output / (label + '.chrome.json'), value)
        return value

    def Widget(self, chrome=None):
        matches = [widget for widget in (chrome or self.Chrome())['widgets'] if widget['name'] == self._args.widget]
        if len(matches) != 1:
            raise Blocked('Expected one visible ' + self._args.widget + '; inspect the saved chrome dump')
        widget = matches[0]
        if self.WindowPid(int(widget.get('native_handle', 0))) != self._pid:
            raise Blocked('Analyzer widget belongs to a different native process')
        return widget

    def Element(self, name, widget=None):
        widget = widget or self.Widget()
        matches = [element for element in widget['elements'] if element['name'] == name]
        if len(matches) != 1:
            raise Blocked('Expected one visible element in Analyzer: ' + name)
        return dict(matches[0], host=int(widget['native_handle']), widget_rect=widget['rect'])

    def Text(self, name):
        element = self.Element(name)
        # Summary controls render compact captions; diagnostic oracles consume their complete native detail payload.
        if name in ('FrameAnalysis.Preview.Status', 'FrameAnalysis.Preview.PixelPick'):
            return element.get('tooltip', element.get('text', ''))
        return element.get('text', '')

    def Message(self, hwnd, message, wparam=0, lparam=0):
        self.Guard()
        if self.WindowPid(hwnd) != self._pid:
            raise Blocked('Native target changed ownership')
        result = ctypes.c_size_t()
        if not self._user.SendMessageTimeoutW(hwnd, message, wparam, lparam, 2, 3000, ctypes.byref(result)):
            raise Blocked('Owned native window is not processing messages')

    def Pointer(self, rect, hwnd=None):
        self.Guard()
        hwnd = hwnd or self._hwnd
        if self.WindowPid(hwnd) != self._pid or not self._user.IsWindowVisible(hwnd):
            raise Blocked('Input target is not a visible owned window')
        if self._user.IsIconic(hwnd):
            self._user.ShowWindow(hwnd, 9)
        if self._user.GetForegroundWindow() != hwnd:
            self._user.SetForegroundWindow(hwnd)
            time.sleep(.15)
        if self._user.GetForegroundWindow() != hwnd:
            raise Blocked('Owned Editor must be foreground for native input; no global key/focus workaround is attempted')
        x, y = Center(rect)
        x, y = round(x * self._scale), round(y * self._scale)
        client = wintypes.RECT()
        self._user.GetClientRect(hwnd, ctypes.byref(client))
        if not (0 <= x < client.right and 0 <= y < client.bottom):
            raise Blocked('Requested control is outside the client viewport; scroll/rearrange before clicking')
        origin = wintypes.POINT()
        self._user.ClientToScreen(hwnd, ctypes.byref(origin))
        screen = wintypes.POINT(origin.x + x, origin.y + y)
        self._user.SetCursorPos(screen.x, screen.y)
        hit = self._user.WindowFromPoint(screen)
        if self._user.GetAncestor(hit, 2) != hwnd:
            raise Blocked('The requested owned control is obscured by another native window')
        self.Message(hwnd, 0x0200, 0, ((y & 65535) << 16) | (x & 65535))
        time.sleep(.10)
        return hwnd, x, y, screen

    def Click(self, element, label='click'):
        if not element.get('enabled', True):
            raise Blocked('Control is disabled: ' + element.get('name', label))
        rect = element['rect']
        if min(rect[2:]) <= 0 or not all(math.isfinite(value) for value in rect):
            raise Blocked('Control has no valid arranged rectangle')
        hwnd, x, y, unused = self.Pointer(rect, element.get('host'))
        packed = ((y & 65535) << 16) | (x & 65535)
        self.Message(hwnd, 0x0201, 1, packed)
        time.sleep(.08)
        self.Message(hwnd, 0x0202, 0, packed)
        time.sleep(.18)
        self._actions.append(dict(action=label, element=element, hwnd=hwnd, client_point=[x, y], unix=time.time()))
        WriteJson(self._output / 'native-actions.json', self._actions)

    def ClickName(self, name):
        self.Click(self.Element(name), name)

    def ControlText(self, name, widget=None):
        widget = widget or self.Widget()
        control = self.Element(name, widget)
        return ' | '.join(element['text'] for element in widget['elements']
                          if element.get('text', '').strip() and Contains(control['rect'], Center(element['rect'])))

    def Wheel(self, element, delta):
        hwnd, unused_x, unused_y, screen = self.Pointer(element['rect'], element.get('host'))
        self.Message(hwnd, 0x020A, (delta & 65535) << 16, ((screen.y & 65535) << 16) | (screen.x & 65535))
        time.sleep(.25)
        self._actions.append(dict(action='native-wheel', element=element, delta=delta, hwnd=hwnd, unix=time.time()))
        WriteJson(self._output / 'native-actions.json', self._actions)

    def Drag(self, start, end, hwnd, label):
        # Both endpoints and every intermediate point retain the normal ownership/foreground/obscuration guards.
        self.Pointer([end[0] - .5, end[1] - .5, 1, 1], hwnd)
        unused, x, y, unused_screen = self.Pointer([start[0] - .5, start[1] - .5, 1, 1], hwnd)
        packed = ((y & 65535) << 16) | (x & 65535)
        completed = False
        try:
            self.Message(hwnd, 0x0201, 1, packed)
            time.sleep(.15)
            for step in range(1, 17):
                point = [start[axis] + (end[axis] - start[axis]) * step / 16 for axis in range(2)]
                unused, x, y, unused_screen = self.Pointer([point[0] - .5, point[1] - .5, 1, 1], hwnd)
                packed = ((y & 65535) << 16) | (x & 65535)
                self.Message(hwnd, 0x0200, 1, packed)
            completed = True
        finally:
            self.Message(hwnd, 0x0202, 0, packed)
            self._actions.append(dict(action=label, hwnd=hwnd, start=start, end=end, completed=completed, unix=time.time()))
            WriteJson(self._output / 'native-actions.json', self._actions)
        time.sleep(.25)

    def AnalyzerDock(self, chrome=None):
        chrome = chrome or self.Chrome()
        widget = self.Widget(chrome)
        matches = [node for node in chrome.get('dock_nodes', [])
                   if node.get('title') == self._args.widget.removesuffix('_content') and node.get('type') == 2
                   and node.get('parent_id') == 4294967295 and int(node.get('native_handle', 0)) == int(widget['native_handle'])]
        if len(matches) != 1:
            raise Blocked('Analyzer must be an observed standalone floating Dock leaf for native edge resizing')
        if self._dock_restore and matches[0]['id'] != self._dock_restore['id']:
            raise Blocked('Analyzer Dock identity changed before layout restoration')
        return matches[0]

    def ResizeDock(self, size):
        node = self.AnalyzerDock()
        x, y, width, height = node['rect']
        # DockWindow::HoverEdge accepts only the outer 5px band, including diagonal corners.
        self.Drag([x + width + 2, y + height + 2], [x + size[0] + 2, y + size[1] + 2],
                  int(node['native_handle']), 'native-analyzer-dock-resize')

        def Observed():
            current = self.AnalyzerDock()
            return current if all(abs(current['rect'][axis] - [x, y, *size][axis]) <= 2 for axis in range(4)) else None

        return self.Wait(Observed, 'Analyzer Dock position preserved and requested size arranged')

    def ResizeMainSplit(self, ratio):
        split = self.Element('GraphicsAnalyzer.MainSplit')
        if not split.get('split_horizontal') or not 0.1 <= ratio <= 0.9:
            raise Blocked('Expected the observed horizontal Analyzer MainSplit with a valid target ratio')
        x, y, width, height = split['rect']
        self.Drag([x + width * split['split_ratio'], y + height * .5], [x + width * ratio, y + height * .5],
                  split['host'], 'native-analyzer-main-split-resize')

        def Observed():
            current = self.Element('GraphicsAnalyzer.MainSplit')
            return current if abs(current.get('split_ratio', -1) - ratio) <= .005 else None

        return self.Wait(Observed, 'Analyzer MainSplit native divider ratio changed')

    def Options(self, name):
        self.ClickName(name)
        items = self.Wait(lambda: self.PopupItems(root_name='Dropdown_' + name), 'dropdown items: ' + name)
        labels = [item['text'] for item in items]
        if len(set(labels)) != len(labels):
            raise Blocked('Dropdown contains ambiguous duplicate labels: ' + name)
        return items

    def Choose(self, name, text):
        items = self.Options(name)
        selected = next((item for item in items if item['text'] == text), None)
        if selected is None:
            self.Message(items[0]['host'], 0x0100, 0x1B)
            self.Message(items[0]['host'], 0x0101, 0x1B)
            raise Blocked('Required dropdown option is absent: ' + name + ' = ' + text)
        self.Click(selected, name + '=' + text)
        self.Wait(lambda: self.ControlText(name) == text, 'selected dropdown text: ' + text)
        return text

    def ClosePopup(self, host):
        self.Message(host, 0x0100, 0x1B)
        self.Message(host, 0x0101, 0x1B)
        time.sleep(.15)

    def TableRows(self, name):
        table = self.Element(name)
        x, y, width, height = table['rect']
        # B1 shared table geometry: 24px header and 26px row. These are visible ordinals, never record IDs.
        count = min(self._args.max_rows, max(0, int((height - 24) / 26)))
        return [dict(name=name, host=table['host'], rect=[x + 4, y + 24 + index * 26, max(1, width - 8), 26], visible_ordinal=index)
                for index in range(count)]

    def SelectAccess(self, require_live=False):
        attempts = []
        for row in self.TableRows('GraphicsAnalyzer.Passes'):
            self.Click(row, 'select-observed-pass-row')
            footer = self.Text('GraphicsAnalyzer.Selection')
            if not re.search(r'Pass \d+ \|', footer):
                continue
            for access in self.TableRows('GraphicsAnalyzer.PassAccess'):
                self.Click(access, 'select-observed-access-row')
                footer = self.Text('GraphicsAnalyzer.Selection')
                if not re.search(r'R\d+ v\d+.*(?:Before|After) access \d+', footer):
                    continue
                if require_live:
                    try:
                        self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Live | Frame'), 'actual live preview', 1.2)
                    except AssertionError:
                        attempts.append(dict(selection=footer, preview=self.Text('FrameAnalysis.Preview.Status')))
                        continue
                return dict(selection=footer, preview=self.Text('FrameAnalysis.Preview.Status'), unsuccessful_candidates=attempts)
        WriteJson(self._output / 'access-candidates.json', attempts)
        raise Blocked('No suitable declared access was observable in the bounded visible pass/access rows; inspect chrome/fixture')

    def Camera(self):
        query = self.Rpc('scene.query_entities', dict(name=self._args.camera_name, name_match='exact', limit=2))
        if query.get('has_more') or len(query['items']) != 1 or 'Ailu.ECS.CCamera' not in query['items'][0]['component_types']:
            raise Blocked('Create a unique private CCamera fixture before --stage camera')
        camera = query['items'][0]
        chrome = self.Chrome('camera-before')
        outline = next((widget for widget in chrome['widgets'] if widget['name'] == 'WorldOutline_content'), None)
        scene_views = [widget for widget in chrome['widgets']
                       if any(element['name'] == 'SceneViewportStatus' for element in widget['elements'])]
        if outline is None or not scene_views:
            raise Blocked('WorldOutline and SceneView must both remain visible to produce the preview View')
        labels = [element for element in outline['elements'] if element.get('text') == camera['name']]
        if len(labels) != 1:
            raise Blocked('Unique camera text is not currently visible in WorldOutline; no guessed row will be clicked')
        self.Click(dict(labels[0], host=int(outline['native_handle'])), 'select-fixture-camera')
        state = self.Rpc('editor.get_state')
        if camera['entity_guid'] not in state.get('selection', []):
            # Existing TreeView drag tracking may suppress the first synthesized left click; native context-click selects its row.
            hwnd, x, y, unused = self.Pointer(labels[0]['rect'], int(outline['native_handle']))
            packed = ((y & 65535) << 16) | (x & 65535)
            self.Message(hwnd, 0x0204, 2, packed)
            time.sleep(.08)
            self.Message(hwnd, 0x0205, 0, packed)
            time.sleep(.18)
            self._actions.append(dict(action='native-context-select-fixture-camera', hwnd=hwnd, client_point=[x, y], unix=time.time()))
            WriteJson(self._output / 'native-actions.json', self._actions)
            self.ClosePopup(hwnd)
            state = self.Rpc('editor.get_state')
        if state.get('selection') != [camera['entity_guid']]:
            raise AssertionError('Native outline selection did not select the unique fixture camera')
        self.Chrome('camera-selected')
        return dict(camera=camera, observed_selection=state['selection'], scene_view_widgets=[widget['name'] for widget in scene_views])

    def Captured(self):
        self.EnsureOpen()
        self.Choose('GraphicsAnalyzer.Source', 'Captured frame')
        if self.CaptureRevision() == 0:
            self.CaptureFrame()

    def Graphs(self):
        self.Captured()

        def CaptureQualifier(status):
            match = re.search(r'\| Captured frame \| Frame (\d+) \| .* \| Capture (\d+)\b', status)
            if match is None:
                raise AssertionError('Graph selection lost its captured frame/revision qualifier: ' + status)
            return tuple(int(value) for value in match.groups())

        capture_qualifier = CaptureQualifier(self.Text('GraphicsAnalyzer.Status'))

        def AssertGraphStatus(option, status):
            if CaptureQualifier(status) != capture_qualifier:
                raise AssertionError('Graph selection changed the immutable captured frame/revision')
            expected = re.search(r'\| V([0-9A-Fa-f]+) \| G(\d+)$', option)
            actual = re.search(r'\| V([0-9A-Fa-f]+) G(\d+) \|', status)
            if expected is None or actual is None or (int(expected[1], 16), int(expected[2])) != (int(actual[1], 16), int(actual[2])):
                raise AssertionError('Observed View/execution qualifier differs from selected graph option: ' + repr((option, status)))

        def ClearedSelection():
            footer = self.Text('GraphicsAnalyzer.Selection')
            # Accept the em dash and the replacement glyphs observed in native chrome; all four identity fields must share that empty marker.
            pattern = (r'Pass (?P<empty>\u2014|\ufffd+) \| Event (?P=empty) \| (?P=empty) \| Before access (?P=empty) '
                       r'\| Mip 0 Slice 0 \| GPU timing unavailable')
            return footer if re.fullmatch(pattern, footer) else None

        items = self.Options('GraphicsAnalyzer.Graph')
        labels = [item['text'] for item in items]
        self.ClosePopup(items[0]['host'])
        graphs = [text for text in labels if text != 'All frame events']
        view_ids = set(re.findall(r'\| V([0-9A-Fa-f]+)', ' '.join(graphs)))
        if len(graphs) < 2 or len(view_ids) < 2:
            raise Blocked('Multi-View capture needs two distinct actual V IDs; available choices: ' + repr(labels))
        evidence = []
        selected_graphs, selected_views = [], set()
        for text in graphs:
            match = re.search(r'\| V([0-9A-Fa-f]+)', text)
            if match and match.group(1) not in selected_views:
                selected_graphs.append(text)
                selected_views.add(match.group(1))
        for index, text in enumerate(selected_graphs[:2]):
            self.Choose('GraphicsAnalyzer.Graph', text)
            status = self.Text('GraphicsAnalyzer.Status')
            AssertGraphStatus(text, status)
            cleared = self.Wait(ClearedSelection, 'distinct View clears prior pass/event/resource/access selection', 3) if index else None
            self.Choose('GraphicsAnalyzer.Content', 'Resources')
            access = self.SelectAccess(require_live=False)
            footer = self.Text('GraphicsAnalyzer.Selection')
            if not re.search(r'^Pass \d+ \|', footer) or not re.search(r'\| R\d+ v\d+ \| (?:Before|After) access \d+ \|', footer):
                raise AssertionError('Native graph access selection did not establish nonempty pass/resource/access identities: ' + footer)
            selected_status = self.Text('GraphicsAnalyzer.Status')
            AssertGraphStatus(text, selected_status)
            evidence.append(dict(option=text, status=status, cleared_selection=cleared, selection=footer,
                                 selected_status=selected_status, access=access))
            self.Chrome('graphs-selected-access-' + str(index + 1))
        self.Choose('GraphicsAnalyzer.Graph', 'All frame events')
        status = self.Text('GraphicsAnalyzer.Status')
        if 'All frame events' not in status or CaptureQualifier(status) != capture_qualifier:
            raise AssertionError('All-frame selection lost its observed capture scope/qualifier')
        cleared = self.Wait(ClearedSelection, 'All frame events clears prior pass/event/resource/access selection', 3)
        evidence.append(dict(option='All frame events', status=status, selection=cleared, cleared_selection=cleared))
        self.Chrome('graphs-all-frame-cleared')
        return dict(options=labels, unique_view_ids=sorted(view_ids), capture_qualifier=capture_qualifier, selections=evidence)

    def DetailLines(self):
        elements = self.Widget()['elements']
        return [(element['name'], element.get('text', '')) for element in elements
                if element['name'] in ('FrameAnalysis.DetailLabel', 'FrameAnalysis.DetailValue', 'FrameAnalysis.SelectedEvent')]

    def EventRows(self):
        widget = self.Widget()
        tree = self.Element('FrameAnalysis.Events', widget)
        labels = []
        for element in widget['elements']:
            text = element.get('text', '')
            if re.match(r'^\[\d+\]', text) and Contains(tree['rect'], Center(element['rect'])):
                labels.append(dict(element, host=tree['host']))
        return labels

    def Events(self):
        self.Captured()
        self.Choose('GraphicsAnalyzer.Graph', 'All frame events')
        self.Choose('GraphicsAnalyzer.Content', 'Events')
        rows = self.EventRows()
        if not rows:
            raise Blocked('No visible actual event rows; capture/fixture prerequisite is missing')
        self.Click(rows[0], 'select-observed-event')
        self.Wait(lambda: re.search(r'Event \d+ \|', self.Text('GraphicsAnalyzer.Selection')), 'selected event footer')
        pages = {}
        for tab in ('Summary', 'Pipeline State', 'Geometry', 'Resource Bindings', 'Binding Cache', 'Statistics'):
            self.ClickName('FrameAnalysis.Tab.' + tab)
            widget = self.Widget()
            names = [element['name'] for element in widget['elements']]
            if tab in ('Resource Bindings', 'Binding Cache'):
                if 'FrameAnalysis.Bindings' not in names or 'FrameAnalysis.EventDetails' in names:
                    raise AssertionError('Binding tab did not display the actual binding page')
            elif 'FrameAnalysis.EventDetails' not in names or 'FrameAnalysis.Bindings' in names:
                raise AssertionError('Details tab did not display the actual details page')
            lines = self.DetailLines()
            if tab == 'Statistics' and ('FrameAnalysis.SelectedEvent', 'Frame statistics | all graphs') not in lines:
                raise AssertionError('Statistics tab has no real capture statistics title')
            pages[tab] = lines
            self.Chrome('events-' + tab.replace(' ', '-').lower())
        # Filtering rebuilds the tree with ExpandAll; normalize the group collapsed by the native selection above before comparing rows.
        self.ClickName('FrameAnalysis.Filter.Draw')
        self.ClickName('FrameAnalysis.Filter.Draw')
        before = [element['text'] for element in self.EventRows()]
        self.ClickName('FrameAnalysis.Filter.Draw')
        after = [element['text'] for element in self.EventRows()]
        self.ClickName('FrameAnalysis.Filter.Draw')
        restored = [element['text'] for element in self.EventRows()]
        if before == after:
            raise Blocked('Draw filter produced no observable visible-row change; choose a capture with visible Draw events')
        if restored != before:
            raise AssertionError('Draw filter did not restore captured event rows')
        return dict(tabs=pages, filter_normalization='Draw toggle round-trip expands all groups before baseline',
                    filter_before=before, filter_after=after, filter_restored=restored)

    def Resources(self):
        self.Captured()
        items = self.Options('GraphicsAnalyzer.Graph')
        graphs = [item['text'] for item in items if item['text'] != 'All frame events']
        self.ClosePopup(items[0]['host'])
        if not graphs:
            raise Blocked('Captured graph metadata is required')
        self.Choose('GraphicsAnalyzer.Graph', graphs[0])
        self.Choose('GraphicsAnalyzer.Content', 'Resources')
        evidence = self.SelectAccess()
        if not evidence['preview'].startswith('Metadata-only capture:'):
            raise AssertionError('Captured access incorrectly offers historical live pixels')
        before = self.Text('GraphicsAnalyzer.Selection')
        selections = []
        for row in self.TableRows('FrameAnalysis.Resources.Table'):
            self.Click(row, 'select-observed-resource-row')
            footer = self.Text('GraphicsAnalyzer.Selection')
            if re.search(r'R\d+ v\d+', footer):
                selections.append(footer)
                if footer != before:
                    break
        if not selections:
            raise Blocked('No actual resource selection was independently visible in footer')
        return dict(access=evidence, resource_selections=selections, graph=graphs[0], metadata_only=True)

    def Live(self):
        self.EnsureOpen()
        evidence = self.LiveSelection()
        self.ClickName('FrameAnalysis.Preview.Freeze')
        self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Frozen | Frame'), 'actual frozen preview')
        frozen_status = self.Text('FrameAnalysis.Preview.Status')
        frozen_root = self.Text('GraphicsAnalyzer.Status')
        frozen_selection = self.Text('GraphicsAnalyzer.Selection')
        try:
            first = self.Presented('frozen-a')
            time.sleep(.6)
            second = self.Presented('frozen-b')
            if self.Text('FrameAnalysis.Preview.Status') != frozen_status or self.Text('GraphicsAnalyzer.Status') != frozen_root:
                raise AssertionError('Frozen preview metadata advanced while frozen')
            if self.Text('GraphicsAnalyzer.Selection') != frozen_selection:
                raise AssertionError('Frozen selection changed without native input')
            if any(self.Element(name).get('enabled', True) for name in ('GraphicsAnalyzer.Passes', 'GraphicsAnalyzer.PassAccess')):
                raise AssertionError('Live pass/access navigator remains enabled while frozen')
            image_rect = self.Element('FrameAnalysis.Preview.Image')['rect']
            box = tuple(round(value * self._scale) for value in (image_rect[0], image_rect[1], image_rect[0] + image_rect[2],
                                                               image_rect[1] + image_rect[3]))
            if min(image_rect[2:]) <= 0 or box[0] < 0 or box[1] < 0 or box[2] > first.width or box[3] > first.height:
                raise Blocked('Preview image ROI is empty/clipped in the native client; pixel equality cannot certify Freeze')
            if first.crop(box).tobytes() != second.crop(box).tobytes():
                raise AssertionError('Frozen preview client pixels changed across the stationary pair')
        finally:
            if self.ControlText('FrameAnalysis.Preview.Freeze') == 'Live':
                self.ClickName('FrameAnalysis.Preview.Freeze')
        self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Live | Frame'), 'unfrozen preview resumed')
        self.Wait(lambda: self.Text('GraphicsAnalyzer.Status') != frozen_root, 'live graph metadata resumed')
        self.ClickName('FrameAnalysis.Preview.Thumbnails')
        try:
            self.Wait(lambda: self.ControlText('FrameAnalysis.Preview.Thumbnails') == 'Hide Thumbnails', 'thumbnail mode enabled')
            thumbnail_results = self.Wait(self.ThumbnailState, 'nonzero native thumbnail results and visible cards', 16)
            self.Presented('thumbnails')
        finally:
            if self.ControlText('FrameAnalysis.Preview.Thumbnails') == 'Hide Thumbnails':
                self.ClickName('FrameAnalysis.Preview.Thumbnails')
        evidence.update(frozen_status=frozen_status, frozen_selection=frozen_selection, frozen_pixels_equal=True,
                        resumed_status=self.Text('FrameAnalysis.Preview.Status'), thumbnail_mode_toggled=True,
                        thumbnail_results=thumbnail_results,
                        thumbnail_pixel_correctness='NOT_RUN')
        return evidence

    def LiveSelection(self):
        if self._args.use_selection:
            if self.ControlText('GraphicsAnalyzer.Source') != 'Live':
                raise Blocked('--use-selection requires an already selected live graph/access')
            self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Live | Frame'), 'selected live texture pixels', 8)
            return dict(selection=self.Text('GraphicsAnalyzer.Selection'), preview=self.Text('FrameAnalysis.Preview.Status'),
                        access_source='caller-selected native access')
        self.Choose('GraphicsAnalyzer.Source', 'Live')
        return self.SelectAccess(require_live=True)

    def ThumbnailState(self):
        widget = self.Widget()
        status = self.Element('FrameAnalysis.Preview.Status', widget).get('text', '')
        count = re.search(r'\b(\d+) previews', status)
        memory = re.search(r'\b([\d.]+) KiB', status)
        if not count or not memory or int(count.group(1)) == 0 or float(memory.group(1)) <= 0:
            return None
        labels = [element for element in widget['elements'] if re.match(r'^.+  \|  Frame \d+(?:  \|  stale)?$', element.get('text', ''))]
        images = [element for element in widget['elements'] if element['name'] == 'Image' and element['rect'][2] > 0 and
                  element['rect'][3] > 0 and any(abs(element['rect'][1] - label['rect'][1]) < 1 and
                  element['rect'][0] < label['rect'][0] for label in labels)]
        if not labels or not images:
            return None
        return dict(status=status, result_count=int(count.group(1)), preview_kib=float(memory.group(1)),
                    card_labels=[label['text'] for label in labels], image_rectangles=[image['rect'] for image in images])

    def Thumbnails(self):
        self.EnsureOpen()
        selection = self.LiveSelection()
        evidence = dict(selection=selection)
        if self.ControlText('FrameAnalysis.Preview.Pin') != 'Pin selected':
            raise Blocked('Start thumbnail acceptance with an unpinned live selection')
        try:
            self.ClickName('FrameAnalysis.Preview.Pin')
            self.Wait(lambda: self.ControlText('FrameAnalysis.Preview.Pin') == 'Unpin selected', 'actual pin toggle')
            self.ClickName('FrameAnalysis.Preview.AllLive')
            self.Wait(lambda: self.ControlText('FrameAnalysis.Preview.AllLive') == 'All Live On', 'AllLive mode enabled')
            evidence['all_live'] = self.Wait(lambda: self.ThumbnailState() if 'All realtime' in self.Text('FrameAnalysis.Preview.Status')
                                           else None, 'AllLive backend results and image cards', 16)
            self.Presented('all-live-thumbnails')
            self.ClickName('FrameAnalysis.Preview.CaptureAll')

            def CaptureAllReady():
                state = self.ThumbnailState()
                if state and re.match(r'^Captured [1-9]\d* previews', state['status']):
                    frames = set(re.findall(r'  \|  Frame (\d+)', ' '.join(state['card_labels'])))
                    if len(frames) != 1:
                        raise AssertionError('Capture All results span multiple source frames')
                    return state
                status = self.Text('FrameAnalysis.Preview.Status')
                if any(word in status.lower() for word in ('rejected', 'budget', 'unavailable', 'limit')):
                    raise Blocked('Capture All fixture/backend prerequisite: ' + status)
                if 'failed' in status.lower():
                    raise AssertionError('Capture All backend failed: ' + status)
                return None

            evidence['capture_all'] = self.Wait(CaptureAllReady, 'CaptureAll publishes one-frame results', 20)
            evidence['pin_mode_observed'] = self.ControlText('FrameAnalysis.Preview.Pin')
            self.Presented('capture-all-thumbnails')
            return evidence
        finally:
            if self.ControlText('FrameAnalysis.Preview.Freeze') == 'Live':
                self.ClickName('FrameAnalysis.Preview.Freeze')
            if self.ControlText('FrameAnalysis.Preview.Pin') == 'Unpin selected':
                self.ClickName('FrameAnalysis.Preview.Pin')
            if self.ControlText('FrameAnalysis.Preview.AllLive') == 'All Live On':
                self.ClickName('FrameAnalysis.Preview.AllLive')
            if self.ControlText('FrameAnalysis.Preview.Thumbnails') == 'Hide Thumbnails':
                self.ClickName('FrameAnalysis.Preview.Thumbnails')

    def Mip(self):
        self.EnsureOpen()
        access = self.LiveSelection()
        items = self.Options('FrameAnalysis.Preview.Mip')
        labels = [item['text'] for item in items]
        self.ClosePopup(items[0]['host'])
        if 'Mip 1' not in labels:
            raise Blocked('Selected live texture has only one mip; multi-mip fixture/explicit access selection required')
        self.Choose('FrameAnalysis.Preview.Mip', 'Mip 1')
        self.Wait(lambda: 'Mip 1 Slice' in self.Text('GraphicsAnalyzer.Selection') and
                  'mip 1 slice' in self.Text('FrameAnalysis.Preview.Status'), 'shared Mip 1 selection and actual preview')
        result = dict(access=access, selection=self.Text('GraphicsAnalyzer.Selection'), preview=self.Text('FrameAnalysis.Preview.Status'))
        self.Presented('mip-1')
        self.Choose('FrameAnalysis.Preview.Mip', 'Mip 0')
        return result

    def Themes(self):
        self.EnsureOpen()
        self._theme = self.Rpc('editor.theme')
        evidence = {}
        for preset in ('Light', 'Dark'):
            applied = self.Rpc('editor.theme', dict(preset=preset))
            if applied.get('preset') != preset:
                raise AssertionError('Requested theme did not apply')
            time.sleep(.4)
            evidence[preset] = dict(theme=applied, status=self.Text('GraphicsAnalyzer.Status'))
            self.Presented('theme-' + preset.lower())
            self.Chrome('theme-' + preset.lower())
        return dict(presets=evidence, visual_review='NOT_RUN; inspect paired PNGs')

    def Presented(self, label):
        try:
            from PIL import ImageGrab
        except ImportError as error:
            raise Blocked('Presented native-window evidence requires existing Pillow; no dependency is installed by this driver') from error
        widget = self.Widget()
        hwnd = int(widget['native_handle'])
        self.Pointer(widget['rect'], hwnd)
        self.Message(hwnd, 0x000F)  # Normal native paint, without a synthetic UI/renderer mutation.
        time.sleep(.2)
        self.Guard()
        client, origin = wintypes.RECT(), wintypes.POINT()
        self._user.GetClientRect(hwnd, ctypes.byref(client))
        self._user.ClientToScreen(hwnd, ctypes.byref(origin))
        if client.right <= 0 or client.bottom <= 0:
            raise Blocked('Owned native client has no visible extent')
        points = [(round((client.right - 1) * x / 4), round((client.bottom - 1) * y / 4)) for x in range(5) for y in range(5)]
        for x, y in points:
            hit = self._user.WindowFromPoint(wintypes.POINT(origin.x + x, origin.y + y))
            if self._user.GetAncestor(hit, 2) != hwnd:
                raise Blocked('Native client capture is partially obscured/offscreen; no external window is moved')
        bbox = [origin.x, origin.y, origin.x + client.right, origin.y + client.bottom]
        image = ImageGrab.grab(bbox=tuple(bbox), all_screens=True).convert('RGB')
        path = self._output / (label + '.presented.png')
        if path.exists():
            raise Blocked('Presented capture label must be unique: ' + label)
        image.save(path)
        self._report['captures'][label + '-presented'] = dict(path=str(path), hwnd=hwnd, client_screen_bbox=bbox,
                                                           image_size=list(image.size), widget_rect=widget['rect'],
                                                           sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                                                           transport='Pillow ImageGrab of guarded native client', visual_review='NOT_RUN')
        WriteJson(self._output / 'result.json', self._report)
        return image

    def Layout(self):
        self.Captured()
        split_before = self.Element('GraphicsAnalyzer.MainSplit')
        self._split_restore = split_before['split_ratio']
        pass_width_before = self.Element('GraphicsAnalyzer.Passes')['rect'][2]
        split_target = self._split_restore + (.08 if self._split_restore <= .7 else -.08)
        split_after = self.ResizeMainSplit(split_target)
        pass_width_after = self.Element('GraphicsAnalyzer.Passes')['rect'][2]
        if abs(pass_width_after - pass_width_before) < 4:
            raise AssertionError('MainSplit ratio changed without an observable navigator width change')
        self.Chrome('main-split-resized')
        split_restored = self.ResizeMainSplit(self._split_restore)
        self._split_restore = None
        widget = self.Widget()
        hwnd = int(widget['native_handle'])
        rectangle = wintypes.RECT()
        self._user.GetWindowRect(hwnd, ctypes.byref(rectangle))
        original_host = [rectangle.left, rectangle.top, rectangle.right - rectangle.left, rectangle.bottom - rectangle.top]
        width, height = self._args.small_size
        shared_host = hwnd == self._hwnd
        if shared_host:
            self._dock_restore = dict(self.AnalyzerDock())
            self.ResizeDock([width, height])
        else:
            self.Pointer(widget['rect'], hwnd)
            self._resized[hwnd] = original_host
            if not self._user.SetWindowPos(hwnd, None, 0, 0, width, height, 0x0016):  # Independent owned native host only.
                raise Blocked('Cannot resize the owned Analyzer native host')
        time.sleep(.5)
        small = self.Chrome('small-layout')
        if shared_host:
            current = wintypes.RECT()
            self._user.GetWindowRect(hwnd, ctypes.byref(current))
            if [current.left, current.top, current.right - current.left, current.bottom - current.top] != original_host:
                raise AssertionError('Floating Dock resize unexpectedly changed the main Editor native window rectangle')
        self.Presented('small-layout')
        self.Choose('GraphicsAnalyzer.Source', 'Captured frame')
        self.Choose('GraphicsAnalyzer.Content', 'Events')
        before = [(row['name'], row['text'], row['rect']) for row in self.EventRows()]
        self.Wheel(self.Element('FrameAnalysis.Events'), -720)
        after = [(row['name'], row['text'], row['rect']) for row in self.EventRows()]
        if before == after:
            raise Blocked('Native event scroll has no observable row change; captured tree is too short or wheel routing failed')
        self.Presented('small-scrolled')
        return dict(resize_target='floating Dock' if shared_host else 'independent native host', requested_outer_size=[width, height],
                    observed_widget=self.Widget(small)['rect'], main_host_unchanged=True if shared_host else None,
                    main_split=dict(before=split_before, after=split_after, restored=split_restored,
                                    navigator_width_before=pass_width_before, navigator_width_after=pass_width_after),
                    scroll_before=before, scroll_after=after, visual_review='NOT_RUN')

    def HideReopen(self):
        self.EnsureOpen()
        chrome = self.Chrome('before-hide')
        candidates = []
        for widget in chrome['widgets']:
            if widget['name'] != 'Graphics Analyzer_title' and not (widget['name'] == 'DockTab' and
                    any(element.get('text') == 'Graphics Analyzer' for element in widget['elements'])):
                continue
            buttons = [element for element in widget['elements'] if element.get('style_id') == 'Editor.IconButton']
            if len(buttons) == 2:
                # DockWindow/DockTab creates workspace/expand followed by close, both native IconButton controls.
                close = max(buttons, key=lambda element: element['rect'][0])
                candidates.append(dict(close, host=int(widget['native_handle'])))
        if len(candidates) != 1:
            raise Blocked('Cannot uniquely identify Analyzer native header close button; no generic close coordinate is guessed')
        self.Click(candidates[0], 'hide-owned-analyzer-dock')
        self.Wait(lambda: not any(widget['name'] == self._args.widget for widget in self.Chrome()['widgets']), 'Analyzer hidden')
        self.Chrome('hidden')
        self.Open()
        return dict(hidden_observed=True, reopened_observed=True, status=self.Text('GraphicsAnalyzer.Status'))

    def Interact(self):
        self.EnsureOpen()
        result = []
        for name in self._args.click:
            before = self.Chrome()
            self.ClickName(name)
            result.append(dict(action='click', name=name, chrome_before=before, chrome_after=self.Chrome()))
        for choice in self._args.choose:
            name, separator, text = choice.partition('=')
            if not separator:
                raise Blocked('--choose must be NAME=exact observed text')
            self.Choose(name, text)
            result.append(dict(action='choose', name=name, observed_text=self.ControlText(name)))
        for value in self._args.type:
            name, separator, text = value.partition('=')
            if not separator or len(text) > 128:
                raise Blocked('--type requires NAME=text of at most 128 characters')
            element = self.Element(name)
            if 'input_text' not in element:
                raise Blocked('--type targets an observed InputBlock only')
            self.Click(element, 'focus-input-' + name)
            hwnd = element['host']
            for message, key in ((0x0100, 0x11), (0x0100, 0x41), (0x0101, 0x41), (0x0101, 0x11), (0x0100, 8), (0x0101, 8)):
                self.Message(hwnd, message, key)
                time.sleep(.05)
            for character in text:
                self.Message(hwnd, 0x0102, ord(character))
            self.Wait(lambda: self.Element(name).get('input_text') == text, 'actual native input text')
            result.append(dict(action='type', name=name, text=text))
        for value in self._args.row:
            name, separator, ordinal = value.partition('=')
            if not separator or int(ordinal) < 0:
                raise Blocked('--row requires NAME=nonnegative visible ordinal')
            rows = self.TableRows(name)
            if int(ordinal) >= len(rows):
                raise Blocked('Explicit visible row is outside the arranged table viewport')
            self.Click(rows[int(ordinal)], 'explicit-diagnostic-visible-row')
            result.append(dict(action='row', name=name, visible_ordinal=int(ordinal), observed_selection=self.Text('GraphicsAnalyzer.Selection')))
        for wheel in self._args.wheel:
            name, separator, delta = wheel.partition('=')
            if not separator:
                raise Blocked('--wheel must be NAME=signed integer delta')
            self.Wheel(self.Element(name), int(delta))
            result.append(dict(action='wheel', name=name, delta=int(delta)))
        if not result:
            raise Blocked('Interact needs --click/--choose/--type/--row/--wheel; probe provides a read-only chrome dump')
        return dict(native_actions=result, semantic_assertions='NOT_RUN; inspect observed state and use focused stages')

    def Wait(self, predicate, description, timeout=12):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            value = predicate()
            if value:
                return value
            time.sleep(.12)
        raise AssertionError('Observed UI condition timed out: ' + description)

    def PopupItems(self, chrome=None, root_name=None):
        result = []
        for widget in (chrome or self.Chrome())['widgets']:
            if not widget['name'].startswith('PopupWidget'):
                continue
            if root_name and not any(element['name'] == root_name for element in widget['elements']):
                continue
            for element in widget['elements']:
                if element.get('text', '').strip() and element['rect'][2] > 0 and element['rect'][3] > 0:
                    result.append(dict(element, host=int(widget['native_handle']), widget_rect=widget['rect']))
        return result

    def Open(self):
        chrome = self.Chrome('before-open')
        toolbar = next((widget for widget in chrome['widgets'] if widget['name'] == 'EditorToolbar'), None)
        if toolbar is None:
            raise Blocked('EditorToolbar is unavailable')
        menu = next((element for element in toolbar['elements'] if element['name'] == 'ToolbarMenu'), None)
        if menu is None:
            raise Blocked('Native ToolbarMenu control is unavailable')
        self.Click(dict(menu, host=int(toolbar['native_handle'])), 'open-native-menu')
        window = self.Wait(lambda: next((item for item in self.PopupItems() if item['text'] == 'Window'), None), 'Window submenu')
        self.Pointer(window['rect'], window['host'])
        analyzer = self.Wait(lambda: next((item for item in self.PopupItems() if item['text'] == 'Graphics Analyzer'), None), 'Graphics Analyzer menu entry')
        self.Click(analyzer, 'open-graphics-analyzer')
        self.Wait(lambda: any(widget['name'] == self._args.widget for widget in self.Chrome()['widgets']), 'Analyzer visible')
        self.Chrome('opened')
        self.Element('GraphicsAnalyzer.Capture')
        self.Element('GraphicsAnalyzer.Source')

    def EnsureOpen(self):
        if not any(widget['name'] == self._args.widget for widget in self.Chrome()['widgets']):
            self.Open()

    def CaptureRevision(self):
        match = re.search(r'\bCapture (\d+)\b', self.Text('GraphicsAnalyzer.Status'))
        return int(match.group(1)) if match else 0

    def CaptureFrame(self):
        self.EnsureOpen()
        previous = self.CaptureRevision()
        self.ClickName('GraphicsAnalyzer.Capture')
        self.Wait(lambda: self.CaptureRevision() > previous and self.Text('GraphicsAnalyzer.Status').startswith('Ready'), 'new Ready capture revision', 20)
        status = self.Text('GraphicsAnalyzer.Status')
        if 'Captured frame' not in status:
            raise AssertionError('Capture did not select captured metadata source')
        self.Chrome('capture-ready')
        return dict(previous_revision=previous, revision=self.CaptureRevision(), observed_status=status)

    def Snapshot(self, label):
        if self.WindowPid(self._hwnd) != self._pid:
            raise Blocked('Main capture HWND changed ownership')
        directory = self._output / 'captures' / label
        if directory.exists():
            raise Blocked('Capture output already exists: ' + label)
        self.Rpc('render.capture_window', dict(output_directory=str(directory)))
        status = self.Wait(lambda: self.CaptureStatus(), 'native PNG capture complete', 25)
        paths = sorted(directory.rglob('*.png'))
        if not paths:
            raise AssertionError('Completed transport produced no PNG')
        images = []
        for path in paths:
            data = path.read_bytes()
            if data[:8] != b'\x89PNG\r\n\x1a\n' or len(data) < 33 or data[12:16] != b'IHDR':
                raise AssertionError('Invalid native capture PNG header')
            width, height = struct.unpack('>II', data[16:24])
            if min(width, height) <= 0:
                raise AssertionError('Empty native capture dimensions')
            images.append(dict(path=str(path), size=[width, height], sha256=hashlib.sha256(data).hexdigest()))
        analyzer = next((widget for widget in self.Chrome()['widgets'] if widget['name'] == self._args.widget), None)
        result = dict(transport=status, images=images, visual_review='NOT_RUN', captured_hwnd=self._hwnd,
                      analyzer_in_main_capture=bool(analyzer and int(analyzer['native_handle']) == self._hwnd))
        self._report['captures'][label] = result
        self.Chrome(label)
        if analyzer:
            self.Presented(label)
        return result

    def CaptureStatus(self):
        value = self.Rpc('render.capture_status')
        if value['state'] in ('failed', 'cancelled'):
            raise AssertionError('Native capture failed: ' + json.dumps(value))
        return value if value['state'] == 'completed' else None

    def Check(self, name, callback):
        row = dict(name=name, status='RUNNING')
        self._checks.append(row)
        try:
            row['evidence'] = callback()
            row['status'] = 'PASS'
        except Blocked as error:
            row.update(status='BLOCKED', reason=str(error))
            raise
        except Exception as error:
            row.update(status='FAIL', reason=repr(error))
            raise
        finally:
            WriteJson(self._output / 'result.json', self._report)

    def Finish(self, error=None):
        if error:
            self._report.update(status='BLOCKED' if isinstance(error, Blocked) else 'FAIL', error=repr(error))
        else:
            self._report['status'] = 'PASS'
        try:
            self.Chrome('final')
        except Exception as capture_error:
            self._report['final_dump_error'] = repr(capture_error)
        if self._theme:
            try:
                self.Rpc('editor.theme', dict(preset=self._theme['preset'], style_path=self._theme['style_path'], ui_path=self._theme['ui_path']))
            except Exception as restore_error:
                self._report.update(status='FAIL', restore_error=repr(restore_error))
        for hwnd, rectangle in self._resized.items():
            try:
                self.Guard()
                if self.WindowPid(hwnd) != self._pid or not self._user.SetWindowPos(hwnd, None, *rectangle, 0x0014):
                    raise Blocked('Could not restore the owned native window rectangle')
            except Exception as restore_error:
                self._report.update(status='FAIL', layout_restore_error=repr(restore_error))
        if self._dock_restore:
            try:
                self.ResizeDock(self._dock_restore['rect'][2:])
                self._report['restored_dock'] = self.AnalyzerDock()
                self._dock_restore = None
                self.Chrome('restored-layout')
            except Exception as restore_error:
                self._report.update(status='FAIL', layout_restore_error=repr(restore_error))
        if self._split_restore is not None:
            try:
                self._report['restored_main_split'] = self.ResizeMainSplit(self._split_restore)
                self._split_restore = None
            except Exception as restore_error:
                self._report.update(status='FAIL', split_restore_error=repr(restore_error))
        self._user.SetCursorPos(self._cursor.x, self._cursor.y)
        WriteJson(self._output / 'result.json', self._report)
        self._kernel.CloseHandle(self._process)
        return 0 if self._report['status'] == 'PASS' else 3 if self._report['status'] == 'BLOCKED' else 1


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=15)
    parser.add_argument('--stage', choices=('probe', 'camera', 'open', 'capture', 'graphs', 'events', 'resources', 'live', 'thumbnails', 'mip', 'themes',
                                          'layout', 'hide-reopen', 'interact'), default='probe')
    parser.add_argument('--camera-name', default='M2 Preview Camera')
    parser.add_argument('--max-rows', type=int, default=8, help='Bound visible pass/access candidate scanning, without guessing record IDs')
    parser.add_argument('--use-selection', action='store_true', help='Live/Mip/Thumbnails: preserve the caller-selected live access')
    parser.add_argument('--small-size', type=int, nargs=2, default=(1100, 760), metavar=('WIDTH', 'HEIGHT'))
    parser.add_argument('--click', action='append', default=[], help='Interact only: exact scoped control name')
    parser.add_argument('--choose', action='append', default=[], help='Interact only: scoped dropdown NAME=exact option text')
    parser.add_argument('--type', action='append', default=[], help='Interact only: observed InputBlock NAME=text')
    parser.add_argument('--row', action='append', default=[], help='Interact only: scoped table NAME=visible row ordinal (not a record ID)')
    parser.add_argument('--wheel', action='append', default=[], help='Interact only: scoped element NAME=signed wheel delta')
    parser.add_argument('--snapshot', action='store_true', help='Capture the native main window after the requested phase')
    args = parser.parse_args()
    if args.expected_pid <= 0 or args.max_rows < 1 or args.max_rows > 32 or min(args.small_size) < 400:
        parser.error('Use positive expected PID, max-rows 1..32 and native sizes >=400')
    output_existed = args.output.exists()
    driver = None
    try:
        driver = Driver(args)
        state = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(state.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Live Editor project does not match the selected private session')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        driver.Check('pinned session and chrome observation', lambda: driver.Chrome('probe'))
        WriteJson(driver._output / 'initial-state.json', state)
        if args.stage == 'open':
            driver.Check('native menu opens Analyzer', driver.Open)
        elif args.stage == 'capture':
            driver.Check('native Capture produces a new Ready revision', driver.CaptureFrame)
        elif args.stage != 'probe':
            method = {'camera': driver.Camera, 'graphs': driver.Graphs, 'events': driver.Events, 'resources': driver.Resources,
                      'live': driver.Live, 'thumbnails': driver.Thumbnails, 'mip': driver.Mip, 'themes': driver.Themes, 'layout': driver.Layout,
                      'hide-reopen': driver.HideReopen, 'interact': driver.Interact}[args.stage]
            driver.Check('native ' + args.stage, method)
        if args.snapshot or args.stage != 'probe':
            driver.Check('native composed-window PNG transport', lambda: driver.Snapshot(args.stage))
        return driver.Finish()
    except Exception as error:
        if driver:
            return driver.Finish(error)
        result = dict(status='BLOCKED' if isinstance(error, Blocked) else 'FAIL', error=repr(error), requested_stage=args.stage)
        if not output_existed and args.output.is_dir() and Inside(args.output, kArtifactRoot):
            WriteJson(args.output / 'result.json', result)
        print(json.dumps(result))
        return 3 if isinstance(error, Blocked) else 1


if __name__ == '__main__':
    raise SystemExit(Main())
