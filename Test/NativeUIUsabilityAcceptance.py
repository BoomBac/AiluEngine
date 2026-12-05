"""S3 M3 public acceptance through real task MCP stdio tools/call.
Invoke through PeripheralWorkspace Invoke -resource Desktop. No build/Cook/Player work is performed here.
Two task-owned Editor phases prove save/reload, then repair a deliberate Lua binding defect in the same run.
Native keyboard, capture transport, pixel numerics and visual acceptance are separately identified.
"""
import argparse
import copy
import json
import os
from pathlib import Path
import queue
import shutil
import subprocess
import sys
import threading
import time
import traceback
import uuid

sys.dont_write_bytecode = True
from NativeUIAuthoringAcceptance import Node, NormalizeChildReferences, StopOwnedEditor, Wait
from WidgetAuthoringEditorAcceptance import NativeInput, SaveJson, Fingerprint
from NativeUIObservationAcceptance import Assertion


class McpClient:
    """Each automation call uses MCP tools/call. No direct Editor pipe client is used."""
    def __init__(self, manifest, session, output):
        self.session, self.output, self.records = session, output, []
        self.session_path = Path(manifest['project']) / '.ailu/editor_session.json'
        self.lines = queue.Queue()
        self.stderr = (output / 'mcp.stderr.txt').open('wb')
        self.process = subprocess.Popen(['dotnet', str(Path(manifest['binaries']) / 'mcp/AiluMcpServer.dll'),
                                         '--project', manifest['project']], cwd=manifest['runtime'],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.stderr,
                                        text=True, encoding='utf-8', creationflags=subprocess.CREATE_NO_WINDOW)
        def Read():
            for line in self.process.stdout:
                self.lines.put(line)
            self.lines.put(None)
        self.reader = threading.Thread(target=Read, daemon=True)
        self.reader.start()
        try:
            self.initialized = self.Request('initialize', dict(protocolVersion='2024-11-05', capabilities={},
                                           clientInfo=dict(name='S3NativeUIUsabilityM3', version='1')))
            self.process.stdin.write(json.dumps(dict(jsonrpc='2.0', method='notifications/initialized')) + '\n')
            self.process.stdin.flush()
            self.tools = {item['name']: item for item in self.Request('tools/list', {})['tools']}
            required = {'ui.copy_template', 'ui.apply_style', 'ui.inspect_style', 'ui.inspect', 'ui.interact',
                        'ui.validate_layout', 'gameplay.start', 'gameplay.assert', 'asset.write_script'}
            assert required <= self.tools.keys(), required - self.tools.keys()
        except Exception:
            try:
                self.Close()
            except Exception:
                if self.process.poll() is None:
                    self.process.kill()
                    self.process.wait(timeout=15)
            raise

    def Request(self, method, parameters):
        assert json.loads(self.session_path.read_text(encoding='utf-8-sig')) == self.session, 'Task session changed'
        request = dict(jsonrpc='2.0', id=len(self.records) + 1, method=method, params=parameters)
        record = dict(request=request, started_monotonic=time.monotonic())
        self.records.append(record)
        SaveJson(self.output / 'mcp.json', self.records)
        try:
            self.process.stdin.write(json.dumps(request, ensure_ascii=False) + '\n')
            self.process.stdin.flush()
            while True:
                line = self.lines.get(timeout=60)
                assert line is not None, ('MCP stdout closed', self.process.poll())
                response = json.loads(line)
                if 'id' not in response:
                    record.setdefault('notifications', []).append(response)
                    continue
                assert response.get('id') == request['id'] and 'error' not in response, response
                record['response'] = response
                return response['result']
        finally:
            record['finished_monotonic'] = time.monotonic()
            SaveJson(self.output / 'mcp.json', self.records)

    def Call(self, method, arguments=None, expect_success=True):
        result = self.Request('tools/call', dict(name=method, arguments=arguments or {}))
        texts = [item['text'] for item in result.get('content', []) if item.get('type') == 'text']
        assert len(texts) == 1, result
        if expect_success:
            assert result.get('isError') is False, (method, result)
            return json.loads(texts[0])
        assert result.get('isError') is True, (method, result)
        return dict(code=texts[0].split(':', 1)[0], message=texts[0], mcp=result)

    def Close(self):
        if self.process.poll() is None:
            self.process.stdin.close()
            try:
                self.process.wait(timeout=15)
            except subprocess.TimeoutExpired:
                self.process.kill()  # Only this exact driver's sidecar PID.
                self.process.wait(timeout=15)
                raise
        self.reader.join(timeout=2)
        self.stderr.close()
        assert self.process.returncode == 0, self.process.returncode


def Inspect(client, identity):
    return client.Call('ui.inspect_asset', dict(asset_guid=identity['asset_guid']))


def Save(client, identity):
    current = Inspect(client, identity)
    return client.Call('asset.save', dict(asset_guid=identity['asset_guid'], expected_revision=current['revision']))


def Patch(client, identity, operations):
    current = Inspect(client, identity)
    result = client.Call('ui.patch', dict(asset_guid=identity['asset_guid'], expected_revision=current['revision'], operations=operations))
    Save(client, identity)  # Published authored edits must be saved before the next revision-checked transaction.
    return result


def CreateWidget(client, prefix, name, root, size=(1280, 720)):
    NormalizeChildReferences(root)
    uri = f'project://UI/{prefix}/{name}.alasset'
    body = dict(_design_size=list(size), _root=root)
    result = client.Call('asset.create', dict(kind='widget', asset_path=uri, widget=body))
    return dict(asset_guid=result['asset_guid'], asset_path=uri, name=name, initial_body=body)


