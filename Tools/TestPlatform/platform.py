"""Isolated test manifest runner; Python standard library only."""
import argparse
import concurrent.futures
import ctypes
import datetime
import json
import os
import socket
from pathlib import Path
import re
import signal
import subprocess
import sys
import threading
import time
import uuid

kVariables = {'worktree', 'binaries', 'build', 'project', 'output', 'fixture', 'editor', 'mcp', 'python'}
kCategories = {'CPU', 'GPU', 'Editor', 'Player', 'Benchmark'}
kEnvAllowlist = {'PATH', 'SystemRoot', 'WINDIR', 'COMSPEC', 'PATHEXT', 'NUMBER_OF_PROCESSORS', 'PROCESSOR_ARCHITECTURE',
                 'TEMP', 'TMP', 'DOTNET_CLI_HOME', 'NUGET_PACKAGES', 'USERPROFILE', 'APPDATA', 'LOCALAPPDATA'}
kDefaultManifest = Path(__file__).with_name('cases.json')
kCancelled = threading.Event()


def WriteJson(file, value):
    file.write_text(json.dumps(value, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')


def Expand(value, variables):
    def Replace(match):
        key = match[1]
        if key not in kVariables or not variables.get(key):
            raise ValueError('Unknown or unresolved placeholder: ' + key)
        return str(variables[key])
    return re.sub(r'\$\{([^}]+)\}', Replace, value)


def LoadManifest(file, worktree=None):
    manifest = json.loads(Path(file).read_text(encoding='utf-8-sig'))
    if manifest.get('schema_version') != 1 or not isinstance(manifest.get('cases'), list):
        raise ValueError('Unsupported manifest schema')
    ids = set()
    for entry in manifest['cases']:
        case_id = entry.get('id', '')
        if not isinstance(case_id, str) or not re.fullmatch(r'[a-z0-9][a-z0-9_.-]*', case_id) or case_id in ids:
            raise ValueError('Invalid/duplicate case id: ' + str(case_id))
        ids.add(case_id)
        if entry.get('category') not in kCategories or entry.get('resource') not in ('Cpu', 'Gpu', 'Desktop'):
            raise ValueError('Invalid category/resource: ' + case_id)
        if entry.get('verification') not in ('VERIFIED', 'UNVERIFIED'):
            raise ValueError('Missing verification: ' + case_id)
        command = entry.get('command')
        if not isinstance(command, list) or not command or any(not isinstance(value, str) or not value for value in command):
            raise ValueError('Invalid command: ' + case_id)
        timeout = entry.get('timeout_seconds')
        if isinstance(timeout, bool) or not isinstance(timeout, (int, float)) or not 0 < timeout <= 7200:
            raise ValueError('Invalid timeout: ' + case_id)
        oracle = entry.get('oracle', {})
        if not entry.get('cwd') or not oracle.get('source') or not oracle.get('description') or oracle.get('kind') != 'exit_code':
            raise ValueError('Invalid cwd/oracle: ' + case_id)
        if not all(isinstance(entry.get(key), list) for key in ('required_targets', 'required_paths')) or not isinstance(entry.get('environment'), dict):
            raise ValueError('Incomplete execution contract: ' + case_id)
        if entry['category'] == 'GPU' and entry['resource'] != 'Gpu' or entry['category'] == 'Editor' and entry['resource'] != 'Desktop':
            raise ValueError('Unsafe resource: ' + case_id)
        for value in command + [entry['cwd']] + entry['required_paths'] + list(entry['environment'].values()):
            if not isinstance(value, str) or any(key not in kVariables for key in re.findall(r'\$\{([^}]+)\}', value)):
                raise ValueError('Invalid string/placeholder: ' + case_id)
        for name in entry['environment']:
            if name not in entry.get('allowed_environment', []):
                raise ValueError('Environment not explicitly allowed: ' + name)
        if worktree:
            source = (Path(worktree) / oracle['source']).resolve()
            if not source.is_relative_to(Path(worktree).resolve()) or not source.is_file():
                raise ValueError('Invalid oracle source: ' + case_id)
    return manifest


class ProcessTree:
    """A waiting Python supervisor enters a kill-on-close job before any workload starts."""
    def __init__(self, command, cwd, environment, directory):
        self._job = None
        self._process = None
        self._stdout = (directory / 'stdout.log').open('wb')
        self._stderr = (directory / 'stderr.log').open('wb')
        self._result_path = directory / 'native-exit.json'
        if os.name == 'nt':
            self._kernel = ctypes.WinDLL('kernel32', use_last_error=True)
            self._kernel.CreateJobObjectW.restype = ctypes.c_void_p
            self._kernel.SetInformationJobObject.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
            self._kernel.AssignProcessToJobObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
            self._kernel.CloseHandle.argtypes = [ctypes.c_void_p]
            self._job = self._kernel.CreateJobObjectW(None, None)
            # JOBOBJECT_EXTENDED_LIMIT_INFORMATION: BasicLimitInformation.LimitFlags is at byte offset 16.
            limits = ctypes.create_string_buffer(144 if ctypes.sizeof(ctypes.c_void_p) == 8 else 112)
            ctypes.c_uint32.from_buffer(limits, 16).value = 0x2000
            if not self._job or not self._kernel.SetInformationJobObject(self._job, 9, limits, len(limits)):
                self.Close()
                raise OSError(ctypes.get_last_error(), 'Cannot create kill-on-close job')
        try:
            self._process = subprocess.Popen([sys.executable, '-B', str(Path(__file__).resolve()), '_child',
                json.dumps(command), str(self._result_path)], cwd=cwd, env=environment, stdin=subprocess.PIPE,
                stdout=self._stdout, stderr=self._stderr, start_new_session=os.name != 'nt')
            if self._job and not self._kernel.AssignProcessToJobObject(self._job, int(self._process._handle)):
                self._process.kill()
                self._process.wait()
                raise OSError(ctypes.get_last_error(), 'Cannot assign process to isolated job')
            self._process.stdin.write(b'go\n')
            self._process.stdin.close()
        except BaseException:
            self.Close()
            raise

    def Poll(self):
        return self._process.poll()

    def ExitCode(self):
        if self._result_path.exists():
            return json.loads(self._result_path.read_text(encoding='utf-8'))['exit_code']
        return self._process.returncode

    def Close(self):
        if self._job:
            self._kernel.CloseHandle(self._job)
            self._job = None
        elif self._process:
            try:
                os.killpg(self._process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        if self._process:
            self._process.wait()
        self._stdout.close()
        self._stderr.close()


def RunCase(entry, variables, directory, resource='Cpu'):
    directory.mkdir()
    started = time.monotonic()
    result = dict(id=entry['id'], category=entry['category'], resource=entry['resource'], status='BLOCKED', reason=None,
                  exit_code=None, oracle=entry['oracle'], required_targets=entry['required_targets'], directory=str(directory),
                  command=None, duration_seconds=None, expected_artifacts=entry.get('artifacts', []))
    tree = None
    try:
        if kCancelled.is_set():
            result.update(status='CANCELLED', reason='Cancellation requested before launch')
            return result
        if entry['verification'] != 'VERIFIED':
            result.update(status='UNVERIFIED', reason=entry.get('reason', 'Execution contract not verified'))
            return result
        if entry['resource'] != 'Cpu' and resource == 'Cpu':
            result.update(status='WAITING_FOR_RESOURCE', reason='Select a Gpu/Desktop wrapper lease')
            return result
        local = dict(variables, output=str(directory))
        try:
            command = [Expand(value, local) for value in entry['command']]
            cwd = Path(Expand(entry['cwd'], local)).resolve()
            required = [Path(Expand(value, local)) for value in entry['required_paths']]
        except ValueError as error:
            result.update(status='SKIP', reason='Declared capability unresolved: ' + str(error))
            return result
        result['command'] = command
        missing = [str(file) for file in required if not file.exists()]
        if missing:
            result.update(status='SKIP', reason='Declared required paths unavailable', missing_paths=missing)
            return result
        if not cwd.is_relative_to(directory.resolve()):
            raise ValueError('Case cwd must be within its fresh output directory')
        cwd.mkdir(parents=True, exist_ok=True)
        environment = {key: value for key, value in os.environ.items() if key.upper() in {name.upper() for name in kEnvAllowlist}}
        temp = directory / 'temp'
        temp.mkdir()
        environment.update(TEMP=str(temp), TMP=str(temp), PYTHONDONTWRITEBYTECODE='1')
        for key, value in entry['environment'].items():
            environment[key] = Expand(value, local)
        result['environment'] = environment
        tree = ProcessTree(command, cwd, environment, directory)
        result['supervisor_pid'] = tree._process.pid
        while tree.Poll() is None:
            if kCancelled.is_set():
                result.update(status='CANCELLED', reason='Cancellation requested')
                break
            if time.monotonic() - started >= entry['timeout_seconds']:
                result.update(status='TIMEOUT', reason='Declared timeout exceeded')
                break
            time.sleep(0.02)
        else:
            exit_code = tree.ExitCode()
            result.update(exit_code=exit_code, status='PASS' if exit_code == 0 else 'FAIL')
    except (OSError, ValueError) as error:
        result.update(status='BLOCKED', reason=str(error))
    finally:
        if tree:
            tree.Close()
        result['duration_seconds'] = time.monotonic() - started
        WriteJson(directory / 'result.json', result)
    return result


def SelectCases(manifest, ids, tags):
    for case_id in ids:
        if not any(entry['id'] == case_id for entry in manifest['cases']):
            raise ValueError('Unknown case id: ' + case_id)
    return [entry for entry in manifest['cases'] if (not ids or entry['id'] in ids) and
            (not tags or any(tag in entry.get('tags', [entry['category']]) for tag in tags))]


def MergeFragments(manifest, files, worktree=None):
    merged = dict(manifest, cases=list(manifest['cases']))
    ids = {entry['id'] for entry in merged['cases']}
    for file in files:
        fragment = LoadManifest(file, worktree)
        namespace = fragment.get('namespace', '')
        if not re.fullmatch(r's[1-7]', namespace):
            raise ValueError('Fragment requires task namespace s1..s7')
        for entry in fragment['cases']:
            if not entry['id'].startswith(namespace + '.') or entry['id'] in ids:
                raise ValueError('Fragment id is outside namespace or duplicate: ' + entry['id'])
            ids.add(entry['id'])
            merged['cases'].append(entry)
    return merged


def ApplyProfile(cases, file, name):
    profiles = json.loads(Path(file).read_text(encoding='utf-8-sig'))
    if profiles.get('schema_version') != 1 or not isinstance(profiles.get('profiles'), dict):
        raise ValueError('Unsupported profiles schema')
    if name not in profiles['profiles']:
        raise ValueError('Unknown profile: ' + name)
    profile = profiles['profiles'][name]
    if profile.get('required_resource') not in ('Cpu', 'Gpu', 'Desktop') or not isinstance(profile.get('tags'), list):
        raise ValueError('Invalid profile contract')
    selected = [entry for entry in cases if not profile['tags'] or any(tag in entry.get('tags', []) for tag in profile['tags'])]
    return selected, profile['required_resource']


def RunSuite(cases, variables, output, jobs=1, resource='Cpu', dry_run=False):
    output = Path(output).resolve()
    root = Path('F:/AiluEngine/TestArtifacts').resolve()
    if not output.is_relative_to(root) or output == root:
        raise ValueError('Output must be a fresh directory under F:/AiluEngine/TestArtifacts')
    output.mkdir(parents=True, exist_ok=False)
    if not 1 <= jobs <= 16:
        raise ValueError('CPU jobs must be in 1..16')
    if resource != 'Cpu':
        jobs = 1  # One wrapper lease serializes GPU/Editor and avoids simultaneous native sessions.
    kCancelled.clear()
    if dry_run:
        results = [dict(id=entry['id'], status='NOT_RUN', reason='dry-run', command=entry['command']) for entry in cases]
    else:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            futures = [pool.submit(RunCase, entry, variables, output / entry['id'], resource) for entry in cases]
            results = [future.result() for future in futures]
    report = dict(schema_version=1, run_id=output.name, created_utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                  status='PASS' if results and all(result['status'] == 'PASS' for result in results) else 'NOT_RUN' if dry_run or not results else 'FAIL',
                  cases=results, resource=resource, jobs=jobs, variables=variables,
                  baseline_sha=os.environ.get('AILU_TEST_PLATFORM_BASELINE'), source_sha=None,
                  machine=dict(hostname=socket.gethostname(), system=sys.platform, architecture=os.environ.get('PROCESSOR_ARCHITECTURE'), python=sys.version))
    if variables.get('worktree'):
        source = subprocess.run(['git', '-C', variables['worktree'], 'rev-parse', 'HEAD'], capture_output=True, text=True, check=False)
        report['source_sha'] = source.stdout.strip() if source.returncode == 0 else None
    WriteJson(output / 'results.json', report)
    return report


def Main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if argv and argv[0] == '_child':
        if sys.stdin.buffer.readline() != b'go\n':
            return 2
        try:
            exit_code = subprocess.call(json.loads(argv[1]), stdin=subprocess.DEVNULL)
            WriteJson(Path(argv[2]), dict(exit_code=exit_code))
            return 0
        except OSError as error:
            print(str(error), file=sys.stderr)
            return 125
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('command', choices=['list', 'validate', 'run'])
    parser.add_argument('--manifest', type=Path, default=kDefaultManifest)
    parser.add_argument('--id', action='append', default=[])
    parser.add_argument('--tag', action='append', default=[])
    parser.add_argument('--var', action='append', default=[])
    parser.add_argument('--output', type=Path)
    parser.add_argument('--jobs', type=int, default=1)
    parser.add_argument('--dry-run', action='store_true')
    parser.add_argument('--profile')
    parser.add_argument('--profiles', type=Path, default=Path(__file__).with_name('profiles.json'))
    parser.add_argument('--fragment', action='append', type=Path, default=[])
    parser.add_argument('--report', action='store_true')
    options = parser.parse_args(argv)
    variables = {'python': sys.executable}
    for value in options.var:
        key, separator, item = value.partition('=')
        if not separator or key not in kVariables or not item:
            raise ValueError('Invalid variable: ' + value)
        variables[key] = item
    manifest = LoadManifest(options.manifest, variables.get('worktree'))
    manifest = MergeFragments(manifest, options.fragment, variables.get('worktree'))
    cases = SelectCases(manifest, options.id, options.tag)
    required_resource = 'Cpu'
    if options.profile:
        cases, required_resource = ApplyProfile(cases, options.profiles, options.profile)
    if options.command == 'list':
        print(json.dumps(dict(schema_version=1, cases=cases), indent=2))
    elif options.command == 'validate':
        if len(options.var) > 1:
            for entry in cases:
                for value in entry['command'] + [entry['cwd']] + entry['required_paths'] + list(entry['environment'].values()):
                    Expand(value, variables)
        print(json.dumps(dict(schema_version=1, status='PASS', cases=len(cases), categories=sorted({entry['category'] for entry in cases}))))
    else:
        if not options.output:
            raise ValueError('run requires explicit --output')
        resource = os.environ.get('AILU_TEST_PLATFORM_RESOURCE')
        if not options.dry_run and resource not in ('Cpu', 'Gpu', 'Desktop'):
            raise ValueError('Use Run-TestPlatform.ps1 through the PeripheralWorkspace Invoke resource wrapper')
        for signum in (signal.SIGINT, signal.SIGTERM):
            signal.signal(signum, lambda *_: kCancelled.set())
        if required_resource != 'Cpu' and resource == 'Cpu' and not options.dry_run:
            raise ValueError('Selected profile requires Gpu/Desktop wrapper resource')
        report = RunSuite(cases, variables, options.output, options.jobs, resource or 'Cpu', options.dry_run)
        if options.report:
            from report import Generate
            Generate(options.output / 'results.json')
        print(json.dumps(dict(status=report['status'], output=str(options.output))))
        return 0 if report['status'] == 'PASS' or options.dry_run else 1
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(Main())
    except (OSError, ValueError, KeyError) as error:
        print(str(error), file=sys.stderr)
        raise SystemExit(2)
