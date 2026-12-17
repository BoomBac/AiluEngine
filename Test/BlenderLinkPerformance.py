"""Isolated native export, fast receiver and exact-stream replay using validation lifecycle helpers."""
import argparse
import contextlib
import ctypes
import importlib.util
import json
import math
import os
import platform
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import uuid
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'Test/BlenderLinkValidation'))
import runner as lifecycle
HEADER = struct.Struct('<IHHIQ')
FEATURES = ['instance_batch_v1', 'mesh_prototype_v1', 'static_mesh_batch_v1', 'scene_display_v1', 'world_environment_v1', 'sync_modes_v1',
            'material_uv_transform_v1', 'material_scalar_channel_v1', 'preview_emission_v1']


def write_json(path, value):
    temporary = path.with_suffix(path.suffix + '.tmp')
    temporary.write_text(json.dumps(value, indent=2), encoding='utf-8')
    temporary.replace(path)


def native_failure_evidence(stage):
    evidence = {'scope': 'Fresh isolated native sinks; debug-layer failures may bypass or outlive buffered FileAppender output.',
                'phase_metrics_source': 'authoritative FileAppender; debug errors and crash stack are separate evidence'}
    debug_path = stage / 'engine_debug.log'
    if debug_path.is_file():
        lines = debug_path.read_text(encoding='utf-8', errors='replace').splitlines()
        errors = [{'line': index + 1, 'text': line} for index, line in enumerate(lines)
                  if 'D3D12 ERROR:' in line or 'D3D12: **BREAK**' in line or 'DXGI_ERROR_DEVICE_' in line
                  or 'D3D12 device removal detected after' in line]
        evidence['native_debug'] = {'path': str(debug_path), 'sha256': lifecycle.sha256(debug_path),
                                    'error_line_count': len(errors), 'last_error_lines': errors[-32:]}
    crash_path = stage / 'editor-state/crash.log'
    if crash_path.is_file():
        text = crash_path.read_text(encoding='utf-8', errors='replace')
        code = re.search(r'^Code:\s+(0x[0-9A-Fa-f]+)', text, re.MULTILINE)
        evidence['isolated_crash'] = {'path': str(crash_path), 'sha256': lifecycle.sha256(crash_path),
                                     'exception_code': code.group(1) if code else None,
                                     'limits': 'Crash location and stack are evidence, not a unique root-cause attribution.'}
    return evidence


def packet_records(path):
    with path.open('rb') as incoming:
        while header := incoming.read(HEADER.size):
            if len(header) != HEADER.size:
                raise ValueError('Truncated packet header')
            magic, version, kind, size, sequence = HEADER.unpack(header)
            if magic != 0x4B4C4C41 or version != 1 or size > 256 * 1024 * 1024:
                raise ValueError('Invalid protocol header')
            payload = incoming.read(size)
            if len(payload) != size:
                raise ValueError('Truncated packet payload')
            yield header, kind, sequence, payload


def packet_manifest(path,allow_incomplete=False):
    counts, sizes, begins, ends = Counter(), Counter(), [], []
    syncs, active, previous_sequence = [], None, None
    for _, kind, sequence, payload in packet_records(path):
        if previous_sequence is not None and sequence <= previous_sequence:
            raise ValueError(f'Packet sequence is not strictly increasing: {previous_sequence} -> {sequence}')
        previous_sequence = sequence
        counts[kind] += 1
        sizes[kind] += HEADER.size + len(payload)
        if kind == 10:
            if active is not None:
                raise ValueError('Crossed/replaced Begin before End in performance recording')
            begins.append(dict(json.loads(payload), sequence=sequence))
            active = {'begin': begins[-1], 'message_types': {}}
        if active is not None:
            item = active['message_types'].setdefault(str(kind), {'count': 0, 'bytes': 0})
            item['count'] += 1
            item['bytes'] += len(payload)
        if kind == 11:
            if active is None:
                raise ValueError('End without Begin in performance recording')
            ends.append(sequence)
            active['end_sequence'] = sequence
            syncs.append(active)
            active = None
    if active is not None:
        if not allow_incomplete:
            raise ValueError('Recording ended before FullSync End')
        syncs.append(active)
    if allow_incomplete and (len(begins)!=1 or ends or active is None):
        raise ValueError('Incomplete replay requires exactly one Begin, no End and one open snapshot')
    run_ids = [begin.get('run_id') for begin in begins if begin.get('run_id') not in (None, '')]
    if any(not isinstance(run_id, str) for run_id in run_ids) or len(run_ids) != len(set(run_ids)):
        raise ValueError('Performance recording requires distinct string run IDs for each correlated sync')
    return {'path': str(path), 'sha256': lifecycle.sha256(path), 'bytes': path.stat().st_size,
            'counts': dict(counts), 'bytes_by_type': dict(sizes), 'begins': begins, 'ends': ends, 'syncs': syncs,
            'strict_sequence_and_non_crossing_pairs': True,'last_sequence':previous_sequence,'full_sync_complete':active is None,
            'incomplete_prefix':allow_incomplete}


def receive_exact(peer, count, stopped=None):
    data = bytearray()
    while len(data) < count:
        if stopped is not None and stopped.is_set():
            raise ConnectionAbortedError('Receiver stopped')
        try:
            part = peer.recv(min(count - len(data), 1024 * 1024))
        except socket.timeout:
            if stopped is None:
                raise
            continue
        if not part:
            raise ConnectionError(f'Peer disconnected ({len(data)}/{count} bytes)')
        data.extend(part)
    return bytes(data)


class FastReceiver:
    """Drain-only peer. Its End proves receipt, never Engine application."""
    def __init__(self, output, delay=0.0, disconnect_after=None):
        self.listener = socket.socket()
        self.listener.bind(('127.0.0.1', 0))
        self.port = self.listener.getsockname()[1]
        self.listener.listen(1)
        self.listener.settimeout(.25)
        self.stopped = threading.Event()
        self.delay, self.disconnect_after = delay, disconnect_after
        self.summary = {'status': 'incomplete', 'received_bytes': 0, 'received_packets': 0, 'ends': []}
        self.output, self.peer = output, None
        self.thread = threading.Thread(target=self.run, daemon=True)

    def run(self):
        started, last_write = time.perf_counter(), 0
        try:
            while not self.stopped.is_set():
                try:
                    self.peer, _ = self.listener.accept()
                    break
                except socket.timeout:
                    continue
            if self.peer is None:
                return
            self.peer.settimeout(.25)
            with (self.output / 'received_packets.bin').open('wb') as stream:
                while not self.stopped.is_set():
                    header = receive_exact(self.peer, HEADER.size, self.stopped)
                    magic, version, kind, size, sequence = HEADER.unpack(header)
                    if magic != 0x4B4C4C41 or version != 1 or size > 256 * 1024 * 1024:
                        raise ValueError('Invalid protocol header')
                    payload = receive_exact(self.peer, size, self.stopped)
                    if kind == 1:
                        reply = json.dumps({'accepted': True, 'protocol_version': 1, 'features': FEATURES}).encode()
                        self.peer.sendall(HEADER.pack(magic, 1, 2, len(reply), sequence) + reply)
                        continue
                    if kind == 3:
                        self.peer.sendall(HEADER.pack(magic, 1, 4, 0, sequence))
                        continue
                    stream.write(header)
                    stream.write(payload)
                    self.summary['received_bytes'] += HEADER.size + size
                    self.summary['received_packets'] += 1
                    if kind == 10:
                        self.summary['last_begin'] = json.loads(payload)
                        self.summary['status'] = 'receiving'
                    if kind == 11:
                        stream.flush()
                        self.summary['ends'].append({'sequence': sequence, 'elapsed_us': (time.perf_counter() - started) * 1e6})
                        self.summary['status'] = 'received_end'
                    if kind in (10, 11) or time.perf_counter() - last_write >= 5:
                        write_json(self.output / 'receiver_summary.json', self.summary)
                        last_write = time.perf_counter()
                    if self.disconnect_after and self.summary['received_packets'] >= self.disconnect_after:
                        raise ConnectionAbortedError('Injected receiver disconnect')
                    self.stopped.wait(self.delay)
        except Exception as error:
            if type(error) is ConnectionError and str(error) == f'Peer disconnected (0/{HEADER.size} bytes)' and self.summary.get('status') == 'received_end':
                self.summary['orderly_disconnect_after_end'] = True
            elif not self.stopped.is_set():
                self.summary.update(status='failed', error=f'{type(error).__name__}: {error}')
        finally:
            if self.peer:
                self.peer.close()
            self.summary['wall_us'] = (time.perf_counter() - started) * 1e6
            write_json(self.output / 'receiver_summary.json', self.summary)

    def stop(self):
        self.stopped.set()
        if self.peer:
            with contextlib.suppress(OSError):
                self.peer.shutdown(socket.SHUT_RDWR)
        self.thread.join(timeout=3)
        self.listener.close()


def RecordMemoryPressure(summary,sample):
    """Keep pressure ratios paired to one sample when the system commit limit changes."""
    usable=lambda value:isinstance(value,(int,float)) and not isinstance(value,bool) and math.isfinite(value) and value>=0
    summary['commit_limit_bytes_definition']='Last usable sampled commit limit; never divide peak_commit_bytes by this legacy field.'
    summary.setdefault('peak_commit_pressure_ratio',None)
    available=sample.get('available_ram_bytes')
    if usable(available) and (summary.get('min_available_ram_bytes') is None or available<summary['min_available_ram_bytes']):
        summary['min_available_ram_bytes']=available
        summary['min_available_ram_sample']=dict(sample)
    if 'commit_bytes' not in sample and 'commit_limit_bytes' not in sample:
        return
    commit,limit=sample.get('commit_bytes'),sample.get('commit_limit_bytes')
    valid=usable(commit) and usable(limit) and limit>0 and commit<=limit
    pair=dict(sample,pressure_ratio=commit/limit if valid else None)
    if usable(commit) and (summary.get('peak_commit_bytes') is None or commit>summary['peak_commit_bytes']):
        summary['peak_commit_bytes']=commit
        summary['peak_commit_bytes_sample']=pair
    if usable(limit) and limit>0:
        summary['commit_limit_bytes']=limit
        summary['last_commit_sample']=pair
    if valid:
        if summary['peak_commit_pressure_ratio'] is None or pair['pressure_ratio']>summary['peak_commit_pressure_ratio']:
            summary['peak_commit_pressure_ratio']=pair['pressure_ratio']
            summary['peak_commit_pressure_sample']=pair
    else:
        summary['invalid_commit_pair_count']=summary.get('invalid_commit_pair_count',0)+1
        summary.setdefault('first_invalid_commit_pair',pair)