def CreateFixture(client, prefix, output, report, texture_uri=None):
    schema = {item['type'].split('::')[-1]: item for item in client.Call('ui.describe')['controls']}
    assert {'Slider', 'CheckBox', 'VerticalBox'} <= schema.keys(), 'M3 public authoring controls are unavailable'
    if texture_uri:
        texture = client.Call('asset.inspect', dict(asset_path=texture_uri))
    else:
        textures = client.Call('asset.query', dict(type='Ailu.Render.Texture2D', path_prefix='project://', limit=128))['items']
        if not textures:
            textures = client.Call('asset.query', dict(type='Ailu.Render.Texture2D', path_prefix='engine://', limit=128))['items']
        assert textures, 'Supply --texture-uri naming an existing runtime texture; the fixture never generates artwork'
        texture = client.Call('asset.inspect', dict(asset_guid=textures[0]['asset_guid']))
    assert texture['type'].endswith('Texture2D') and texture['path'].startswith(('project://', 'engine://')), texture
    report['texture'] = texture
    row = Node(schema, 'Button', 'RowAction')
    row['_children'][0]['_text'] = 'Reusable inventory card'
    row['_style_override']['_override_mask'] |= 1 | 2
    row['_style_override']['_normal']['_background']['_tint'] = [0.12, 0.32, 0.5, 1.0]
    row['_style_override']['_normal']['_background']['_type'] = 'kTexture'
    row['_style_override']['_normal']['_background']['_texture_guid'] = texture['asset_guid']
    row['_style_override']['_hovered']['_background']['_tint'] = [0.2, 0.5, 0.7, 1.0]
    template = CreateWidget(client, prefix, 'InventoryRow', row, (300, 30))
    root = Node(schema, 'Canvas', 'UsabilityRoot')
    root['_style_override']['_override_mask'] |= 1
    root['_style_override']['_background']['_tint'] = [0.055, 0.075, 0.11, 1.0]
    label = Node(schema, 'Text', 'HealthLabel', 'Canvas', (350, 40), (1600, 20))  # Controlled layout fault.
    label['_text'] = 'Health'
    progress = Node(schema, 'ProgressBar', 'Health', 'Canvas', (350, 24), (24, 68))
    progress['_value'] = 0.75
    inventory = Node(schema, 'VerticalBox', 'Inventory', 'Canvas', (350, 330), (24, 170))
    slider = Node(schema, 'Slider', 'Volume', 'Canvas', (260, 30), (420, 180))
    checkbox = Node(schema, 'CheckBox', 'Music', 'Canvas', (260, 30), (420, 222))
    animated = Node(schema, 'Text', 'AnimatedStatus', 'Canvas', (350, 40), (420, 275))
    animated['_text'] = 'Real UI presentation'
    icon = Node(schema, 'Image', 'Icon', 'Canvas', (64, 64), (730, 24))
    icon['_texture_guid'] = texture['asset_guid']
    buttons = []
    for index, name in enumerate(('UpdateInventory', 'PauseButton', 'AnimateButton', 'SampleAnimation', 'CancelAnimation')):
        button = Node(schema, 'Button', name, 'Canvas', (230, 36), (850, 190 + index * 48))
        button['_children'][0]['_text'] = name
        buttons.append(button)
    buttons[0]['_style_override']['_override_mask'] |= 1
    buttons[0]['_style_override']['_normal']['_opacity'] = 0.8
    root['_children'] = [label, progress, inventory, slider, checkbox, animated, icon] + buttons
    hud = CreateWidget(client, prefix, 'MainHUD', root)
    popup_root = Node(schema, 'Canvas', 'PauseRoot')
    resume = Node(schema, 'Button', 'ResumeButton', 'Canvas', (300, 70), (480, 300))
    resume['_children'][0]['_text'] = 'Resume gameplay'
    popup_root['_children'] = [resume]
    popup = CreateWidget(client, prefix, 'PauseMenu', popup_root)
    report['assets'] = dict(template=template, hud=hud, popup=popup)
    SaveJson(output / 'report.json', report)
    source_before = Inspect(client, template)
    profile_before = client.Call('build.profile_roots.get', dict(profile='windows_development'))
    required_roots = [template['asset_path'], popup['asset_path']]
    try:
        profile_set = client.Call('build.profile_roots.set', dict(profile='windows_development',
                                  assets=list(dict.fromkeys(profile_before['assets'] + required_roots))))
        assert set(required_roots) <= set(profile_set['assets'])
        report['cook_roots'] = dict(profile='windows_development', required_assets=required_roots,
                                   applied=profile_set, original=profile_before, restored=False)
    finally:
        restored = client.Call('build.profile_roots.set', dict(profile='windows_development', assets=profile_before['assets']))
        assert restored['assets'] == profile_before['assets']
        report.setdefault('cook_roots', {})['restored'] = True
    source_style = client.Call('ui.inspect_style', dict(asset_guid=template['asset_guid'], element_guid=row['_guid']))
    local_before = client.Call('ui.inspect_style', dict(asset_guid=hud['asset_guid'], element_guid=buttons[0]['_guid']))
    style_args = dict(source_asset_guid=template['asset_guid'], source_revision=str(source_before['revision']),
                      source_element_guid=row['_guid'], asset_guid=hud['asset_guid'], element_guid=buttons[0]['_guid'])
    applied = client.Call('ui.apply_style', dict(**style_args, expected_revision=Inspect(client, hud)['revision']))
    local_after = client.Call('ui.inspect_style', dict(asset_guid=hud['asset_guid'], element_guid=buttons[0]['_guid']))
    assert local_before['style_override']['_normal'] == local_after['style_override']['_normal']
    assert local_after['style_override']['_hovered'] == source_style['style_override']['_hovered']
    Save(client, hud)
    noop = client.Call('ui.apply_style', dict(**style_args, expected_revision=Inspect(client, hud)['revision']))
    assert not noop['changed'] and not noop['committed'], noop
    copies = []
    for index in range(2):
        current = Inspect(client, hud)
        slot = copy.deepcopy(schema['Canvas']['child_slot'])
        slot['_size'], slot['_position'] = [260, 36], [420, 24 + index * 48]
        result = client.Call('ui.copy_template', dict(source_asset_guid=template['asset_guid'], source_revision=str(source_before['revision']),
                             source_element_guid=row['_guid'], asset_guid=hud['asset_guid'], expected_revision=current['revision'],
                             parent_guid=root['_guid'], index=len(current['widget']['_root']['_children']), slot=slot))
        assert result['mode'] == 'copy_baked' and result['changed']
        Save(client, hud)
        copies.append(result)
        copied_guid = next(item['copied_guid'] for item in result['guid_map'] if item['source_guid'] == row['_guid'])
        Patch(client, hud, [dict(op='rename', guid=copied_guid, value='CopiedCard' + str(index))])
    first, second = [{item['copied_guid'] for item in result['guid_map']} for result in copies]
    assert first.isdisjoint(second) and row['_guid'] not in first | second
    assert Inspect(client, template) == source_before, 'Source preset/template was mutated'
    failed_layout = client.Call('ui.validate_layout', dict(asset_guid=hud['asset_guid'], profiles=[dict(width=1280, height=720)]))
    assert failed_layout['valid'] is False, failed_layout
    diagnostics = failed_layout['profiles'][0]['layout']['diagnostics']
    assert any(item['severity'] == 'error' and item.get('element_guid') == label['_guid'] for item in diagnostics), diagnostics
    SaveJson(output / 'layout-defect-before.json', failed_layout)
    repaired_slot = copy.deepcopy(label['_slot_obj'])
    repaired_slot['_position'] = [24, 20]
    repair = Patch(client, hud, [dict(op='set_slot', guid=label['_guid'], slot=repaired_slot)])
    valid_layout = client.Call('ui.validate_layout', dict(asset_guid=hud['asset_guid'], profiles=[dict(width=1280, height=720)]))
    assert valid_layout['valid'] is True, valid_layout
    for identity in (template, hud, popup):
        Save(client, identity)
        identity['saved_body'] = Inspect(client, identity)['widget']
    report['authoring'] = dict(result='PASS', style_source=source_style, local_before=local_before, local_after=local_after,
                               style_apply=applied, repeated_style=noop, copies=copies, source_immutable=True,
                               layout_failure=failed_layout, layout_repair=repair, layout_after=valid_layout)
    return report['assets']


