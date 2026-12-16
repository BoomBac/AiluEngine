"""Exercise replacement of an unfinished preview snapshot on an owned replay peer.

Run inside the Performance Runner lock with its existing peer, diagnostics and
disposable project. No processes are started here. The first snapshot is held
before End until the engine acknowledges its last packet. A second Begin replaces
it with a different source image. This tests cancellation on replacement, not
disconnect or arbitrary GPU pixel correctness.
"""
import json
from pathlib import Path
import struct
import sys
import time
import uuid
import zlib

from m3_native_failures import LastSnapshot, ReadJson, Write
from progressive_texture_observer import Capture
import BlenderLinkPerformance as performance
import runner as lifecycle

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from WidgetAuthoringEditorAcceptance import RpcClient


def Encode(value):
    return json.dumps(value, separators=(',', ':')).encode()


def WriteImage(path, width, height):
    def Chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data) & 0xffffffff)
    rows = (b'\0' + bytes([12, 220, 64, 255]) * width) * height
    data = b'\x89PNG\r\n\x1a\n' + Chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0))
    path.write_bytes(data + Chunk(b'IDAT', zlib.compress(rows)) + Chunk(b'IEND', b''))


def Run(project, output, port, baseline_packets, owned_editor_pid, *, peer, diagnostics, fixture=None, timeout=60, env=None):
    project, output = Path(project).resolve(), Path(output).resolve()
    if project.is_file():
        project = project.parent
    if lifecycle.RUN_LOCK is None or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()) or output.exists():
        raise ValueError('Requires the runner lock and a fresh F: artifact directory')
    output.mkdir(parents=True)
    timeout = min(90, float(timeout))
    report = {'status': 'FAIL', 'checks': [], 'editor_pid': owned_editor_pid}
    original_hash = lifecycle.sha256(Path(baseline_packets))
    sequence = performance.packet_manifest(Path(baseline_packets))['last_sequence']

    def Wait(predicate, label):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            value = predicate()
            if value:
                return value
            time.sleep(.025)
        raise TimeoutError(label)

    def Check(label, condition):
        report['checks'].append({'name': label, 'pass': bool(condition)})
        if not condition:
            raise AssertionError(label)

    def Send(kind, payload):
        nonlocal sequence
        sequence += 1
        peer.sendall(performance.HEADER.pack(0x4B4C4C41, 1, kind, len(payload), sequence) + payload)

    def Begin(snapshot, label, preview):
        run_id = str(uuid.uuid4())
        for kind, payload in snapshot:
            if kind == 11:
                continue
            if kind == 10:
                value = json.loads(payload)
                value.update(run_id=run_id, mode=label, sync_mode='preview' if preview else 'full')
                payload = Encode(value)
            Send(kind, payload)
        last = sequence
        def Applied():
            value = ReadJson(Path(diagnostics) / run_id / 'engine_summary.json')
            return value if value and value.get('run_id') == run_id and value.get('current_sequence') == last and (
                value.get('boundaries', {}).get('begin_applied') is True and
                value.get('boundaries', {}).get('end_applied') is False and not value.get('apply_failure_observed')) else None
        report[label] = {'run_id': run_id, 'last_sequence': last, 'receipt': Wait(Applied, label + ' applied')}
        return run_id

    def End(snapshot, run_id):
        Send(11, next(payload for kind, payload in snapshot if kind == 11))
        def Completed():
            value = ReadJson(Path(diagnostics) / run_id / 'engine_summary.json')
            return value if value and value.get('run_id') == run_id and value.get('status') == 'completed' and (
                value.get('boundaries', {}).get('end_applied') is True and not value.get('apply_failure_observed')) else None
        return Wait(Completed, 'replacement End')

    def Inspect(rpc, entity):
        actual = rpc.Call('scene.inspect_entity', {'entity_guid': entity, 'include_components': False,
            'include_mesh_summary': True, 'include_mesh_data': True})
        slots = actual.get('mesh_data', {}).get('material_slots', [])
        if len(slots) != 1 or slots[0].get('is_fallback') is not False:
            return None
        textures = {item['property']: item for item in slots[0].get('textures', [])}
        if not textures or not all(item.get('gpu_ready') and item.get('is_current_asset_snapshot')
                                   and 0 < item.get('width', 0) <= 512 and 0 < item.get('height', 0) <= 512
                                   and item.get('asset_guid') and item.get('object_id') for item in textures.values()):
            return None
        return textures

    def BeginOnly(snapshot):
        value = json.loads(next(payload for kind, payload in snapshot if kind == 10))
        run_id = str(uuid.uuid4())
        value.update(run_id=run_id, mode='freeze_committed_preview', sync_mode='preview')
        Send(10, Encode(value))
        last = sequence
        def Applied():
            receipt = ReadJson(Path(diagnostics) / run_id / 'engine_summary.json')
            return receipt if receipt and receipt.get('current_sequence') == last and (
                receipt.get('boundaries', {}).get('begin_applied') is True
                and receipt.get('boundaries', {}).get('end_applied') is False
                and not receipt.get('apply_failure_observed')) else None
        return run_id, Wait(Applied, 'freeze Begin applied')

    def Remaining(snapshot, run_id):
        for kind, payload in snapshot:
            if kind not in (10, 11):
                Send(kind, payload)
        last = sequence
        def Applied():
            receipt = ReadJson(Path(diagnostics) / run_id / 'engine_summary.json')
            return receipt if receipt and receipt.get('current_sequence') == last and (
                receipt.get('boundaries', {}).get('begin_applied') is True
                and receipt.get('boundaries', {}).get('end_applied') is False
                and not receipt.get('apply_failure_observed')) else None
        return Wait(Applied, 'remaining interrupted packets applied')

    try:
        original = LastSnapshot(Path(baseline_packets))
        materials = [json.loads(payload) for kind, payload in original if kind == 21]
        objects = [json.loads(payload) for kind, payload in original if kind == 12]
        Check('single_material_fixture', len(materials) == 1 and bool(materials[0].get('base_color_path')))
        report['baseline_albedo_source'] = {'path': materials[0]['base_color_path'],
            'sha256': lifecycle.sha256(Path(materials[0]['base_color_path']))}
        entity = next(item['guid'] for item in objects if item.get('object_type') == 'MESH')
        source = output / 'replacement.png'
        WriteImage(source, 768, 768)
        replacement = []
        for kind, payload in original:
            if kind == 21:
                value = json.loads(payload)
                value['base_color_path'] = str(source)
                payload = Encode(value)
            replacement.append((kind, payload))
        session = ReadJson(project / '.ailu/editor_session.json')
        Check('owned_editor', session and session.get('pid') == owned_editor_pid)
        rpc = RpcClient(session, output, caller='ProgressiveTextureNegative')
        # The runner's baseline replay has already applied End. Observe the committed
        # preview before freezing refinement with a new Begin. A missed window is
        # recorded explicitly and does not count as a visual pass.
        expected = ReadJson(Path(fixture)) if fixture else None
        report['fixture'] = str(Path(fixture).resolve()) if fixture else None
        if fixture:
            Check('fixture_entity_matches_recording', expected and expected.get('entity_guid') == entity)
        report['preview_capture'] = {'status': 'INCONCLUSIVE', 'reason': '512px window not observed before replacement'}
        old_camera = None
        interrupted_run = None
        try:
            deadline = time.monotonic() + min(timeout, 10)
            observed = None
            while time.monotonic() < deadline:
                status = rpc.Call('blender_link.status')
                if status.get('preview_ready'):
                    observed = Inspect(rpc, entity)
                    break
                time.sleep(.025)
            if observed:
                interrupted_run, receipt = BeginOnly(original)
                report['freeze_receipt'] = receipt
                frozen = Inspect(rpc, entity)
                if frozen == observed:
                    report['preview_capture']['reason'] = 'Capture not completed'
                    camera_file = Path(baseline_packets).parent / 'camera.json'
                    if camera_file.is_file():
                        old_camera = rpc.Call('editor.get_scene_camera')
                        rpc.Call('editor.set_scene_camera', ReadJson(camera_file))
                        capture = Capture(rpc, output, 'frozen_preview_gpu', time.monotonic() + timeout)
                        after = Inspect(rpc, entity)
                        report['preview_capture'] = {'status': 'PASS' if after == frozen else 'INCONCLUSIVE',
                            'before': frozen, 'after': after, 'capture': capture,
                            'scope': 'Stable 512px binding and capture transport. Pixel analysis remains separate.'}
                    else:
                        report['preview_capture']['reason'] = 'Fixture camera.json unavailable'
                else:
                    report['preview_capture']['reason'] = 'Texture refined before Begin was applied'
        finally:
            if old_camera is not None:
                rpc.Call('editor.set_scene_camera', {'position': old_camera['target_position'],
                    'pitch_degrees': old_camera['pitch_degrees'], 'yaw_degrees': old_camera['yaw_degrees'],
                    'fov_degrees': old_camera['fov_degrees'], 'aa_mode': old_camera['aa_mode'], 'snap': True})
        if interrupted_run is None:
            interrupted_run = Begin(original, 'interrupted_preview', True)
        else:
            report['interrupted_preview'] = {'run_id': interrupted_run, 'receipt': Remaining(original, interrupted_run)}
        # No End was sent. A new Begin must discard all prior staged work.
        run_id = Begin(replacement, 'replacement_preview', True)
        def Cancelled():
            value = ReadJson(Path(diagnostics) / interrupted_run / 'engine_summary.json')
            return value if value and value.get('run_id') == interrupted_run and value.get('status') == 'cancelled' else None
        report['interrupted_receipt'] = Wait(Cancelled, 'interrupted snapshot cancellation')
        Check('interrupted_end_never_applied', not report['interrupted_receipt'].get('boundaries', {}).get('end_applied'))
        report['replacement_receipt'] = End(replacement, run_id)
        def Ready():
            status = rpc.Call('blender_link.status')
            return status if status.get('full_resolution_ready') and not status.get('refinement_pending') and (
                not status.get('refinement_failed') and not status.get('preview_texture_failures')) else None
        report['ready'] = Wait(Ready, 'replacement full resolution')
        actual = rpc.Call('scene.inspect_entity', {'entity_guid': entity, 'include_components': False,
            'include_mesh_summary': True, 'include_mesh_data': True})
        slots = actual.get('mesh_data', {}).get('material_slots', [])
        Check('replacement_material', len(slots) == 1 and slots[0].get('is_fallback') is False)
        textures = {item['property']: item for item in slots[0].get('textures', [])}
        albedo = textures.get('_AlbedoTex', {})
        Check('replacement_not_interrupted_source', (albedo.get('width'), albedo.get('height')) == (768, 768)
              and albedo.get('gpu_ready') is True and albedo.get('is_current_asset_snapshot') is True)
        report['actual'] = actual
        report['status'] = 'PASS'
    except Exception as error:
        report['error'] = f'{type(error).__name__}: {error}'
    finally:
        report['original_recording_unchanged'] = lifecycle.sha256(Path(baseline_packets)) == original_hash
        if not report['original_recording_unchanged']:
            report['status'] = 'FAIL'
        Write(output / 'progressive_texture_negative.json', report)
    return report, peer
