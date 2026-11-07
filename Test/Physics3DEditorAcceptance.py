"""Native Windows input driver for the isolated Jolt M5 project. Never targets a user's project implicitly."""
import argparse
import ctypes
from ctypes import wintypes
import json
import hashlib
import os
import shutil
import subprocess
import sys
from pathlib import Path
import struct
import time
import traceback


class EditorDriver:
    def __init__(self, project, output):
        self._output = output
        output.mkdir(parents=True, exist_ok=False)
        self._session = json.loads((project / '.ailu/editor_session.json').read_text())
        self._records = []
        self._inputs = []
        self._user = ctypes.windll.user32
        self._user.SendMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        self._user.SendMessageW.restype = wintypes.LPARAM
        self._user.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wintypes.UINT]
        self._user.GetForegroundWindow.restype = wintypes.HWND
        self._user.SetForegroundWindow.argtypes = [wintypes.HWND]
        self._user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
        self._foreground = self._user.GetForegroundWindow()
        self._cursor = wintypes.POINT()
        self._user.GetCursorPos(ctypes.byref(self._cursor))
        self._was_topmost = False
        self._handle = None
        callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

        def Find(handle, _):
            pid = wintypes.DWORD()
            self._user.GetWindowThreadProcessId(handle, ctypes.byref(pid))
            rect = wintypes.RECT()
            self._user.GetClientRect(handle, ctypes.byref(rect))
            if pid.value == self._session['pid'] and rect.right > 400:
                self._handle = handle
            return True

        self._user.EnumWindows(callback(Find), 0)
        assert self._handle, 'No main window for isolated Editor PID'
        self._rect = wintypes.RECT()
        self._user.GetWindowRect(self._handle, ctypes.byref(self._rect))
        self._was_topmost = bool(self._user.GetWindowLongW(self._handle, -20) & 8)
        self._user.ShowWindow(self._handle, 9)
        self._user.SetWindowPos(self._handle, -1, 0, 0, 1920, 1080, 0x0040)
        self._user.SetForegroundWindow(self._handle)
        time.sleep(1)
        self._dpi = self._user.GetDpiForWindow(self._handle)

    def Rpc(self, method, arguments=None):
        request = dict(request_id=len(self._records) + 1, method=method, arguments=arguments or {},
                       context=dict(allow_write=True, allow_destructive=True, caller='Physics3DM5Acceptance'))
        for attempt in range(30):
            try:
                pipe = open(self._session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if attempt == 29:
                    raise
                time.sleep(.1)
        with pipe:
            blob = json.dumps(request).encode()
            pipe.write(struct.pack('<I', len(blob)) + blob)

            def Read(size):
                result = b''
                while len(result) < size:
                    part = pipe.read(size - len(result))
                    if not part:
                        raise RuntimeError('Editor disconnected')
                    result += part
                return result

            result = json.loads(Read(struct.unpack('<I', Read(4))[0]))
        self._records.append(dict(request=request, result=result))
        (self._output / 'rpc.json').write_text(json.dumps(self._records, indent=2))
        assert result['success'], result
        return result.get('data')

    def Geometry(self):
        return self.Rpc('editor.chrome')

    def Elements(self):
        return [element for widget in self.Geometry()['widgets'] for element in widget['elements']]

    def Find(self, name=None, text=None):
        return next(element for element in self.Elements()
                    if (name is None or element['name'] == name) and (text is None or element.get('text') == text))

    def FindInput(self, content):
        return next(element for element in self.Elements() if element.get('input_text') == content)

    def Key(self, key, down):
        assert self._user.GetForegroundWindow() == self._handle, 'Native keyboard target lost foreground'
        self._user.keybd_event(key, 0, 0 if down else 2, 0)
        self._inputs.append(dict(kind='OS_KEYDOWN' if down else 'OS_KEYUP', key=key, time=time.time()))
        time.sleep(.09)

    def Chord(self, key, shift=False):
        self.Key(0x11, True)
        if shift:
            self.Key(0x10, True)
        self.Key(key, True)
        self.Key(key, False)
        if shift:
            self.Key(0x10, False)
        self.Key(0x11, False)
        time.sleep(.3)

    def Click(self, rect, ctrl=False):
        x, y = int(rect[0] + rect[2] / 2), int(rect[1] + rect[3] / 2)
        assert 0 <= x < 1920 and 0 <= y < 1080, rect
        point = wintypes.POINT(x, y)
        self._user.ClientToScreen(self._handle, ctypes.byref(point))
        self._user.SetCursorPos(point.x, point.y)
        packed = y << 16 | (x & 0xffff)
        self._user.SendMessageW(self._handle, 0x200, 0, packed)
        time.sleep(.15)
        if ctrl:
            self.Key(0x11, True)
        self._user.mouse_event(0x2, 0, 0, 0, 0)
        time.sleep(.15)
        self._user.mouse_event(0x4, 0, 0, 0, 0)
        if ctrl:
            self.Key(0x11, False)
        self._inputs.append(dict(kind='OS_MOUSE_LEFTDOWN_LEFTUP', client=[x, y], ctrl=ctrl, time=time.time()))
        self.FlushInputs()
        time.sleep(.3)

    def Type(self, rect, text, commit=True):
        self.Click(rect)
        self.Chord(ord('A'))
        for char in text:
            self._user.SendMessageW(self._handle, 0x102, ord(char), 0)
        self._inputs.append(dict(kind='WM_CHAR', text=text, time=time.time()))
        self.FlushInputs()
        if commit:
            self.Key(0x0d, True)
            self.Key(0x0d, False)
        time.sleep(.4)

    def InspectorElements(self):
        return next(widget['elements'] for widget in self.Geometry()['widgets'] if widget['name'] in ('ObjectDetail', 'Object Detail', 'ObjectDetail_content'))

    def FieldElements(self, key):
        elements = self.InspectorElements()
        index = next(i for i, element in enumerate(elements) if element['name'] == key)
        row = elements[index]['rect']
        # The chrome list is DFS, and subsequent sibling rows stop containment in this row's geometry.
        return [element for element in elements[index + 1:]
                if row[0] <= element['rect'][0] < row[0] + row[2] and
                row[1] <= element['rect'][1] < row[1] + max(row[3], 1)]

    def Field(self, key):
        return next(element for element in self.FieldElements(key) if 'input_text' in element)

    def FieldText(self, key):
        return [element.get('text') for element in self.FieldElements(key) if 'text' in element]

    def Choice(self, key, text):
        dropdown = next(element for element in self.FieldElements(key) if element['name'] == 'Dropdown')
        self.Click(dropdown['rect'])
        options = [element for element in self.Elements() if element.get('text') == text]
        assert options, ('No native dropdown option', key, text)
        self.Click(options[-1]['rect'])

    def SetSection(self, title, expanded):
        elements = self.InspectorElements()
        titles = [i for i, element in enumerate(elements) if element.get('text', '').casefold() == title.casefold()]
        if not titles:
            return
        title_index = titles[0]
        label = elements[title_index]
        section = next(element for element in reversed(elements[:title_index]) if element['name'] == 'CollapsibleView')
        is_expanded = section['rect'][3] > 32
        if is_expanded != expanded:
            self.Click(label['rect'])
            time.sleep(.3)

    def PrepareInspector(self, *expanded):
        for title in ('Transform', 'Persistent ID', 'Hierarchy', 'Rigid Body', 'Collider'):
            self.SetSection(title, title in expanded)

    def Select(self, name, ctrl=False, search=None):
        if not ctrl:
            self.Type(self.Find(name='WorldOutlineSearch')['rect'], name if search is None else search)
        elements = self.Elements()
        label_index = next(i for i, element in enumerate(elements) if element.get('text') == name)
        row = next(element for element in reversed(elements[:label_index]) if element['name'].startswith('TreeRow_'))
        self.Click(row['rect'], ctrl)

    def AddComponents(self, name):
        self.Select(name)
        for component in ('Collider', 'Rigid Body'):
            self.Click(self.Find(text='Add Component')['rect'])
            self.Type(self.FindInput('Search components...')['rect'], component)
            self.Click(self.Find(text=component)['rect'])
        self.PrepareInspector('Rigid Body')

    def RemoveComponent(self, title):
        elements = self.InspectorElements()
        index = next(i for i, element in enumerate(elements) if element.get('text', '').casefold() == title.casefold())
        row_y = elements[index]['rect'][1]
        action = next(element for element in elements[index:] if element['name'] == 'ComponentActions' and
                      abs(element['rect'][1] - row_y) < 20)
        self.Click(action['rect'])
        self.Click(self.Find(text='Remove Component')['rect'])

    def FlushInputs(self):
        (self._output / 'native-input.json').write_text(json.dumps(self._inputs, indent=2))

    def SaveGeometry(self, label):
        (self._output / (label + '-geometry.json')).write_text(json.dumps(self.Geometry(), indent=2))

    def Check(self, result, label, condition, actual=None):
        result.setdefault('checks', []).append(dict(label=label, status='PASS' if condition else 'FAIL', actual=actual))
        assert condition, (label, actual)

    def Capture(self, label):
        self.Rpc('render.capture_window', dict(output_directory=str(self._output / label)))
        for _ in range(100):
            status = self.Rpc('render.capture_status')
            if status['state'] == 'completed':
                return status
            assert status['state'] not in ('failed', 'cancelled'), status
            time.sleep(.15)
        raise TimeoutError(label)

    def Close(self):
        (self._output / 'native-input.json').write_text(json.dumps(self._inputs, indent=2))
        for key in (0x11, 0x10, 0x12):
            self._user.keybd_event(key, 0, 2, 0)
        self._user.SetWindowPos(self._handle, -1 if self._was_topmost else -2, self._rect.left, self._rect.top,
                               self._rect.right - self._rect.left, self._rect.bottom - self._rect.top, 0x10)
        self._user.SetCursorPos(self._cursor.x, self._cursor.y)
        self._user.SetForegroundWindow(self._foreground)


def RunTheme(project, output, theme, probe_only=False, handoff=False):
    driver = EditorDriver(project, output)
    result = dict(status='FAIL', theme=theme, pid=driver._session['pid'], dpi=driver._dpi,
                  input_scope='OS keyboard and mouse events, native WM_CHAR text routed through the Editor window')
    try:
        result['theme_applied'] = driver.Rpc('editor.theme', dict(preset=theme))
        driver.Rpc('editor.activate_panel', dict(type_name='Ailu::Editor::WorldOutline'))
        driver.Rpc('editor.activate_panel', dict(type_name='Ailu::Editor::ObjectDetail'))
        result['initial'] = driver.Rpc('editor.get_state')
        driver.Select('UI_Edit_A')
        result['selected'] = driver.Rpc('editor.get_state')
        if not probe_only:
            driver.AddComponents('UI_Edit_A')
            result['after_add'] = driver.Rpc('editor.get_state')
            driver.Check(result, 'body created after native add', result['after_add']['physics3d_bodies'] ==
                         result['initial']['physics3d_bodies'] + 1, result['after_add'])
            driver.Type(driver.Field('_mass')['rect'], '2.5')
            driver.Check(result, 'mass native commit', driver.Field('_mass')['input_text'] == '2.5000')
            driver.Chord(ord('Z'))
            driver.Check(result, 'mass undo', driver.Field('_mass')['input_text'] == '1.0000')
            driver.Chord(ord('Z'), shift=True)
            driver.Check(result, 'mass redo', driver.Field('_mass')['input_text'] == '2.5000')
            driver.Type(driver.Field('_mass')['rect'], '-2')
            error = driver.Find(name='_mass:error')
            driver.Check(result, 'invalid mass retained with message',
                         driver.Field('_mass')['input_text'] == '-2' and bool(error.get('text')), error)
            result['invalid_capture'] = driver.Capture(theme.lower() + '-invalid-mass')
            driver.Type(driver.Field('_mass')['rect'], '2.5')
            revision = driver.Rpc('editor.get_state')['scene_edit_revision']
            driver.Check(result, 'velocity readonly',
                         all('input_text' not in element for element in driver.FieldElements('_velocity[0]')))
            driver.SaveGeometry('readonly')
            driver.Check(result, 'readonly refresh clean', driver.Rpc('editor.get_state')['scene_edit_revision'] == revision)
            driver.Choice('_motion', 'Static')
            driver.Check(result, 'static mass disabled and retained', not driver.Field('_mass')['enabled'] and
                         driver.Field('_mass')['input_text'] == '2.5000')
            driver.Choice('_motion', 'Dynamic')
            driver.PrepareInspector('Collider')
            driver.Choice('_type', 'Capsule')
            driver.Check(result, 'shape native capsule', 'Capsule' in driver.FieldText('_type'))
            driver.Type(driver.Field('_center[0]')['rect'], '.25')
            driver.Type(driver.Field('height')['rect'], '1.2')
            driver.Choice('axis', 'Z')
            driver.Check(result, 'capsule center length axis', driver.Field('_center[0]')['input_text'] == '0.2500' and
                         driver.Field('height')['input_text'] == '1.2000' and 'Z' in driver.FieldText('axis'))
            driver.Chord(ord('Z'))
            driver.Check(result, 'axis undo', 'Y' in driver.FieldText('axis'))
            driver.Chord(ord('Z'), shift=True)
            driver.Check(result, 'axis redo', 'Z' in driver.FieldText('axis'))
            driver.Choice('_type', 'Sphere')
            driver.Chord(ord('Z'))
            driver.Check(result, 'shape coupled undo', 'Capsule' in driver.FieldText('_type') and
                         driver.Field('height')['input_text'] == '1.2000' and 'Z' in driver.FieldText('axis'))
            driver.Chord(ord('Z'), shift=True)
            driver.Check(result, 'shape redo sphere', 'Sphere' in driver.FieldText('_type') and
                         not any(element['name'] == 'height' for element in driver.InspectorElements()))
            bodies_before_remove = driver.Rpc('editor.get_state')['physics3d_bodies']
            driver.RemoveComponent('Collider')
            driver.Check(result, 'remove collider native', not any(element.get('text', '').casefold() == 'collider' for element in driver.InspectorElements()))
            driver.Check(result, 'body removed after native removal', driver.Rpc('editor.get_state')['physics3d_bodies'] == bodies_before_remove - 1)
            driver.Chord(ord('Z'))
            driver.PrepareInspector('Collider')
            driver.Check(result, 'body rebuilt after component undo', driver.Rpc('editor.get_state')['physics3d_bodies'] == bodies_before_remove)
            driver.Check(result, 'remove collider undo', 'Sphere' in driver.FieldText('_type'))
            driver.Type(driver.Field('_friction')['rect'], '.2')
            result['single_capture'] = driver.Capture(theme.lower() + '-single-inspector')
            driver.AddComponents('UI_Edit_B')
            driver.PrepareInspector('Collider')
            driver.Type(driver.Field('_friction')['rect'], '.8')
            driver.Select('UI_Edit_A', search='UI_Edit_')
            driver.Select('UI_Edit_B', ctrl=True)
            driver.PrepareInspector('Collider')
            driver.Check(result, 'native multiselection', len(driver.Rpc('editor.get_state')['selection']) == 2)
            driver.Check(result, 'mixed friction', driver.Field('_friction')['input_text'] == '--')
            driver.Type(driver.Field('_friction')['rect'], '.4')
            driver.Check(result, 'multi friction commit', driver.Field('_friction')['input_text'] == '0.4000')
            driver.Chord(ord('Z'))
            driver.Check(result, 'one undo restores both friction values', driver.Field('_friction')['input_text'] == '--')
            driver.Select('UI_Edit_A')
            driver.PrepareInspector('Collider')
            driver.Check(result, 'first friction restored', driver.Field('_friction')['input_text'] == '0.2000')
            driver.Select('UI_Edit_B')
            driver.PrepareInspector('Collider')
            driver.Check(result, 'second friction restored', driver.Field('_friction')['input_text'] == '0.8000')
            result['after_multi'] = driver.Rpc('editor.get_state')
        result['capture'] = driver.Capture(theme.lower() + '-inspector')
        result['final'] = driver.Rpc('editor.get_state')
        driver.SaveGeometry('final')
        result['status'] = 'PASS'
        if handoff and theme == 'Light':
            (output / 'handoff-ready.json').write_text(json.dumps(dict(pid=driver._session['pid'], pipe=driver._session['pipe_name'],
                                                                       project=str(project), state=result['final']), indent=2))
            for _ in range(1800):
                if (output / 'handoff-complete.json').exists(): break
                time.sleep(.5)
            else: raise TimeoutError('Root Light handoff completion')
    except Exception as error:
        result['error'] = repr(error)
        result['traceback'] = traceback.format_exc()
        try:
            result['failure_capture'] = driver.Capture('failure')
            driver.SaveGeometry('failure')
        except Exception as capture_error:
            result['capture_error'] = repr(capture_error)
    finally:
        (output / 'report.json').write_text(json.dumps(result, indent=2))
        driver.Close()
    return result


def Launch(args):
    args.output.mkdir(parents=True, exist_ok=False)
    stage = args.editor_directory.resolve()
    assert str(stage).lower().startswith('f:\\ailuengine\\testartifacts\\'), stage
    source = args.source_project.resolve()
    native_root = args.native_project.resolve()
    assert not native_root.exists(), 'NativeProject root must be fresh'
    native_root.mkdir(parents=True)
    config_path = stage / 'EditorConfig.json'
    config_backup = config_path.read_bytes()
    user = ctypes.windll.user32
    user.GetForegroundWindow.restype = wintypes.HWND
    user.SetForegroundWindow.argtypes = [wintypes.HWND]
    user.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
    foreground = user.GetForegroundWindow()
    cursor = wintypes.POINT()
    user.GetCursorPos(ctypes.byref(cursor))
    results = []
    try:
        for theme in (['Light', 'Dark'] if args.theme == 'Both' else [args.theme]):
            project = native_root / theme
            shutil.copytree(source, project, ignore=shutil.ignore_patterns('editor_session.json'))
            project_file = next(project.glob('*.ailuproject'))
            run = args.output / theme
            run.mkdir()
            dock = run / 'dock_layout.json'
            shutil.copy2(Path(__file__).resolve().parents[1] / 'Editor/dock_layout.json', dock)
            config = json.loads(config_backup)
            config['_scene_path'] = 'project://Scenes/JoltDelivery.almap'
            config['_window_size'] = [1920, 1080]
            config['_theme_preset'] = theme
            config_path.write_text(json.dumps(config, indent=2))
            command = [str(stage / 'Editor.exe'), str(project_file), '--scene', 'project://Scenes/JoltDelivery.almap',
                       '--dock-layout', str(dock)]
            metadata = dict(command=command, project=str(project),
                            scene_before_sha256=hashlib.sha256((project / 'Assets/Scenes/JoltDelivery.almap').read_bytes()).hexdigest(),
                            editor_sha256=hashlib.sha256((stage / 'Editor.exe').read_bytes()).hexdigest(),
                            engine_sha256=hashlib.sha256((stage / 'Engine_d.dll').read_bytes()).hexdigest())
            (run / 'launch.json').write_text(json.dumps(metadata, indent=2))
            startup = subprocess.STARTUPINFO()
            startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startup.wShowWindow = 0
            with (run / 'stdout.log').open('w') as stdout, (run / 'stderr.log').open('w') as stderr:
                process = subprocess.Popen(command, cwd=run, stdout=stdout, stderr=stderr, startupinfo=startup)
                try:
                    for _ in range(240):
                        assert process.poll() is None, ('Editor startup exit', process.returncode)
                        session_file = project / '.ailu/editor_session.json'
                        if session_file.exists():
                            session = json.loads(session_file.read_text())
                            if session['pid'] == process.pid:
                                break
                        time.sleep(.5)
                    else:
                        raise TimeoutError('Editor session startup')
                    time.sleep(3)
                    result = RunTheme(project, run / 'native', theme, args.probe_only, args.handoff_light)
                    results.append(result)
                finally:
                    if process.poll() is None:
                        handles = []
                        callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
                        def Find(handle, _):
                            pid = wintypes.DWORD()
                            user.GetWindowThreadProcessId(handle, ctypes.byref(pid))
                            if pid.value == process.pid:
                                handles.append(handle)
                            return True
                        user.EnumWindows(callback(Find), 0)
                        for handle in handles:
                            user.PostMessageW(handle, 0x10, 0, 0)
                        try:
                            process.wait(timeout=90)
                        except subprocess.TimeoutExpired:
                            (run / 'shutdown-failure.json').write_text(json.dumps(dict(pid=process.pid, status='FAIL', reason='No natural WM_CLOSE exit')))
                            raise
                    (run / 'exit.json').write_text(json.dumps(dict(editor_exit=process.returncode, residual_process=process.poll() is None)))
                    assert process.returncode == 0, ('Editor natural exit failed', process.returncode)
    finally:
        config_path.write_bytes(config_backup)
        user.SetCursorPos(cursor.x, cursor.y)
        user.SetForegroundWindow(foreground)
        restoration = dict(editor_config_restored=config_path.read_bytes() == config_backup,
                           foreground_before=foreground, foreground_after=user.GetForegroundWindow(),
                           cursor_before=[cursor.x, cursor.y])
        after = wintypes.POINT()
        user.GetCursorPos(ctypes.byref(after))
        restoration['cursor_after'] = [after.x, after.y]
        (args.output / 'restoration.json').write_text(json.dumps(restoration, indent=2))
        (args.output / 'report.json').write_text(json.dumps(results, indent=2))
    return all(result['status'] == 'PASS' for result in results) and bool(results)


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--project', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--theme', choices=['Light', 'Dark', 'Both'], default='Both')
    parser.add_argument('--probe-only', action='store_true')
    parser.add_argument('--handoff-light', action='store_true')
    parser.add_argument('--editor-directory', type=Path)
    parser.add_argument('--source-project', type=Path)
    parser.add_argument('--native-project', type=Path)
    args = parser.parse_args()
    if args.editor_directory:
        assert args.source_project and args.native_project
        passed = Launch(args)
    else:
        assert args.project and args.theme != 'Both'
        passed = RunTheme(args.project, args.output, args.theme, args.probe_only, args.handoff_light)['status'] == 'PASS'
    raise SystemExit(0 if passed else 1)


if __name__ == '__main__':
    Main()
