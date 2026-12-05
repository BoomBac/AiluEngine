"""S3 M2 public Automation/real desktop acceptance; invoke under native-ui Desktop wrapper.

Requires current M2 Editor, IR005 glue and a fresh --output under manifest.tests. Preview PNGs and numeric ROI
checks are independent of visual acceptance, which remains NOT_RUN until an operator examines the originals.
No cold reopen, M1 authoring regression, Cook or Player gate is claimed.
"""
import argparse
import base64
import copy
import ctypes
from ctypes import wintypes
import hashlib
import io
import json
import msvcrt
import os
import queue
from pathlib import Path
import subprocess
import struct
import sys
import time
import threading
import traceback
import uuid

sys.dont_write_bytecode = True
from NativeUIAuthoringAcceptance import Node, NormalizeChildReferences, StopOwnedEditor, OpenWidget, Wait
from WidgetAuthoringEditorAcceptance import RpcClient, NativeInput, Capture, SaveJson, Fingerprint


def McpProbe(manifest, session, identity, canonical, output):
    # Sidecar is task-private, short lived, and serialized with all direct pipe calls.
    dll = Path(manifest['binaries']) / 'mcp/AiluMcpServer.dll'
    assert dll.is_file(), 'PrepareMcp must already have produced the task DLL; never build dependencies here'
    session_path = Path(manifest['project']) / '.ailu/editor_session.json'
    assert json.loads(session_path.read_text(encoding='utf-8-sig')) == session
    records = []
    lines = queue.Queue()
    process = None
    with (output / 'mcp.stderr.txt').open('wb') as stderr:
        try:
            process = subprocess.Popen(['dotnet', str(dll), '--project', manifest['project']], cwd=Path(manifest['runtime']),
                                       stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=stderr, text=True, encoding='utf-8',
                                       creationflags=subprocess.CREATE_NO_WINDOW)
            def ReadLines():
                for line in process.stdout:
                    lines.put(line)
                lines.put(None)
            reader = threading.Thread(target=ReadLines, daemon=True)
            reader.start()
            def Request(method, parameters):
                request = dict(jsonrpc='2.0', id=len(records) + 1, method=method, params=parameters)
                record = dict(request=request)
                records.append(record)
                SaveJson(output / 'mcp.json', records)
                process.stdin.write(json.dumps(request) + '\n')
                process.stdin.flush()
                line = lines.get(timeout=45)
                assert line is not None, ('MCP stdout closed', process.poll())
                response = json.loads(line)
                record['response'] = response
                SaveJson(output / 'mcp.json', records)
                assert response.get('id') == request['id'] and 'error' not in response, response
                return response['result']
            def Tool(name, arguments):
                result = Request('tools/call', dict(name=name, arguments=arguments))
                assert result.get('isError') is False, result
                texts = [item['text'] for item in result['content'] if item['type'] == 'text']
                assert len(texts) == 1, result
                return json.loads(texts[0])
            initialized = Request('initialize', dict(protocolVersion='2024-11-05', capabilities={},
                                                       clientInfo=dict(name='S3NativeUIObservationM2', version='1')))
            process.stdin.write(json.dumps(dict(jsonrpc='2.0', method='notifications/initialized')) + '\n')
            process.stdin.flush()
            tools = {item['name']: item for item in Request('tools/list', {})['tools']}
            required = {'ui.inspect', 'ui.validate_layout', 'ui.interact', 'ui.preview', 'ui.preview_capture', 'ui.preview_capture_read'}
            assert required <= tools.keys(), required - tools.keys()
            assert 'owner' in tools['ui.inspect']['inputSchema']['properties']
            assert 'profiles' in tools['ui.validate_layout']['inputSchema']['properties']
            assert 'expected_layout_revision' in tools['ui.interact']['inputSchema']['properties']
            # This newly created unique asset proves the sidecar reached this precise private Editor session.
            inspected = Tool('ui.inspect_asset', dict(asset_guid=identity['asset_guid']))
            assert inspected['asset_guid'] == identity['asset_guid'] and inspected == canonical
            validated = Tool('ui.validate_layout', dict(asset_guid=identity['asset_guid'], profiles=[
                dict(width=800, height=600, scale_mode='letterbox', dpi=1.5)]))
            assert validated['valid'] and validated['profiles'][0]['layout']['layout_ready'], validated
            process.stdin.close()
            process.wait(timeout=15)
            reader.join(timeout=2)
            assert process.returncode == 0, process.returncode
            assert json.loads(session_path.read_text(encoding='utf-8-sig')) == session
            return dict(result='PASS', pid=process.pid, exit_code=process.returncode, dll=str(dll), dll_sha256=Fingerprint(dll),
                        protocol=initialized['protocolVersion'], session_id=session['session_id'], tool_count=len(tools),
                        calls='initialize/tools-list/ui.inspect_asset/ui.validate_layout; serialized same-session sidecar')
        finally:
            if process and process.poll() is None:
                process.kill()  # Only this function's own sidecar; never the Editor or another task.
                process.wait(timeout=15)
            SaveJson(output / 'mcp.json', records)


def ReadyPreview(rpc, preview_id):
    def Read():
        value = rpc.Call('ui.preview_inspect', dict(preview_id=preview_id, max_elements=1024))
        return value if value['layout']['layout_ready'] else None
    return Wait(Read, 'natural preview layout', 45)


def ReadyRuntime(rpc, handle=None, require_input=False):
    def Read():
        query = dict(domains=['ui'], max_elements=1024)
        if handle:
            query['widget_handles'] = [handle]
        value = rpc.Call('gameplay.snapshot', query)
        domain = value['domains']['ui']
        if not (domain['available'] and domain['widgets'] and domain['widgets'][0]['layout']['layout_ready']):
            return None
        layout = domain['widgets'][0]['layout']
        if require_input:
            host = layout['host_window_rect']
            if not (layout['interaction_enabled'] and host and host[2] > 0 and host[3] > 0):
                return None
        return value
    return Wait(Read, 'natural runtime layout', 45)


def Element(widget, name):
    return next(item for item in widget['layout']['elements'] if item['name'] == name)


def Assertion(snapshot, widget, kind, **extra):
    status = snapshot['status']
    return dict(type=kind, run_id=status['run_id'], run_instance=status['run_instance'], scene_guid=status['scene_guid'],
                scene_revision=status['scene_revision'],
                step_index=status['step_index'], widget_handle=widget['handle'], **extra)


def CheckedAssert(rpc, assertion):
    value = rpc.Call('gameplay.assert', dict(assertions=[assertion]))
    assert value.get('passed') is True, value
    return value