class ResourceSampler:
    def __init__(self, output):
        self.output, self.processes, self.peaks = output, {}, {}
        self.stopped = threading.Event()
        try:
            import psutil
            self.psutil = psutil
        except ImportError:
            self.psutil = None
        self.summary = {'available': self.psutil is not None or os.name == 'nt', 'period_seconds': 1,
                        'note': 'Sampled peaks are lower bounds; directory size is not cumulative disk writes.'}
        self.thread = threading.Thread(target=self.run, daemon=True)

    def add(self, name, process):
        self.processes[name] = process.pid

    def run(self):
        if self.psutil is None:
            self.run_windows()
            return
        with (self.output / 'memory_samples.jsonl').open('w', encoding='utf-8') as stream:
            while not self.stopped.is_set():
                ram = self.psutil.virtual_memory()
                sample = {'monotonic_seconds': time.perf_counter(), 'available_ram_bytes': ram.available, 'processes': {}}
                for name, pid in list(self.processes.items()):
                    try:
                        process = self.psutil.Process(pid)
                        for label, target in [(name, process)] + [(f'{name}_child_{child.pid}', child) for child in process.children(recursive=True)]:
                            info = target.memory_info()._asdict()
                            row = {key: info.get(key) for key in ('rss', 'vms', 'private', 'peak_wset', 'num_page_faults')}
                            row['pid'] = target.pid
                            sample['processes'][label] = row
                            peak = self.peaks.setdefault(label, {})
                            for key, value in row.items():
                                if value is not None and key != 'pid':
                                    peak[key] = max(peak.get(key, 0), value)
                    except self.psutil.Error:
                        continue
                RecordMemoryPressure(self.summary,sample)
                stream.write(json.dumps(sample) + '\n')
                stream.flush()
                self.stopped.wait(1)

    def run_windows(self):
        from ctypes import wintypes
        class ProcessMemory(ctypes.Structure):
            _fields_ = [('cb', wintypes.DWORD), ('PageFaultCount', wintypes.DWORD)] + [
                (name, ctypes.c_size_t) for name in ('PeakWorkingSetSize', 'WorkingSetSize', 'QuotaPeakPagedPoolUsage',
                'QuotaPagedPoolUsage', 'QuotaPeakNonPagedPoolUsage', 'QuotaNonPagedPoolUsage', 'PagefileUsage',
                'PeakPagefileUsage', 'PrivateUsage')]
        class PerformanceInfo(ctypes.Structure):
            _fields_ = [('cb', wintypes.DWORD)] + [(name, ctypes.c_size_t) for name in ('CommitTotal', 'CommitLimit',
                'CommitPeak', 'PhysicalTotal', 'PhysicalAvailable', 'SystemCache', 'KernelTotal', 'KernelPaged', 'KernelNonpaged',
                'PageSize')] + [(name, wintypes.DWORD) for name in ('HandleCount', 'ProcessCount', 'ThreadCount')]
        kernel, psapi = ctypes.WinDLL('kernel32', use_last_error=True), ctypes.WinDLL('psapi', use_last_error=True)
        kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        psapi.GetProcessMemoryInfo.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD]
        psapi.GetPerformanceInfo.argtypes = [ctypes.c_void_p, wintypes.DWORD]
        self.summary['provider'] = 'Windows PSAPI; known owned Blender/Editor PIDs; encoder children unavailable'
        self.summary['encoder_children_available'] = False
        with (self.output / 'memory_samples.jsonl').open('w', encoding='utf-8') as stream:
            while not self.stopped.is_set():
                sample = {'monotonic_seconds': time.perf_counter(), 'processes': {}}
                performance = PerformanceInfo()
                performance.cb = ctypes.sizeof(performance)
                if psapi.GetPerformanceInfo(ctypes.byref(performance), ctypes.sizeof(performance)):
                    available = performance.PhysicalAvailable * performance.PageSize
                    sample.update(available_ram_bytes=available, commit_bytes=performance.CommitTotal * performance.PageSize,
                                  commit_limit_bytes=performance.CommitLimit * performance.PageSize)
                for name, pid in list(self.processes.items()):
                    handle = kernel.OpenProcess(0x0400 | 0x0010, False, pid)
                    if not handle:
                        continue
                    try:
                        memory = ProcessMemory()
                        memory.cb = ctypes.sizeof(memory)
                        if not psapi.GetProcessMemoryInfo(handle, ctypes.byref(memory), ctypes.sizeof(memory)):
                            continue
                        row = {'pid': pid, 'rss': memory.WorkingSetSize, 'private': memory.PrivateUsage,
                               'peak_wset': memory.PeakWorkingSetSize, 'num_page_faults': memory.PageFaultCount}
                        sample['processes'][name] = row
                        peak = self.peaks.setdefault(name, {})
                        for key, value in row.items():
                            if key != 'pid':
                                peak[key] = max(peak.get(key, 0), value)
                    finally:
                        kernel.CloseHandle(handle)
                RecordMemoryPressure(self.summary,sample)
                stream.write(json.dumps(sample) + '\n')
                stream.flush()
                self.stopped.wait(1)

    def stop(self):
        self.stopped.set()
        if self.thread.is_alive():
            self.thread.join(timeout=3)
        self.summary.update(peaks=self.peaks, gpu_budget=None,
                            unavailable=['GPU residency/upload counters', 'encoder children when PSAPI fallback is used'])
        write_json(self.output / 'memory_summary.json', self.summary)


def create_project(template, target):
    target.mkdir()
    descriptor = target / 'benchmark.ailuproject'
    data = json.loads(template.read_text(encoding='utf-8-sig'))
    data.update(_project_name='BlenderLinkPerformance', _project_guid=str(uuid.uuid4()), _startup_scene='project://scene/empty.almap')
    write_json(descriptor, data)
    spec = importlib.util.spec_from_file_location('blender_perf_scene_helpers', ROOT / 'Tools/generate_ddgi_test_scenes.py')
    helpers = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(helpers)
    scene = helpers.scene_document('BlenderLinkPerformance', 'Isolated benchmark startup scene', [])
    scene_path = target / 'Assets/scene/empty.almap'
    scene_path.parent.mkdir(parents=True)
    write_json(scene_path, scene)
    database = {'assets': []}
    helpers.register_asset(database, scene['_header']['_guid'], 'project://scene/empty.almap', helpers.ASSET_TYPE_SCENE)
    (target / 'Library').mkdir()
    write_json(target / 'Library/AssetDatabase.json', database)
    return descriptor


def engine_metrics(text, check_apply_errors=True):
    if check_apply_errors and re.search(r'\[BlenderLiveLink\] Apply failed|Incoming queue limit reached', text):
        raise RuntimeError('Engine reported Apply failure or queue overflow')
    rows = []
    for found in re.finditer(r'\[BlenderLiveLink\] FullSync import: ([^\r\n]+)', text):
        line = found.group(1)
        row = {key: float(value) for key, value in re.findall(r'(\w+_ms)=([\d.]+)', line)}
        row['by_type'] = {kind: {'count': int(count), 'bytes': int(size), 'apply_ms': float(cost)}
                          for kind, count, size, cost in re.findall(r'type(\d+)=(\d+)/(\d+)B/([\d.]+)ms', line)}
        row['log_summary'] = line
        rows.append(row)
    return rows


def audit_summary(summary, diagnostics_off=False):
    """Completion, diagnostic correlation and quality are distinct verdicts."""
    if summary.get('recording_mode') == 'timing-only':
        return audit_timing_summary(summary)
    checks = []
    recording = summary.get('recording', {})
    if 'syncs' not in recording and recording.get('path'):
        recording = packet_manifest(Path(recording['path']))
    begins, ends = recording.get('begins', []), recording.get('ends', [])
    checks.append({'check': 'ordered_begin_end', 'pass': bool(begins) and len(begins) == len(ends)
                   and all(begin['sequence'] < end for begin, end in zip(begins, ends))})
    if summary['mode'] == 'receiver':
        receiver = summary.get('receiver', {})
        checks.append({'check': 'receiver_complete', 'pass': receiver.get('status') == 'received_end'
                       and len(receiver.get('ends', [])) == len(ends)})
        received_path = Path(recording.get('path', '')).parent.parent / 'received_packets.bin'
        checks.append({'check': 'actual_wire_equals_receiver', 'pass': received_path.is_file()
                       and lifecycle.sha256(received_path) == recording.get('sha256')})
    for index, begin in enumerate(begins):
        run_id = begin.get('run_id')
        reports = summary.get('diagnostic_runs', {}).get(run_id, {})
        if not diagnostics_off:
            if summary['mode'] != 'replay':
                sender = reports.get('blender_summary', {})
                checks.append({'check': 'sender_run_id_and_drained', 'run_id': run_id,
                               'pass': bool(run_id) and sender.get('run_id') == run_id and sender.get('status') == 'sender_drained'})
                expected = recording.get('syncs', [])[index]['message_types']
                actual = sender.get('transport', {}).get('types', {})
                expected_sender = {kind: [value['count'], value['bytes'] + HEADER.size * value['count']] for kind, value in expected.items()}
                checks.append({'check': 'sender_packet_counts_and_wire_bytes', 'run_id': run_id, 'pass': actual == expected_sender,
                               'expected': expected_sender, 'actual': actual})
            if summary['mode'] != 'receiver':
                engine = reports.get('engine_summary', {})
                boundaries = engine.get('boundaries', {})
                checks.append({'check': 'engine_run_id_and_applied_end', 'run_id': run_id,
                               'pass': bool(run_id) and engine.get('run_id') == run_id and engine.get('status') == 'completed'
                               and boundaries.get('begin_applied') is True and boundaries.get('end_applied') is True
                               and engine.get('apply_failure_observed') is False})
                expected = recording.get('syncs', [])[index]['message_types']
                actual = {kind: {key: value.get(key) for key in ('count', 'bytes')} for kind, value in engine.get('message_types', {}).items()}
                checks.append({'check': 'engine_packet_counts_and_payload_bytes', 'run_id': run_id, 'pass': actual == expected,
                               'expected': expected, 'actual': actual})
    return {'status': 'PASS' if all(item['pass'] for item in checks) else 'FAIL', 'checks': checks,
            'diagnostics': 'disabled for overhead comparison' if diagnostics_off else 'required correlated reports',
            'quality': 'INCONCLUSIVE; this audit does not inspect imported bindings, pixels or GPU completion'}


def audit_timing_summary(summary):
    """Count/byte correlation is timing evidence, without a recorded content oracle."""
    checks, run_ids = [], []
    exports = summary.get('exports', [])
    checks.append({'check': 'timing_only_native_exports', 'pass': summary.get('mode') == 'native' and bool(exports)
                   and summary.get('recording') is None})
    for export in exports:
        syncs = export.get('sender_syncs', [])
        checks.append({'check': 'one_complete_sender_sync', 'pass': len(syncs) == 1 and export.get('status') == 'sender_drained'
                       and export.get('recording_mode') == 'timing-only'})
        for sync in syncs:
            begin, end = sync.get('begin', {}), sync.get('end_sequence')
            run_id = begin.get('run_id')
            run_ids.append(run_id)
            expected = sync.get('message_types', {})
            reports = summary.get('diagnostic_runs', {}).get(run_id, {})
            sender, engine = reports.get('blender_summary', {}), reports.get('engine_summary', {})
            transport, boundaries = sender.get('transport', {}), engine.get('boundaries', {})
            checks.append({'check': 'owned_sender_run_and_ordered_boundaries', 'run_id': run_id,
                           'pass': bool(run_id) and sender.get('run_id') == run_id and sender.get('host_pid') == export.get('sender_pid')
                           and export.get('sender_pid') == summary.get('blender_pid')
                           and export.get('sender_pid') in summary.get('owned_pids', [])
                           and isinstance(begin.get('sequence'), int) and isinstance(end, int) and begin['sequence'] < end
                           and expected.get('10', {}).get('count') == 1 and expected.get('11', {}).get('count') == 1
                           and sender.get('status') == 'sender_drained' and transport.get('pending') == 0
                           and transport.get('ended') is True and transport.get('failed') is False})
            checks.append({'check': 'owned_engine_run_and_applied_end', 'run_id': run_id,
                           'pass': engine.get('run_id') == run_id and engine.get('host_pid') == summary.get('engine_pid')
                           and summary.get('engine_pid') in summary.get('owned_pids', []) and engine.get('status') == 'completed'
                           and boundaries.get('begin_applied') is True and boundaries.get('end_applied') is True
                           and engine.get('apply_failure_observed') is False and engine.get('current_sequence') == end})
            expected_sender = {kind: [value['count'], value['bytes'] + HEADER.size * value['count']] for kind, value in expected.items()}
            actual_engine = {kind: {key: value.get(key) for key in ('count', 'bytes')}
                             for kind, value in engine.get('message_types', {}).items()}
            checks.append({'check': 'sender_counts_and_wire_bytes', 'run_id': run_id,
                           'pass': transport.get('types') == expected_sender, 'expected': expected_sender, 'actual': transport.get('types')})
            checks.append({'check': 'engine_counts_and_payload_bytes', 'run_id': run_id,
                           'pass': actual_engine == expected, 'expected': expected, 'actual': actual_engine})
    checks.append({'check': 'distinct_nonempty_run_ids', 'pass': bool(run_ids)
                   and all(isinstance(run_id, str) and run_id for run_id in run_ids) and len(run_ids) == len(set(run_ids))})
    return {'status': 'PASS' if all(item['pass'] for item in checks) else 'FAIL', 'checks': checks,
            'scope': 'Timing-only sender/Engine run, ownership, Begin/End and count/byte correlation.',
            'quality': 'INCONCLUSIVE; no packet recording, replay, content hashes, imported-binding, pixel or GPU-completion evidence.'}