def LuaSource(assets, repaired, texture_uri):
    substitutions = dict(ROW=json.dumps(assets['template']['asset_path']), POPUP=json.dumps(assets['popup']['asset_path']),
                         HEALTH='0.75' if repaired else '0.10', VERSION='repaired' if repaired else 'defective', TEXTURE=json.dumps(texture_uri))
    source = r"""local Probe = {}
-- @property
Probe.row_template = Widget(@ROW@)
-- @property
Probe.pause_template = Widget(@POPUP@)
function Probe:emit_state(label)
    local t = self.animated:get_translation_offset()
    local s = self.animated:get_scale_multiplier()
    local payload = string.format('{"label":"%s","version":"@VERSION@","slider":%.6f,"checked":%s,"health":%.6f,' ..
        '"opacity":%.6f,"translate_x":%.6f,"scale_x":%.6f,"fade_playing":%s,"fade_state":"%s","blocking":%s}',
        label, self.hud:find_slider("Volume"):get_value(), tostring(self.hud:find_check_box("Music"):is_checked()),
        self.hud:find_progress_bar("Health"):get_value(), self.animated:get_opacity_multiplier(), t.x, s.x,
        tostring(self.fade ~= nil and self.fade:is_playing()), self.fade ~= nil and self.fade:state() or "none", tostring(self.pause:is_blocking()))
    gameplay.emit_event("S3M3State", payload)
end
function Probe:setup()
    self.hud = ui.get_scene_hud()
    assert(self.hud:is_valid())
    self.hud:find_text("HealthLabel"):set_text("HP binding @VERSION@")
    self.hud:find_progress_bar("Health"):set_value(@HEALTH@)
    assert(self.hud:find_slider("Volume"):set_value(0.35))
    assert(self.hud:find_check_box("Music"):set_checked(true))
    self.hud:find_element("Music"):set_enabled(false)
    self.animated = self.hud:find_element("AnimatedStatus")
    self.hud:find_image("Icon"):set_texture(@TEXTURE@)
    self.pause = ui.create_widget(self.pause_template)
    assert(self.pause:is_valid())
    self.pause:show(false)
    self.pause:set_blocking(false)
    self.pause:find_button("ResumeButton"):on_click(function()
        self.pause:show(false)
        self.pause:set_blocking(false)
        self:emit_state("resumed")
    end)
    self.pause:on_cancel(function()
        self.pause:show(false)
        self.pause:set_blocking(false)
        self:emit_state("cancelled_menu")
    end)
    self.list = self.hud:create_list("Inventory", self.row_template)
    assert(self.list:is_valid())
    self.keys = {}
    for i = 1, 10 do self.keys[i] = "item" .. i end
    assert(self.list:set_keys(self.keys))
    for _, key in ipairs(self.keys) do self.list:find_item(key):find_button("RowAction"):set_text(key) end
    self.kept = self.list:find_item("item1")
    self.removed = self.list:find_item("item10")
    self.kept:find_button("RowAction"):on_click(function()
        gameplay.emit_event("S3M3RowClick", "item1")
        self:update_inventory()
    end)
    self.update_inventory = function(self)
        local next_keys = {"item2", "item1", "item3", "item4", "item5", "item6", "item7", "item8", "item9", "item11"}
        assert(self.list:set_keys(next_keys))
        for _, key in ipairs(next_keys) do self.list:find_item(key):find_button("RowAction"):set_text(key) end
        assert(self.kept:is_valid() and not self.removed:is_valid())
        self.hud:find_slider("Volume"):set_value(0.65)
        self.hud:find_check_box("Music"):set_checked(false)
        self.hud:find_element("Music"):set_enabled(true)
        self:emit_state("list_diff")
    end
    self.hud:find_button("UpdateInventory"):on_click(function() self:update_inventory() end)
    self.hud:find_button("PauseButton"):on_click(function()
        self.pause:set_blocking(true)
        self.pause:show(true)
        assert(self.pause:focus("ResumeButton"))
        self:emit_state("pause_open")
    end)
    self.hud:find_button("AnimateButton"):on_click(function()
        self.animated:reset_presentation("fade")
        self.animated:reset_presentation("translate")
        self.animated:reset_presentation("scale")
        self.fade = self.animated:fade_to(0.25, 30.0, "linear")
        self.move = self.animated:translate_to(48.0, 0.0, 30.0, "linear")
        self.scale = self.animated:scale_to(1.4, 1.4, 30.0, "linear")
        self:emit_state("animation_start")
    end)
    self.hud:find_button("SampleAnimation"):on_click(function() self:emit_state("animation_sample") end)
    self.hud:find_button("CancelAnimation"):on_click(function()
        assert(self.fade:cancel() and self.move:cancel() and self.scale:cancel())
        self:emit_state("animation_cancel")
        self.animated:reset_presentation("fade")
        self.animated:reset_presentation("translate")
        self.animated:reset_presentation("scale")
    end)
    assert(self.hud:find_button("CopiedCard0"):is_valid() and self.hud:find_button("CopiedCard1"):is_valid())
    if @HEALTH@ == 0.75 then
        assert(self.hud:find_progress_bar("Health"):get_value() > 0.749)
        assert(self.hud:find_slider("Volume"):get_value() > 0.349 and self.hud:find_check_box("Music"):is_checked())
        assert(self.list:find_item("item10"):is_valid())
        print("M3_UI_PLAYER_READY items=10 typed_values=PASS copied_templates=PASS")
    end
    self:emit_state("ready")
end
function Probe:on_create() self:setup() end
function Probe:on_reload() self:setup() end
return Probe
"""
    for key, value in substitutions.items():
        source = source.replace('@' + key + '@', value)
    return source


def RuntimeSnapshot(client, hud, require_input=False):
    def Read():
        value = client.Call('gameplay.snapshot', dict(domains=['ui'], max_items=8, max_elements=1024, max_events=128))
        domain = value['domains']['ui']
        widgets = [item for item in domain['widgets'] if item['asset_guid'] == hud['asset_guid']]
        if not domain['available'] or domain['truncated'] or not widgets or not widgets[0]['layout']['layout_ready']:
            return None
        assert not value['status'].get('error_code'), value['status']
        assert not value['events_truncated'], 'Bounded workflow overflowed earliest-128 events'
        if require_input and not widgets[0]['layout']['interaction_enabled']:
            return None
        return value
    return Wait(Read, 'current native M3 UI layout', 45)


def Widget(snapshot, identity):
    return next(item for item in snapshot['domains']['ui']['widgets'] if item['asset_guid'] == identity['asset_guid'])


def Element(widget, name=None, guid=None, text=None):
    matches = [item for item in widget['layout']['elements'] if
               (name is None or item['name'] == name) and (guid is None or item['guid'] == guid) and
               (text is None or item.get('text') == text)]
    assert len(matches) == 1, (name, guid, text, matches)
    return matches[0]


def StateEvent(snapshot, label, version=None):
    for event in reversed(snapshot['events']):
        if event['type'] == 'S3M3State':
            payload = json.loads(event['payload'])
            if payload['label'] == label and (version is None or payload['version'] == version):
                return payload
    return None


def Click(client, hud, name, run_id):
    snapshot = RuntimeSnapshot(client, hud, True)
    widget = Widget(snapshot, hud)
    element = Element(widget, name=name)
    result = client.Call('ui.interact', dict(widget_handle=widget['handle'], element_guid=element['guid'], action='pointer_click',
                         expected_layout_revision=widget['layout']['layout_revision'], run_id=run_id,
                         run_instance=snapshot['status']['run_instance']))
    assert result['applied'] and result['clicked'], (name, result)
    return result