def Fixture(rpc, prefix):
    schema = {item['type'].split('::')[-1]: item for item in rpc.Call('ui.describe')['controls']}
    root = Node(schema, 'Canvas', 'ObservationRoot')
    root['_style_override']['_override_mask'] |= 1
    root['_style_override']['_background']['_type'] = 'kColor'
    root['_style_override']['_background']['_tint'] = [0.08, 0.12, 0.18, 1.0]
    label = Node(schema, 'Text', 'StatusLabel', 'Canvas', (400, 48), (32, 32))
    label['_text'] = 'Native M2 Ready'
    label['_style_override']['_override_mask'] |= (1 << 8) | (1 << 2)
    label['_style_override']['_content_color'] = [1.0, 1.0, 1.0, 1.0]
    label['_style_override']['_font_size'] = 28.0
    button = Node(schema, 'Button', 'ActionButton', 'Canvas', (240, 56), (32, 112))
    button['_children'][0]['_text'] = 'Native Action'
    button['_children'][0]['_style_override']['_override_mask'] |= (1 << 8) | (1 << 2)
    button['_children'][0]['_style_override']['_font_size'] = 22.0
    button['_children'][0]['_style_override']['_content_color'] = [1.0, 1.0, 1.0, 1.0]
    button['_style_override']['_override_mask'] |= 1
    button['_style_override']['_normal']['_content_color'] = [1.0, 1.0, 1.0, 1.0]
    button['_style_override']['_normal']['_background']['_type'] = 'kColor'
    button['_style_override']['_normal']['_background']['_tint'] = [0.15, 0.35, 0.55, 1.0]
    progress = Node(schema, 'ProgressBar', 'Progress', 'Canvas', (400, 24), (32, 208))
    progress['_value'] = 0.625
    root['_children'] = [label, button, progress]
    body = dict(_design_size=[1280.0, 720.0], _root=root)
    NormalizeChildReferences(root)
    path = f'project://{prefix}.alasset'
    created = rpc.Call('asset.create', dict(kind='widget', asset_path=path, widget=body))
    return dict(asset_guid=created['asset_guid'], asset_path=path, name=prefix, body=body)


def PreviewPixels(path, layout, size):
    from PIL import Image, ImageStat
    with Image.open(path) as image:
        image.load()
        assert image.size == tuple(size), (image.size, size)
        rgb = image.convert('RGB')
        alpha = image.convert('RGBA').getchannel('A')
        fields = {}
        for name in ('StatusLabel', 'ActionButton', 'Progress'):
            element = next(item for item in layout['elements'] if item['name'] == name)
            x, y, width, height = element['geometry']['pixel_rect']
            rect = (max(0, int(x)), max(0, int(y)), min(image.width, int(x + width)), min(image.height, int(y + height)))
            assert rect[2] > rect[0] and rect[3] > rect[1], (name, rect)
            roi = rgb.crop(rect)
            stats = ImageStat.Stat(roi)
            colors = roi.getcolors(roi.width * roi.height)
            fields[name] = dict(rect=rect, mean=stats.mean, stddev=stats.stddev, distinct_colors=len(colors))
            assert len(colors) >= 2 and max(stats.stddev) > 1.0, (name, fields[name])
        return dict(size=list(image.size), sha256=Fingerprint(path), alpha_extrema=alpha.getextrema(), rois=fields,
                    conclusion='nonempty independent native control ROIs; human visual acceptance separate')


def PreviewAcceptance(rpc, output, identity, artifact_root):
    records = []
    before = rpc.Call('ui.inspect_asset', dict(asset_guid=identity['asset_guid']))
    profiles = [dict(width=width, height=height, scale_mode='letterbox', dpi=dpi)
                for width, height, dpi in ((1920, 1080, 1.0), (3440, 1440, 1.5), (800, 600, 2.0), (1080, 1920, 1.0))]
    cpu = rpc.Call('ui.validate_layout', dict(asset_guid=identity['asset_guid'], profiles=profiles))
    assert cpu['valid'] and len(cpu['profiles']) == 4, cpu
    SaveJson(output / 'cpu-profiles.json', cpu)
    for profile in profiles[:3]:
        preview = rpc.Call('ui.preview', dict(asset_guid=identity['asset_guid'], profile=profile))
        preview_id = preview['preview_id']
        try:
            ready = ReadyPreview(rpc, preview_id)
            assert ready['source_current'] and ready['source'] == 'preview'
            assert not ready['layout']['interaction_enabled'] and not ready['layout']['truncated']
            started = rpc.Call('ui.preview_capture', dict(preview_id=preview_id, expected_asset_revision=ready['asset_revision'],
                                                       expected_layout_revision=ready['layout']['layout_revision'], max_elements=1024))
            capture_id = started['capture_id']
            def Completed():
                value = rpc.Call('ui.preview_capture_status', dict(capture_id=capture_id))
                assert value['state'] not in ('failed', 'cancelled'), value
                return value if value['state'] == 'completed' else None
            capture = Wait(Completed, 'real preview PNG', 60)
            assert capture['layout']['layout_ready'] and capture['asset_revision'] == ready['asset_revision']
            assert capture['layout']['layout_revision'] == ready['layout']['layout_revision']
            assert int(capture['capture_frame_index']) >= int(capture['layout']['frame_index']) and len(capture['files']) == 1
            path = Path(capture['files'][0])
            assert path.resolve().is_relative_to(artifact_root.resolve()) and path.is_file(), path
            manifest = json.loads(Path(capture['image_manifest']).read_text(encoding='utf-8-sig'))
            assert int(manifest['frames'][0]['engine_frame']) == int(capture['engine_readback_frame'])
            read = rpc.Call('ui.preview_capture_read', dict(capture_id=capture_id, max_bytes=16 * 1024 * 1024))
            blob = base64.b64decode(read['image_base64'], validate=True)
            assert hashlib.sha256(blob).hexdigest() == Fingerprint(path)
            review = PreviewPixels(path, capture['layout'], (profile['width'], profile['height']))
            records.append(dict(profile=profile, preview=ready, capture=capture, numeric_review=review))
            SaveJson(output / 'preview-captures.json', records)
        finally:
            rpc.Call('ui.preview_close', dict(preview_id=preview_id))
    after = rpc.Call('ui.inspect_asset', dict(asset_guid=identity['asset_guid']))
    assert after == before, 'preview must preserve asset body/revision/dirty/publication'
    SaveJson(output / 'preview-captures.json', records)
    return dict(cpu_profiles=cpu, captures=records, source_unchanged=True)


def ViewCapture(rpc, associated, handle):
    args = dict(view_kind='game', width=800, height=600)
    if associated:
        args['widget_handles'] = [handle]
    request = rpc.Call('gameplay.capture', args)
    capture_id = request['capture_id']
    def Completed():
        status = rpc.Call('render.capture_view_status', dict(capture_id=capture_id))
        assert status['state'] not in ('failed', 'cancelled'), status
        return status if status['state'] == 'completed' else None
    result = Wait(Completed, 'associated' if associated else 'legacy capture', 60)
    assert len(result['files']) >= 1
    if associated:
        assert result['ui_metadata']['available'] is True, result
    else:
        assert 'ui_metadata' not in result, result
    return result