def prefix_engine_matches(recording,engine,require_disconnected=False):
    expected=recording['syncs'][0]['message_types']
    actual={kind:{key:value.get(key) for key in ('count','bytes')} for kind,value in engine.get('message_types',{}).items()}
    boundaries=engine.get('boundaries',{})
    return (actual==expected and engine.get('current_sequence')==recording['last_sequence']
            and engine.get('run_id')==recording['begins'][0].get('run_id') and engine.get('apply_failure_observed') is False
            and boundaries.get('begin_applied') is True and boundaries.get('end_applied') is False
            and (not require_disconnected or engine.get('status')=='incomplete'))


def read_engine_report(path):
    try:
        return json.loads(path.read_text(encoding='utf-8'))
    except (OSError,ValueError):
        return {}


def engine_run_completed(diagnostics, run_id, owned_pid):
    if not isinstance(run_id, str) or not run_id:
        return False
    report_path = (diagnostics / run_id / 'engine_summary.json').resolve()
    if not report_path.is_relative_to(diagnostics.resolve()):
        raise ValueError('Engine diagnostic run escaped its owned stage')
    report = read_engine_report(report_path)
    if report.get('run_id') != run_id or report.get('host_pid') != owned_pid:
        return False
    if report.get('apply_failure_observed') or report.get('status') == 'failed':
        raise RuntimeError('Engine diagnostic reported Apply failure: ' + str(report.get('reason', '')))
    return (report.get('status') == 'completed' and report.get('boundaries', {}).get('begin_applied') is True
            and report.get('boundaries', {}).get('end_applied') is True)


def prefix_audit(summary):
    recording=summary['recording']
    run_id=recording['begins'][0].get('run_id')
    engine=summary.get('diagnostic_runs',{}).get(run_id,{}).get('engine_summary',{})
    snapshot=summary.get('prefix_cpu_snapshot',{})
    checks=[{'check':'one_begin_no_synthesized_end','pass':recording.get('incomplete_prefix') is True and not recording['ends']},
            {'check':'all_prefix_type_count_payload_bytes_and_last_sequence_applied','pass':prefix_engine_matches(recording,engine,True)},
            {'check':'owned_cpu_rpc_observation','pass':snapshot.get('editor_pid') in summary['owned_pids'] and snapshot.get('query') is not None},
            {'check':'source_prepared_prefix_sha256','pass':summary.get('prefix_provenance',{}).get('output_sha256')==recording['sha256']},
            {'check':'owned_cleanup','pass':summary.get('owned_processes_exited') is True and not summary.get('cleanup_errors')
             and all(row['restored'] for row in summary.get('restoration',[]))}]
    return {'status':'MEASURED_PARTIAL' if all(item['pass'] for item in checks) else 'FAIL','checks':checks,
            'full_sync_complete':False,'end_synthesized':False,'expected_message_types':recording['syncs'][0]['message_types'],
            'actual_message_types':engine.get('message_types'),'expected_last_sequence':recording['last_sequence'],
            'actual_last_sequence':engine.get('current_sequence'),'scope':'Stopped production prefix only; no full-scene or GPU acceptance'}


def replay(path, port, timeout, on_end=None):
    peer = socket.create_connection(('127.0.0.1', port), timeout=min(timeout, 180))
    peer.settimeout(timeout)
    hello = json.dumps({'client': 'BlenderLinkPerformanceReplay', 'features': FEATURES}).encode()
    peer.sendall(HEADER.pack(0x4B4C4C41, 1, 1, len(hello), 1) + hello)
    magic, version, kind, size, _ = HEADER.unpack(receive_exact(peer, HEADER.size))
    response = json.loads(receive_exact(peer, size))
    if magic != 0x4B4C4C41 or version != 1 or kind != 2 or not response.get('accepted'):
        peer.close()
        raise RuntimeError('Replay handshake rejected')
    try:
        if on_end:
            for header, kind, sequence, payload in packet_records(path):
                peer.sendall(header + payload)
                if kind == 11:
                    on_end(sequence)
        else:
            with path.open('rb') as stream:
                for data in iter(lambda: stream.read(1024 * 1024), b''):
                    peer.sendall(data)
    except BaseException:
        peer.close()
        raise
    return peer