def KeyboardSubmit(client, hud, native, name, label, previous=False):
    """Actual window keys; never retries an applied event or bypasses the semantic interaction token guard."""
    focused = None
    for _ in range(4):
        snapshot = RuntimeSnapshot(client, hud, True)
        widget = Widget(snapshot, hud)
        target = Element(widget, name=name)
        if target['focused']:
            focused = snapshot
            break
        try:
            if previous:
                native.Key(0x10)
            native.Key(0x09)
            native.Key(0x09, up=True)
        finally:
            if previous:
                native.Key(0x10, up=True)
    assert focused is not None, ('Native navigation did not focus the expected target', name)
    expected = focused['status']
    sequence = max((int(item.get('sequence', 0)) for item in focused['events']), default=0)
    native.Key(0x0D)
    native.Key(0x0D, up=True)
    def Observed():
        snapshot = RuntimeSnapshot(client, hud, True)
        assert all(snapshot['status'][field] == expected[field] for field in ('run_id', 'run_instance', 'scene_guid', 'step_index'))
        for event in reversed(snapshot['events']):
            if int(event.get('sequence', 0)) <= sequence or event['type'] != 'S3M3State':
                continue
            payload = json.loads(event['payload'])
            if payload['label'] == label and payload['version'] == 'repaired':
                widget = Widget(snapshot, hud)
                event_assert = Checked(client, Assertion(snapshot, widget, 'ui_event_occurred', element_guid=target['guid'],
                                                        event_type='click', after_sequence=sequence))
                return dict(execution='physical window Tab/Shift+Tab and Enter via SendInput', target_guid=target['guid'],
                            focused_snapshot=focused, after_sequence=sequence, state_event=event, state=payload,
                            ui_click_assert=event_assert, snapshot=snapshot)
        return None
    return Wait(Observed, 'new actual native submit event for ' + name, 10)


def Checked(client, assertion, passed=True):
    result = client.Call('gameplay.assert', dict(assertions=[assertion]))
    assert result['passed'] is passed, result
    return result


def CaptureGame(client, hud, output, name='animation'):
    before = RuntimeSnapshot(client, hud)
    selected = Widget(before, hud)
    handle = selected['handle']
    expected_control = Element(selected, 'AnimatedStatus')
    # Keep the live output extent: this animation check does not repeat M2 resolution/scaler acceptance.
    requested = client.Call('gameplay.capture', dict(view_kind='game', widget_handles=[handle]))
    def Completed():
        status = client.Call('render.capture_view_status', dict(capture_id=requested['capture_id']))
        assert status['state'] not in ('failed', 'cancelled'), status
        return status if status['state'] == 'completed' else None
    completed = Wait(Completed, 'real game-animation capture', 60)
    assert completed['ui_metadata']['available'] and completed['files'], completed
    path = Path(completed['files'][0]).resolve()
    from PIL import Image, ImageStat
    with Image.open(path) as image:
        image.load()
        stats = ImageStat.Stat(image.convert('RGB'))
        assert max(stats.stddev) > 1.0, 'Real game capture is empty'
        x, y, width, height = expected_control['geometry']['pixel_rect']
        rect = (max(0, int(x) - 12), max(0, int(y) - 12),
                min(image.width, int(x + width) + 80), min(image.height, int(y + height) + 24))
        assert rect[2] > rect[0] and rect[3] > rect[1], rect
        roi = image.convert('RGB').crop(rect)
        roi_stats = ImageStat.Stat(roi)
        assert max(roi_stats.stddev) > 1.0, 'Animated control region contains no independently measurable foreground'
        numeric = dict(size=list(image.size), mean=stats.mean, stddev=stats.stddev, sha256=Fingerprint(path),
                       animated_region=dict(rect=rect, mean=roi_stats.mean, stddev=roi_stats.stddev,
                                            coordinate_source='pre-request native element pixel_rect plus bounded presentation margin'))
    archived = output / (name + '-native.png')
    assert not archived.exists()
    shutil.copy2(path, archived)
    assert Fingerprint(archived) == numeric['sha256']
    result = dict(capture=completed, archived_png=str(archived), pixels=numeric,
                  visual_acceptance='NOT_RUN; inspect immutable native PNG separately')
    SaveJson(output / (name + '-capture.json'), result)
    return result


def SceneMetadataRows(value, guid):
    rows = []
    if isinstance(value, dict):
        if guid in value:
            rows.append(value[guid])
        if any(isinstance(child, str) and child == guid and 'guid' in key.lower() for key, child in value.items()):
            rows.append(value)
        for child in value.values():
            rows.extend(SceneMetadataRows(child, guid))
    elif isinstance(value, list):
        for child in value:
            rows.extend(SceneMetadataRows(child, guid))
    return sorted({json.dumps(row, sort_keys=True, ensure_ascii=False) for row in rows})


def BackupMain(client, manifest, output, report):
    project = Path(manifest['project']).resolve()
    state = client.Call('editor.get_state')
    asset = client.Call('asset.inspect', dict(asset_guid=state['scene_guid']))
    assert asset['path'].startswith('project://') and asset['type'].endswith('Scene'), asset
    # A freshly reopened Editor has no prior scene writes; Asset's loaded edit/saved revision both begin at zero.
    assert asset['revision'] == 0, 'Refuse to persist a pre-existing modified Main asset'
    scene = (project / 'Assets' / asset['path'][len('project://'):]).resolve()
    assert scene.is_relative_to(project / 'Assets') and scene.is_file(), scene
    files = [scene] + [path for path in scene.parent.glob(scene.name + '.*') if path.is_file()]
    databases = sorted(project.rglob('AssetDatabase.json'))
    directory = output / 'main-original'
    directory.mkdir()
    records = []
    for index, path in enumerate(dict.fromkeys(files + databases)):
        backup = directory / (str(index) + '-' + path.name)
        shutil.copy2(path, backup)
        records.append(dict(path=str(path), relative_path=path.relative_to(project).as_posix(), backup=str(backup), sha256=Fingerprint(path),
                            role='scene' if path == scene else 'asset_database' if path in databases else 'scene_sidecar'))
    original_rows = {str(path): SceneMetadataRows(json.loads(path.read_text(encoding='utf-8-sig')), asset['asset_guid']) for path in databases}
    result = dict(scene_uri=asset['path'], scene_guid=asset['asset_guid'], original_state=state, original_asset=asset,
                  original_dirty=False, dirty_basis='fresh Editor process, loaded asset edit revision 0, no scene mutations before backup',
                  files=records, original_metadata_rows=original_rows, restored=False)
    report['main_backup'] = result
    SaveJson(directory / 'metadata.json', result)
    SaveJson(output / 'report.json', report)
    return result


def SaveCookFixture(client, manifest, output, report):
    backup = report['main_backup']
    client.Call('scene.save')
    directory = output / 'saved-fixture-blobs'
    directory.mkdir()
    records = []
    for index, original in enumerate(backup['files']):
        path = Path(original['path'])
        assert path.is_file(), path
        saved = directory / (str(index) + '-' + path.name)
        shutil.copy2(path, saved)
        records.append(dict(relative_path=original['relative_path'], saved_blob=str(saved), sha256=Fingerprint(saved), role=original['role']))
    scene_record = next(item for item in records if item['role'] == 'scene')
    document = json.loads(Path(scene_record['saved_blob']).read_text(encoding='utf-8-sig'))
    assert document['_header']['_guid'] == backup['scene_guid'], document['_header']
    runtime, hud = report['runtime'], report['assets']['hud']
    assert document['_game_ui_asset_guid'] == hud['asset_guid'], 'scene.save did not persist the actual fixture HUD'
    entities = {item['_entity_guid']: item for item in document['_entities']}
    camera = entities[runtime['camera_guid']]
    assert camera['_tag_component']['_tag'] == 'MainCamera' and isinstance(camera['_camera_component'], dict), camera
    assert 'CCamera' not in camera['_disabled_components'] and camera['_hierarchy_component']['_enabled'], camera
    actor = entities[runtime['actor_guid']]
    assert actor['_script_component']['_script_asset'] == runtime['script']['asset_guid'], actor
    assert 'ScriptComponent' not in actor['_disabled_components'] and actor['_hierarchy_component']['_enabled'], actor
    saved_bindings = dict(hud_guid=document['_game_ui_asset_guid'], camera_guid=camera['_entity_guid'],
                          actor_guid=actor['_entity_guid'], script_guid=actor['_script_component']['_script_asset'])
    report['startup_scene'] = dict(asset_path=backup['scene_uri'], asset_guid=backup['scene_guid'])
    report['fixture_save'] = dict(method='real MCP tools/call scene.save', files=records, scene_guid=backup['scene_guid'],
                                 main_fixture_sha256=scene_record['sha256'], main_original_sha256=backup['files'][0]['sha256'],
                                 saved_bindings=saved_bindings)
    report['build_profile'] = 'windows_development'
    required = []
    for role, key in (('hud', 'hud'), ('row', 'template'), ('menu', 'popup')):
        identity = report['assets'][key]
        inspected = Inspect(client, identity)
        assert not inspected['dirty'] and inspected['widget'] == identity['saved_body'], 'Runtime values mutated an authored template'
        required.append(dict(role=role, asset_guid=identity['asset_guid'], asset_path=identity['asset_path'], saved_revision=inspected['revision']))
    script = client.Call('asset.inspect', dict(asset_guid=report['runtime']['script']['asset_guid']))
    required.append(dict(role='script', asset_guid=script['asset_guid'], asset_path=script['path'], saved_revision=script['revision']))
    texture = report['texture']
    required.append(dict(role='texture', asset_guid=texture['asset_guid'], asset_path=texture['path'], saved_revision=texture['revision']))
    report['required_assets'] = required
    SaveJson(output / 'report.json', report)


