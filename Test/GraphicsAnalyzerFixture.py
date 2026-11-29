"""Create the private M2 camera fixture through the specified Editor session; performs no native input."""
import argparse
import ctypes
from ctypes import wintypes
import json
import msvcrt
import os
from pathlib import Path
import struct
import sys
import time


kCameraName = 'M2 Preview Camera'
kCameraType = 'Ailu.ECS.CCamera'


def WriteJson(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')


class FixtureClient:
    def __init__(self, project, expected_pid, output):
        self._project_file = project.resolve() if project.suffix.lower() == '.ailuproject' else None
        self._project = self._project_file.parent if self._project_file else project.resolve()
        self._expected_pid = expected_pid
        self._output = output
        self._records = []
        self._session = self.ReadSession()
        self._kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        self._kernel.PeekNamedPipe.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                                              ctypes.c_void_p, ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
        self._kernel.PeekNamedPipe.restype = wintypes.BOOL
        WriteJson(output / 'session.json', self._session)

    def ReadSession(self):
        session = json.loads((self._project / '.ailu/editor_session.json').read_text(encoding='utf-8-sig'))
        if session.get('pid') != self._expected_pid:
            raise RuntimeError('Refusing session PID mismatch')
        actual_project = Path(session['project_path']).resolve()
        # EditorApp publishes CurrentProject().RootDirectory(), not the .ailuproject filename.
        if actual_project != self._project:
            raise RuntimeError('Refusing session project_path mismatch')
        if not str(session.get('pipe_name', '')).startswith('\\\\.\\pipe\\'):
            raise RuntimeError('Refusing invalid session pipe_name')
        return session

    def ReadExact(self, pipe, size, deadline):
        result = bytearray()
        native_handle = wintypes.HANDLE(msvcrt.get_osfhandle(pipe.fileno()))
        while len(result) < size:
            if time.monotonic() >= deadline:
                raise TimeoutError('Editor RPC response deadline exceeded; mutation will not be retried')
            available = wintypes.DWORD()
            if not self._kernel.PeekNamedPipe(native_handle, None, 0, None, ctypes.byref(available), None):
                raise ctypes.WinError(ctypes.get_last_error())
            if not available.value:
                time.sleep(0.02)
                continue
            part = pipe.read(min(size - len(result), available.value))
            if not part:
                raise RuntimeError('Editor disconnected before complete response')
            result.extend(part)
        return bytes(result)

    def Rpc(self, method, arguments):
        session = self.ReadSession()
        if any(session.get(key) != self._session.get(key) for key in ('session_id', 'pipe_name')):
            raise RuntimeError('Editor session changed during fixture preparation')
        request = dict(request_id=len(self._records) + 1, method=method, arguments=arguments,
                       context=dict(caller='GraphicsAnalyzerM2Fixture', allow_write=True, allow_destructive=False, interactive=False))
        record = dict(request=request)
        self._records.append(record)
        try:
            deadline = time.monotonic() + 20.0
            while True:
                try:
                    pipe = open(session['pipe_name'], 'r+b', buffering=0)
                    break
                except OSError:
                    if time.monotonic() >= deadline:
                        raise
                    time.sleep(0.1)  # Retry connection only, before sending any mutation.
            with pipe:
                body = json.dumps(request).encode('utf-8')
                packet = struct.pack('<I', len(body)) + body
                if pipe.write(packet) != len(packet):
                    raise RuntimeError('Incomplete RPC write; mutation will not be retried')
                length = struct.unpack('<I', self.ReadExact(pipe, 4, deadline))[0]
                if not 0 < length <= 16 * 1024 * 1024:
                    raise RuntimeError('Invalid RPC response length')
                result = json.loads(self.ReadExact(pipe, length, deadline))
            record['response'] = result
            if result.get('request_id') != request['request_id'] or not result.get('success'):
                raise RuntimeError('Editor RPC failed: ' + json.dumps(result))
            return result['data']
        except Exception as error:
            record['error'] = str(error)
            raise
        finally:
            WriteJson(self._output / 'rpc.json', self._records)

    def QueryCamera(self):
        result = self.Rpc('scene.query_entities', dict(name=kCameraName, name_match='exact', limit=2))
        if result['has_more'] or len(result['items']) > 1:
            raise RuntimeError('Refusing duplicate M2 Preview Camera entities')
        return result['items']

    def Prepare(self):
        items = self.QueryCamera()
        created = not items
        if created:
            self.Rpc('scene.create_entity', dict(name=kCameraName))
            items = self.QueryCamera()  # Direct create currently returns null, not the documented GUID.
            if len(items) != 1:
                raise RuntimeError('Created camera entity was not uniquely observable')
            self.Rpc('scene.add_component', dict(entity_guid=items[0]['entity_guid'], component_type=kCameraType))
        elif kCameraType not in items[0]['component_types']:
            raise RuntimeError('Refusing same-name existing entity without CCamera')
        verified = self.QueryCamera()
        if len(verified) != 1 or kCameraType not in verified[0]['component_types']:
            raise RuntimeError('Camera component creation was not independently observable')
        return dict(status='PASS', pid=self._expected_pid, project=str(self._project), created=created,
                    camera=verified[0], scene_saved=False, geometry_created=False,
                    next_step='Native-click this entity in WorldOutline while SceneView is visible to enable camera preview.')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True, help='Private project directory or .ailuproject path')
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--output', type=Path, required=True, help='Fresh evidence directory')
    args = parser.parse_args()
    if os.name != 'nt' or args.expected_pid <= 0:
        parser.error('A positive expected PID and Windows are required')
    args.output.mkdir(parents=True, exist_ok=False)
    try:
        report = FixtureClient(args.project, args.expected_pid, args.output).Prepare()
        WriteJson(args.output / 'fixture.json', report)
        print(json.dumps(report, ensure_ascii=False))
        return 0
    except Exception as error:
        WriteJson(args.output / 'fixture.json', dict(status='FAIL', error=str(error), pid=args.expected_pid))
        print(str(error), file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(Main())