def run_case(args, stage, source, mode):
    stage.mkdir(parents=True, exist_ok=False)
    export_dir, diagnostics = stage / 'export', stage / 'diagnostics'
    export_dir.mkdir()
    diagnostics.mkdir()
    temporary_dir = stage / 'temp'
    temporary_dir.mkdir()
    summary = {'schema_version': 1, 'run_id': stage.name, 'status': 'incomplete', 'mode': mode,
               'sync_mode': args.sync_mode, 'clock': 'runner perf_counter; independent process clocks never subtracted',
               'transfer_mode': args.transfer_mode, 'first_sync_gated': args.gate_first_sync, 'editor_visible': args.visible_editor,
               'recording_mode': args.recording,
               'start_unix_seconds': time.time(), 'owned_pids': [], 'quality_oracle': 'INCONCLUSIVE: run structural/material/render validation separately',
               'os_cache_state': args.os_cache_state, 'configuration_changes': [], 'timeout_seconds': args.timeout,
               'source': str(source) if source else None, 'source_sha256': lifecycle.sha256(source) if source else None,
               'editor': str(args.editor), 'blender': str(args.blender), 'host_pid': os.getpid(),
               'system': {'platform': platform.platform(), 'logical_cpu_count': os.cpu_count()}}
    for label, path in (('editor', args.editor), ('engine', args.editor.parent / 'Engine_d.dll'),
                        ('plugin', ROOT / 'Plugins/BlenderLiveLink/bin/debug/AiluBlenderLiveLink.dll'), ('blender', args.blender)):
        summary[label + '_sha256'] = lifecycle.sha256(path) if path.is_file() else None
    summary['addon_source_sha256'] = {path.name: lifecycle.sha256(path) for path in (ROOT / 'Tools/Blender/ailu_live_link').glob('*.py')}
    for key, command in (('head', ['git', 'rev-parse', 'HEAD']), ('dirty_status', ['git', 'status', '--short', '--ignore-submodules'])):
        completed = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
        summary[key] = completed.stdout.strip() if completed.returncode == 0 else {'unavailable': completed.stderr}
    config_path = lifecycle.selected_engine_config(args.editor)
    summary['engine_config_path'] = str(config_path)
    summary['engine_config_original_sha256'] = lifecycle.sha256(config_path)
    summary['engine_config'] = json.loads(config_path.read_text(encoding='utf-8-sig'))
    summary['asset_batch_policy'] = 'force' if os.environ.get('AILU_BLENDER_ASSET_BATCH') == 'force' else 'auto'
    summary['source_group_policy'] = 'single' if os.environ.get('AILU_BLENDER_SOURCE_GROUP') == 'single' else 'sequential'
    summary['resource_reuse_policy'] = 'disabled' if os.environ.get('AILU_BLENDER_RESOURCE_REUSE') == '0' else 'enabled'
    snapshots = {path: (path.exists(), path.read_bytes() if path.is_file() else None)
                 for path in lifecycle.shared_state_paths(args.editor)} if mode != 'receiver' else {}
    write_json(stage / 'run.json', summary)
    editor_process = blender_process = capture_process = observer_process = peer = receiver = None
    sampler = ResourceSampler(stage)
    if sampler.summary['available']:
        sampler.thread.start()
    env = dict(os.environ, AILU_BLENDER_DIAGNOSTICS_DIR=str(diagnostics), AILU_BLENDER_DIAGNOSTICS_MODE=args.sync_mode,
               AILU_BLENDER_PERF_TIMEOUT=str(args.timeout), AILU_BLENDER_PERF_HOLD_TIMEOUT=str(args.timeout), AILU_BLENDER_PERF_SYNCS=str(args.sync_count),
               TEMP=str(temporary_dir), TMP=str(temporary_dir), AILU_BLENDER_PERF_TEMP=str(temporary_dir))
    if args.diagnostics_off:
        env['AILU_BLENDER_DIAGNOSTICS'] = '0'
    if args.installed_addon:
        env['AILU_BLENDER_PERF_INSTALLED'] = '1'
    if args.addon_operator:
        env['AILU_BLENDER_PERF_OPERATOR'] = '1'
    env['AILU_BLENDER_PERF_TRANSFER_MODE'] = args.transfer_mode
    env['AILU_BLENDER_PERF_RECORDING'] = args.recording
    if args.gate_first_sync:
        env['AILU_BLENDER_PERF_GATE_FIRST_SYNC'] = '1'
    if args.source_reference:
        env['AILU_BLENDER_PERF_SOURCE_REFERENCE'] = '1'
    if args.shed_incremental:
        env['AILU_BLENDER_PERF_SHED_INCREMENTAL'] = '1'
        env['AILU_BLENDER_PERF_INCREMENTAL_GATE'] = '1'
    if args.persist_scene:
        env['AILU_BLENDER_CAPTURE_SAVE_SCENE'] = '1'
    for option, variable in ((args.bake_reference, 'AILU_BLENDER_PERF_BAKE_REFERENCE'), (args.material_reference, 'AILU_BLENDER_PERF_MATERIAL_REFERENCE')):
        if option:
            env[variable] = str(option.resolve())
    if args.full_sync_budget_ms is not None:
        env['AILU_BLENDER_LIVE_LINK_FULL_SYNC_BUDGET_MS'] = str(args.full_sync_budget_ms)
    if args.disable_mesh_cache:
        env['AILU_BLENDER_LIVE_LINK_DISABLE_MESH_CACHE'] = '1'
    logs, log_path = [], ROOT / 'FileAppender_log.txt'
    try:
        if args.allow_incomplete_stream:
            verification_start=time.perf_counter()
            provenance=json.loads((args.packets.parent/'prefix_manifest.json').read_text(encoding='utf-8'))
            if provenance.get('status')!='PREPARED_PARTIAL' or provenance.get('end_synthesized') is not False:
                raise ValueError('Incomplete replay requires verified prepare_blender_link_prefix.py evidence')
            identity=provenance.get('path_identity_audit',{})
            source_paths={item['source_path'] for item in provenance.get('dependencies',[])}
            target_paths={item['target'] for item in provenance.get('dependencies',[])}
            if identity.get('status')!='PASS' or len(source_paths)!=len(target_paths):
                raise ValueError('Prepared dependencies must preserve one distinct target path per original source path')
            if lifecycle.sha256(args.packets)!=provenance.get('output_sha256'):
                raise ValueError('Prepared prefix hash changed')
            for dependency in provenance.get('dependencies',[]):
                if lifecycle.sha256(Path(dependency['target']))!=dependency['sha256']:
                    raise ValueError('Prepared prefix dependency hash changed: '+dependency['target'])
            summary.update(prefix_provenance=provenance,prefix_dependency_verification_us=(time.perf_counter()-verification_start)*1e6,
                           full_sync_complete=False,end_synthesized=False)
        if mode != 'replay':
            if source:
                if stage.is_relative_to(source.parent):
                    raise ValueError('Output must not be inside the source directory')
                setup_start = time.perf_counter()
                summary['source_dependencies'] = [{'relative_path': str(path.relative_to(source.parent)), 'bytes': path.stat().st_size,
                    'sha256': lifecycle.sha256(path)} for path in sorted(source.parent.rglob('*')) if path.is_file()]
                summary['source_dependency_hash_setup_us'] = (time.perf_counter() - setup_start) * 1e6
                write_json(stage / 'run.json', summary)
                copy_start = time.perf_counter()
                shutil.copytree(source.parent, stage / 'input')
                fixture = stage / 'input' / source.name
                summary.update(source_copy=str(fixture), source_copy_sha256=lifecycle.sha256(fixture), source_copy_us=(time.perf_counter() - copy_start) * 1e6)
            else:
                fixture = stage / 'fixture/tiny.blend'
                fixture.parent.mkdir()
                lifecycle.make_fixture(args.blender, fixture, stage / 'fixture/create.log', args.timeout, args.fixture_kind, 'full')
        if mode == 'receiver':
            receiver = FastReceiver(stage, args.receiver_delay_ms / 1000, args.disconnect_after)
            receiver.thread.start()
            port = receiver.port
        else:
            port = lifecycle.find_free_port()
            project = create_project(args.project, stage / 'project')
            summary['project'] = str(project)
            if args.disable_native_capturers:
                config = dict(summary['engine_config'])
                changes = {key: {'before': config.get(key), 'after': False} for key in ('_enable_rdc', '_enable_pix')
                           if config.get(key) is not False}
                config.update(_enable_rdc=False, _enable_pix=False)
                config_path = args.editor.parent / 'EngineConfig.json'
                config_path.write_text(json.dumps(config, indent=2), encoding='utf-8')
                summary['engine_config_path'] = str(config_path)
                summary['engine_config'] = config
                summary['configuration_changes'].append({'purpose': 'Explicit native capturer isolation; RenderGraph ImageCapture is independent.',
                    'path': str(config_path), 'changes': changes, 'restoration': 'Exact pre-run bytes restored in finally.'})
            if args.enable_dred:
                config = dict(summary['engine_config'])
                changes = {key: {'before': config.get(key), 'after': True} for key in ('_enable_dred_breadcrumbs', '_enable_dred_page_fault')
                           if config.get(key) is not True}
                config.update(_enable_dred_breadcrumbs=True, _enable_dred_page_fault=True)
                config_path = args.editor.parent / 'EngineConfig.json'
                config_path.write_text(json.dumps(config, indent=2), encoding='utf-8')
                summary['engine_config_path'] = str(config_path)
                summary['engine_config'] = config
                summary['configuration_changes'].append({'purpose': 'Explicit DRED fault diagnosis; additional diagnostic overhead is not a timing control.',
                    'path': str(config_path), 'changes': changes, 'restoration': 'Exact pre-run bytes restored in finally.'})
            if args.disable_d3d_debug_layer:
                config = dict(summary['engine_config'])
                changes = {'_enable_d3d12_debug_layer': {'before': config.get('_enable_d3d12_debug_layer'), 'after': False}}
                config['_enable_d3d12_debug_layer'] = False
                config_path = args.editor.parent / 'EngineConfig.json'
                config_path.write_text(json.dumps(config, indent=2), encoding='utf-8')
                summary['engine_config_path'] = str(config_path)
                summary['engine_config'] = config
                summary['configuration_changes'].append({'purpose': 'Explicit D3D/DXGI debug-configuration control; not correctness or performance acceptance.',
                    'path': str(config_path), 'changes': changes, 'restoration': 'Exact pre-run bytes restored in finally.'})
            for path in lifecycle.SHARED_STATE:
                if path.name in {'FileAppender_log.txt', 'crash.log'} and path.exists():
                    path.write_bytes(b'')
            env['AILU_BLENDER_LIVE_LINK_PORT'] = str(port)
            editor_log = (stage / 'editor_stdout.log').open('wb')
            logs.append(editor_log)
            editor_state = stage / 'editor-state'
            editor_state.mkdir()
            log_path = editor_state / 'FileAppender_log.txt'
            summary['engine_log_path'] = str(log_path)
            summary['engine_log_scope'] = 'Authoritative isolated FileAppender; outer Editor exceptions write here without OutputDebugString.'
            editor_command = [str(args.editor), str(project), '--editor-user-dir', str(editor_state)]
            if args.capture or args.progressive_capture or args.progressive_negative:
                grants = 'safe_write,external_effect' + (',destructive_write' if args.persist_scene else '')
                editor_command.append('--automation-grant=' + grants)
            elif args.reuse_validation and env.get('AILU_BLENDER_M4_ENTITY_LIFECYCLE') == '1':
                editor_command.append('--automation-grant=safe_write')
            if args.capture_debug_output:
                from windows_debug_output import start_editor
                debug_log_path = stage / 'engine_debug.log'
                summary['debug_transport_path'] = str(debug_log_path)
                editor_process = start_editor(editor_command, ROOT, editor_log, env, debug_log_path, visible=args.visible_editor)
            else:
                editor_process = lifecycle.start_hidden(editor_command, ROOT, editor_log, env)
            summary['owned_pids'].append(editor_process.pid)
            summary['engine_pid'] = editor_process.pid
            sampler.add('Editor', editor_process)
            lifecycle.wait_for(lambda: log_path.exists() and f'Server listening on 127.0.0.1:{port}' in log_path.read_text(encoding='utf-8', errors='replace'),
                               args.startup_timeout, 'owned Editor Live Link listener', {'Editor': editor_process})
            lifecycle.wait_for(lambda: lifecycle.has_editor_session(project.parent, editor_process.pid),
                               args.startup_timeout, 'owned Editor automation session', {'Editor': editor_process})
            actual_log = log_path.read_text(encoding='utf-8', errors='replace')
            selected_marker = 'Loading EngineConfig from ' + str(config_path).replace('\\', '/')
            summary['engine_config_load_verified'] = selected_marker.casefold() in actual_log.replace('\\', '/').casefold()
            if not summary['engine_config_load_verified']:
                raise RuntimeError('Actual Editor EngineConfig selection differs from the recorded configuration')
            if args.disable_native_capturers and ('RenderDoc API loaded' in actual_log or 'RenderDoc v' in actual_log):
                raise RuntimeError('Native capture SDK remained active despite isolated configuration')
        summary['port'] = port
        write_json(stage / 'run.json', summary)
        env['AILU_BLENDER_LIVE_LINK_PORT'] = str(port)
        def observed_engine_imports(required):
            # Only terminated lines are complete transport records while FileAppender is still buffered.
            text = log_path.read_text(encoding='utf-8', errors='replace')
            rows = engine_metrics(text[:text.rfind('\n') + 1])
            if len(rows) >= required:
                return rows
            debug_path = stage / 'engine_debug.log'
            if debug_path.is_file():
                debug = debug_path.read_text(encoding='utf-8', errors='replace')
                alternative = engine_metrics(debug[:debug.rfind('\n') + 1])
                if len(alternative) >= required:
                    if rows != alternative[:len(rows)]:
                        raise RuntimeError('Complete FileAppender and debug timing rows disagree')
                    summary['engine_imports_timing_source'] = {
                        'path': str(debug_path), 'reason': 'Complete debug rows; FileAppender buffered its suffix.',
                        'completion_gate': 'owned per-run diagnostic End' if not args.diagnostics_off else 'complete log rows; diagnostics explicitly disabled'}
                    return alternative
            return rows
        def completed_runs(run_ids, expected_log_ends=None):
            if args.diagnostics_off:
                expected_log_ends = len(run_ids) if expected_log_ends is None else expected_log_ends
                return len(observed_engine_imports(expected_log_ends)) >= expected_log_ends
            return all(engine_run_completed(diagnostics, run_id, editor_process.pid) for run_id in run_ids)
        readiness_rpc = None
        readiness_started = None
        readiness_checkpoint = 0.0
        def sample_readiness():
            nonlocal readiness_checkpoint
            if readiness_rpc is None:
                return False
            before = time.perf_counter()
            status = readiness_rpc.Call('blender_link.status')
            elapsed = (time.perf_counter() - readiness_started) * 1e6
            row = {'runner_trigger_elapsed_us': elapsed, 'rpc_wall_us': (time.perf_counter() - before) * 1e6,
                'status': {key: status.get(key) for key in ('preview_ready', 'full_resolution_ready', 'refinement_pending',
                    'refinement_failed', 'preview_texture_failures', 'preview_pending_materials', 'texture_prepare_running',
                    'texture_prepare_reserved_bytes', 'texture_prepare_peak_running', 'texture_prepare_peak_reserved_bytes')}}
            readiness = summary['preview_readiness']
            readiness['samples'].append(row)
            if args.readiness_lightweight:
                readiness['max_rpc_wall_us'] = max(readiness.get('max_rpc_wall_us', 0.0), row['rpc_wall_us'])
            if status.get('preview_ready'):
                readiness.setdefault('first_preview_ready', row)
            if status.get('full_resolution_ready'):
                readiness.setdefault('first_full_resolution_ready', row)
            settled = (status.get('preview_ready') and status.get('refinement_pending') == 0
                       and status.get('preview_pending_materials') == 0)
            if settled:
                readiness.setdefault('refinement_settled', row)
            complete = bool(status.get('preview_ready')) if args.preview_only else settled
            if not args.readiness_lightweight or complete or time.perf_counter() - readiness_checkpoint >= 5.0:
                write_json(stage / 'preview_readiness.json', readiness)
                readiness_checkpoint = time.perf_counter()
            return complete
        def capture_engine_checkpoint(index, run_id, end_sequence=None):
            nonlocal capture_process
            if not args.engine_checkpoints:
                return
            if mode not in ('native', 'replay') or args.allow_incomplete_stream or args.diagnostics_off:
                raise RuntimeError('Engine checkpoints require complete owned native/replay applied-End diagnostics')
            if not engine_run_completed(diagnostics, run_id, editor_process.pid):
                raise RuntimeError('Engine checkpoint cannot precede the owned applied End')
            report_path = diagnostics / run_id / 'engine_summary.json'
            before = read_engine_report(report_path)
            if not isinstance(before.get('current_sequence'), int) or before['current_sequence'] <= 0:
                raise RuntimeError('Engine checkpoint requires a positive applied End sequence')
            if end_sequence is not None and before.get('current_sequence') != end_sequence:
                raise RuntimeError('Engine checkpoint End sequence differs from recording')
            directory = stage / 'engine_checkpoints' / f'sync_{index:03d}'
            directory.mkdir(parents=True, exist_ok=False)
            checkpoint_log = (directory / 'observer.log').open('wb')
            logs.append(checkpoint_log)
            checkpoint_start = time.perf_counter()
            capture_process = lifecycle.start_hidden(['node', str(ROOT / 'Test/BlenderLinkPerformanceCapture.mjs'),
                str(project.parent), str(directory)], ROOT, checkpoint_log,
                dict(env, AILU_BLENDER_CAPTURE_EDITOR_PID=str(editor_process.pid), AILU_BLENDER_CAPTURE_ALL_ENTITIES='1',
                     AILU_BLENDER_CAPTURE_SNAPSHOT_ONLY='1', AILU_BLENDER_CAPTURE_MESH_FINGERPRINTS='1'))
            summary['owned_pids'].append(capture_process.pid)
            lifecycle.wait_for(lambda: capture_process.poll() is not None, min(args.timeout, 600),
                f'owned read-only Engine checkpoint {index}', {'Editor': editor_process})
            if capture_process.returncode:
                raise RuntimeError('Engine checkpoint failed; see ' + str(directory / 'observer.log'))
            snapshot_path = directory / 'engine_snapshot.json'
            snapshot = json.loads(snapshot_path.read_text(encoding='utf-8'))
            content = snapshot.get('mesh_content_fingerprints', {})
            if snapshot.get('editor_pid') != editor_process.pid or content.get('schema') != 1 or content.get('algorithm') != 'sha256' or content.get('source') != 'current_cpu_mesh':
                raise RuntimeError('Engine checkpoint lacks its owned current CPU mesh fingerprint evidence')
            if not engine_run_completed(diagnostics, run_id, editor_process.pid):
                raise RuntimeError('Owned applied-End diagnostic changed during checkpoint')
            after = read_engine_report(report_path)
            if before.get('current_sequence') != after.get('current_sequence'):
                raise RuntimeError('Engine command sequence advanced during the paused checkpoint')
            wall_us = (time.perf_counter() - checkpoint_start) * 1e6
            summary.setdefault('engine_checkpoints', []).append({'sync_index': index, 'run_id': run_id,
                'end_sequence': before.get('current_sequence'), 'path': str(snapshot_path), 'sha256': lifecycle.sha256(snapshot_path),
                'wall_us': wall_us, 'observer_exit_code': capture_process.returncode, 'unique_mesh_count': content.get('unique_mesh_count'),
                'diagnostic_before': before, 'diagnostic_after': after,
                'scope': 'Read-only actual CPU Mesh content after owned applied End, before releasing next Begin; not GPU readback or visual acceptance.'})
            summary['engine_checkpoint_oracle_overhead_us'] = sum(item['wall_us'] for item in summary['engine_checkpoints'])
            summary['runner_timing_instrumentation'] = {'engine_checkpoints_enabled': True,
                'raw_replay_window_includes_oracle_pauses': mode == 'replay', 'total_runner_wall_includes_oracle_pauses': True,
                'native_per_sync_trigger_window_excludes_preceding_checkpoint': mode == 'native',
                'rule': 'Keep raw wall values. CPU hashing also perturbs caches/scheduling; paused oracle wall is not a counterfactual saving. '
                        'Native next-sync trigger begins only after the previous checkpoint finishes; producer/Engine phase values are unchanged.'}
            write_json(stage / 'summary_partial.json', summary)
        summary['completion_observer'] = ('Receiver wire End; no Engine peer' if mode == 'receiver' else
                                         'Owned per-run JSON counters/last sequence/empty queue; intentionally no End' if args.allow_incomplete_stream else
                                         'Complete log rows; diagnostics explicitly disabled' if args.diagnostics_off else
                                         'Owned per-run JSON reports with matching run ID/PID and actual applied Begin/End')
        started = time.perf_counter()
        if mode == 'replay':
            summary['recording'] = packet_manifest(args.packets,args.allow_incomplete_stream)
            if not summary['recording']['ends'] and not args.allow_incomplete_stream:
                raise ValueError('Recording has no FullSync End')
            ends_applied = 0
            def wait_replay_end(sequence):
                nonlocal ends_applied
                ends_applied += 1
                run_ids = [item.get('run_id') for item in summary['recording']['begins'][:ends_applied]]
                lifecycle.wait_for(lambda: completed_runs(run_ids),
                                   args.timeout, f'recorded End {sequence} applied before next Begin', {'Editor': editor_process})
                capture_engine_checkpoint(ends_applied - 1, run_ids[-1], sequence)
            gated = len(summary['recording']['ends']) > 1 or args.engine_checkpoints
            summary['replay_end_gated'] = gated
            peer = replay(args.packets, port, args.timeout, wait_replay_end if gated else None)
            summary['runner_send_drained_us'] = (time.perf_counter() - started) * 1e6
        else:
            blender_log = (stage / 'blender.log').open('wb')
            logs.append(blender_log)
            blender_process = lifecycle.start_hidden([str(args.blender), '--background', '--factory-startup', '--disable-autoexec', str(fixture),
                '--python-exit-code', '1', '--python', str(ROOT / 'Test/BlenderLinkPerformanceExport.py'), '--', str(export_dir)], fixture.parent, blender_log, env)
            summary['owned_pids'].append(blender_process.pid)
            summary['blender_pid'] = blender_process.pid
            sampler.add('Blender', blender_process)
            write_json(stage / 'run.json', summary)
            if args.gate_first_sync:
                lifecycle.wait_for(lambda: (export_dir / 'ready_to_sync.json').exists(), args.startup_timeout,
                                   'Blender loaded and connected before sync trigger', {'Blender': blender_process, 'Editor': editor_process})
                summary['blender_startup_before_sync_us'] = (time.perf_counter() - started) * 1e6
                if args.progressive_fixture:
                    observer_log = (stage / 'progressive_observer.log').open('wb')
                    logs.append(observer_log)
                    observer_output = stage / 'progressive-observer'
                    observer_timeout = min(args.timeout, 600)
                    observer_command = [sys.executable, '-B', str(ROOT / 'Test/BlenderLinkValidation/progressive_texture_observer.py'),
                        '--project', str(project.parent), '--stage', str(stage), '--fixture', str(args.progressive_fixture),
                        '--output', str(observer_output), '--pid', str(editor_process.pid), '--timeout', str(observer_timeout)]
                    if args.progressive_capture:
                        observer_command.append('--capture')
                    observer_process = lifecycle.start_hidden(observer_command, ROOT, observer_log, env)
                    summary['owned_pids'].append(observer_process.pid)
                    sampler.add('ProgressiveObserver', observer_process)
                    summary['progressive_observer'] = {'pid': observer_process.pid, 'output': str(observer_output),
                        'source_reference': str(args.progressive_fixture), 'capture_enabled': args.progressive_capture,
                        'timeout_seconds': observer_timeout, 'startup_and_source_proof_outside_sync_window': True,
                        'raw_sync_window_includes_observer_rpc_and_enabled_capture': True}
                    def observer_ready():
                        ready_path = observer_output / 'ready.json'
                        if not ready_path.is_file():
                            return False
                        ready = json.loads(ready_path.read_text(encoding='utf-8'))
                        return (observer_process.poll() is None and ready.get('status') == 'ready'
                                and ready.get('editor_pid') == editor_process.pid and ready.get('observer_pid') == observer_process.pid)
                    lifecycle.wait_for(observer_ready, min(args.startup_timeout, observer_timeout),
                        'progressive observer owned project/source proof ready before sync trigger',
                        {'Blender': blender_process, 'Editor': editor_process, 'ProgressiveObserver': observer_process})
                    summary['progressive_observer']['ready'] = json.loads((observer_output / 'ready.json').read_text(encoding='utf-8'))
                if args.preview_readiness:
                    from WidgetAuthoringEditorAcceptance import RpcClient
                    session = read_engine_report(project.parent / '.ailu/editor_session.json')
                    if session.get('pid') != editor_process.pid:
                        raise RuntimeError('Readiness RPC ownership mismatch')
                    readiness_output = stage / 'readiness'
                    readiness_output.mkdir()
                    readiness_rpc = RpcClient(session, readiness_output, caller='PreviewReadinessTiming',
                                              history_limit=1 if args.readiness_lightweight else None)
                    summary['preview_readiness'] = {'samples': [],
                        'scope': 'Runner-clock upper-bound observations of owner readiness; not earliest displayed GPU frame.',
                        'capture_enabled': False, 'rpc_sampling_included_in_raw_wall': True,
                        'lightweight': args.readiness_lightweight, 'measurement_end': 'preview_ready' if args.preview_only else 'refinement_settled'}
                started = time.perf_counter()
                readiness_started = started
                (export_dir / 'start_sync').touch()
            for index in range(args.sync_count):
                export_path = export_dir / ('export.json' if index == 0 else f'export_{index}.json')
                if index:
                    (export_dir / f'next_full_sync_{index}').touch()
                def completed():
                    if args.preview_readiness:
                        sample_readiness()
                    if receiver and receiver.summary.get('status') == 'failed':
                        raise RuntimeError('Receiver failed: ' + receiver.summary.get('error', 'unknown'))
                    if not export_path.exists():
                        return False
                    if receiver:
                        return len(receiver.summary['ends']) >= index + 1
                    export = json.loads(export_path.read_text(encoding='utf-8'))
                    run_ids = [item.get('run_id') for item in export.get('sync_runs', [])]
                    return (args.diagnostics_off or bool(run_ids)) and completed_runs(run_ids, index + 1)
                lifecycle.wait_for(completed, args.timeout, f'sync {index} sender drain and receiver/apply End', {'Blender': blender_process, 'Editor': editor_process})
                export = json.loads(export_path.read_text(encoding='utf-8'))
                summary.setdefault('exports', []).append(export)
                summary.setdefault('runner_windows', []).append({'sync_index': index, 'trigger_to_confirmed_completion_us': (time.perf_counter() - started) * 1e6,
                    'source_reference_report_overhead_included': bool(args.source_reference),
                    'boundary': 'sender report available + receiver wire End; enabled source-reference work included; no Engine peer' if receiver else
                    'sender report available + Engine End applied; overlap, poll latency and enabled source-reference report work included'})
                write_json(stage / 'summary_partial.json', summary)
                if args.engine_checkpoints:
                    run_id = export.get('sync_runs', [])[-1].get('run_id')
                    capture_engine_checkpoint(index, run_id)
                # Release the next marker only after the preceding read-only oracle finished.
                started = time.perf_counter()
            if args.recording == 'full':
                summary['recording'] = packet_manifest(export_dir / 'packets.bin')
            else:
                summary['recording_evidence'] = {'available': False, 'mode': 'timing-only',
                    'note': 'No packets/replay/content evidence; completion uses owned diagnostic and sender count/byte correlation.'}
            if not all(item.get('source_restored') for item in summary['exports']):
                raise RuntimeError('Exporter failed source state restoration')
        if args.allow_incomplete_stream:
            recording=summary['recording']
            engine_report_path=diagnostics/recording['begins'][0]['run_id']/'engine_summary.json'
            def prefix_complete():
                report=read_engine_report(engine_report_path)
                if report.get('apply_failure_observed') or report.get('status')=='failed':
                    raise RuntimeError('Engine failed applying incomplete prefix')
                engine_metrics(log_path.read_text(encoding='utf-8',errors='replace'))
                return prefix_engine_matches(recording,report)
            lifecycle.wait_for(prefix_complete,args.timeout,'all prefix message counts/payload bytes and last sequence applied',{'Editor':editor_process})
            summary['prefix_observed_applied_us']=(time.perf_counter()-started)*1e6
            summary['prefix_applied_checkpoint']=read_engine_report(engine_report_path)
            observer_log=(stage/'prefix_observer.log').open('wb')
            logs.append(observer_log)
            observer_code=("import fs from 'node:fs'; import {Rpc,Write} from './Test/TaaEditorAcceptanceClient.mjs';"
                "const s=JSON.parse(fs.readFileSync(process.argv[2]+'/.ailu/editor_session.json','utf8'));"
                "if(s.pid!==Number(process.env.AILU_BLENDER_PREFIX_EDITOR_PID))throw Error('owned PID mismatch');"
                "const query=await Rpc('scene.query_entities',{offset:0,limit:64});"
                "Write('prefix_cpu_snapshot.json',{editor_pid:s.pid,query,evidence:'Owner CPU state sample after diagnostic-confirmed prefix; no End or GPU completion'});")
            observer_process=lifecycle.start_hidden(['node','--input-type=module','-e',observer_code,'BlenderLinkPrefixSnapshot',
                str(project.parent),str(stage)],ROOT,observer_log,dict(env,AILU_BLENDER_PREFIX_EDITOR_PID=str(editor_process.pid),AILU_ACCEPTANCE_RPC_TIMEOUT_MS='1000'))
            summary['owned_pids'].append(observer_process.pid)
            lifecycle.wait_for(lambda:observer_process.poll() is not None,min(args.timeout,60),'owned CPU observer RPC',{'Editor':editor_process})
            if observer_process.returncode:
                raise RuntimeError('Prefix CPU observer failed; see prefix_observer.log')
            summary['prefix_cpu_snapshot']=json.loads((stage/'prefix_cpu_snapshot.json').read_text(encoding='utf-8'))
            settle_start=time.perf_counter()
            before=read_engine_report(engine_report_path)
            while time.perf_counter()-settle_start<args.maintenance_settle_seconds:
                if editor_process.poll() is not None:
                    raise RuntimeError('Editor exited during bounded maintenance sample')
                engine_metrics(log_path.read_text(encoding='utf-8',errors='replace'))
                time.sleep(min(.5,max(0,args.maintenance_settle_seconds-(time.perf_counter()-settle_start))))
            after=read_engine_report(engine_report_path)
            delta={name:{key:value.get(key,0)-before.get('phases',{}).get(name,{}).get(key,0)
                         for key in ('count','total_us','bytes')} for name,value in after.get('phases',{}).items()}
            summary['maintenance_window']={'requested_seconds':args.maintenance_settle_seconds,'runner_wall_us':(time.perf_counter()-settle_start)*1e6,
                'first_engine_report_wall_us':before.get('wall_us'),'last_engine_report_wall_us':after.get('wall_us'),'phase_deltas':delta,
                'semantics':'Sampled safe-boundary inclusive phase deltas; report cadence may differ from runner window. This is not a completion criterion.'}
            peer.close()
            peer=None
            lifecycle.wait_for(lambda:prefix_engine_matches(recording,read_engine_report(engine_report_path),True),min(args.timeout,60),
                               'incomplete Engine report after normal disconnect',{'Editor':editor_process})
            summary['prefix_disconnect_checkpoint']=read_engine_report(engine_report_path)
        if mode != 'receiver' and not args.allow_incomplete_stream:
            run_ids = ([item.get('run_id') for export in summary['exports'] for item in export.get('sync_runs', [])]
                       if args.recording == 'timing-only' else [item.get('run_id') for item in summary['recording']['begins']])
            expected = len(run_ids)
            lifecycle.wait_for(lambda: completed_runs(run_ids),
                               args.timeout, 'Engine applied all recorded End packets', {'Editor': editor_process})
            lifecycle.wait_for(lambda: len(observed_engine_imports(expected)) >= expected, min(args.timeout, 30),
                               'complete End timing transport rows after diagnostic-confirmed completion', {'Editor': editor_process})
            summary['engine_imports'] = observed_engine_imports(expected)
            if args.preview_readiness:
                lifecycle.wait_for(sample_readiness, args.timeout,
                    'preview ready' if args.preview_only else 'preview refinement settled (failures retained)', {'Editor': editor_process})
            summary['runner_trigger_to_apply_end_us'] = (time.perf_counter() - started) * 1e6 if mode == 'replay' else None
            if args.progressive_fixture:
                lifecycle.wait_for(lambda: observer_process.poll() is not None, min(args.timeout, 600),
                    'progressive preview/refinement observer completion while keeping owned Editor and Blender alive',
                    {'Blender': blender_process, 'Editor': editor_process})
                result_path = stage / 'progressive-observer/result.json'
                if not result_path.is_file():
                    raise RuntimeError('Progressive observer exited without a result report')
                summary['progressive_validation'] = json.loads(result_path.read_text(encoding='utf-8'))
                if observer_process.returncode or summary['progressive_validation'].get('status') not in ('PASS', 'INCONCLUSIVE'):
                    raise RuntimeError('Progressive observer failed; see progressive_validation and progressive_observer.log')
                summary['quality_oracle'] = ('Progressive sub-verdicts retained verbatim; INCONCLUSIVE is not pixel/first-frame acceptance. '
                                             'Runner PASS applies to its completion/restoration audit only.')
            if args.source_reference:
                snapshot_dir = stage / 'source_snapshot'
                snapshot_dir.mkdir()
                snapshot_log = (stage / 'source_snapshot.log').open('wb')
                logs.append(snapshot_log)
                snapshot_start = time.perf_counter()
                capture_process = lifecycle.start_hidden(['node', str(ROOT / 'Test/BlenderLinkPerformanceCapture.mjs'),
                    str(project.parent), str(snapshot_dir)], ROOT, snapshot_log,
                    dict(env, AILU_BLENDER_CAPTURE_EDITOR_PID=str(editor_process.pid),
                         AILU_BLENDER_CAPTURE_ALL_ENTITIES='1', AILU_BLENDER_CAPTURE_SNAPSHOT_ONLY='1',
                         AILU_BLENDER_CAPTURE_MESH_FINGERPRINTS='1' if args.engine_checkpoints else '0'))
                summary['owned_pids'].append(capture_process.pid)
                lifecycle.wait_for(lambda: capture_process.poll() is not None, min(args.timeout, 300),
                                   'independent unchanged Engine state snapshot', {'Editor': editor_process})
                if capture_process.returncode:
                    raise RuntimeError('Unchanged Engine snapshot failed; see source_snapshot.log')
                summary['source_snapshot'] = {'path': str(snapshot_dir / 'engine_snapshot.json'),
                    'wall_us': (time.perf_counter() - snapshot_start) * 1e6,
                    'scope': 'Unchanged post-End actual state before any mutation; validation overhead outside producer timings.'}
            if args.shed_incremental:
                observer_log = (stage / 'shed_incremental_observer.log').open('wb')
                logs.append(observer_log)
                observer_process = lifecycle.start_hidden(['node', str(ROOT / 'Test/BlenderLinkValidation/m4_shed_incremental.mjs'),
                    str(project.parent), str(stage), str(editor_process.pid)], ROOT, observer_log, env)
                summary['owned_pids'].append(observer_process.pid)
                (export_dir / 'start_shed_incremental').touch()
                lifecycle.wait_for(lambda: observer_process.poll() is not None, min(args.timeout, 600),
                                   'M4 real source incremental observer', {'Editor': editor_process, 'Blender': blender_process})
                report_path = stage / 'm4_shed_incremental.json'
                sender_path = stage / 'm4_shed_incremental_sender.json'
                def sender_finished():
                    try:
                        return json.loads(sender_path.read_text(encoding='utf-8')).get('status') in ('PASS', 'FAIL')
                    except (FileNotFoundError, PermissionError, json.JSONDecodeError):
                        return False
                lifecycle.wait_for(sender_finished, min(args.timeout, 90), 'M4 source incremental cleanup/report',
                                   {'Editor': editor_process, 'Blender': blender_process})
                summary['shed_incremental'] = json.loads(report_path.read_text(encoding='utf-8')) if report_path.is_file() else {}
                sender = json.loads(sender_path.read_text(encoding='utf-8')) if sender_path.is_file() else {}
                if observer_process.returncode or summary['shed_incremental'].get('status') != 'PASS' or sender.get('status') != 'PASS':
                    raise RuntimeError('M4 real source incremental assertions failed; see reports')
                # Keep benchmark intervals explicit: mutation traffic has separate reports and is not an unchanged warm sample.
                summary['benchmark_recording'] = summary['recording']
                summary['recording'] = packet_manifest(export_dir / 'packets.bin')
            if args.progressive_negative:
                import progressive_texture_negative as negative_driver
                summary['progressive_negative'], peer = negative_driver.Run(project.parent, stage / 'pn', port, args.packets,
                    editor_process.pid, peer=peer, diagnostics=diagnostics, timeout=min(args.timeout, 90), env=env)
                if summary['progressive_negative'].get('status') != 'PASS':
                    raise RuntimeError('Progressive snapshot negative failed; see pn report')
            if args.reuse_validation:
                # Separate correctness scenario; its mutations and expected failure IDs are not benchmark samples.
                spec = importlib.util.spec_from_file_location('blender_m4_native_reuse',
                    ROOT / 'Test/BlenderLinkValidation/m4_native_reuse.py')
                reuse_driver = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(reuse_driver)
                reuse_output = stage / 'reuse_validation'
                try:
                    summary['reuse_validation'], peer = reuse_driver.Run(project.parent, reuse_output, port, args.packets,
                        editor_process.pid, peer=peer, diagnostics=diagnostics, timeout=min(args.timeout, 90), env=env)
                finally:
                    report_path = reuse_output / 'm4_native_reuse.json'
                    if report_path.is_file():
                        summary['reuse_validation'] = json.loads(report_path.read_text(encoding='utf-8'))
                if summary.get('reuse_validation', {}).get('status') != 'PASS':
                    raise RuntimeError('M4 native reuse lifecycle failed; see reuse_validation report')
            if args.persistence_negative:
                # This is a separate correctness stage. Its intentionally failed runs never replace baseline run IDs or timing.
                peer.close()
                peer = None
                spec = importlib.util.spec_from_file_location('blender_m3_native_failures',
                    ROOT / 'Test/BlenderLinkValidation/m3_native_failures.py')
                negative_driver = importlib.util.module_from_spec(spec)
                spec.loader.exec_module(negative_driver)
                negative_output = stage / 'negative'
                try:
                    summary['persistence_negative'] = negative_driver.Run(project.parent, negative_output, port, args.packets,
                        editor_process.pid, engine_log=log_path, diagnostics=diagnostics, timeout=min(args.timeout, 120), env=env)
                finally:
                    report_path = negative_output / 'm3_native_failures.json'
                    if report_path.is_file():
                        summary['persistence_negative'] = json.loads(report_path.read_text(encoding='utf-8'))
                if summary.get('persistence_negative', {}).get('status') != 'PASS':
                    raise RuntimeError('M3 native persistence negative cases failed; see negative report')
            if args.capture:
                camera = args.capture_camera or (export_dir / 'camera.json' if mode == 'native' else args.packets.parent / 'camera.json')
                if not camera.is_file():
                    raise FileNotFoundError(f'Capture needs a camera.json or --capture-camera: {camera}')
                if editor_process.poll() is not None:
                    raise RuntimeError('Editor exited before capture')
                capture_dir = stage / 'capture'
                capture_dir.mkdir()
                shutil.copy2(camera, capture_dir / 'camera.json')
                capture_log = (stage / 'capture.log').open('wb')
                logs.append(capture_log)
                summary['capture'] = {'status': 'running', 'output': str(capture_dir), 'camera': str(camera),
                                      'timeout_seconds': args.capture_timeout, 'driver': 'BlenderLinkPerformanceCapture.mjs'}
                capture_start = time.perf_counter()
                try:
                    capture_process = lifecycle.start_hidden(['node', str(ROOT / 'Test/BlenderLinkPerformanceCapture.mjs'),
                        str(project.parent), str(capture_dir), str(export_dir / 'packets.bin' if mode == 'native' else args.packets)],
                        ROOT, capture_log, dict(env, AILU_BLENDER_CAPTURE_EDITOR_PID=str(editor_process.pid),
                            AILU_BLENDER_CAPTURE_MESH_FINGERPRINTS='1' if args.engine_checkpoints else '0'))
                    summary['owned_pids'].append(capture_process.pid)
                    lifecycle.wait_for(lambda: capture_process.poll() is not None, args.capture_timeout,
                                       'RenderGraph capture driver completion', {'Editor': editor_process})
                    if capture_process.returncode:
                        raise RuntimeError(f'Capture driver exited {capture_process.returncode}; see capture.log')
                    summary['capture'].update(status='CAPTURED', wall_us=(time.perf_counter() - capture_start) * 1e6,
                                              quality='Capture transport/driver checks only; inspect manifest and image analysis separately')
                except Exception as error:
                    summary['capture'].update(status='FAIL', error=f'{type(error).__name__}: {error}')
                    raise
        if args.inject_failure:
            raise RuntimeError('Injected failure after completion')
        summary['status'] = 'MEASURED_PARTIAL' if args.allow_incomplete_stream else 'PASS'
    except Exception as error:
        summary.update(status='FAIL', error=f'{type(error).__name__}: {error}')
    finally:
        cleanup_errors = []
        def cleanup(label, action):
            try:
                return action()
            except Exception as error:
                cleanup_errors.append({'step': label, 'error': f'{type(error).__name__}: {error}'})
                return None
        summary['end_unix_seconds'] = time.time()
        cleanup('release exporter', lambda: (export_dir / 'release').touch())
        def close_blender():
            if blender_process and blender_process.poll() is None:
                try:
                    blender_process.wait(timeout=15)
                except subprocess.TimeoutExpired:
                    lifecycle.stop_owned(blender_process)
        cleanup('stop owned Blender', close_blender)
        if peer:
            cleanup('close replay socket', peer.close)
        if receiver:
            cleanup('stop owned receiver', receiver.stop)
            summary['receiver'] = receiver.summary
        cleanup('stop owned capture', lambda: lifecycle.stop_owned(capture_process))
        cleanup('stop owned observer', lambda: lifecycle.stop_owned(observer_process))
        cleanup('close owned Editor', lambda: lifecycle.close_owned_editor(editor_process))
        cleanup('stop memory sampler', sampler.stop)
        summary['memory'] = sampler.summary
        for log in logs:
            cleanup('close owned log', log.close)
        if mode != 'receiver' and log_path.exists():
            cleanup('collect Engine log', lambda: shutil.copy2(log_path, stage / 'engine.log'))
            engine_log = cleanup('read authoritative Editor failure', lambda: log_path.read_text(encoding='utf-8', errors='replace')) or ''
            failures = [line.split('Editor execution failed:', 1)[1].strip() for line in engine_log.splitlines()
                        if 'Editor execution failed:' in line]
            if failures:
                summary['engine_execution_error'] = failures[-1]
            if summary.get('engine_imports'):
                # Explicit correctness drivers may report expected Apply failures after the benchmark; only compare its timing rows here.
                final_rows = cleanup('verify final timing transport', lambda: engine_metrics(engine_log, check_apply_errors=False))
                expected_rows = summary['engine_imports']
                summary['engine_imports_final_file_verified'] = final_rows is not None and final_rows[:len(expected_rows)] == expected_rows
                if not summary['engine_imports_final_file_verified']:
                    summary.update(status='FAIL', timing_validation_error='Final FileAppender timing rows do not match the observed benchmark rows')
                    summary['engine_imports_final_file_rows'] = final_rows
        native_evidence = cleanup('collect isolated native failure evidence', lambda: native_failure_evidence(stage))
        if native_evidence is not None:
            summary['native_failure_evidence'] = native_evidence
        owned = set(summary['owned_pids'])
        active = cleanup('check external processes', lifecycle.active_interactive_processes)
        conflicts = [item for item in active if item['Id'] not in owned] if active is not None else [{'error': 'process inventory unavailable'}]
        restoration = []
        for path, (existed, original) in snapshots.items():
            try:
                if conflicts:
                    raise RuntimeError('External Editor/Blender appeared; preserve shared state')
                if existed:
                    if not path.exists() or path.read_bytes() != original:
                        path.parent.mkdir(parents=True, exist_ok=True)
                        path.write_bytes(original)
                    restored = path.read_bytes() == original
                else:
                    if path.exists():
                        path.unlink()
                    restored = not path.exists()
                restoration.append({'path': str(path), 'restored': restored})
            except Exception as error:
                restoration.append({'path': str(path), 'restored': False, 'error': str(error)})
        summary['restoration'] = restoration
        source_hash = cleanup('verify source hash', lambda: lifecycle.sha256(source)) if source else None
        summary['source_unchanged'] = source is None or source_hash == summary['source_sha256']
        dependency_verify_start = time.perf_counter()
        dependency_failures = []
        for dependency in summary.get('source_dependencies', []):
            path = source.parent / dependency['relative_path']
            digest = cleanup('verify source dependency ' + str(path), lambda: lifecycle.sha256(path))
            if digest != dependency['sha256']:
                dependency_failures.append(str(path))
        summary['source_dependency_hash_verify_us'] = (time.perf_counter() - dependency_verify_start) * 1e6
        summary['source_dependencies_unchanged'] = not dependency_failures
        summary['source_dependency_changes'] = dependency_failures
        summary['process_exit_codes'] = {'Editor': editor_process.returncode if editor_process else None, 'Blender': blender_process.returncode if blender_process else None,
                                         'NodeCapture': capture_process.returncode if capture_process else None,'NodeObserver':observer_process.returncode if observer_process else None}
        summary['owned_processes_exited'] = all(process is None or process.poll() is not None for process in (editor_process, blender_process, capture_process,observer_process))
        if not summary['source_unchanged'] or dependency_failures or any(not row['restored'] for row in restoration) or not summary['owned_processes_exited']:
            summary.update(status='FAIL', restoration_error='Source/shared state/owned process cleanup failed')
        if summary['status'] in ('PASS','MEASURED_PARTIAL') and any(code not in (None, 0) for code in summary['process_exit_codes'].values()):
            summary.update(status='FAIL', error='Owned process abnormal exit')
        summary['diagnostic_runs'] = {}
        for path in diagnostics.rglob('*_summary.json'):
            try:
                summary['diagnostic_runs'].setdefault(path.parent.name, {})[path.stem] = dict(
                    json.loads(path.read_text(encoding='utf-8')), source_report=str(path), report_kind='summary')
            except (OSError, ValueError) as error:
                summary.setdefault('diagnostic_read_errors', []).append({'path': str(path), 'error': str(error)})
        for path in diagnostics.glob('*/blender_partial.json'):
            owners = summary['diagnostic_runs'].setdefault(path.parent.name, {})
            if 'blender_summary' not in owners:
                try:
                    owners['blender_summary'] = dict(json.loads(path.read_text(encoding='utf-8')), source_report=str(path),
                        report_kind='partial_fallback', finality='Last producer checkpoint; runner failure/exit determines incomplete outcome')
                except (OSError, ValueError) as error:
                    summary.setdefault('diagnostic_read_errors', []).append({'path': str(path), 'error': str(error)})
        for path in diagnostics.glob('*/slow_items.json'):
            owners = summary['diagnostic_runs'].get(path.parent.name, {})
            if 'blender_summary' in owners:
                try:
                    owners['blender_summary'].update(slow_items=json.loads(path.read_text(encoding='utf-8')).get('items', []), slow_items_source=str(path))
                except (OSError, ValueError) as error:
                    summary.setdefault('diagnostic_read_errors', []).append({'path': str(path), 'error': str(error)})
        if summary['status'] == 'PASS':
            summary['completion_audit'] = cleanup('audit completion evidence', lambda: audit_summary(summary, args.diagnostics_off))
            if not summary['completion_audit'] or summary['completion_audit']['status'] != 'PASS':
                summary.update(status='FAIL', error='Completion/run-ID/count-byte audit failed; see completion_audit')
        if summary['status']=='MEASURED_PARTIAL':
            summary['completion_audit']=cleanup('audit prefix application',lambda:prefix_audit(summary))
            if not summary['completion_audit'] or summary['completion_audit']['status']!='MEASURED_PARTIAL':
                summary.update(status='FAIL',error='Incomplete prefix audit failed')
        partial_recording = export_dir / 'packets.bin'
        if 'recording' not in summary and partial_recording.exists():
            try:
                summary['partial_recording'] = packet_manifest(partial_recording)
            except Exception as error:
                summary['partial_recording'] = {'path': str(partial_recording), 'error': str(error)}
        if cleanup_errors:
            summary.update(status='FAIL', cleanup_errors=cleanup_errors)
        cleanup('write restoration report', lambda: write_json(stage / 'restoration.json', {key: summary[key]
            for key in ('restoration', 'source_unchanged', 'source_dependencies_unchanged', 'owned_processes_exited')}))
        cleanup('write summary report', lambda: write_json(stage / 'summary.json', summary))
        if cleanup_errors:
            summary.update(status='FAIL', cleanup_errors=cleanup_errors)
        cleanup('write final run report', lambda: write_json(stage / 'run.json', summary))
        if cleanup_errors:
            summary.update(status='FAIL', cleanup_errors=cleanup_errors)
            try:
                write_json(stage / 'summary.json', summary)
            except Exception:
                pass
    print(json.dumps({'status': summary['status'], 'report': str(stage / 'summary.json'), 'error': summary.get('error')}), flush=True)
    return summary