def VerifyMainRestored(client, output, report):
    backup = report['main_backup']
    client.Call('scene.save')
    actual = client.Call('asset.inspect', dict(asset_guid=backup['scene_guid']))
    assert actual['path'] == backup['scene_uri'] and actual['asset_guid'] == backup['scene_guid'], actual
    checks = []
    for record in backup['files']:
        path = Path(record['path'])
        if record['role'] == 'asset_database':
            rows = SceneMetadataRows(json.loads(path.read_text(encoding='utf-8-sig')), backup['scene_guid'])
            assert rows == backup['original_metadata_rows'][str(path)], (path, rows)
            checks.append(dict(path=str(path), scene_metadata_rows_match=True))
        else:
            assert Fingerprint(path) == record['sha256'], ('Main native Undo/save did not exactly restore bytes', path)
            checks.append(dict(path=str(path), original_sha256=record['sha256'], restored_sha256=Fingerprint(path)))
    backup['restored'], backup['checks'] = True, checks
    SaveJson(output / 'report.json', report)


def MakeCookSource(manifest, output, report):
    assert report['main_backup']['restored'] and report['phases']['reopen-runtime']['exit_code'] == 0
    project, destination = Path(manifest['project']).resolve(), output / 'cook-source'
    # The Editor is stopped before project copying. Overlay only exact bytes written earlier by its public scene.save.
    shutil.copytree(project, destination, ignore=shutil.ignore_patterns('editor_session.json'))
    for item in report['fixture_save']['files']:
        source, target = Path(item['saved_blob']), destination / item['relative_path']
        assert Fingerprint(source) == item['sha256'] and target.resolve().is_relative_to(destination.resolve())
        shutil.copy2(source, target)
        assert Fingerprint(target) == item['sha256']
    project_file = destination / 'Peripheral.ailuproject'
    assert project_file.is_file(), project_file
    report['cook_source_project'] = str(project_file.resolve())
    report['cook_source_provenance'] = dict(result='PASS', source_project=manifest['project'],
        operation='normal Editor exit; copy project; overlay exact public scene.save fixture blobs and metadata; no semantic almap rewrite',
        fixture_scene_guid=report['startup_scene']['asset_guid'], original_main_restored=True,
        fixture_scene_sha256=report['fixture_save']['main_fixture_sha256'])
    SaveJson(output / 'report.json', report)