def CloseOwnWidgetEditor(rpc, native, identity, report, output):
    # DockWindow creates workspace then close as the two rightmost native Editor.IconButtons.
    # Select from this exact fixture title, perform SendInput, and prove its actual dock widgets disappeared.
    native.Foreground(resize=False)
    chrome = rpc.Call('editor.chrome')
    title_name = 'Widget Editor - ' + identity['name']
    title = next(item for item in chrome['widgets'] if item['name'] == title_name + '_title')
    assert any(item.get('text') == title_name for item in title['elements']), title
    buttons = [item for item in title['elements'] if item.get('style_id') == 'Editor.IconButton' and item['enabled']]
    assert len(buttons) == 2, buttons
    close = max(buttons, key=lambda item: item['rect'][0])
    SaveJson(output / 'widget-editor-before-native-close.json', chrome)
    native.Click(close['rect'])
    def Closed():
        current = rpc.Call('editor.chrome')
        return current if not any(item['name'].startswith(title_name) for item in current['widgets']) else None
    closed = Wait(Closed, 'native WidgetEditor close and unobstructed GameView', 15)
    assert not any(item.get('title') == title_name for item in closed['dock_nodes']), closed['dock_nodes']
    SaveJson(output / 'widget-editor-after-native-close.json', closed)
    report['native_widget_editor_close'] = dict(method='SendInput title close button', rect=close['rect'], closed=True,
                                               title=title_name, reason='remove fixture floating dock before physical gameplay input')
    SaveJson(output / 'report.json', report)


def RuntimeAcceptance(rpc, native, identity, report, output):
    state = rpc.Call('editor.get_state')
    original_scene_guid = state['scene_guid']
    undo_count = 0
    camera_name = 'S3M2Camera' + uuid.uuid4().hex[:10]
    started = False
    try:
        rpc.Call('scene.create_entity', dict(name=camera_name))
        undo_count += 1
        cameras = rpc.Call('scene.query_entities', dict(name=camera_name, name_match='exact', limit=2))
        assert not cameras['has_more'] and len(cameras['items']) == 1, cameras
        camera_guid = cameras['items'][0]['entity_guid']
        rpc.Call('scene.add_component', dict(entity_guid=camera_guid, component_type='Ailu.ECS.CCamera'))
        undo_count += 1
        rpc.Call('scene.set_property', dict(target=dict(kind='component', scene_guid=original_scene_guid, entity_guid=camera_guid,
                                                      component_type='Ailu.ECS.TagComponent'), property_path='_tag', value='MainCamera'))
        undo_count += 1
        verified = rpc.Call('scene.query_entities', dict(name=camera_name, name_match='exact', limit=2))
        assert len(verified['items']) == 1 and 'Ailu.ECS.CCamera' in verified['items'][0]['component_types'], verified
        report['camera_fixture'] = dict(entity_guid=camera_guid, name=camera_name, component_type='Ailu.ECS.CCamera',
                                       tag='MainCamera', scene_saved=False, source='public undoable scene commands')
        state = rpc.Call('editor.get_state')
        assigned = rpc.Call('scene.set_hud', dict(scene_guid=original_scene_guid, expected_scene_revision=state['scene_edit_revision'],
                                                widget_asset_guid=identity['asset_guid']))
        undo_count += int(assigned['changed'])
        rpc.Call('gameplay.start', dict(scene_guid=original_scene_guid, run_id='s3-m2-' + uuid.uuid4().hex[:12], observe_domains=['ui']))
        started = True
        native.Foreground()
        rpc.Call('editor.activate_panel', dict(type_name='Ailu::Editor::GameView'))
        def HostReady():
            value = ReadyRuntime(rpc)
            host = value['domains']['ui']['widgets'][0]['layout']['host_window_rect']
            return value if host and host[2] > 0 and host[3] > 0 else None
        mapped = Wait(HostReady, 'actual GameView camera host mapping', 30)
        host = mapped['domains']['ui']['widgets'][0]['layout']['host_window_rect']
        native.Click([host[0] + host[2] - 5, host[1] + host[3] - 5, 2, 2])
        snapshot = ReadyRuntime(rpc, require_input=True)
        widget = next(item for item in snapshot['domains']['ui']['widgets'] if item['asset_guid'] == identity['asset_guid'])
        handle = widget['handle']
        label, button, progress = [Element(widget, name) for name in ('StatusLabel', 'ActionButton', 'Progress')]
        report['runtime'] = dict(snapshot=snapshot, assertions=[])
        SaveJson(output / 'report.json', report)
        assertions = [
            Assertion(snapshot, widget, 'ui_widget_visible', visible=True),
            Assertion(snapshot, widget, 'ui_text_equals', element_guid=label['guid'], text='Native M2 Ready'),
            Assertion(snapshot, widget, 'ui_value_near', element_guid=progress['guid'], value=0.625, tolerance=0.001, units='normalized'),
            Assertion(snapshot, widget, 'ui_layout_valid', layout_revision=widget['layout']['layout_revision'], frame_index=widget['layout']['frame_index'])]
        for assertion in assertions:
            checked = CheckedAssert(rpc, assertion)
            report['runtime']['assertions'].append(dict(assertion=assertion, result=checked))
            SaveJson(output / 'report.json', report)
        stale = copy.deepcopy(assertions[-1])
        stale['layout_revision'] = str(int(stale['layout_revision']) + 1)
        stale_result = rpc.Call('gameplay.assert', dict(assertions=[stale]))
        assert stale_result['passed'] is False and len(stale_result['failures']) == 1, stale_result
        assert stale_result['failures'][0]['code'] == 'layout_revision_conflict', stale_result
        report['runtime']['stale_layout_assertion'] = dict(assertion=stale, result=stale_result)
        SaveJson(output / 'report.json', report)
        semantic = rpc.Call('ui.interact', dict(widget_handle=handle, element_guid=button['guid'],
                                             expected_layout_revision=widget['layout']['layout_revision'], action='pointer_click',
                                             run_id=snapshot['status']['run_id'], run_instance=snapshot['status']['run_instance']))
        assert semantic['applied'] and semantic['clicked'] and semantic['execution'].startswith('synchronous_owner_input_route'), semantic
        report['runtime']['semantic'] = semantic
        SaveJson(output / 'report.json', report)
        snapshot = ReadyRuntime(rpc, handle)
        widget = snapshot['domains']['ui']['widgets'][0]
        button = Element(widget, 'ActionButton')
        CheckedAssert(rpc, Assertion(snapshot, widget, 'ui_event_occurred', element_guid=button['guid'], event_type='click',
                                     after_sequence=0, receipt_id=semantic['receipt_id']))
        sequence = max((int(item.get('sequence', 0)) for item in snapshot['events']), default=0)
        probe = button['hit_probe']
        assert probe['known'] and probe['reachable_at_point'] and probe['window_point'] is not None, probe
        x, y = probe['window_point']
        native.Click([x - 1, y - 1, 2, 2])
        snapshot = ReadyRuntime(rpc, handle)
        widget = snapshot['domains']['ui']['widgets'][0]
        physical = CheckedAssert(rpc, Assertion(snapshot, widget, 'ui_event_occurred', element_guid=button['guid'], event_type='click',
                                               after_sequence=sequence))
        report['runtime'].update(snapshot=snapshot, physical_mouse_assertion=physical)
        SaveJson(output / 'report.json', report)
        report['runtime']['associated_capture'] = ViewCapture(rpc, True, handle)
        SaveJson(output / 'report.json', report)
        report['runtime']['legacy_capture'] = ViewCapture(rpc, False, handle)
        SaveJson(output / 'report.json', report)
    finally:
        if started:
            rpc.Call('gameplay.stop')
        for _ in range(undo_count):
            rpc.Call('editor.undo')  # Restore HUD, camera tag/component/entity in reverse order; never save the fixture scene.
        remaining = rpc.Call('scene.query_entities', dict(name=camera_name, name_match='exact', limit=2))
        assert not remaining['items'] and not remaining['has_more'], remaining
        report.setdefault('camera_fixture', {})['restored'] = True
        SaveJson(output / 'report.json', report)