def guarded_case(args, stage, source, mode):
    """Retain setup/cleanup failures occurring before run_case's owned-resource try/finally."""
    try:
        return run_case(args, stage, source, mode)
    except Exception as error:
        failure = {'schema_version': 1, 'run_id': stage.name, 'mode': mode, 'status': 'FAIL',
                   'error': f'{type(error).__name__}: {error}', 'failure_boundary': 'uncaught setup or report/cleanup exception'}
        try:
            stage.mkdir(parents=True, exist_ok=True)
            for candidate in ('summary.json', 'run.json'):
                if (stage / candidate).exists():
                    previous = json.loads((stage / candidate).read_text(encoding='utf-8'))
                    failure = dict(previous, **failure)
                    break
            write_json(stage / 'summary.json', failure)
            write_json(stage / 'run.json', failure)
        except Exception as report_error:
            failure['report_write_error'] = str(report_error)
        print(json.dumps(failure), flush=True)
        return failure


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--blender', type=Path, default=Path(os.environ.get('BLENDER_EXE', 'D:/blender5.0/blender.exe')))
    parser.add_argument('--editor', type=Path, default=Path(os.environ.get('AILU_EDITOR_EXE', 'F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe')))
    parser.add_argument('--project', '--project-template', type=Path, default=lifecycle.DEFAULT_TEMPLATE, help='Template for isolated project')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--stage')
    parser.add_argument('--source-blend', type=Path)
    parser.add_argument('--mode', choices=('native', 'receiver', 'replay'), default='native')
    parser.add_argument('--recording', choices=('full', 'timing-only'), default='full',
                        help='full retains packet/content evidence; timing-only excludes recorder IO/hashes and requires native owned diagnostics')
    parser.add_argument('--sync-mode', choices=('cold', 'warm'), default='cold', help='Label; use --sync-count 2 for same-session warm Full Sync')
    parser.add_argument('--sync-count', type=int, default=1)
    parser.add_argument('--packets', type=Path)
    parser.add_argument('--allow-incomplete-stream',action='store_true',help='Replay only: measure a verified stopped prefix without synthesizing End or full-sync PASS')
    parser.add_argument('--maintenance-settle-seconds',type=float,default=5,help='Bounded maintenance sample after prefix application is proven; not a completion gate')
    parser.add_argument('--replays', type=int, default=0)
    parser.add_argument('--replay-stage')
    parser.add_argument('--skip-native', action='store_true')
    parser.add_argument('--scene', choices=('bmw', 'classroom', 'both'))
    parser.add_argument('--fixture-kind', choices=('empty', 'cube'), default='cube')
    parser.add_argument('--timeout', type=float, default=None)
    parser.add_argument('--startup-timeout', type=float, default=180)
    parser.add_argument('--receiver-delay-ms', type=float, default=0)
    parser.add_argument('--disconnect-after', type=int)
    parser.add_argument('--inject-failure', action='store_true')
    parser.add_argument('--engine-checkpoints', action='store_true',
        help='Read-only CPU mesh SHA snapshot after each owned applied Engine End, before next Begin; native/complete replay only')
    parser.add_argument('--capture', action='store_true', help='After applied End, run the existing RenderGraph capture driver (default off)')
    parser.add_argument('--persist-scene', action='store_true', help='Save only the isolated imported scene after capture, for fresh-Editor reopen validation')
    parser.add_argument('--persistence-negative', action='store_true', help='Separate replay correctness stage: bounded M3 failure/disconnect cases before capture')
    parser.add_argument('--reuse-validation', action='store_true', help='Separate bounded M4 replay resource lifecycle assertions on the owned peer')
    parser.add_argument('--progressive-negative', action='store_true', help='Replay-only progressive snapshot cancellation and replacement assertions')
    parser.add_argument('--preview-readiness', action='store_true', help='Native preview owner-readiness sampling on the runner clock')
    parser.add_argument('--preview-only', action='store_true', help='End readiness measurement at preview_ready without waiting for refinement')
    parser.add_argument('--readiness-lightweight', action='store_true', help='Bound RPC log history and checkpoint readiness every five seconds')
    parser.add_argument('--capture-camera', type=Path, help='Camera JSON; defaults beside native export or replay packets')
    parser.add_argument('--capture-timeout', type=float, default=300)
    parser.add_argument('--capture-debug-output', action=argparse.BooleanOptionalAction, default=True)
    parser.add_argument('--disable-native-capturers', action='store_true', help='Temporarily disable RenderDoc/PIX in the actual runtime config; restore exact original bytes')
    parser.add_argument('--enable-dred', action='store_true', help='Temporarily enable actual DRED breadcrumbs/page faults for failure diagnosis; restore exact original config')
    parser.add_argument('--disable-d3d-debug-layer', action='store_true',
        help='Diagnostic control for the D3D/DXGI debug-config branch; restore exact original bytes, never a correctness acceptance run')
    parser.add_argument('--diagnostics-off', action='store_true')
    parser.add_argument('--installed-addon', action='store_true')
    parser.add_argument('--addon-operator', action='store_true',
        help='Use registered Blender connect/Full Sync operators in native or receiver mode, without saving preferences')
    parser.add_argument('--transfer-mode', choices=('full', 'preview'), default='full', help='Production material transfer mode, distinct from cold/warm label')
    parser.add_argument('--gate-first-sync', action='store_true', help='Trigger first sync only after Blender load and connection; exclude startup from sync window')
    parser.add_argument('--visible-editor', action='store_true', help='Show the owned Editor window during measurement')
    parser.add_argument('--source-reference', action='store_true',
        help='Capture evaluated bpy source after each native/receiver sync; receiver provides no Engine oracle')
    parser.add_argument('--progressive-fixture', type=Path, help='Independent expected.json for the small native progressive texture observer')
    parser.add_argument('--progressive-capture', action='store_true', help='Use the progressive observer exclusive GPU captures; excludes runner --capture')
    parser.add_argument('--shed-incremental', action='store_true', help='Bounded owned source mutations and actual Engine RPC assertions after unchanged sync samples')
    parser.add_argument('--bake-reference', type=Path)
    parser.add_argument('--material-reference', type=Path)
    parser.add_argument('--full-sync-budget-ms', type=int, choices=(4, 16, 32, 64))
    parser.add_argument('--disable-mesh-cache', action='store_true')
    parser.add_argument('--os-cache-state', default='uncontrolled; fresh process is not cold filesystem cache')
    parser.add_argument('--dry-run', action='store_true')
    parser.add_argument('--cleanup-self-test', action='store_true')
    args = parser.parse_args()
    if args.preview_only and not args.preview_readiness:
        parser.error('--preview-only requires --preview-readiness')
    if args.cleanup_self_test:
        return lifecycle.cleanup_self_test()
    if args.timeout is None:
        args.timeout=600 if args.allow_incomplete_stream else 7200
    if args.readiness_lightweight and not args.preview_readiness:
        parser.error('--readiness-lightweight requires --preview-readiness')
    if args.progressive_capture and not args.progressive_fixture:
        parser.error('--progressive-capture requires --progressive-fixture')
    if args.preview_readiness and (args.mode != 'native' or args.transfer_mode != 'preview' or not args.gate_first_sync
                                  or args.sync_count != 1 or args.progressive_fixture or args.capture or args.diagnostics_off):
        parser.error('--preview-readiness requires single gated native preview with diagnostics and exclusive sampling')
    if args.progressive_fixture:
        if (args.mode != 'native' or args.transfer_mode != 'preview' or not args.addon_operator or not args.gate_first_sync
                or args.sync_count != 1 or args.diagnostics_off or args.capture or args.engine_checkpoints or args.source_reference
                or args.shed_incremental or args.replays or args.skip_native or args.replay_stage or args.persistence_negative
                or args.reuse_validation or args.allow_incomplete_stream or args.bake_reference or args.material_reference
                or not args.source_blend):
            parser.error('--progressive-fixture requires native preview/addon-operator/gate-first-sync/sync-count 1/source-blend with diagnostics and no overlapping capture/replay/oracle stages')
        args.progressive_fixture = args.progressive_fixture.resolve()
        if not args.progressive_fixture.is_file():
            parser.error('--progressive-fixture expected.json is unavailable')
    if args.recording == 'timing-only' and (args.mode != 'native' or args.diagnostics_off or args.replays or args.skip_native
            or args.capture or args.engine_checkpoints or args.source_reference or args.shed_incremental or args.persistence_negative
            or args.reuse_validation or args.allow_incomplete_stream or args.bake_reference or args.material_reference):
        parser.error('--recording timing-only requires native diagnostics and excludes packet/content/capture/replay/reference validation stages')
    args.blender, args.editor, args.project, args.output = (path.resolve() for path in (args.blender, args.editor, args.project, args.output))
    for path in ([args.blender] if args.mode == 'receiver' else [args.editor,args.project] if args.mode=='replay' else [args.blender,args.editor,args.project]):
        if not path.is_file():
            parser.error(f'File unavailable: {path}')
    if args.sync_count < 1 or args.timeout <= 0 or args.replays < 0:
        parser.error('sync-count and timeout must be positive; replays cannot be negative')
    if args.mode == 'replay' and (args.packets is None or not args.packets.is_file()):
        parser.error('--mode replay requires an existing --packets')
    if args.allow_incomplete_stream:
        if args.mode!='replay' or args.diagnostics_off or args.capture or args.replays or args.skip_native:
            parser.error('--allow-incomplete-stream requires a single replay case with diagnostics enabled and no capture')
        if not (args.packets.parent/'prefix_manifest.json').is_file():
            parser.error('Prepare verified dependency paths with Test/prepare_blender_link_prefix.py first')
        if not 0<=args.maintenance_settle_seconds<=min(args.timeout,600):
            parser.error('--maintenance-settle-seconds must be bounded by timeout and <=600')
    if args.engine_checkpoints and (args.mode == 'receiver' or args.allow_incomplete_stream or args.diagnostics_off):
        parser.error('--engine-checkpoints requires native or complete replay with owned applied-End diagnostics')
    if args.disable_d3d_debug_layer and args.mode == 'receiver':
        parser.error('--disable-d3d-debug-layer requires an Engine peer')
    if args.capture and args.mode == 'receiver':
        parser.error('--capture requires native or replay Engine mode')
    if args.persist_scene and not args.capture:
        parser.error('--persist-scene requires --capture on an isolated Engine run')
    if args.progressive_negative and (args.mode != 'replay' or args.allow_incomplete_stream or args.persistence_negative or args.reuse_validation
                                     or args.progressive_fixture or args.capture or args.recording != 'full'):
        parser.error('--progressive-negative requires a complete exclusive replay')
    if args.persistence_negative and (args.mode != 'replay' or args.allow_incomplete_stream):
        parser.error('--persistence-negative requires a complete Engine replay in a separate correctness stage')
    if args.reuse_validation and (args.mode != 'replay' or args.allow_incomplete_stream or args.persistence_negative):
        parser.error('--reuse-validation requires a complete separate replay correctness stage')
    if args.addon_operator and args.mode not in ('native', 'receiver'):
        parser.error('--addon-operator requires native or receiver Blender export')
    if args.transfer_mode == 'preview' and (not args.addon_operator or args.mode != 'native'):
        parser.error('--transfer-mode preview requires --addon-operator and --mode native')
    if args.gate_first_sync and args.mode not in ('native', 'receiver'):
        parser.error('--gate-first-sync requires Blender export')
    if args.visible_editor and (args.mode == 'receiver' or not args.capture_debug_output):
        parser.error('--visible-editor requires an owned Editor with debug-output transport')
    if args.source_reference and args.mode not in ('native', 'receiver'):
        parser.error('--source-reference requires native or receiver Blender export; replay has no bpy source')
    if args.shed_incremental and args.mode != 'native':
        parser.error('--shed-incremental requires native Blender export with an Engine peer')
    if args.sync_mode == 'warm':
        parser.error('A fresh process/project cannot be labelled warm; use --sync-count 2 (index 0 cold, index 1 same-session warm)')
    sources = [('scene', args.source_blend.resolve() if args.source_blend else None)]
    if args.scene:
        legacy = {'bmw': Path('I:/Downloads/BMW27.blend/BMW27.blend'), 'classroom': Path('I:/Downloads/classroom/classroom/classroom.blend')}
        sources = [(key, path) for key, path in legacy.items() if args.scene in (key, 'both')]
    if any(path is not None and not path.is_file() for _, path in sources):
        parser.error('Source .blend is unavailable')
    if args.dry_run:
        print(json.dumps({'status': 'PASS', 'mode': 'dry-run', 'side_effects': False,
                          'arguments': {key: str(value) for key, value in vars(args).items()},
                          'source_copy_policy': 'copy source folder, preserve relative dependencies, original hashes checked'}, indent=2))
        return 0
    lifecycle.reject_existing_interactive_processes()
    args.output.mkdir(parents=True, exist_ok=True)
    lifecycle.acquire_run_lock(args.output / '.runner.lock')
    suite_dir = args.output / (args.stage or f'{time.strftime("%Y%m%d-%H%M%S")}-{uuid.uuid4().hex[:8]}')
    try:
        suite_dir.mkdir(exist_ok=False)
    except Exception:
        lifecycle.release_run_lock()
        raise
    suite = {'schema_version': 1, 'status': 'incomplete', 'runs': []}
    try:
        lifecycle.reject_existing_interactive_processes()
        for name, source in sources:
            if not args.skip_native:
                row = guarded_case(args, suite_dir / f'{name}_0', source, args.mode)
                suite['runs'].append(row)
                write_json(suite_dir / 'summary.json', suite)
                if row['status'] != 'PASS':
                    break
            for trial in range(1, args.replays + 1):
                recording_dir = (args.output / args.replay_stage / f'{name}_0/export' if args.replay_stage else suite_dir / f'{name}_0/export')
                args.packets = recording_dir / 'packets_replay.bin'
                if not args.packets.exists():
                    args.packets = recording_dir / 'packets.bin'
                row = guarded_case(args, suite_dir / f'{name}_{trial}', None, 'replay')
                suite['runs'].append(row)
                write_json(suite_dir / 'summary.json', suite)
                if row['status'] != 'PASS':
                    break
            if suite['runs'] and suite['runs'][-1]['status'] != 'PASS':
                break
        suite['status'] = ('MEASURED_PARTIAL' if suite['runs'] and all(row['status']=='MEASURED_PARTIAL' for row in suite['runs'])
                           else 'PASS' if suite['runs'] and all(row['status']=='PASS' for row in suite['runs']) else 'FAIL')
    except Exception as error:
        suite.update(status='FAIL', error=f'{type(error).__name__}: {error}')
    finally:
        try:
            write_json(suite_dir / 'summary.json', suite)
        finally:
            lifecycle.release_run_lock()
    return 0 if suite['status'] in ('PASS','MEASURED_PARTIAL') else 1


if __name__ == '__main__':
    sys.exit(main())