def Runtime(client, manifest, process, assets, output, report):
    hud, popup = assets['hud'], assets['popup']
    scene_guid = client.Call('editor.get_state')['scene_guid']
    prefix, undo_count, started = 'S3M3' + uuid.uuid4().hex[:10], 0, False
    native = None
    fixture = report.setdefault('runtime', dict(result='FAIL'))
    BackupMain(client, manifest, output, report)
    try:
        client.Call('scene.create_entity', dict(name=prefix + 'Camera'))
        undo_count += 1
        cameras = client.Call('scene.query_entities', dict(name=prefix + 'Camera', name_match='exact', limit=2))['items']
        assert len(cameras) == 1, cameras
        camera_guid = cameras[0]['entity_guid']
        client.Call('scene.add_component', dict(entity_guid=camera_guid, component_type='Ailu.ECS.CCamera'))
        undo_count += 1
        client.Call('scene.set_property', dict(target=dict(kind='component', scene_guid=scene_guid, entity_guid=camera_guid,
                             component_type='Ailu.ECS.TagComponent'), property_path='_tag', value='MainCamera'))
        undo_count += 1
        state = client.Call('editor.get_state')
        assigned = client.Call('scene.set_hud', dict(scene_guid=scene_guid, expected_scene_revision=state['scene_edit_revision'],
                               widget_asset_guid=hud['asset_guid']))
        undo_count += int(assigned['changed'])
        script_uri = f'project://Scripts/{prefix}.alasset'
        texture_uri = report['texture']['path']
        defective, repaired = LuaSource(assets, False, texture_uri), LuaSource(assets, True, texture_uri)
        (output / 'fixture-defective.lua').write_text(defective, encoding='utf-8')
        (output / 'fixture-repaired.lua').write_text(repaired, encoding='utf-8')
        script = client.Call('asset.create', dict(kind='script', asset_path=script_uri, source=defective))
        recipe = dict(id=prefix, version=1, asset_refs=[dict(id='controller', path=script_uri)],
                      entities=[dict(id='actor', name=prefix + 'Actor', components={'Ailu.ECS.ScriptComponent': {'_script_asset': '$controller'}})])
        recipe_result = client.Call('game.recipe.apply', dict(recipe=recipe))
        assert recipe_result['valid'], recipe_result
        undo_count += 1
        actors = client.Call('scene.query_entities', dict(name=prefix + 'Actor', name_match='exact', limit=2))['items']
        assert len(actors) == 1, actors
        actor_guid = actors[0]['entity_guid']
        client.Call('gameplay.start', dict(scene_guid=scene_guid, run_id=prefix, observe_domains=['ui']))
        started = True
        client.Call('editor.activate_panel', dict(type_name='Ailu::Editor::GameView'))
        native = NativeInput(process.pid, report)
        native.Foreground()
        mapped = RuntimeSnapshot(client, hud)
        host = Widget(mapped, hud)['layout']['host_window_rect']
        assert host and host[2] > 0 and host[3] > 0, mapped
        native.Click([host[0] + host[2] - 4, host[1] + host[3] - 4, 2, 2])
        client.Call('gameplay.step', dict(steps=1))
        def Ready():
            snapshot = RuntimeSnapshot(client, hud, True)
            return snapshot if StateEvent(snapshot, 'ready', 'defective') else None
        before = Wait(Ready, 'real typed Widget/list Lua on_create', 45)
        widget = Widget(before, hud)
        rows = [item for item in widget['layout']['elements'] if item['role'] == 'button' and item['name'] == 'RowAction']
        assert len(rows) == 10 and {item['text'] for item in rows} == {'item' + str(i) for i in range(1, 11)}, rows
        assert len({item['guid'] for item in rows}) == 10
        bad_assertion = Assertion(before, widget, 'ui_value_near', element_guid=Element(widget, 'Health')['guid'],
                                  value=0.75, tolerance=0.001, units='normalized')
        failure = Checked(client, bad_assertion, False)
        SaveJson(output / 'binding-defect-before.json', dict(assertion=bad_assertion, result=failure, snapshot=before))
        same_run, old_step = before['status']['run_id'], before['status']['step_index']
        prior_rows = {item['guid'] for item in rows}
        prior_hud, prior_popup = widget['handle'], Widget(before, popup)['handle']
        fixed = client.Call('asset.write_script', dict(asset_guid=script['asset_guid'], source=repaired,
                            expected_hash=script['content_hash'], validate=True))
        client.Call('gameplay.step', dict(steps=1))  # Real ScriptSystem source-change teardown/rebuild at ordinary owner update.
        def Reloaded():
            snapshot = RuntimeSnapshot(client, hud, True)
            return snapshot if StateEvent(snapshot, 'ready', 'repaired') else None
        after = Wait(Reloaded, 'real ScriptSystem hot reload/on_reload callback', 45)
        assert after['status']['run_id'] == same_run and after['status']['step_index'] > old_step
        widget = Widget(after, hud)
        binding_pass = Checked(client, Assertion(after, widget, 'ui_value_near', element_guid=Element(widget, 'Health')['guid'],
                                                value=0.75, tolerance=0.001, units='normalized'))
        assert len([item for item in after['domains']['ui']['widgets'] if item['asset_guid'] == popup['asset_guid']]) == 1, 'Reload leaked popup'
        reloaded_rows = [item for item in widget['layout']['elements'] if item['role'] == 'button' and item['name'] == 'RowAction']
        assert len(reloaded_rows) == 10 and prior_rows.isdisjoint(item['guid'] for item in reloaded_rows), 'Reload retained old list rows'
        assert widget['handle'] == prior_hud and Widget(after, popup)['handle'] != prior_popup, 'Borrowed HUD/owned popup lifetime mismatch'
        typed = StateEvent(after, 'ready', 'repaired')
        slider, checkbox = Element(widget, 'Volume'), Element(widget, 'Music')
        assert abs(typed['slider'] - 0.35) < 0.001 and typed['checked'] is True
        assert abs(slider['value'] - typed['slider']) < 0.001 and slider['value_units'] == 'control_range'
        assert checkbox['checked'] is True and checkbox['enabled'] is False
        row_before = {item['text']: item for item in widget['layout']['elements'] if item['role'] == 'button' and item['name'] == 'RowAction'}
        focus = client.Call('ui.interact', dict(widget_handle=widget['handle'], element_guid=row_before['item1']['guid'], action='focus',
                            expected_layout_revision=widget['layout']['layout_revision'], run_id=prefix,
                            run_instance=after['status']['run_instance']))
        assert focus['applied'], focus
        native.Key(0x09)
        native.Key(0x09, up=True)
        navigated = RuntimeSnapshot(client, hud)
        assert any(item['focused'] and item['guid'] != row_before['item1']['guid'] for item in Widget(navigated, hud)['layout']['elements'])
        # A real routed click focuses item1 before its callback diffs the list. Its GUID and focus must survive reorder.
        widget = Widget(navigated, hud)
        row_click = client.Call('ui.interact', dict(widget_handle=widget['handle'], element_guid=row_before['item1']['guid'],
                               action='pointer_click', expected_layout_revision=widget['layout']['layout_revision'], run_id=prefix,
                               run_instance=navigated['status']['run_instance']))
        assert row_click['applied'] and row_click['clicked'], row_click
        diff_snapshot = RuntimeSnapshot(client, hud)
        widget = Widget(diff_snapshot, hud)
        diff_state = StateEvent(diff_snapshot, 'list_diff', 'repaired')
        assert diff_state and abs(diff_state['slider'] - 0.65) < 0.001 and diff_state['checked'] is False
        rows_after = {item['text']: item for item in widget['layout']['elements'] if item['role'] == 'button' and item['name'] == 'RowAction'}
        assert set(rows_after) == {'item' + str(i) for i in range(1, 10)} | {'item11'}
        assert all(rows_after[key]['guid'] == row_before[key]['guid'] for key in rows_after.keys() & row_before.keys())
        assert rows_after['item1']['focused'], rows_after['item1']
        assert Element(widget, 'Music')['enabled'] is True and Element(widget, 'Music')['checked'] is False
        assert abs(Element(widget, 'Volume')['value'] - 0.65) < 0.001
        assert any(item['type'] == 'S3M3RowClick' and item['payload'] == 'item1' for item in diff_snapshot['events'])
        update_click = Click(client, hud, 'UpdateInventory', prefix)  # Same keys/data exercise the unchanged-item path.
        pause_click = Click(client, hud, 'PauseButton', prefix)
        def PopupReady():
            value = RuntimeSnapshot(client, hud)
            popup_widget = Widget(value, popup)
            return value if popup_widget['visible'] and popup_widget['layout']['layout_ready'] else None
        pause_snapshot = Wait(PopupReady, 'actual popup layout', 30)
        pause_widget = Widget(pause_snapshot, popup)
        assert pause_widget['blocking']
        resume = Element(pause_widget, 'ResumeButton')
        resume_click = client.Call('ui.interact', dict(widget_handle=pause_widget['handle'], element_guid=resume['guid'], action='pointer_click',
                                  expected_layout_revision=pause_widget['layout']['layout_revision'], run_id=prefix,
                                  run_instance=pause_snapshot['status']['run_instance']))
        assert resume_click['applied'] and resume_click['clicked'], resume_click
        resumed = RuntimeSnapshot(client, hud)
        assert not Widget(resumed, popup)['visible'] and not Widget(resumed, popup)['blocking']
        # Widget keeps its own 400ms double-click history across a click in another widget. These are separate menu operations.
        cadence_start = time.monotonic()
        time.sleep(0.6)
        menu_click_spacing = time.monotonic() - cadence_start
        Click(client, hud, 'PauseButton', prefix)
        Wait(PopupReady, 'reopened native popup before keyboard cancel', 30)
        native.Key(0x1B)
        native.Key(0x1B, up=True)
        def MenuCancelled():
            value = RuntimeSnapshot(client, hud)
            return value if not Widget(value, popup)['visible'] and StateEvent(value, 'cancelled_menu', 'repaired') else None
        menu_cancelled = Wait(MenuCancelled, 'real desktop Escape/on_cancel route', 30)
        assert not Widget(menu_cancelled, popup)['blocking']
        animation_baseline = CaptureGame(client, hud, output, 'animation-baseline')
        animation_start = Click(client, hud, 'AnimateButton', prefix)
        client.Call('gameplay.pause')
        paused_step = client.Call('gameplay.status')['step_index']
        sample_input_a = KeyboardSubmit(client, hud, native, 'SampleAnimation', 'animation_sample')
        sample_a = sample_input_a['state']
        time.sleep(0.6)  # Natural real-time UI clock; no frame/run advancement RPC.
        sample_input_b = KeyboardSubmit(client, hud, native, 'SampleAnimation', 'animation_sample')
        sample_b = sample_input_b['state']
        assert client.Call('gameplay.status')['step_index'] == paused_step
        assert sample_a['fade_playing'] and sample_b['fade_playing']
        assert sample_b['opacity'] < sample_a['opacity'] and sample_b['translate_x'] > sample_a['translate_x']
        assert sample_b['scale_x'] > sample_a['scale_x'], (sample_a, sample_b)
        animation_capture = CaptureGame(client, hud, output)
        from PIL import Image, ImageChops, ImageStat
        with Image.open(animation_baseline['archived_png']) as baseline, Image.open(animation_capture['archived_png']) as active:
            assert baseline.size == active.size
            rect_a = animation_baseline['pixels']['animated_region']['rect']
            rect_b = animation_capture['pixels']['animated_region']['rect']
            # Sample the left glyph region only; exclude neighboring controls and their focus/hover transitions.
            roi = (min(rect_a[0], rect_b[0]), min(rect_a[1], rect_b[1]),
                   min(baseline.width, min(rect_a[0], rect_b[0]) + 160), max(rect_a[3], rect_b[3]))
            delta = ImageChops.difference(baseline.convert('RGB').crop(roi), active.convert('RGB').crop(roi))
            changed = sum(1 for value in delta.getdata() if max(value) > 2)
            mean = sum(ImageStat.Stat(delta).mean) / 3.0
            assert changed > 8 and mean > 0.01, ('Animation presentation did not change native foreground pixels', changed, mean)
            animation_pixels = dict(roi=roi, changed_pixels=changed, mean_absolute_rgb_delta=mean,
                                    baseline_sha256=animation_baseline['pixels']['sha256'], active_sha256=animation_capture['pixels']['sha256'])
        SaveJson(output / 'animation-pixel-delta.json', animation_pixels)
        # Capture may legitimately wait up to 60 seconds. Cancel a fresh real tween, independent of readback latency.
        capture_followup_start = KeyboardSubmit(client, hud, native, 'AnimateButton', 'animation_start', previous=True)
        followup_state = capture_followup_start['state']
        assert followup_state and followup_state['fade_playing'], followup_state
        cancelled = KeyboardSubmit(client, hud, native, 'CancelAnimation', 'animation_cancel')
        cancel_state = cancelled['state']
        assert cancel_state and not cancel_state['fade_playing'] and cancel_state['fade_state'] == 'inactive'
        restart_input = KeyboardSubmit(client, hud, native, 'AnimateButton', 'animation_start', previous=True)
        restart = restart_input['state']
        assert restart and restart['fade_playing']
        final_cancel = KeyboardSubmit(client, hud, native, 'CancelAnimation', 'animation_cancel')
        assert not final_cancel['state']['fade_playing'] and final_cancel['state']['fade_state'] == 'inactive'
        client.Call('gameplay.resume')
        fixture.update(result='PASS', camera_guid=camera_guid, actor_guid=actor_guid, script=script, recipe=recipe_result,
                       deliberate_binding_failure=failure, script_hot_reload=fixed, same_run_repaired=True, binding_pass=binding_pass,
                       reload_ownership=dict(borrowed_hud_preserved=True, owned_popup_replaced=True, prior_row_guids=sorted(prior_rows),
                                             fresh_row_guids=sorted(item['guid'] for item in reloaded_rows)),
                       typed_initial=typed, retained_row_guids={key: row_before[key]['guid'] for key in rows_after.keys() & row_before.keys()},
                       row_click=row_click, retained_focus=True, update_click=update_click, typed_after_diff=diff_state,
                       keyboard_navigation=navigated, pause_open=pause_click, pause_resume=resume_click,
                       pause_keyboard_cancel=menu_cancelled, menu_click_spacing_seconds=menu_click_spacing, animation_start=animation_start,
                       paused_clock_samples=[sample_a, sample_b], paused_step=paused_step, animation_capture=animation_capture,
                       animation_baseline=animation_baseline, animation_pixel_delta=animation_pixels,
                       animation_native_inputs=[sample_input_a, sample_input_b, capture_followup_start, cancelled, restart_input, final_cancel],
                       capture_followup_start=capture_followup_start, capture_followup_state=followup_state,
                       animation_cancel=cancelled, cancel_state=cancel_state, restart=restart)
        SaveJson(output / 'report.json', report)
    finally:
        cleanup_errors = []
        if started:
            try:
                client.Call('gameplay.stop')
            except Exception:
                cleanup_errors.append(traceback.format_exc())
        if fixture.get('result') == 'PASS' and not cleanup_errors:
            try:
                SaveCookFixture(client, manifest, output, report)
            except Exception:
                cleanup_errors.append(traceback.format_exc())
        if native:
            try:
                native.Restore()
            except Exception:
                cleanup_errors.append(traceback.format_exc())
        for _ in range(undo_count):
            try:
                client.Call('editor.undo')
            except Exception:
                cleanup_errors.append(traceback.format_exc())
                break
        try:
            VerifyMainRestored(client, output, report)
            remaining = client.Call('scene.query_entities', dict(name=prefix + 'Actor', name_match='exact', limit=2))
            assert not remaining['items'], remaining
        except Exception:
            cleanup_errors.append(traceback.format_exc())
        fixture['scene_commands_restored'] = not cleanup_errors
        if cleanup_errors:
            fixture.update(result='FAIL', restoration_errors=cleanup_errors)
        SaveJson(output / 'report.json', report)
        assert not cleanup_errors, cleanup_errors