def PreviewBoundaries(rpc, identity):
    active = []
    checks = []
    def Rejected(method, arguments, code):
        rejected = rpc.Call(method, arguments, expect_success=False)
        assert rejected['error']['code'] == code, rejected
        checks.append(dict(method=method, arguments=arguments, code=code))
    try:
        args = dict(asset_guid=identity['asset_guid'], profile=dict(width=320, height=180, scale_mode='letterbox'))
        for _ in range(2):
            active.append(rpc.Call('ui.preview', args)['preview_id'])
        Rejected('ui.preview', args, 'capacity')
        old = active[0]
        Rejected('ui.preview_close', dict(preview_id=old, expected_layout_revision='1'), 'invalid_argument')
        Rejected('ui.preview_capture_status', dict(capture_id='1', max_bytes=1), 'invalid_argument')
        rpc.Call('ui.preview_close', dict(preview_id=old))
        active.remove(old)
        Rejected('ui.preview_inspect', dict(preview_id=old), 'preview_not_found')
        replacement = rpc.Call('ui.preview', args)['preview_id']
        active.append(replacement)
        assert replacement != old
        checks.append(dict(method='ui.preview', capacity_recovered=True, old_preview_id=old, replacement_preview_id=replacement))
        return dict(result='PASS', checks=checks, rendered_capture='NOT_RUN; no repeated screenshots')
    finally:
        for preview_id in active:
            rpc.Call('ui.preview_close', dict(preview_id=preview_id))


def PreviewLifecycle(rpc, identity, report, output, artifact_root):
    result = dict(result='NOT_VERIFIED', pending_cancel_verified=False, attempts=[], scope='pending cancel/retire and surface reuse; no visual gate')
    report['preview_lifecycle'] = result
    preview = rpc.Call('ui.preview', dict(asset_guid=identity['asset_guid'],
                                        profile=dict(width=4096, height=2048, scale_mode='letterbox', dpi=1.0)))
    preview_id = preview['preview_id']
    closed = False
    def Status(capture_id):
        return rpc.Call('ui.preview_capture_status', dict(capture_id=capture_id))
    def Terminal(capture_id):
        def Read():
            value = Status(capture_id)
            return value if value['state'] in ('completed', 'cancelled', 'failed') else None
        return Wait(Read, 'bounded preview lifecycle terminal state', 60)
    def Start():
        ready = ReadyPreview(rpc, preview_id)
        return rpc.Call('ui.preview_capture', dict(preview_id=preview_id, expected_asset_revision=ready['asset_revision'],
                                                 expected_layout_revision=ready['layout']['layout_revision'], max_elements=1024))
    try:
        for attempt in range(2):
            requested = Start()
            capture_id = requested['capture_id']
            before = Status(capture_id)
            record = dict(attempt=attempt + 1, requested=requested, immediately_before_cancel=before)
            result['attempts'].append(record)
            SaveJson(output / 'report.json', report)
            if before['state'] in ('waiting_for_layout', 'capturing'):
                cancelled = rpc.Call('ui.preview_capture_cancel', dict(capture_id=capture_id))
                record['cancel_response'] = cancelled
                terminal = Terminal(capture_id)
                record['terminal'] = terminal
                assert terminal['state'] != 'failed', terminal
                if cancelled['state'] == 'cancelled' and terminal['state'] == 'cancelled':
                    result['pending_cancel_verified'] = True
            else:
                assert before['state'] == 'completed', before
                record['observation'] = 'No pending cancellation opportunity; completed before cancel call, not counted as cancellation evidence'
            SaveJson(output / 'report.json', report)
            if result['pending_cancel_verified']:
                break
        # Reuse exactly the same preview/output after cancellation; completed readback must survive retirement of the prior request.
        fresh = Start()
        completed = Terminal(fresh['capture_id'])
        assert completed['state'] == 'completed' and len(completed['files']) == 1, completed
        path = Path(completed['files'][0]).resolve()
        assert path.is_relative_to(artifact_root.resolve()) and path.is_file(), path
        from PIL import Image
        with Image.open(path) as image:
            image.load()
            assert image.size == (4096, 2048), image.size
        too_small = rpc.Call('ui.preview_capture_read', dict(capture_id=fresh['capture_id'], max_bytes=1), expect_success=False)
        assert too_small['error']['code'] == 'artifact_too_large', too_small
        result.update(fresh_completed=completed, fresh_png_sha256=Fingerprint(path), bounded_read_rejection=too_small)
        SaveJson(output / 'report.json', report)
        rpc.Call('ui.preview_close', dict(preview_id=preview_id))
        closed = True
        stale = rpc.Call('ui.preview_inspect', dict(preview_id=preview_id), expect_success=False)
        assert stale['error']['code'] == 'preview_not_found', stale
        result['closed_preview_rejection'] = stale
        result['result'] = 'PASS' if result['pending_cancel_verified'] else 'NOT_VERIFIED'
        SaveJson(output / 'report.json', report)
        return result
    finally:
        if not closed:
            rpc.Call('ui.preview_close', dict(preview_id=preview_id))
        SaveJson(output / 'report.json', report)


