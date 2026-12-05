"""Explicit packaged Player smoke; default Build/Verify remain static and do not use this runner.

Import PlayerRun(package, output, verify_tool, ...) and use PrepareRun/Initialize/Capture/Close/Cleanup.
The caller owns desktop/GPU coordination and any native input. Cleanup terminates only this object's Popen handle.
Game-specific image regions and gameplay assertions belong to the sample driver, not this generic probe transport.
"""

import sys
sys.dont_write_bytecode = True  # Acceptance imports must not create checkout-local caches.

import argparse
import base64
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import time
import uuid


kArtifactRoot = Path('F:/AiluEngine/TestArtifacts')
kPhaseFiles = {'loading': 'started.json', 'init': 'initialized.json', 'first-frame': 'first-frame.json',
               'loop-exited': 'loop-exited.json', 'exit': 'finalized.json'}
kPhaseAliases = {'started': 'loading', 'initialized': 'init', 'first_frame': 'first-frame', 'finalized': 'exit'}


class PhaseFailure(RuntimeError):
    def __init__(self, phase, reason, message):
        super().__init__(message)
        self.phase, self.reason = phase, reason


def Fingerprint(path):
    digest = hashlib.sha256()
    with Path(path).open('rb') as source:
        for block in iter(lambda: source.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def ReadJson(path):
    return json.loads(Path(path).read_text(encoding='utf-8-sig'))


def SaveJson(path, value):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + '.' + uuid.uuid4().hex + '.tmp')
    temporary.write_text(json.dumps(value, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
    for attempt in range(5):
        try:
            temporary.replace(path)
            return
        except OSError as error:
            if getattr(error, 'winerror', None) not in (5, 32, 33) or attempt == 4:
                raise
            time.sleep(0.005)


def RejectLinks(path):
    path = Path(path).absolute()
    for candidate in (path, *path.parents):
        if candidate.exists() and (candidate.is_symlink() or getattr(candidate.stat(), 'st_file_attributes', 0) & 0x400):
            raise ValueError(f'Reparse/linked path is not an independent run input: {candidate}')


def Inventory(root):
    root = Path(root)
    RejectLinks(root)
    files = {}
    for directory, directories, names in os.walk(root, followlinks=False):
        for name in directories + names:
            RejectLinks(Path(directory) / name)
        for name in names:
            path = Path(directory) / name
            files[path.relative_to(root).as_posix()] = {'size': path.stat().st_size, 'sha256': Fingerprint(path)}
    return dict(sorted(files.items()))


def CleanEnvironment():
    environment = {key: value for key, value in os.environ.items() if not key.upper().startswith(('AILU_', 'LUA_'))}
    windows = Path(os.environ.get('SystemRoot', 'C:/Windows'))
    environment['PATH'] = os.pathsep.join((str(windows / 'System32'), str(windows)))
    return environment


class PlayerDeliveryRun:
    def __init__(self, package, output, verify_tool, expected_scene=None, unavailable_source_roots=(), timeouts=None, desktop_modules=(),
                 graphics_mode='windowed'):
        if graphics_mode not in ('windowed', 'hidden-compat'):
            raise ValueError('Unsupported Player probe graphics mode')
        self.graphics_mode = graphics_mode
        self.package = Path(package).absolute()
        self.output = Path(output).absolute()
        self.verify_tool = Path(verify_tool).absolute()
        self.expected_scene = expected_scene
        self.desktop_modules = {Path(path).resolve(strict=True): Fingerprint(path) for path in desktop_modules}
        for path in self.desktop_modules:
            RejectLinks(path)
        self.unavailable_source_roots = [Path(root).absolute() for root in unavailable_source_roots]
        self.run_id = uuid.uuid4().hex
        self.timeouts = {'loading': 30, 'init': 120, 'first-frame': 60, 'exit': 30, **(timeouts or {})}
        self.runtime_directory = self.output / 'package'
        self.probe_directory = self.output / 'probe'
        self.cwd = self.output / 'logs'
        self.process = None
        self._streams = []
        self._events = []
        self._event_offset = 0
        self._event_file = None
        self._prepared = False
        self._owns_output = False
        self._cleaned = False
        self._identity_checked = False
        self._requested_captures = {'first'}
        self._start_ns = 0
        self.record = {'schema_version': 1, 'run_id': self.run_id, 'static': {'status': 'not_run'},
                       'runtime': {'status': 'not_run'}, 'phases': {}, 'captures': {}, 'cleanup': {}}

    @property
    def root(self):
        return self.output

    @property
    def probe(self):
        return self.probe_directory

    @property
    def pid(self):
        return self.process.pid if self.process is not None else None

    @property
    def window_handle(self):
        return int(self.record['phases'].get('init', {}).get('hwnd', 0))

    def _CheckUnavailableSources(self):
        for root in self.unavailable_source_roots:
            if root.exists():
                raise ValueError(f'Source isolation requires this root to be unavailable: {root}')
        self.record['source_isolation'] = {'confirmed': bool(self.unavailable_source_roots),
                                           'unavailable_roots': [str(root) for root in self.unavailable_source_roots]}

    def PrepareRun(self):
        if self._prepared:
            raise ValueError('Run already prepared')
        if os.name != 'nt' or ctypes.sizeof(ctypes.c_void_p) != 8:
            raise ValueError('Use 64-bit Python on Windows for the actual AMD64 Player')
        RejectLinks(self.output)
        if self.output.exists() or not self.output.resolve().is_relative_to(kArtifactRoot.resolve()):
            raise ValueError('Choose a fresh output directory under F:/AiluEngine/TestArtifacts')
        RejectLinks(self.package)
        if not self.package.is_dir() or self.output.resolve().is_relative_to(self.package.resolve()):
            raise ValueError('Run output must be outside the original package')
        if not self.verify_tool.is_file():
            raise ValueError('An explicit AiluBuild executable is required')
        self._CheckUnavailableSources()
        self.original_inventory = Inventory(self.package)
        self.output.mkdir(parents=True)
        self._owns_output = True
        shutil.copytree(self.package, self.runtime_directory, copy_function=shutil.copy2)
        self.copy_inventory = Inventory(self.runtime_directory)
        if self.original_inventory != self.copy_inventory:
            raise ValueError('Private package copy differs from the original bytes')
        self.config = ReadJson(self.runtime_directory / 'player.json')
        self.engine_config = ReadJson(self.runtime_directory / 'EngineConfig.json')
        self.suite = ReadJson(self.runtime_directory / 'RuntimeSuite.json')
        suite_names = {Path(item['path']).name.casefold() for item in self.suite['files']}
        if any(path.name.casefold() in suite_names for path in self.desktop_modules):
            raise ValueError('Desktop module exceptions cannot replace a declared runtime suite component')
        self.executable = (self.runtime_directory / self.suite['player']).resolve(strict=True)
        self.engine = (self.runtime_directory / self.suite['engine']).resolve(strict=True)
        for path in (self.executable, self.engine):
            if not path.is_relative_to(self.runtime_directory.resolve()):
                raise ValueError('Runtime suite executable/Engine escapes the private package')
        self.expected_scene = self.expected_scene or self.config['startupScene']
        if self.expected_scene != self.config['startupScene']:
            raise ValueError('Expected scene differs from the unchanged packaged launch configuration')
        manifest = ReadJson(self.runtime_directory / self.config['manifest'])
        self.expected_scene_guid = manifest['startupSceneGuid']
        self.cwd.mkdir()
        self.record.update(package=str(self.package), private_package=str(self.runtime_directory), cwd=str(self.cwd),
                           executable=str(self.executable), expected_scene=self.expected_scene, expected_scene_guid=self.expected_scene_guid,
                           build_id=manifest['buildId'], runtime_suite_id=self.suite['suiteId'], copy_bytes_equal=True,
                           inventory=self.original_inventory, environment={'PATH': CleanEnvironment()['PATH'], 'AILU_variables_removed': True})
        # These are deliberately stale and outside the fresh probe directory. Neither is a success signal.
        SaveJson(self.output / 'ready.json', {'schema_version': 1, 'run_id': 'stale-run', 'pid': 0, 'ready': True, 'first_frame': True})
        (self.output / 'old-frame.png').write_bytes(base64.b64decode(
            'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+a1xkAAAAASUVORK5CYII='))
        SaveJson(self.output / 'inventory.json', self.record)
        verify_directory = self.output / 'verify'
        verify_directory.mkdir()
        report = verify_directory / 'report.json'
        command = [str(self.verify_tool), 'verify', '--package', str(self.runtime_directory), '--report', str(report)]
        with (verify_directory / 'stdout.log').open('wb') as stdout, (verify_directory / 'stderr.log').open('wb') as stderr:
            child = subprocess.Popen(command, cwd=verify_directory, env=CleanEnvironment(), stdout=stdout, stderr=stderr,
                                     creationflags=subprocess.CREATE_NO_WINDOW)
            try:
                exit_code = child.wait(timeout=300)
            except BaseException:
                if child.poll() is None:
                    child.kill()
                child.wait(timeout=10)
                raise
        verification = ReadJson(report).get('verification', {}) if report.is_file() else {}
        self.record['static'] = {'status': 'passed' if exit_code == 0 else 'failed', 'pid': child.pid,
                                 'exit_code': exit_code, 'report': str(report), 'verification': verification}
        if exit_code != 0 or not verification.get('success') or verification.get('runtime') != 'not_run' or any(
                verification.get(phase) != 'passed' for phase in ('structure', 'runtimeSuite', 'staticDependencies')):
            raise ValueError('Independent static Verify did not pass all static phases with runtime=not_run')
        if Path(verification['player']).resolve() != self.executable:
            raise ValueError('Verify did not identify the exact suite-declared Player executable')
        if Inventory(self.runtime_directory) != self.copy_inventory or Inventory(self.package) != self.original_inventory:
            raise ValueError('Static Verify changed package bytes')
        self._prepared = True
        SaveJson(self.output / 'result.json', self.record)
        return self

    def Start(self):
        if not self._prepared or self.process is not None or self.probe_directory.exists():
            raise ValueError('Start requires one prepared run and an absent fresh probe directory')
        self._CheckUnavailableSources()
        self._streams = [(self.cwd / 'stdout.log').open('wb'), (self.cwd / 'stderr.log').open('wb')]
        command = [str(self.executable), '--run-probe', self.run_id, str(self.probe_directory)]
        if self.graphics_mode == 'hidden-compat':
            command += ['--graphics', 'hidden-compat']
        self._start_ns = time.time_ns()
        self.process = subprocess.Popen(command, cwd=self.cwd, env=CleanEnvironment(), stdout=self._streams[0], stderr=self._streams[1],
                                        creationflags=subprocess.CREATE_NO_WINDOW)
        self.record['runtime'] = {'status': 'running', 'pid': self.pid, 'command': command, 'started_unix_ns': self._start_ns}
        SaveJson(self.output / 'result.json', self.record)
        return self.process

    def _ReadRecord(self, path):
        RejectLinks(path)
        data = ReadJson(path)
        if data.get('schema_version') != 1 or data.get('run_id') != self.run_id or data.get('pid') != self.pid:
            raise ValueError(f'Stale or unrelated process evidence: {path}')
        if path.stat().st_mtime_ns < self._start_ns - 1_000_000_000:
            raise ValueError(f'Evidence predates the owned process: {path}')
        timestamp = data.get('timestamp_unix_ms', 0)
        if timestamp < self._start_ns / 1_000_000 - 1000 or timestamp > time.time_ns() / 1_000_000 + 1000:
            raise ValueError(f'Probe event timestamp does not identify this run: {path}')
        return data

    def _CheckProcessIdentity(self, force=False):
        if self._identity_checked and not force:
            return
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        psapi = ctypes.WinDLL('psapi', use_last_error=True)
        kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
        kernel.GetProcessTimes.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.FILETIME), ctypes.POINTER(wintypes.FILETIME),
                                          ctypes.POINTER(wintypes.FILETIME), ctypes.POINTER(wintypes.FILETIME)]
        psapi.EnumProcessModulesEx.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.HMODULE), wintypes.DWORD,
                                              ctypes.POINTER(wintypes.DWORD), wintypes.DWORD]
        psapi.GetModuleFileNameExW.argtypes = [wintypes.HANDLE, wintypes.HMODULE, wintypes.LPWSTR, wintypes.DWORD]
        handle = kernel.OpenProcess(0x410, False, self.pid)
        if not handle:
            raise OSError(ctypes.get_last_error(), 'Cannot inspect the owned Player process')
        try:
            name, size = ctypes.create_unicode_buffer(32768), wintypes.DWORD(32768)
            if not kernel.QueryFullProcessImageNameW(handle, 0, name, ctypes.byref(size)) or Path(name.value).resolve() != self.executable:
                raise ValueError('Actual process image differs from the verified Player')
            times = [wintypes.FILETIME() for _ in range(4)]
            if not kernel.GetProcessTimes(handle, *[ctypes.byref(value) for value in times]):
                raise OSError(ctypes.get_last_error(), 'Cannot read Player process creation time')
            created_unix = ((times[0].dwHighDateTime << 32) | times[0].dwLowDateTime) / 10_000_000 - 11644473600
            if created_unix < self._start_ns / 1_000_000_000 - 1 or created_unix > time.time() + 1:
                raise ValueError('PID creation time does not identify this run')
            modules, needed = (wintypes.HMODULE * 2048)(), wintypes.DWORD()
            if not psapi.EnumProcessModulesEx(handle, modules, ctypes.sizeof(modules), ctypes.byref(needed), 3) or needed.value > ctypes.sizeof(modules):
                raise OSError(ctypes.get_last_error(), 'Cannot enumerate all owned Player modules')
            paths = []
            for module in modules[:needed.value // ctypes.sizeof(wintypes.HMODULE)]:
                name = ctypes.create_unicode_buffer(32768)
                if not psapi.GetModuleFileNameExW(handle, module, name, len(name)):
                    raise OSError(ctypes.get_last_error(), 'Cannot identify a loaded Player module')
                paths.append(Path(name.value).resolve())
            if self.engine not in paths:
                raise ValueError('The actual loaded Engine module is not the verified packaged Engine')
            runtime_files = {Path(item['path']).name.casefold(): item['path'] for item in self.suite['files']
                             if item['role'] in ('player', 'engine', 'dependency')}
            observed_runtime = []
            for path in paths:
                relative = runtime_files.get(path.name.casefold())
                if relative is None:
                    continue
                expected = (self.runtime_directory / relative).resolve(strict=True)
                if path != expected or Fingerprint(path) != self.copy_inventory[relative]['sha256']:
                    raise ValueError(f'Loaded runtime module differs from the verified suite: {path}, expected {expected}')
                observed_runtime.append({'path': str(path), 'sha256': self.copy_inventory[relative]['sha256']})
            self.record['observed_runtime_modules'] = observed_runtime
            windows = Path(os.environ.get('SystemRoot', 'C:/Windows')).resolve()
            foreign = [path for path in paths if not path.is_relative_to(windows) and not path.is_relative_to(self.runtime_directory.resolve())]
            unexpected = [str(path) for path in foreign if path not in self.desktop_modules or Fingerprint(path) != self.desktop_modules[path]]
            if unexpected:
                raise ValueError(f'Loaded unrecorded non-system modules outside the isolated package: {unexpected}')
            self.record['desktop_extensions'] = [{'path': str(path), 'sha256': self.desktop_modules[path]} for path in foreign]
            identities = []
            for path in (self.executable, self.engine):
                relative = path.relative_to(self.runtime_directory.resolve()).as_posix()
                actual_hash = Fingerprint(path)
                if actual_hash != self.copy_inventory[relative]['sha256']:
                    raise ValueError('Actual loaded component bytes differ from the prepared package')
                identities.append({'path': str(path), 'sha256': actual_hash})
            self.record['process_identity'] = {'pid': self.pid, 'created_unix': created_unix, 'components': identities,
                                                'loaded_modules': [str(path) for path in paths]}
            self.record.setdefault('process_identity_checks', []).append(self.record['process_identity'])
            self._identity_checked = True
        finally:
            kernel.CloseHandle(handle)

    def WaitForPhase(self, phase, timeout=120):
        phase = kPhaseAliases.get(phase, phase)
        if phase not in kPhaseFiles or self.process is None:
            raise ValueError('Unknown phase or Player not started')
        path = self.probe_directory / kPhaseFiles[phase]
        deadline = time.monotonic() + timeout
        while True:
            if path.is_file():
                data = self._ReadRecord(path)
                if data.get('phase') != path.stem:
                    raise ValueError(f'Probe event phase differs from its expected protocol file: {path}')
                for key, expected in (('exe_path', self.executable), ('engine_path', self.engine), ('package_root', self.runtime_directory.resolve())):
                    if Path(data.get(key, '')).resolve() != expected:
                        raise ValueError(f'Probe reports an unexpected {key}')
                for key, component in (('exe_sha256', self.executable), ('engine_sha256', self.engine)):
                    relative = component.relative_to(self.runtime_directory.resolve()).as_posix()
                    if data.get(key) != self.copy_inventory[relative]['sha256']:
                        raise ValueError(f'Probe reports unexpected {key}')
                if phase in ('loading', 'init') and self.process.poll() is None:
                    try:
                        self._CheckProcessIdentity()
                    except OSError:
                        if self.process.poll() is None:
                            raise
                        # A fast initialization failure can exit between the event and module enumeration.
                        # Preserve its actual next failed phase; a positive run still requires independent module proof in Close.
                        self.record['process_identity'] = {'pid': self.pid, 'status': 'unavailable_process_exited'}
                if phase == 'init':
                    if data.get('scene_uri') != self.expected_scene or data.get('scene_guid') != self.expected_scene_guid or not int(data.get('hwnd', 0)):
                        raise PhaseFailure(phase, 'identity_mismatch', 'Initialized scene/window differs from the expected package scene')
                    self._ValidateWindow(int(data['hwnd']))
                    if data.get('playing') is not True:
                        raise PhaseFailure(phase, 'not_playing', 'The initialized Player did not enter gameplay mode')
                    if data.get('component_identity') != self.suite['playerIdentity'] or data.get('engine_identity') != self.suite['engineIdentity']:
                        raise ValueError('Initialized component identities differ from the verified runtime suite')
                    for key, configured in (('multi_thread_rendering', 'isMultiThreadRender'), ('graphics_jobs', 'enable_graphics_job')):
                        if configured in self.engine_config and data.get(key) != self.engine_config[configured]:
                            raise ValueError(f'Probe changed the packaged {configured} setting')
                    if int(data.get('job_worker_count', 0)) <= 0:
                        raise ValueError('Initialized worker count is missing')
                    for key in ('cache_root', 'user_data_root'):
                        path = Path(data.get(key, '')).resolve()
                        if not path.is_relative_to(self.probe_directory.resolve()):
                            raise ValueError(f'Probe {key} is not isolated outside the package')
                if phase == 'first-frame':
                    data = self._WaitForVisibleStartup(data, deadline)
                self.record['phases'][phase] = data
                return data
            if self.process.poll() is not None:
                raise PhaseFailure(phase, 'premature_exit', f'Player exited {self.process.returncode} before {phase}')
            if time.monotonic() >= deadline:
                raise PhaseFailure(phase, 'timeout', f'Timed out waiting for {phase}')
            time.sleep(0.05)

    def _WaitForVisibleStartup(self, data, deadline):
        # The initial swapchain buffer can precede the first submitted scene packet. It is evidence, never a successful frame.
        attempt = 0
        while True:
            try:
                data['validated_capture'] = self._ValidateCapture(data, data['capture_id'])
                return data
            except PhaseFailure as error:
                if error.reason != 'blank_image':
                    raise
                self.record.setdefault('rejected_startup_captures', []).append(
                    dict(capture_id=data['capture_id'], png=data['png'], png_sha256=data['png_sha256'],
                         engine_frame=data['engine_frame'], reason=error.reason))
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise PhaseFailure('first-frame', 'timeout', 'No nonblank production frame arrived before the startup deadline') from error
                attempt += 1
                capture_id = 'startup-visible-' + str(attempt)
                try:
                    self.RequestCapture(capture_id, remaining)
                except PhaseFailure as capture_error:
                    if capture_error.reason != 'blank_image':
                        raise
                data = self._ReadRecord(self.probe_directory / 'captures' / (capture_id + '.json'))

    def _ValidateWindow(self, window):
        user = ctypes.WinDLL('user32', use_last_error=True)
        user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
        user.IsWindow.argtypes = [wintypes.HWND]
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(window, ctypes.byref(owner))
        if not user.IsWindow(window) or owner.value != self.pid:
            raise ValueError('Probe HWND belongs to another process')

    def _CapturePath(self, value):
        path = Path(value)
        path = path if path.is_absolute() else self.probe_directory / path
        RejectLinks(path)
        path = path.resolve(strict=True)
        if not path.is_relative_to(self.probe_directory.resolve() / 'captures'):
            raise ValueError('Capture evidence escapes this fresh probe run')
        if path.stat().st_mtime_ns < self._start_ns - 1_000_000_000:
            raise ValueError('Capture predates the owned process')
        return path

    def _ValidateCapture(self, data, capture_id):
        if data.get('scene_uri') != self.expected_scene or data.get('scene_guid') != self.expected_scene_guid:
            raise ValueError('Completed capture belongs to a different active scene')
        if data.get('capture_id') != capture_id:
            raise ValueError('Capture ID does not match the requested frame')
        if data.get('selector') != 'MainWindowUI' or data.get('state') != 'completed' or any(
                int(data.get(key, 0)) != 1 for key in ('submitted_frame_count', 'completed_frame_count')):
            raise ValueError('Probe did not complete one production MainWindowUI capture')
        if any(int(data.get(key, 0)) <= 0 for key in ('application_frame', 'graphics_frame', 'cpu_fence', 'gpu_completed_fence')):
            raise ValueError('Completed production frame lacks renderer/fence counters')
        manifest_path = self._CapturePath(data['manifest'])
        png_path = self._CapturePath(data['png'])
        manifest = ReadJson(manifest_path)
        if manifest.get('state') != 'completed' or manifest.get('output_format') != 'png' or len(manifest.get('frames', [])) != 1:
            raise ValueError('Production capture did not finish exactly one PNG frame')
        frame = manifest['frames'][0]
        if int(frame.get('engine_frame', -1)) < 0 or (manifest_path.parent / frame['file']).resolve() != png_path:
            raise ValueError('PNG is not the completed production frame described by its session manifest')
        if int(data.get('engine_frame', -1)) != int(frame['engine_frame']) or int(data.get('session_id', 0)) <= 0:
            raise ValueError('Probe/session production frame counters do not agree')
        if int(data['graphics_frame']) <= int(frame['engine_frame']):
            raise ValueError('Probe did not observe completion of Present for the captured production frame')
        if data.get('png_sha256') != Fingerprint(png_path):
            raise ValueError('Probe PNG digest differs from the completed capture bytes')
        from PIL import Image, ImageStat
        with Image.open(png_path) as image:
            image.load()
            if image.size != (manifest['width'], manifest['height']) or image.size != (data.get('width'), data.get('height')) or min(image.size) < 64:
                raise ValueError('Capture dimensions do not identify a usable Player window')
            gray = image.convert('RGB').convert('L')
            nonblack = 1 - sum(gray.histogram()[:3]) / (image.width * image.height)
            variance = ImageStat.Stat(gray).var[0]
            if nonblack < 0.005 or variance < 0.5:
                raise PhaseFailure('first-frame', 'blank_image', 'Captured Player frame is black or lacks spatial image content')
            pixels = {'width': image.width, 'height': image.height, 'nonblack_fraction': nonblack, 'luminance_variance': variance}
        result = {'manifest': str(manifest_path), 'png': str(png_path), 'png_sha256': Fingerprint(png_path),
                  'session_id': data['session_id'], 'engine_frame': frame['engine_frame'], 'pixels': pixels,
                  'sample_roi_verification': 'not_run'}
        self.record['captures'][capture_id] = result
        return result

    def RequestCapture(self, capture_id, timeout=60):
        if not re.fullmatch(r'[A-Za-z0-9_-]{1,64}', capture_id) or capture_id in self._requested_captures:
            raise ValueError('Choose a new simple capture ID')
        if self.process is None or self.process.poll() is not None or not self.probe_directory.is_dir():
            raise ValueError('Capture requires the owned live Player')
        self._requested_captures.add(capture_id)
        SaveJson(self.probe_directory / 'capture-request.json', {'run_id': self.run_id, 'pid': self.pid, 'capture_id': capture_id})
        path = self.probe_directory / 'captures' / (capture_id + '.json')
        deadline = time.monotonic() + timeout
        while not path.is_file():
            if self.process.poll() is not None:
                raise PhaseFailure('first-frame', 'premature_exit', 'Player exited before the requested capture completed')
            if time.monotonic() >= deadline:
                raise PhaseFailure('first-frame', 'timeout', 'Requested capture did not finish')
            time.sleep(0.05)
        return self._ValidateCapture(self._ReadRecord(path), capture_id)

    def RequestExit(self):
        if self.process is None or self.process.poll() is not None or not self.probe_directory.is_dir():
            return False
        SaveJson(self.probe_directory / 'exit-request.json', {'run_id': self.run_id, 'pid': self.pid})
        self.record['runtime']['exit_requested_unix_ns'] = time.time_ns()
        return True

    def Close(self, timeout=30):
        self._CheckProcessIdentity(force=True)
        self.RequestExit()
        deadline = time.monotonic() + timeout
        try:
            loop = self.WaitForPhase('loop-exited', max(0, deadline - time.monotonic()))
            finalized = self.WaitForPhase('exit', max(0, deadline - time.monotonic()))
        except PhaseFailure as error:
            raise PhaseFailure('exit', error.reason, str(error)) from error
        if loop.get('failed') is not False or loop.get('first_frame_completed') is not True or any(
                finalized.get(key) is not True for key in ('normal_exit', 'success', 'first_frame_completed')):
            raise PhaseFailure('exit', 'finalization_failed', 'Probe did not confirm successful finalization after its completed first frame')
        try:
            code = self.process.wait(timeout=max(0.01, deadline - time.monotonic()))
        except subprocess.TimeoutExpired as error:
            raise PhaseFailure('exit', 'timeout', 'Player finalized but did not exit') from error
        if code != 0:
            raise PhaseFailure('exit', 'exit_code', f'Player exited unsuccessfully: {code}')
        if not self._identity_checked:
            raise ValueError('A positive run requires independently observed live Player/Engine module identities')
        self.record['runtime'].update(status='passed', exit_code=code, normal_exit=True)
        return code

    def CheckScriptLog(self, expected, timeout=10):
        deadline = time.monotonic() + timeout
        while True:
            paths = [path for directory in (self.cwd, self.probe_directory)
                     for pattern in ('*.log', 'FileAppender_log.txt') for path in directory.rglob(pattern)]
            text = '\n'.join(path.read_text(encoding='utf-8-sig', errors='replace') for path in paths)
            if expected in text:
                self.record['script_readiness'] = {'expected_log': expected, 'passed': True, 'files': [str(path) for path in paths]}
                return
            if time.monotonic() >= deadline:
                raise PhaseFailure('init', 'script_readiness_missing', f'Fresh process logs lack the expected script readiness text: {expected}')
            time.sleep(0.1)

    def Initialize(self):
        if not self._prepared:
            self.PrepareRun()
        if self.process is None:
            self.Start()
        self.WaitForPhase('loading', self.timeouts['loading'])
        self.WaitForPhase('init', self.timeouts['init'])
        return self.WaitForPhase('first-frame', self.timeouts['first-frame'])

    def Capture(self, name, timeout=60):
        return self.RequestCapture(name, timeout)

    def Snapshot(self):
        deadline = time.monotonic() + 0.5
        while True:
            try:
                return self._ReadRecord(self.probe_directory / 'snapshot.json')
            except OSError as error:
                if (error.errno not in (2, 13) and getattr(error, 'winerror', None) not in (5, 32, 33)) or time.monotonic() >= deadline:
                    raise
                if self.process.poll() is not None:
                    raise
                time.sleep(0.005)

    def Events(self):
        path = self.probe_directory / 'events.jsonl'
        if not path.is_file():
            return []
        RejectLinks(path)
        # Long playable sessions append many samples. Reparse only complete new records, retaining each record's identity checks.
        with path.open('rb') as stream:
            stat = os.fstat(stream.fileno())
            identity = (stat.st_dev, stat.st_ino)
            if self._event_file not in (None, identity) or stat.st_size < self._event_offset:
                raise ValueError('Gameplay event file changed identity or was truncated during the run')
            self._event_file = identity
            stream.seek(self._event_offset)
            for line in stream:
                if not line.endswith(b'\n'):
                    break
                data = json.loads(line.decode('utf-8-sig'))
                if data.get('schema_version') != 1 or data.get('run_id') != self.run_id or data.get('pid') != self.pid:
                    raise ValueError('Gameplay event belongs to an unrelated run')
                self._events.append(data)
                self._event_offset += len(line)
        return self._events.copy()

    def VerifyOriginal(self):
        unchanged = Inventory(self.package) == self.original_inventory
        self.record['cleanup']['original_package_bytes_unchanged'] = unchanged
        if not unchanged:
            raise ValueError('Original published package changed during the test')
        return True

    def Cleanup(self):
        if self._cleaned:
            return self.record['cleanup']
        forced = False
        if self.process is not None and self.process.poll() is None:
            try:
                self.RequestExit()
            except OSError as error:
                self.record['cleanup']['exit_request_error'] = str(error)
            try:
                self.process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                forced = True
                self.process.kill()  # Exact owned Popen handle; never taskkill/name scans or unrelated process trees.
                self.process.wait(timeout=10)
        for stream in self._streams:
            stream.close()
        self.record['cleanup'].update(forced_owned_process_exit=forced, pid=self.pid,
                                      process_exited=self.process is None or self.process.poll() is not None)
        if self.process is not None:
            self.record['runtime']['exit_code'] = self.process.returncode
        if hasattr(self, 'original_inventory'):
            self.VerifyOriginal()
        self._CheckUnavailableSources()
        self._cleaned = True
        if self._owns_output:
            SaveJson(self.output / 'result.json', self.record)
        return self.record['cleanup']


PlayerRun = PlayerDeliveryRun


def PrepareRun(package, output, verify_tool, expected_scene=None, unavailable_source_roots=(), timeouts=None):
    return PlayerDeliveryRun(package, output, verify_tool, expected_scene, unavailable_source_roots, timeouts).PrepareRun()


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--verify-tool', required=True, type=Path)
    parser.add_argument('--expected-scene')
    parser.add_argument('--desktop-module', action='append', default=[], type=Path,
                        help='Explicit installed desktop hook DLL; path and bytes are pinned')
    parser.add_argument('--expected-script-log')
    parser.add_argument('--unavailable-source-root', action='append', default=[], type=Path)
    parser.add_argument('--negative', choices=('loading', 'init', 'first-frame', 'exit'))
    parser.add_argument('--loading-timeout', type=float, default=30)
    parser.add_argument('--init-timeout', type=float, default=120)
    parser.add_argument('--first-frame-timeout', type=float, default=60)
    parser.add_argument('--exit-timeout', type=float, default=30)
    options = parser.parse_args()
    if any(not 0 < value <= 600 for value in (options.loading_timeout, options.init_timeout, options.first_frame_timeout, options.exit_timeout)):
        parser.error('Phase timeouts must be greater than zero and at most 600 seconds')
    run = PlayerDeliveryRun(options.package, options.output, options.verify_tool, options.expected_scene,
                            options.unavailable_source_root, desktop_modules=options.desktop_module)
    passed = False
    try:
        run.PrepareRun()
        run.Start()
        run.WaitForPhase('loading', options.loading_timeout)
        run.WaitForPhase('init', options.init_timeout)
        run.WaitForPhase('first-frame', options.first_frame_timeout)
        if options.expected_script_log:
            run.CheckScriptLog(options.expected_script_log)
        run.Close(options.exit_timeout)
        if options.negative:
            raise ValueError('The negative case unexpectedly passed every runtime phase')
        passed = True
    except PhaseFailure as error:
        passed = options.negative == error.phase
        run.record['runtime'].update(status='failed', failed_phase=error.phase, reason=error.reason, error=str(error),
                                     expected_failure_observed=passed, expected_failure_phase=options.negative)
    except Exception as error:
        run.record['error'] = str(error)
    finally:
        try:
            run.Cleanup()
        except Exception as error:
            passed = False
            run.record['cleanup_error'] = str(error)
        run.record['passed'] = passed
        if run._owns_output:
            SaveJson(run.output / 'result.json', run.record)
    print(json.dumps({'passed': passed, 'runtime': run.record['runtime'], 'report': str(run.output / 'result.json')}, ensure_ascii=False))
    return 0 if passed else 1


if __name__ == '__main__':
    raise SystemExit(Main())