def Phase(manifest, output, report, label, work):
    directory = output / label
    directory.mkdir()
    runtime, project = Path(manifest['runtime']), Path(manifest['project'])
    editor = Path(manifest['binaries']) / 'out/editor/bin/x64/debug/Editor.exe'
    session_path = project / '.ailu/editor_session.json'
    assert not session_path.exists(), 'Refuse to overwrite a session record'
    process = client = session = None
    entry = dict(result='FAIL', calls='real MCP stdio tools/call only')
    report.setdefault('phases', {})[label] = entry
    try:
        with (directory / 'editor.stdout.txt').open('wb') as stdout, (directory / 'editor.stderr.txt').open('wb') as stderr:
            startup = subprocess.STARTUPINFO()
            startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startup.wShowWindow = 0
            process = subprocess.Popen([str(editor), str(project / 'Peripheral.ailuproject'), '--editor-user-dir', str(runtime),
                                        '--dock-layout', str(runtime / 'dock_layout.json'), '--automation-grant=all'],
                                       cwd=runtime, stdout=stdout, stderr=stderr, startupinfo=startup)
            def Session():
                assert process.poll() is None, ('Owned Editor startup exited', process.returncode)
                return json.loads(session_path.read_text(encoding='utf-8-sig')) if session_path.exists() else None
            session = Wait(Session, 'task-owned Editor session', 150)
            assert session['pid'] == process.pid and Path(session['project_path']).resolve() == project.resolve()
            SaveJson(directory / 'session.json', session)
            entry.update(pid=process.pid, session_id=session['session_id'], pipe_name=session['pipe_name'])
            client = McpClient(manifest, session, directory)
            SaveJson(directory / 'methods.json', client.Call('automation.list_methods'))
            work(client, process)
            client.Close()
            client = None
            StopOwnedEditor(process)
            entry['result'] = 'PASS'
    except Exception:
        entry['error'] = traceback.format_exc()
        raise
    finally:
        if client:
            try:
                client.Close()
            except Exception:
                entry['mcp_close_error'] = traceback.format_exc()
        if process and process.poll() is None:
            try:
                StopOwnedEditor(process)
            except Exception:
                process.kill()  # Only the exact PID launched above, after ordinary close failed.
                process.wait(timeout=20)
                entry['forced_exit'] = True
                entry['result'] = 'FAIL'
        if process:
            entry['exit_code'] = process.returncode
            log = runtime / 'FileAppender_log.txt'
            if log.is_file():
                archived_log = directory / 'FileAppender_log.txt'
                shutil.copy2(log, archived_log)
                entry['engine_log'] = dict(path=str(archived_log), sha256=Fingerprint(archived_log))
        if session_path.exists() and session and process and process.returncode == 0:
            actual = json.loads(session_path.read_text(encoding='utf-8-sig'))
            assert all(actual[key] == session[key] for key in ('pid', 'session_id', 'pipe_name', 'project_path'))
            SaveJson(directory / 'completed-session.json', actual)
            session_path.unlink()
        SaveJson(output / 'report.json', report)


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--texture-uri', help='Existing registered texture URI; default selects one from the live asset catalog')
    parser.add_argument('--reuse-authoring-report', type=Path, help='Reuse an actual passed unaffected authoring phase; runtime always runs afresh')
    args = parser.parse_args()
    manifest = json.loads(args.manifest.read_text(encoding='utf-8-sig'))
    assert manifest['task'] == 'native-ui'
    output, artifact_root = args.output.resolve(), Path(manifest['tests']).resolve()
    assert output.is_relative_to(artifact_root) and not output.exists()
    assert Path(os.environ['TEMP']).resolve() == (artifact_root / 'temp').resolve(), 'Use task Desktop wrapper/resource locks'
    editor = Path(manifest['binaries']) / 'out/editor/bin/x64/debug/Editor.exe'
    dll = Path(manifest['binaries']) / 'mcp/AiluMcpServer.dll'
    assert editor.is_file() and dll.is_file(), 'Build/PrepareMcp must be completed separately through the wrapper'
    output.mkdir(parents=True)
    runtime = Path(manifest['runtime'])
    profile_path = Path(manifest['project']) / 'Config/BuildProfiles.json'
    backups = {path: path.read_bytes() if path.exists() else None for path in
               (runtime / 'EditorConfig.json', runtime / 'EngineConfig.json', runtime / 'dock_layout.json', profile_path)}
    report = dict(result='FAIL', scope='S3 M3 public gameplay usability; approved_glue', visual_acceptance='NOT_RUN',
                  cook_player='NOT_RUN; parent-owned separate fixture', editor=str(editor), editor_sha256=Fingerprint(editor),
                  engine_dll_sha256=Fingerprint(editor.parent / 'Engine_d.dll'), mcp_dll_sha256=Fingerprint(dll), project=manifest['project'])
    try:
        if backups[profile_path] is None:
            template = Path(manifest['worktree']) / 'Engine/Res/ProjTemplate/empty/Config/BuildProfiles.json'
            assert template.is_file() and profile_path.resolve().is_relative_to(Path(manifest['project']).resolve())
            profile_path.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(template, profile_path)
            report['profile_fixture_setup'] = dict(source=str(template), sha256=Fingerprint(template), original_absent=True,
                                                   scope='official empty-project config only; removed during final restore')
        def Authoring(client, _):
            before, after = output / 'theme-before', output / 'theme-after'
            before.mkdir()
            after.mkdir()
            original_theme = client.Call('editor.theme', dict(snapshot_directory=str(before)))
            CreateFixture(client, 'S3M3' + uuid.uuid4().hex[:10], output, report, args.texture_uri)
            final_theme = client.Call('editor.theme', dict(snapshot_directory=str(after)))
            assert original_theme['preset'] == final_theme['preset']
            assert all((before / name).read_bytes() == (after / name).read_bytes() for name in ('UITheme.json', 'EditorStyle.json'))
            report['global_theme_unchanged'] = True
        if args.reuse_authoring_report:
            reused_path = args.reuse_authoring_report.resolve(strict=True)
            assert reused_path.is_relative_to(artifact_root)
            reused = json.loads(reused_path.read_text(encoding='utf-8-sig'))
            assert Path(reused['project']).resolve() == Path(manifest['project']).resolve()
            assert reused['authoring']['result'] == 'PASS' and reused['global_theme_unchanged']
            phase = reused['phases']['authoring']
            assert phase['result'] == 'PASS' and phase['exit_code'] == 0 and not phase.get('forced_exit', False)
            frozen_path = artifact_root / 'm2-runidentity-freeze-20261205-01/validation-context.json'
            frozen = json.loads(frozen_path.read_text(encoding='utf-8-sig'))['owned_sources']
            unchanged = ('Editor/Inc/Automation/AutomationUIService.h', 'Editor/Src/Automation/AutomationUIService.cpp',
                         'Engine/Inc/UI/WidgetEditing.h', 'Engine/Src/Assets/WidgetAsset.cpp', 'Engine/Src/Assets/WidgetAssetValidation.cpp')
            source_hashes = {}
            for name in unchanged:
                actual = Fingerprint(Path(manifest['worktree']) / name)
                assert actual == frozen[name], ('Authoring implementation changed; do not reuse its evidence', name)
                source_hashes[name] = actual
            for key in ('assets', 'authoring', 'global_theme_unchanged', 'texture', 'cook_roots'):
                report[key] = copy.deepcopy(reused[key])
            report.setdefault('phases', {})['authoring'] = copy.deepcopy(phase)
            report['phases']['authoring']['reused'] = True
            report['authoring_reuse'] = dict(report=str(reused_path), sha256=Fingerprint(reused_path), source_hashes=source_hashes,
                scope='prior actual MCP copy/style/layout-repair/theme/save phase only; current process reopens exact saved trees before fresh runtime')
            SaveJson(output / 'report.json', report)
        else:
            Phase(manifest, output, report, 'authoring', Authoring)
        def ReloadAndRuntime(client, process):
            for identity in report['assets'].values():
                reopened = Inspect(client, identity)
                assert reopened['widget'] == identity['saved_body'] and not reopened['dirty'], reopened
            report['saved_reload'] = 'PASS; new owned Editor process, normal handler/registry load'
            Runtime(client, manifest, process, report['assets'], output, report)
        Phase(manifest, output, report, 'reopen-runtime', ReloadAndRuntime)
        MakeCookSource(manifest, output, report)
        report['result'] = 'PASS'
    except Exception:
        report['error'] = traceback.format_exc()
        raise
    finally:
        # Phase always joins its exact owned Editor before returning/raising. Emergency restoration is byte-for-byte
        # from the pre-mutation backup, explicitly retained as FAIL evidence rather than a successful native Undo.
        main_backup = report.get('main_backup')
        if main_backup and not main_backup.get('restored'):
            emergency = []
            try:
                for record in main_backup['files']:
                    target, original = Path(record['path']), Path(record['backup'])
                    assert target.resolve().is_relative_to(Path(manifest['project']).resolve())
                    assert Fingerprint(original) == record['sha256']
                    shutil.copy2(original, target)
                    assert Fingerprint(target) == record['sha256']
                    emergency.append(dict(path=str(target), restored_sha256=Fingerprint(target)))
                main_backup['emergency_restored'] = emergency
                report['result'] = 'FAIL'
            except Exception:
                report['emergency_restore_error'] = traceback.format_exc()
                report['result'] = 'FAIL'
        for path, before in backups.items():
            if before is not None:
                path.write_bytes(before)
            elif path.exists():
                path.unlink()
            assert (path.read_bytes() if path.exists() else None) == before
        report['runtime_restored'] = True
        SaveJson(output / 'report.json', report)
    print(json.dumps(dict(result=report['result'], runtime_restored=report['runtime_restored'], output=str(output))))


if __name__ == '__main__':
    Main()
