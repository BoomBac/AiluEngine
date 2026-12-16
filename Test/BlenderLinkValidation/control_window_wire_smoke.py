"""Real add-on/manual-control TCP acceptance against a bounded owned fake Engine peer; no GPU or user blend."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import socket
import struct
import time
import uuid

import runner as lifecycle


HEADER = struct.Struct('<IHHIQ')


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()) or output.exists():
        parser.error('Fresh F: output required')
    lifecycle.acquire_run_lock(output)
    process = log = wire = peer = listener = None
    result = {'status': 'FAIL', 'checks': [], 'limits': ['Real Blender/source add-on and TCP; fake Engine peer is not native Apply/UI acceptance.']}
    messages = []
    incoming = bytearray()
    sequence = 0
    actor = output / 'actor'

    def Read(path):
        try:
            return json.loads(path.read_text())
        except (FileNotFoundError, PermissionError, json.JSONDecodeError):
            return None

    def Check(name, condition, **detail):
        result['checks'].append({'name': name, 'passed': bool(condition), **detail})
        if not condition:
            raise AssertionError(name)

    def Send(kind, value, number=None):
        nonlocal sequence
        sequence += 1
        body = json.dumps(value, separators=(',', ':')).encode()
        packet = HEADER.pack(0x4B4C4C41, 1, kind, len(body), sequence if number is None else number) + body
        offset, deadline = 0, time.monotonic() + 3
        while offset < len(packet):
            try:
                offset += peer.send(packet[offset:])
            except BlockingIOError:
                if time.monotonic() >= deadline:
                    raise TimeoutError('Sending small control message')
                time.sleep(.001)

    def Pump():
        nonlocal peer
        if peer is None:
            try:
                peer, _ = listener.accept()
                peer.setblocking(False)
            except BlockingIOError:
                return
        try:
            data = peer.recv(1024 * 1024)
            if not data:
                peer.close()
                peer = None
                incoming.clear()
                return
            incoming.extend(data)
        except BlockingIOError:
            return
        while len(incoming) >= HEADER.size:
            magic, version, kind, size, number = HEADER.unpack_from(incoming)
            if magic != 0x4B4C4C41 or version != 1 or size > 64 * 1024 * 1024:
                raise ValueError('Malformed/beyond-bounds fixture wire')
            if len(incoming) < HEADER.size + size:
                return
            packet = bytes(incoming[:HEADER.size + size])
            del incoming[:HEADER.size + size]
            wire.write(packet)
            body = packet[HEADER.size:]
            value = json.loads(body) if kind not in {20, 24, 32} else None
            messages.append({'type': kind, 'sequence': number, 'value': value})
            if kind == 1:
                Check('hello_advertises_manual_control_' + str(number), 'manual_control_v1' in value['features'])
                Send(2, {'accepted': True, 'protocol_version': 1, 'features': [
                    'manual_control_v1', 'instance_batch_v1', 'mesh_prototype_v1', 'static_mesh_batch_v1',
                    'scene_display_v1', 'world_environment_v1']}, number)

    def Wait(predicate, label, timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            Pump()
            value = predicate()
            if value:
                return value
            if process.poll() is not None:
                raise RuntimeError('Owned Blender exited while waiting for ' + label)
            time.sleep(.01)
        raise TimeoutError(label)

    def Settle(seconds=.5):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            Pump()
            if process.poll() is not None:
                raise RuntimeError('Owned Blender unexpectedly exited')
            time.sleep(.01)

    def Command(op):
        token = uuid.uuid4().hex
        temporary = actor / 'command.json.writing'
        temporary.write_text(json.dumps({'token': token, 'op': op}))
        temporary.replace(actor / 'command.json')
        return Wait(lambda: Read(actor / ('ack_' + token + '.json')), 'fixture command ' + op)

    try:
        # No Editor/config/GPU involved. Retain preexisting user Blender processes; only this child is controlled.
        result['preexisting_processes'] = lifecycle.active_interactive_processes()
        output.mkdir(parents=True)
        actor.mkdir()
        temporary = output / 'tmp'
        temporary.mkdir()
        listener = socket.socket()
        listener.bind(('127.0.0.1', 0))
        listener.listen(1)
        listener.setblocking(False)
        port = listener.getsockname()[1]
        wire = (output / 'received_packets.bin').open('wb')
        log = (output / 'blender.log').open('wb')
        command = ['D:/blender5.0/blender.exe', '--factory-startup', '--background', '--python-exit-code', '1',
                   '--python', str(Path(__file__).with_name('control_window_fixture.py')), '--',
                   str(actor), str(lifecycle.ROOT), str(port)]
        process = lifecycle.start_hidden(command, lifecycle.ROOT, log,
            dict(os.environ, TEMP=str(temporary), TMP=str(temporary), PYTHONDONTWRITEBYTECODE='1',
                 AILU_BLENDER_DIAGNOSTICS_DIR=str(output / 'diagnostics')))
        result['owned_pid'] = process.pid
        Wait(lambda: Read(actor / 'fixture_ready.json'), 'fixture readiness')
        Wait(lambda: (Read(actor / 'snapshot.json') or {}).get('connected'), 'manual-only connected state')
        Settle(1.0)
        initial = Command('snapshot')
        Check('connect_does_not_send_scene_or_full_sync', initial['full_sync_calls'] == 0 and
              not any(item['type'] in {10, 11, 12, 13, 20, 21, 22, 23, 24, 25, 26, 31, 32} for item in messages))
        Check('connect_does_not_generate_source_guids', initial['scene_guid'] is None and
              all(value is None for value in initial['guids'].values()) and
              all(value is None for value in initial['material_guids'].values()))
        request = str(uuid.uuid4())
        Send(40, {'request_id': request, 'action': 'analyze'})
        Wait(lambda: next((x for x in messages if x['type'] == 43 and x['value'].get('request_id') == request), None), 'complete analysis')
        analysis = [x for x in messages if x['type'] in {41, 42, 43} and x['value'].get('request_id') == request]
        chunks = [x['value'] for x in analysis if x['type'] == 42]
        objects = [obj for chunk in chunks for obj in chunk['objects']]
        expected = Read(actor / 'reference.json')
        Check('analysis_begin_end_and_contiguous_chunks', analysis[0]['type'] == 41 and analysis[-1]['type'] == 43 and
              analysis[-1]['value']['status'] == 'completed' and [chunk['index'] for chunk in chunks] == list(range(len(chunks))))
        for name, target in expected['meshes'].items():
            found = [obj for obj in objects if obj['name'] == name]
            Check('actual_analysis_mesh_' + name, len(found) == 1)
            material = next((m for m in found[0]['materials'] if m['name'] == target['material']), None)
            Check('actual_analysis_bake_route_' + name, material is not None and material['bake_status'] == target['bake_status'])
            Check('actual_analysis_source_texture_' + name, any(t['kind'] == 'source' and t['path'] == expected['texture_path']
                  for t in material['textures']))
            if 'instances' in target:
                Check('analysis_aggregates_real_instances', found[0]['instance_count'] == target['instances'])
        after = Command('snapshot')
        Check('analysis_performs_no_bake_or_sync', after['bake_calls'] == 0 and after['full_sync_calls'] == 0)
        Check('analysis_preserves_source_guid_properties', after['guids'] == initial['guids'] and
              after['material_guids'] == initial['material_guids'] and after['scene_guid'] == initial['scene_guid'])
        (output / 'analysis.json').write_text(json.dumps(analysis, indent=2), encoding='utf-8')

        Command('allow_sync')
        request = str(uuid.uuid4())
        Send(40, {'request_id': request, 'action': 'sync'})
        Wait(lambda: any(x['type'] == 11 for x in messages), 'explicit FullSyncEnd', 45)
        Wait(lambda: any(x['type'] == 44 and x['value'].get('request_id') == request and
                        x['value'].get('status') == 'export_complete' for x in messages), 'explicit sender drain', 45)
        synced = Command('snapshot')
        begin = next(x['value'] for x in messages if x['type'] == 10)
        Check('explicit_sync_has_correlated_begin_and_one_full_sync', synced['full_sync_calls'] == 1 and begin.get('request_id') == request)
        previous = len(messages)
        Command('move')
        Wait(lambda: any(x['type'] == 12 for x in messages[previous:]), 'incremental edit after explicit sync')
        Check('post_sync_edit_is_incremental_not_full', Command('snapshot')['full_sync_calls'] == 1)
        Command('disconnect')
        Wait(lambda: peer is None, 'peer closed')
        previous = len(messages)
        Command('reconnect')
        Wait(lambda: (Read(actor / 'snapshot.json') or {}).get('connected'), 'reconnected idle state')
        Command('move')
        Settle(.5)
        Check('reconnect_requires_explicit_initial_sync', not any(x['type'] in {10, 11, 12, 20, 21, 31, 32} for x in messages[previous:]))
        Command('switch_scene')
        Settle(.5)
        Check('scene_switch_does_not_auto_sync', Command('snapshot')['full_sync_calls'] == 1)
        Command('quit')
        process.wait(timeout=10)
        Check('actor_clean_exit_and_no_bake', process.returncode == 0 and Read(actor / 'fixture_result.json')['bake_calls'] == 0)
        result['status'] = 'PASS'
    except Exception as error:
        result['error'] = repr(error)
    finally:
        lifecycle.stop_owned(process)
        for stream in (log, wire, peer, listener):
            if stream:
                stream.close()
        result['owned_process_exited'] = process is None or process.poll() is not None
        result['message_counts'] = dict(Counter(item['type'] for item in messages))
        if output.exists():
            (output / 'summary.json').write_text(json.dumps(result, indent=2), encoding='utf-8')
        lifecycle.release_run_lock()
    print(json.dumps({'status': result['status'], 'checks': len(result['checks']), 'error': result.get('error')}))
    return 0 if result['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