def PersistentBudgetRead(rpc, capture_id, preview_id, maximum, output):
    # RpcClient.Call opens one connection per call. This sequence deliberately owns exactly one OS pipe handle for both requests.
    evidence = dict(open_count=0, closed_between_requests=False, requests=[])
    evidence_path = output / 'persistent-pipe.json'
    deadline = time.monotonic() + 30.0
    try:
        while True:
            try:
                pipe = open(rpc.session['pipe_name'], 'r+b', buffering=0)
                break
            except OSError:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(0.1)
        evidence['open_count'] = 1
        with pipe:
            os_handle = msvcrt.get_osfhandle(pipe.fileno())
            handle = wintypes.HANDLE(os_handle)
            evidence['same_os_pipe_handle'] = os_handle  # Test trace only; never a public runtime selector.
            def Request(request_id, method, arguments):
                request = dict(request_id=request_id, method=method, arguments=arguments, context=dict(caller=rpc.caller + 'PersistentBudget'))
                record = dict(os_pipe_handle=os_handle, request_id=request_id, request=request)
                evidence['requests'].append(record)
                SaveJson(evidence_path, evidence)
                payload = json.dumps(request).encode('utf-8')
                framed = struct.pack('<I', len(payload)) + payload
                assert pipe.write(framed) == len(framed), 'Partial request write; no replay'
                read_deadline = time.monotonic() + 30.0
                def Read(size):
                    blob = bytearray()
                    while len(blob) < size:
                        available = wintypes.DWORD()
                        if not rpc.kernel32.PeekNamedPipe(handle, None, 0, None, ctypes.byref(available), None):
                            raise ctypes.WinError(ctypes.get_last_error())
                        if available.value:
                            part = pipe.read(min(size - len(blob), available.value))
                            if not part:
                                raise RuntimeError('Persistent Automation pipe disconnected')
                            blob.extend(part)
                        elif time.monotonic() >= read_deadline:
                            raise TimeoutError('Persistent pipe timed out after send; request is not retried: ' + method)
                        else:
                            time.sleep(0.01)
                    return bytes(blob)
                length = struct.unpack('<I', Read(4))[0]
                assert 0 < length <= 16 * 1024 * 1024, length
                response = json.loads(Read(length))
                assert response['request_id'] == request_id, response
                record.update(response_bytes=length, response=response)
                SaveJson(evidence_path, evidence)
                return response
            rejected = Request(900000001, 'ui.preview_capture_read', dict(capture_id=capture_id, max_bytes=maximum))
            assert rejected['success'] is False and rejected['error']['code'] == 'artifact_too_large', rejected
            inspected = Request(900000002, 'ui.preview_inspect', dict(preview_id=preview_id))
            assert inspected['success'] is True, inspected
            alive = inspected['data']
            assert alive['preview_id'] == preview_id and alive['source_current'], alive
            evidence['same_connection_continued_after_rejection'] = True
        evidence['closed_after_sequence'] = True
        return rejected, alive, dict(evidence=str(evidence_path), open_count=1, same_os_pipe_handle=os_handle,
                                    request_ids=[900000001, 900000002], closed_between_requests=False,
                                    same_connection_continued_after_rejection=True)
    except Exception:
        evidence['error'] = traceback.format_exc()
        raise
    finally:
        SaveJson(evidence_path, evidence)


def CaptureReadBudget(rpc, identity, report, output, artifact_root):
    from PIL import Image
    limit = 16 * 1024 * 1024  # Existing AutomationPipeServer payload limit, independent of the caller's raw-file max_bytes.
    result = dict(result='FAIL', scope='CaptureRead file response boundary; lossless fixture re-encoding is not native writer or visual acceptance')
    report['capture_read_budget'] = result
    def CaptureAt(width, height):
        preview = rpc.Call('ui.preview', dict(asset_guid=identity['asset_guid'],
                                            profile=dict(width=width, height=height, scale_mode='letterbox', dpi=1.0)))
        preview_id = preview['preview_id']
        try:
            ready = ReadyPreview(rpc, preview_id)
            request = rpc.Call('ui.preview_capture', dict(preview_id=preview_id, expected_asset_revision=ready['asset_revision'],
                                                        expected_layout_revision=ready['layout']['layout_revision'], max_elements=1024))
            def Completed():
                capture = rpc.Call('ui.preview_capture_status', dict(capture_id=request['capture_id']))
                assert capture['state'] not in ('cancelled', 'failed'), capture
                return capture if capture['state'] == 'completed' else None
            completed = Wait(Completed, 'budget fixture native capture', 60)
            assert len(completed['files']) == 1, completed
            path = Path(completed['files'][0]).resolve()
            assert path.is_relative_to(artifact_root.resolve()) and path.is_file(), path
            return preview_id, completed, path
        except Exception:
            rpc.Call('ui.preview_close', dict(preview_id=preview_id))
            raise
    preview_id, captured, path = CaptureAt(2048, 1664)
    original = path.read_bytes()
    original_sha = hashlib.sha256(original).hexdigest()
    archived = output / 'budget-native-writer-original.png'  # Outside capture directory: retain its one-PNG file contract.
    archived.write_bytes(original)
    try:
        with Image.open(io.BytesIO(original)) as image:
            rgba = image.convert('RGBA')
            dimensions = rgba.size
            pixels_sha = hashlib.sha256(rgba.tobytes()).hexdigest()
            rgba.save(path, format='PNG', compress_level=0)  # Controlled lossless file-read boundary data; never claimed as writer output.
        with Image.open(path) as encoded:
            assert encoded.size == dimensions == (2048, 1664)
            fixture_pixels_sha = hashlib.sha256(encoded.convert('RGBA').tobytes()).hexdigest()
        assert fixture_pixels_sha == pixels_sha
        raw_bytes = path.stat().st_size
        encoded_bytes = 4 * ((raw_bytes + 2) // 3)
        assert raw_bytes < limit < encoded_bytes, (raw_bytes, encoded_bytes, limit)
        result['large_file_fixture'] = dict(capture=captured, native_writer_original=str(archived), native_writer_sha256=original_sha,
                                           reencoded_sha256=Fingerprint(path), rgba_sha256=pixels_sha, reencoded_rgba_sha256=fixture_pixels_sha,
                                           size=list(dimensions), raw_bytes=raw_bytes, base64_bytes=encoded_bytes, raw_max_bytes=limit,
                                           method='lossless RGBA PNG compress_level=0; identical decoded pixels; response reader fixture only')
        SaveJson(output / 'report.json', report)
        rejected, alive, persistent = PersistentBudgetRead(rpc, captured['capture_id'], preview_id, limit, output)
        assert rejected['error']['code'] == 'artifact_too_large', rejected
        details = rejected['error']['details']
        assert details['file_bytes'] == raw_bytes and details['encoded_bytes'] == encoded_bytes
        assert details['metadata_bytes'] > 0 and details['response_limit_bytes'] == limit, details
        assert details['encoded_bytes'] + details['metadata_bytes'] > details['response_limit_bytes']
        result['over_budget_rejection'] = rejected
        assert alive['preview_id'] == preview_id and alive['source_current'], alive
        result['same_pipe_after_rejection'] = persistent
        SaveJson(output / 'report.json', report)
    finally:
        path.write_bytes(original)
        assert Fingerprint(path) == original_sha == Fingerprint(archived), 'Restore original native writer bytes after the reader fixture'
        result['original_writer_restored'] = True
        rpc.Call('ui.preview_close', dict(preview_id=preview_id))
        SaveJson(output / 'report.json', report)
    preview_id, captured, path = CaptureAt(320, 180)
    try:
        exact_bytes = path.stat().st_size
        assert 1 < exact_bytes < limit
        read = rpc.Call('ui.preview_capture_read', dict(capture_id=captured['capture_id'], max_bytes=exact_bytes))
        returned = base64.b64decode(read['image_base64'], validate=True)
        assert len(returned) == exact_bytes and hashlib.sha256(returned).hexdigest() == Fingerprint(path)
        tiny = rpc.Call('ui.preview_capture_read', dict(capture_id=captured['capture_id'], max_bytes=1), expect_success=False)
        assert tiny['error']['code'] == 'artifact_too_large', tiny
        alive = rpc.Call('ui.preview_inspect', dict(preview_id=preview_id))
        assert alive['source_current']
        result['small_native_png'] = dict(capture=captured, exact_raw_max_bytes=exact_bytes, sha256=Fingerprint(path),
                                         exact_read_success=True, max_bytes_one_rejection=tiny, subsequent_client_call_succeeded=True)
        result['result'] = 'PASS'
        SaveJson(output / 'report.json', report)
        return result
    finally:
        rpc.Call('ui.preview_close', dict(preview_id=preview_id))
        SaveJson(output / 'report.json', report)


def ReviewRevision(rpc, identity, report, output):
    result = dict(result='FAIL', scope='IR006 public revision projection after a real routed Lua click callback; no fixed-step advancement during click')
    report['review_revision'] = result
    state = rpc.Call('editor.get_state')
    scene_guid = state['scene_guid']
    prefix = 'S3Revision' + uuid.uuid4().hex[:10]
    camera_name, actor_name, created_name, ready_type = [prefix + suffix for suffix in ('Camera', 'Actor', 'Created', 'Ready')]
    source = ('local Probe = {}\nfunction Probe:on_create()\n'
              '    self.hud = ui.get_scene_hud()\n'
              '    self.button = self.hud:find_button("ActionButton")\n'
              '    self.button:on_click(function()\n'
              '        ScriptScene.current_scene():create_entity(' + json.dumps(created_name) + ')\n'
              '    end)\n'
              '    gameplay.emit_event(' + json.dumps(ready_type) + ', "bound")\n'
              'end\nreturn Probe\n')
    script_uri = 'project://Scripts/' + prefix + '.alasset'
    result['script'] = rpc.Call('asset.create', dict(kind='script', asset_path=script_uri, source=source))
    result['lua_binding'] = 'ScriptScene.current_scene/create_entity verified in Engine/Inc/Framework/Script/generated/ScriptScene.gen.cpp'
    undo_count = 0
    started = False
    try:
        rpc.Call('scene.create_entity', dict(name=camera_name))
        undo_count += 1
        cameras = rpc.Call('scene.query_entities', dict(name=camera_name, name_match='exact', limit=2))
        assert len(cameras['items']) == 1 and not cameras['has_more'], cameras
        camera_guid = cameras['items'][0]['entity_guid']
        rpc.Call('scene.add_component', dict(entity_guid=camera_guid, component_type='Ailu.ECS.CCamera'))
        undo_count += 1
        rpc.Call('scene.set_property', dict(target=dict(kind='component', scene_guid=scene_guid, entity_guid=camera_guid,
                                                      component_type='Ailu.ECS.TagComponent'), property_path='_tag', value='MainCamera'))
        undo_count += 1
        state = rpc.Call('editor.get_state')
        assigned = rpc.Call('scene.set_hud', dict(scene_guid=scene_guid, expected_scene_revision=state['scene_edit_revision'],
                                                widget_asset_guid=identity['asset_guid']))
        undo_count += int(assigned['changed'])
        recipe = dict(id=prefix, version=1, asset_refs=[dict(id='callback_script', path=script_uri)],
                      entities=[dict(id='callback_actor', name=actor_name,
                                     components={'Ailu.ECS.ScriptComponent': {'_script_asset': '$callback_script'}})])
        applied = rpc.Call('game.recipe.apply', dict(recipe=recipe))
        assert applied['valid'], applied
        undo_count += 1
        result['recipe'] = applied
        actors = rpc.Call('scene.query_entities', dict(name=actor_name, name_match='exact', limit=2))
        assert len(actors['items']) == 1 and not actors['has_more'], actors
        rpc.Call('gameplay.start', dict(scene_guid=scene_guid, run_id=prefix, observe_domains=['ui']))
        started = True
        rpc.Call('editor.activate_panel', dict(type_name='Ailu::Editor::GameView'))
        rpc.Call('gameplay.step', dict(steps=1))  # Allow the ordinary ScriptComponent lifecycle to bind before freezing the click step.
        def Bound():
            snapshot = ReadyRuntime(rpc, require_input=True)
            assert not snapshot['status'].get('error_code'), snapshot['status']
            ready = any(event['type'] == ready_type for event in snapshot['events'])
            return snapshot if snapshot['status']['step_index'] == 1 and ready else None
        before = Wait(Bound, 'ordinary Lua on_create callback registration', 45)
        widget = next(item for item in before['domains']['ui']['widgets'] if item['asset_guid'] == identity['asset_guid'])
        button = Element(widget, 'ActionButton')
        old_assertion = Assertion(before, widget, 'ui_widget_visible', visible=True)
        CheckedAssert(rpc, old_assertion)
        before_status = rpc.Call('gameplay.status')
        assert before_status['scene_revision'] == before['status']['scene_revision'] and before_status['step_index'] == 1
        result.update(before=before, before_status=before_status, old_assertion=old_assertion)
        SaveJson(output / 'report.json', report)
        interaction = rpc.Call('ui.interact', dict(widget_handle=widget['handle'], element_guid=button['guid'], action='pointer_click',
                                                  expected_layout_revision=widget['layout']['layout_revision'], run_id=prefix))
        assert interaction['applied'] and interaction['clicked'], interaction
        assert interaction['execution'].startswith('synchronous_owner_input_route'), interaction
        after_status = rpc.Call('gameplay.status')
        after = ReadyRuntime(rpc, widget['handle'], require_input=True)
        new_widget = after['domains']['ui']['widgets'][0]
        assert after_status['step_index'] == after['status']['step_index'] == before_status['step_index']
        assert after_status['scene_revision'] == after['status']['scene_revision'] > before_status['scene_revision']
        created = rpc.Call('scene.query_entities', dict(name=created_name, name_match='exact', limit=2))
        assert len(created['items']) == 1 and not created['has_more'], created
        old_result = rpc.Call('gameplay.assert', dict(assertions=[old_assertion]))
        assert old_result['passed'] is False and len(old_result['failures']) == 1, old_result
        assert old_result['failures'][0]['code'] == 'run_identity_conflict', old_result
        new_assertion = Assertion(after, new_widget, 'ui_widget_visible', visible=True)
        new_result = CheckedAssert(rpc, new_assertion)
        event_result = CheckedAssert(rpc, Assertion(after, new_widget, 'ui_event_occurred', element_guid=button['guid'],
                                                   event_type='click', after_sequence=0, receipt_id=interaction['receipt_id']))
        generic_new = dict(type='value_within', field='scene_revision', value=after_status['scene_revision'], tolerance=0)
        generic_old = dict(type='value_within', field='scene_revision', value=before_status['scene_revision'], tolerance=0)
        generic_new_result = CheckedAssert(rpc, generic_new)
        generic_old_result = rpc.Call('gameplay.assert', dict(assertions=[generic_old]))
        assert generic_old_result['passed'] is False and len(generic_old_result['failures']) == 1, generic_old_result
        result.update(interaction=interaction, after_status=after_status, after=after, created_entity=created,
                      old_token_rejected=old_result, new_token_assertion=new_assertion, new_token_passed=new_result,
                      actual_ui_event_asserted=event_result, generic_new_passed=generic_new_result, generic_old_failed=generic_old_result,
                      step_unchanged=True, result='PASS')
        SaveJson(output / 'report.json', report)
        return result
    finally:
        if started:
            rpc.Call('gameplay.stop')
        for _ in range(undo_count):
            rpc.Call('editor.undo')
        for name in (camera_name, actor_name, created_name):
            remaining = rpc.Call('scene.query_entities', dict(name=name, name_match='exact', limit=2))
            assert not remaining['items'] and not remaining['has_more'], remaining
        result['scene_fixture_restored'] = True
        SaveJson(output / 'report.json', report)


def ValidateBinaryTransition(path, previous, manifest, editor):
    root = Path(manifest['tests']).resolve()
    path = path.resolve()
    assert path.is_relative_to(root) and path.is_file(), 'Transition proof must be task-private evidence'
    proof = json.loads(path.read_text(encoding='utf-8-sig'))
    assert proof['schema'] == 1 and proof['kind'] == 'host_observation_only', proof
    assert proof['old_editor_sha256'].lower() == previous['editor_sha256'].lower()
    assert proof['new_editor_sha256'].lower() == Fingerprint(editor).lower()
    engine = editor.parent / 'Engine_d.dll'
    assert Path(proof['engine_dll']['path']).resolve() == engine.resolve(), 'Transition must name this exact task Engine DLL'
    assert proof['engine_dll']['sha256'].lower() == Fingerprint(engine).lower()
    worktree = Path(manifest['worktree']).resolve()
    def SourceName(value):
        source = Path(value)
        source = source.resolve() if source.is_absolute() else (worktree / source).resolve()
        assert source.is_relative_to(worktree), source
        return source.relative_to(worktree).as_posix()
    changed = {SourceName(item['path']): item for item in proof['changed_sources']}
    assert set(changed) == {'Engine/Src/UI/GameUI.cpp', 'Engine/Inc/UI/WidgetObservation.h'}, changed.keys()
    for name, item in changed.items():
        assert len(item['before_sha256']) == 64 and all(char in '0123456789abcdefABCDEF' for char in item['before_sha256'])
        assert item['before_sha256'].lower() != item['after_sha256'].lower()
        assert Fingerprint(worktree / name).lower() == item['after_sha256'].lower(), name
    unchanged = {SourceName(item['path']): item for item in proof['unchanged_sources']}
    required = {'Engine/Src/UI/Widget.cpp', 'Engine/Src/UI/UIRenderer.cpp',
                'Editor/Src/Automation/AutomationUIPreviewService.cpp', 'Editor/Src/Automation/AutomationUIService.cpp'}
    assert required <= unchanged.keys(), required - unchanged.keys()
    for name, item in unchanged.items():
        source = (worktree / name).resolve()
        assert source.is_relative_to(worktree) and source.is_file(), name
        assert Fingerprint(source).lower() == item['sha256'].lower(), name
    diff = Path(proof['diff']['path']).resolve()
    assert diff.is_relative_to(root) and diff.is_file()
    assert Fingerprint(diff).lower() == proof['diff']['sha256'].lower()
    assert all(proof['impact'].get(key) is False for key in ('render', 'preview', 'ui_service', 'mcp_methods')), proof['impact']
    return dict(proof=str(path), proof_sha256=Fingerprint(path), diff=str(diff), diff_sha256=Fingerprint(diff),
                old_editor_sha256=previous['editor_sha256'], new_editor_sha256=Fingerprint(editor), engine_dll_sha256=Fingerprint(engine),
                binary_different=previous['editor_sha256'].lower() != Fingerprint(editor).lower(),
                scope='Only explicit host observation mapping changed. Rendering/preview/UIService/MCP method source hashes verified unchanged; '
                      'reuse historical PNG/theme/MCP evidence, rerun current runtime observation/input/capture.')


def ReuseEvidence(path, manifest, editor, rpc, binary_transition=None):
    path = path.resolve()
    root = Path(manifest['tests']).resolve()
    assert path.is_relative_to(root) and path.is_file(), path
    previous = json.loads(path.read_text(encoding='utf-8-sig'))
    assert Path(previous['project']).resolve() == Path(manifest['project']).resolve()
    transition = None
    if binary_transition:
        transition = ValidateBinaryTransition(binary_transition, previous, manifest, editor)
    else:
        assert previous['editor_sha256'] == Fingerprint(editor), 'Reuse requires the identical tested Editor binary or explicit verified transition proof'
    assert previous.get('runtime_restored') is True and previous.get('exit_code') == 0, 'Previous process must have exited/restored safely'
    assert previous['mcp']['result'] == 'PASS' and previous['mcp']['exit_code'] == 0
    assert previous['mcp']['dll_sha256'] == Fingerprint(Path(manifest['binaries']) / 'mcp/AiluMcpServer.dll')
    preview = previous['preview']
    assert preview['source_unchanged'] and preview['cpu_profiles']['valid'] and len(preview['captures']) == 3
    verified = []
    for item in preview['captures']:
        image = Path(item['capture']['files'][0]).resolve()
        assert image.is_relative_to(root) and Fingerprint(image) == item['numeric_review']['sha256'], image
        verified.append(dict(path=str(image), sha256=Fingerprint(image)))
    themes = previous['editor_theme_captures']
    assert {item['theme'] for item in themes} == {'Light', 'Dark'}
    for item in themes:
        image = Path(item['capture']['path']).resolve()
        assert image.is_relative_to(root) and Fingerprint(image) == item['capture']['sha256'], image
        verified.append(dict(path=str(image), sha256=Fingerprint(image)))
    identity = previous['identity']
    canonical = rpc.Call('ui.inspect_asset', dict(asset_guid=identity['asset_guid']))
    assert canonical['asset_guid'] == identity['asset_guid'] and not canonical['dirty']
    assert canonical['widget']['_root']['_guid'] == identity['body']['_root']['_guid']
    return identity, dict(mcp=previous['mcp'], preview=preview, editor_theme_captures=themes,
                         reused_evidence=dict(report=str(path), report_sha256=Fingerprint(path), verified_files=verified, binary_transition=transition,
                                              scope='unchanged MCP/preview/two-theme evidence; runtime rerun in new session'))


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--reuse-evidence', type=Path)
    parser.add_argument('--binary-transition', type=Path)
    parser.add_argument('--preview-lifecycle-only', action='store_true')
    parser.add_argument('--capture-read-budget-only', action='store_true')
    parser.add_argument('--review-revision-only', action='store_true')
    args = parser.parse_args()
    assert not (args.preview_lifecycle_only and (args.capture_read_budget_only or args.review_revision_only)), 'Lifecycle mode is separate'
    assert not args.review_revision_only or not args.reuse_evidence, 'Revision review creates its own fixture; no binary evidence reuse'
    assert not args.capture_read_budget_only or not args.reuse_evidence, 'Budget-only creates its own fixture; no binary evidence reuse'
    assert not args.binary_transition or args.reuse_evidence, '--binary-transition requires --reuse-evidence'
    assert not args.preview_lifecycle_only or (args.reuse_evidence and args.binary_transition), 'Lifecycle-only requires reuse evidence and transition proof'
    manifest = json.loads(args.manifest.read_text(encoding='utf-8-sig'))
    assert manifest['task'] == 'native-ui'
    output = args.output.resolve()
    assert output.is_relative_to(Path(manifest['tests']).resolve()) and not output.exists()
    assert Path(os.environ['TEMP']).resolve() == (Path(manifest['tests']) / 'temp').resolve(), 'Use wrapper Desktop resource lock'
    output.mkdir(parents=True)
    runtime, project = Path(manifest['runtime']), Path(manifest['project'])
    editor = Path(manifest['binaries']) / 'out/editor/bin/x64/debug/Editor.exe'
    session_path = project / '.ailu/editor_session.json'
    assert not session_path.exists(), 'Refuse to overwrite another session'
    backups = {path: path.read_bytes() if path.exists() else None
               for path in [runtime / 'EditorConfig.json', runtime / 'dock_layout.json', runtime / 'EngineConfig.json']}
    report = dict(result='FAIL', scope='S3 M2 public runtime/preview/native desktop; approved_glue',
                  visual_acceptance='NOT_RUN', editor=str(editor), project=str(project), editor_sha256=Fingerprint(editor),
                  engine_dll_sha256=Fingerprint(editor.parent / 'Engine_d.dll'))
    process = session = native = rpc = None
    original_theme = None
    try:
        with (output / 'editor.stdout.txt').open('wb') as stdout, (output / 'editor.stderr.txt').open('wb') as stderr:
            startup = subprocess.STARTUPINFO()
            startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startup.wShowWindow = 0
            process = subprocess.Popen([str(editor), str(project / 'Peripheral.ailuproject'), '--editor-user-dir', str(runtime),
                                        '--dock-layout', str(runtime / 'dock_layout.json'), '--automation-grant=all'],
                                       cwd=runtime, stdout=stdout, stderr=stderr, startupinfo=startup)
            def Session():
                assert process.poll() is None, ('Editor startup exited', process.returncode)
                return json.loads(session_path.read_text(encoding='utf-8-sig')) if session_path.exists() else None
            session = Wait(Session, 'Editor session', 150)
            assert session['pid'] == process.pid and Path(session['project_path']).resolve() == project.resolve()
            report.update(pid=process.pid, session_id=session['session_id'], pipe_name=session['pipe_name'])
            SaveJson(output / 'session.json', session)
            rpc = RpcClient(session, output, caller='S3NativeUIObservationM2')
            methods = rpc.Call('automation.list_methods')
            SaveJson(output / 'methods.json', methods)
            names = {item['name'] for item in methods['methods']}
            assert {'ui.inspect', 'ui.validate_layout', 'ui.interact', 'ui.preview', 'ui.preview_capture',
                    'ui.preview_capture_status', 'ui.preview_capture_read', 'ui.preview_close'} <= names
            if not (args.preview_lifecycle_only or args.capture_read_budget_only or args.review_revision_only):
                native = NativeInput(process.pid, report)
            original_theme = rpc.Call('editor.theme')['preset']
            if args.reuse_evidence:
                identity, reused = ReuseEvidence(args.reuse_evidence, manifest, editor, rpc, args.binary_transition)
                report.update(reused, identity=identity)
                chrome = rpc.Call('editor.chrome')
                assert not any(item['name'].startswith('Widget Editor - ') for item in chrome['widgets']), 'Close leftover task fixture editor first'
                SaveJson(output / 'report.json', report)
            elif args.capture_read_budget_only or args.review_revision_only:
                identity = Fixture(rpc, 'S3ReadBudget' + uuid.uuid4().hex[:8])
                report['identity'] = identity
            else:
                identity = Fixture(rpc, 'S3M2' + uuid.uuid4().hex[:8])
                report['identity'] = identity
                canonical = rpc.Call('ui.inspect_asset', dict(asset_guid=identity['asset_guid']))
                report['mcp'] = McpProbe(manifest, session, identity, canonical, output)
                SaveJson(output / 'report.json', report)
                report['preview'] = PreviewAcceptance(rpc, output, identity, Path(manifest['tests']))
                SaveJson(output / 'report.json', report)
                OpenWidget(rpc, native, identity)
                theme_captures = []
                for theme in ('Light', 'Dark'):
                    assert rpc.Call('editor.theme', dict(preset=theme))['preset'] == theme
                    time.sleep(0.4)
                    theme_captures.append(dict(theme=theme, capture=Capture(rpc, output, 'widget-editor-' + theme.lower())))
                    report['editor_theme_captures'] = theme_captures
                    SaveJson(output / 'report.json', report)
                report['editor_theme_captures'] = theme_captures
                CloseOwnWidgetEditor(rpc, native, identity, report, output)
            if args.capture_read_budget_only:
                report['scope'] = 'S3 M2 focused CaptureRead response budget correctness; approved_glue'
                report['capture_read_budget'] = CaptureReadBudget(rpc, identity, report, output, Path(manifest['tests']))
            if args.review_revision_only:
                report['scope'] = 'S3 M2 focused review correctness: CaptureRead budget and/or IR006 real Lua callback Scene revision; approved_glue'
                report['review_revision'] = ReviewRevision(rpc, identity, report, output)
            elif args.preview_lifecycle_only:
                report['scope'] = 'S3 M2 isolated async preview pending cancel/retire/surface reuse; approved_glue'
                report['preview_lifecycle'] = PreviewLifecycle(rpc, identity, report, output, Path(manifest['tests']))
            elif not args.capture_read_budget_only:
                report['preview_boundaries'] = PreviewBoundaries(rpc, identity)
                SaveJson(output / 'report.json', report)
                RuntimeAcceptance(rpc, native, identity, report, output)
            rpc.Call('editor.theme', dict(preset=original_theme))
            original_theme = None
            if native:
                native.Restore()
                native = None
            report['result'] = report['preview_lifecycle']['result'] if args.preview_lifecycle_only else 'PASS'
            StopOwnedEditor(process)
    except Exception:
        report['error'] = traceback.format_exc()
        raise
    finally:
        if rpc and process and process.poll() is None and original_theme:
            try:
                rpc.Call('editor.theme', dict(preset=original_theme))
            except Exception:
                report['theme_restore_error'] = traceback.format_exc()
        if native:
            native.Restore()
        if process and process.poll() is None:
            try:
                StopOwnedEditor(process)
            except Exception:
                process.kill()
                process.wait()
                report.update(forced_exit=True, result='FAIL')
        if process:
            report['exit_code'] = process.returncode
        if session_path.exists() and session and process and process.returncode == 0:
            actual = json.loads(session_path.read_text(encoding='utf-8-sig'))
            assert all(actual[key] == session[key] for key in ('pid', 'session_id', 'pipe_name', 'project_path'))
            SaveJson(output / 'completed-session.json', actual)
            session_path.unlink()
        for path, before in backups.items():
            if before is not None:
                path.write_bytes(before)
            elif path.exists():
                path.unlink()
            assert (path.read_bytes() if path.exists() else None) == before
        report['runtime_restored'] = True
        SaveJson(output / 'report.json', report)
    print(json.dumps({key: report[key] for key in ('result', 'pid', 'exit_code', 'runtime_restored')}))


if __name__ == '__main__':
    Main()
