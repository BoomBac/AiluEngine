"""M4 typed Lua declaration/Inspector acceptance in an already-running private-project Editor.

The parent owns Editor lifetime and native Desktop/GPU locks. Content changes use public APIs and real foreground SendInput.
Use --verify-report <first-run/result.json> after the parent restarts Editor to check saved identities/defaults/overrides.
Top-level error probes are deliberately never played. The parent reviews the Light/Dark captures independently.
"""
import argparse
from contextlib import contextmanager
import ctypes
from ctypes import wintypes
import json
from pathlib import Path
import sys
import time
import traceback
import uuid

sys.dont_write_bytecode = True
from WidgetAuthoringEditorAcceptance import AllElements, Capture, Fingerprint, NativeInput, RpcClient, SaveJson, WaitText


def Contains(outer, inner):
    x, y, width, height = inner
    left, top, viewport_width, viewport_height = outer
    return width > 0 and height > 0 and left <= x + width / 2 <= left + viewport_width and top <= y and y + height <= top + viewport_height


def FindName(rpc, name, popup_only=False):
    for _ in range(35):
        matches = [entry for entry in AllElements(rpc.Call('editor.chrome'), popup_only) if entry.get('name') == name]
        if matches:
            return matches[-1]
        time.sleep(0.1)
    raise AssertionError(f'Arranged native control unavailable: {name}')


def VisiblePopupText(rpc, native, text):
    for _ in range(12):
        geometry = rpc.Call('editor.chrome')
        candidates = [(widget, entry) for widget in geometry['widgets'] if widget['name'].startswith('PopupWidget')
                      for entry in widget['elements'] if entry.get('text') == text]
        for widget, entry in reversed(candidates):
            if Contains(widget['rect'], entry['rect']):
                return entry
        if candidates:
            widget, entry = candidates[-1]
            native.Wheel(widget['rect'], -240 if entry['rect'][1] > widget['rect'][1] else 240)
        else:
            time.sleep(0.15)
    raise AssertionError(f'Native popup entry not visible: {text}')


def InspectorControl(rpc, native, field):
    name = 'ScriptProperty:' + field
    for _ in range(12):
        geometry = rpc.Call('editor.chrome')
        panel = next((widget for widget in geometry['widgets'] if widget['name'] == 'ObjectDetail_content'), None)
        assert panel, 'Object Detail dock must be visible in the runner layout'
        entries = [entry for entry in panel['elements'] if entry.get('name') == name]
        if entries and Contains(panel['rect'], entries[-1]['rect']):
            return entries[-1]
        scrolls = [entry for entry in panel['elements'] if entry.get('name', '').startswith('ScrollView') and entry['rect'][3] > 60]
        viewport = max(scrolls, key=lambda entry: entry['rect'][2] * entry['rect'][3])['rect'] if scrolls else panel['rect']
        native.Wheel(viewport, 360 if entries and entries[-1]['rect'][1] < viewport[1] else -360)
    raise AssertionError(f'Typed Inspector property did not become visible: {field}')


def PickerReadback(rpc, native, field, identity):
    control = InspectorControl(rpc, native, field)
    geometry = rpc.Call('editor.chrome')
    expected = Path(identity['asset_path']).stem
    texts = [entry for entry in AllElements(geometry) if entry.get('text') and Contains(control['rect'], entry['rect'])]
    assert any(entry['text'] == expected for entry in texts), ('Typed picker display differs from its expected asset', field, expected, texts)
    return dict(field=field, expected=identity, control=control, text_elements=texts)


def PickAsset(rpc, native, field, identity):
    native.Click(InspectorControl(rpc, native, field)['rect'])
    search = FindName(rpc, 'ObjectAssetDropdownSearch', True)
    name = Path(identity['asset_path']).stem
    native.TypeText(search['rect'], name)
    assert FindName(rpc, 'ObjectAssetDropdownSearch', True).get('input_text') == name, 'Native picker search text did not arrive'
    native.Click(VisiblePopupText(rpc, native, name)['rect'])
    return PickerReadback(rpc, native, field, identity)


def SelectEntity(rpc, native, entity):
    search = FindName(rpc, 'WorldOutlineSearch')
    native.TypeText(search['rect'], entity['name'])
    for _ in range(35):
        geometry = rpc.Call('editor.chrome')
        outline = next((widget for widget in geometry['widgets'] if widget['name'] == 'WorldOutline_content'), None)
        matches = [] if outline is None else [entry for entry in outline['elements'] if entry.get('text') == entity['name']
                                               and Contains(outline['rect'], entry['rect'])]
        if matches:
            native.Click(matches[-1]['rect'])
            break
        time.sleep(0.1)
    else:
        raise AssertionError('WorldOutline did not show the private fixture entity: ' + entity['name'])
    selected = rpc.Call('editor.get_state')['selection']
    assert selected == [entity['entity_guid']], ('Native WorldOutline selection failed', entity, selected)
    return selected


def AssertRemovedManualUi(rpc, native, methods):
    assert not any(method['name'].startswith('asset.script_resources.') for method in methods), 'Obsolete manual declaration APIs remain registered'
    native.Click(WaitText(rpc, 'Menu')['rect'])
    native.Move(VisiblePopupText(rpc, native, 'Window')['rect'])
    time.sleep(0.25)
    geometry = rpc.Call('editor.chrome')
    popup_text = {entry.get('text') for entry in AllElements(geometry, True)}
    assert 'Build Profiles' in popup_text and 'Script Resources' not in popup_text, popup_text
    for _ in range(2):
        native.Key(0x1B)
        native.Key(0x1B, True)
    return dict(methods_removed=True, menu_removed=True, chrome=geometry)


def Source(fixtures, marker, changed=False):
    page = 'Widget()' if changed else 'Widget(' + json.dumps(fixtures['widget_a']['asset_path']) + ')'
    actions = 'InputAction()' if changed else 'InputAction(' + json.dumps(fixtures['input_a']['asset_guid']) + ')'
    default_page = fixtures['widget_b' if changed else 'widget_a']['asset_path']
    default_actions = fixtures['input_b' if changed else 'input_a']['asset_guid']
    return (f'error("must not execute during inspection {marker}")\nlocal script = {{}}\n'
            f'-- @property\nscript.page = {page}\n-- @property\nscript.actions = {actions}\n'
            f'-- @property\nscript.default_page = Widget({json.dumps(default_page)})\n'
            f'-- @property\nscript.default_actions = InputAction({json.dumps(default_actions)})\nreturn script\n').replace('\n', '\r\n')


def CreateFixtures(rpc, prefix):
    fixtures = {}
    for key, kind in (('widget_a', 'widget'), ('widget_b', 'widget'), ('input_a', 'input_action'), ('input_b', 'input_action')):
        name = prefix + ''.join(part.title() for part in key.split('_'))
        uri = f'project://M4Declarations/{name}.alasset'
        fields = dict(action_maps=[dict(name='Gameplay', actions=[])], contexts=[]) if kind == 'input_action' else {}
        created = rpc.Call('asset.create', dict(kind=kind, asset_path=uri, **fields))
        assert created['created'], created
        fixtures[key] = dict(asset_path=uri, asset_guid=created['asset_guid'])
    return fixtures


def CreateProbe(rpc, fixtures, prefix, preset):
    marker = prefix + preset + 'NoExecute'
    uri = f'project://M4Declarations/{prefix}{preset}Probe.alasset'
    created = rpc.Call('asset.create', dict(kind='script', asset_path=uri, source=Source(fixtures, marker)))
    assert created['created'], created
    script = dict(asset_path=uri, asset_guid=created['asset_guid'])
    name = prefix + preset + 'Probe'
    anchor_name = prefix + preset + 'Anchor'
    recipe = dict(id=prefix + preset, version=1, asset_refs=[dict(id='probe', path=uri)],
                  entities=[dict(id='probe', name=name, components={'Ailu.ECS.ScriptComponent': {'_script_asset': '$probe'}}),
                            dict(id='anchor', name=anchor_name, components={})])
    applied = rpc.Call('game.recipe.apply', dict(recipe=recipe))
    assert applied['valid'], applied

    def Query(entity_name):
        items = rpc.Call('scene.query_entities', dict(name=entity_name, name_match='exact', limit=2))['items']
        assert len(items) == 1, items
        return dict(name=entity_name, entity_guid=items[0]['entity_guid'])

    return dict(script=script, entity=Query(name), anchor=Query(anchor_name), marker=marker, recipe=applied)


def InspectComponent(rpc, probe):
    inspected = rpc.Call('scene.inspect_entity', dict(entity_guid=probe['entity']['entity_guid'], include_components=True,
                                                     components=[dict(type='Ailu.ECS.ScriptComponent', property_paths=['_script_asset'])]))
    component = next(entry for entry in inspected['components'] if entry['type'] == 'Ailu.ECS.ScriptComponent')
    assert component['properties']['_script_asset'] == probe['script']['asset_guid'], component
    return inspected


def ProjectFile(project, uri):
    assert uri.startswith('project://'), ('Private fixture must stay in the project asset mount', uri)
    path = project / 'Assets' / uri.removeprefix('project://')
    assert path.resolve().is_relative_to((project / 'Assets').resolve()), path
    return path


def SavedProperties(rpc, project, scene_identity, probe, expected):
    inspected = rpc.Call('asset.inspect', dict(asset_guid=scene_identity['asset_guid']))
    assert inspected['path'] == scene_identity['asset_path'], inspected
    document_path = ProjectFile(project, scene_identity['asset_path'])
    document = json.loads(document_path.read_text(encoding='utf-8-sig'))
    entity = next(entry for entry in document['_entities'] if entry['_entity_guid'] == probe['entity']['entity_guid'])
    component = entity['_script_component']
    assert component['_script_asset'] == probe['script']['asset_guid'], component
    properties = {entry['_name']: entry for entry in component['_properties'] if not entry.get('_is_orphan', False)}
    for field, (guid, override) in expected.items():
        assert properties[field]['_guid_value'] == guid and properties[field]['_is_override'] is override, (field, properties[field], guid, override)
    return dict(owner='Scene instance', document_path=str(document_path), sha256=Fingerprint(document_path), properties=properties)


def ProbeLogs(rpc, marker):
    observation = rpc.Call('editor.observe', dict(max_entities=1, max_logs=50))
    assert not any(marker in entry['message'] for entry in observation['logs']), ('Inspection executed the top-level error probe', observation['logs'])
    return dict(log_revision=observation['log_revision'], recent_warning_errors=observation['logs'], probe_marker_absent=marker)


@contextmanager
def ReadHandleWithSharing(path, share_mode):
    kernel32 = ctypes.WinDLL('kernel32', use_last_error=True)
    kernel32.CreateFileW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p,
                                     wintypes.DWORD, wintypes.DWORD, wintypes.HANDLE]
    kernel32.CreateFileW.restype = wintypes.HANDLE
    kernel32.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel32.CloseHandle.restype = wintypes.BOOL
    handle = kernel32.CreateFileW(str(path), 0x80000000, share_mode, None, 3, 0x80, None)
    if handle == ctypes.c_void_p(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        yield
    finally:
        if not kernel32.CloseHandle(handle):
            raise ctypes.WinError(ctypes.get_last_error())


def SourceIoFailures(rpc, project, fixtures, theme_result):
    probe = theme_result['probe']
    identity = probe['script']
    document_path = ProjectFile(project, identity['asset_path'])
    source_path = Path(theme_result['source_changed']['source_path']).resolve()
    assert source_path.is_relative_to((project / 'Assets').resolve()), 'IO rejection probe must remain inside the private project'
    source_before, document_before = source_path.read_bytes(), document_path.read_bytes()
    assert b'\r\n' in source_before, 'Rollback fixture must detect accidental CRLF normalization'
    empty_source = rpc.Call('asset.write_script', dict(asset_guid=identity['asset_guid'], source='', validate=True))
    assert source_path.read_bytes() == b'', 'Common atomic source writer must support an empty script'
    assert not json.loads(document_path.read_text(encoding='utf-8-sig'))['_header'].get('_dependencies', []), 'Empty source retained stale edges'
    restored_source = rpc.Call('asset.write_script', dict(asset_guid=identity['asset_guid'], source=source_before.decode('utf-8'), validate=True))
    assert source_path.read_bytes() == source_before and document_path.read_bytes() == document_before, 'Public source restore changed bytes/identity'
    snapshot = rpc.Call('asset.inspect', dict(asset_guid=identity['asset_guid']))
    assert 'revision' in snapshot, 'asset.inspect must expose the real asset revision to verify failed-save rollback'
    attempted_source = Source(fixtures, probe['marker'], False)
    assert attempted_source.encode('utf-8') != source_before, 'IO rejection must attempt an actual source/declaration change'
    arguments = dict(asset_guid=identity['asset_guid'], source=attempted_source, validate=True)
    checks = []
    for name, target, sharing in (('source-read-denied', source_path, 0x2 | 0x4), ('document-replace-denied', document_path, 0x1)):
        before = rpc.Call('asset.inspect', dict(asset_guid=identity['asset_guid']))
        with ReadHandleWithSharing(target, sharing):
            if name == 'source-read-denied':
                try:
                    with source_path.open('rb') as input_file:
                        input_file.read(1)
                except OSError as error:
                    read_denied = dict(type=type(error).__name__, winerror=getattr(error, 'winerror', None))
                else:
                    raise AssertionError('Source handle did not deny new readers; IO rejection precondition is absent')
            else:
                read_denied = None
            rejected = rpc.Call('asset.write_script', arguments, expect_success=False)
        # Reading happens after CloseHandle so the sharing denial cannot hide data loss or a failed rollback.
        assert source_path.read_bytes() == source_before, ('Rejected edit failed to retain/restore source bytes', name, rejected)
        assert document_path.read_bytes() == document_before, ('Rejected edit changed Script document bytes', name, rejected)
        after = rpc.Call('asset.inspect', dict(asset_guid=identity['asset_guid']))
        assert after['revision'] == before['revision'] == snapshot['revision'], ('Rejected edit changed the asset revision', name, before, after)
        assert after['asset_guid'] == before['asset_guid'] == identity['asset_guid'] and after['path'] == before['path'] == identity['asset_path']
        checks.append(dict(name=name, target=str(target), access='GENERIC_READ', share_mode=sharing, read_denial=read_denied,
                           rejected=rejected, before=before, after=after, source_bytes_unchanged=True, document_bytes_unchanged=True))
    return dict(source_path=str(source_path), document_path=str(document_path), checks=checks,
                empty_source=empty_source, restored_source=restored_source,
                source_sha256=Fingerprint(source_path), document_sha256=Fingerprint(document_path))


def RunTheme(rpc, native, output, project, scene_identity, fixtures, prefix, preset):
    rpc.Call('editor.theme', dict(preset=preset))
    probe = CreateProbe(rpc, fixtures, prefix, preset)
    SelectEntity(rpc, native, probe['entity'])
    initial = {field: PickerReadback(rpc, native, field, fixtures[key]) for field, key in
               (('page', 'widget_a'), ('actions', 'input_a'), ('default_page', 'widget_a'), ('default_actions', 'input_a'))}
    inspected = InspectComponent(rpc, probe)
    script_identity = rpc.Call('asset.inspect', dict(asset_guid=probe['script']['asset_guid']))
    script_document = json.loads(ProjectFile(project, script_identity['path']).read_text(encoding='utf-8-sig'))
    header_guids = {entry['_guid'] for entry in script_document['_header'].get('_dependencies', [])}
    assert {fixtures['widget_a']['asset_guid'], fixtures['input_a']['asset_guid']} <= header_guids, script_document['_header']
    rpc.Call('scene.save')
    defaults = {field: (fixtures[key]['asset_guid'], False) for field, key in
                (('page', 'widget_a'), ('actions', 'input_a'), ('default_page', 'widget_a'), ('default_actions', 'input_a'))}
    initial_saved = SavedProperties(rpc, project, scene_identity, probe, defaults)
    initial_image = Capture(rpc, output, preset.lower() + '-typed-defaults')
    overrides = dict(page=PickAsset(rpc, native, 'page', fixtures['widget_b']),
                     actions=PickAsset(rpc, native, 'actions', fixtures['input_b']))
    rpc.Call('scene.save')
    override_expected = dict(defaults, page=(fixtures['widget_b']['asset_guid'], True), actions=(fixtures['input_b']['asset_guid'], True))
    override_saved = SavedProperties(rpc, project, scene_identity, probe, override_expected)
    changed = rpc.Call('asset.write_script', dict(asset_guid=probe['script']['asset_guid'], source=Source(fixtures, probe['marker'], True), validate=True))
    assert changed['asset_guid'] == probe['script']['asset_guid'], changed
    # Native reselection rebuilds Inspector from the changed declaration, without writing component values through RPC.
    SelectEntity(rpc, native, probe['anchor'])
    SelectEntity(rpc, native, probe['entity'])
    final = {field: PickerReadback(rpc, native, field, fixtures[key]) for field, key in
             (('page', 'widget_b'), ('actions', 'input_b'), ('default_page', 'widget_b'), ('default_actions', 'input_b'))}
    rpc.Call('scene.save')
    final_expected = dict(page=(fixtures['widget_b']['asset_guid'], True), actions=(fixtures['input_b']['asset_guid'], True),
                          default_page=(fixtures['widget_b']['asset_guid'], False), default_actions=(fixtures['input_b']['asset_guid'], False))
    final_saved = SavedProperties(rpc, project, scene_identity, probe, final_expected)
    final_image = Capture(rpc, output, preset.lower() + '-override-and-source-reload')
    chrome = rpc.Call('editor.chrome')
    return dict(probe=probe, initial=initial, component=inspected, script_owner_header=script_document['_header'], initial_saved=initial_saved,
                overrides=overrides, override_saved=override_saved, source_changed=changed, final=final, final_saved=final_saved,
                expected=final_expected, log_check=ProbeLogs(rpc, probe['marker']), chrome=chrome,
                screenshots=dict(defaults=initial_image, changed=final_image))


def VerifyReopened(rpc, native, output, project, previous):
    scene = previous['scene']
    rpc.Call('scene.open', dict(scene_path=scene['asset_path']))
    for identity in previous['fixtures'].values():
        inspected = rpc.Call('asset.inspect', dict(asset_guid=identity['asset_guid']))
        assert inspected['path'] == identity['asset_path'], (identity, inspected)
    result = {}
    for preset, original in previous['gui'].items():
        rpc.Call('editor.theme', dict(preset=preset))
        probe = original['probe']
        SelectEntity(rpc, native, probe['entity'])
        inspected = InspectComponent(rpc, probe)
        expected = {name: tuple(values) for name, values in original['expected'].items()}
        saved = SavedProperties(rpc, project, scene, probe, expected)
        readback = {field: PickerReadback(rpc, native, field, previous['fixtures'][key]) for field, key in
                    (('page', 'widget_b'), ('actions', 'input_b'), ('default_page', 'widget_b'), ('default_actions', 'input_b'))}
        result[preset] = dict(component=inspected, saved=saved, readback=readback, log_check=ProbeLogs(rpc, probe['marker']),
                              screenshot=Capture(rpc, output, preset.lower() + '-reopened-typed-properties'))
    return result


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--session', type=Path, required=True)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--prefix', default='M4Vars' + uuid.uuid4().hex[:8])
    parser.add_argument('--verify-report', type=Path)
    args = parser.parse_args()
    assert args.prefix.isalnum(), 'Prefix must be alphanumeric'
    project = args.project.resolve() if args.project.is_dir() else args.project.resolve().parent
    assert project.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()), 'This authoring driver requires a private artifact project'
    assert args.output.resolve().is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()), 'Evidence must stay under the task artifact root'
    args.output.mkdir(parents=True, exist_ok=False)
    session = json.loads(args.session.read_text(encoding='utf-8-sig'))
    assert Path(session['project_path']).resolve() == project, 'Session/project mismatch'
    rpc = RpcClient(session, args.output, allow_destructive=not bool(args.verify_report), caller='M4ScriptDeclarationsAcceptance')
    report = dict(status='FAIL', project=str(project), session=str(args.session.resolve()), pid=session['pid'], gui={},
                  scope='Typed Inspector defaults/overrides/source update/persistence only; top-level error probes are never played')
    profiles = project / 'Config/BuildProfiles.json'
    profiles_before = Fingerprint(profiles)
    native, original_theme, original_search = None, None, None
    try:
        methods = rpc.Call('automation.list_methods')['methods']
        required = {'asset.create', 'asset.inspect', 'asset.write_script', 'scene.save', 'scene.query_entities', 'scene.inspect_entity',
                    'scene.open', 'game.recipe.apply', 'editor.chrome', 'editor.get_state', 'editor.observe'}
        assert required <= {entry['name'] for entry in methods}, 'Required public declaration/scene APIs are unavailable'
        state = rpc.Call('editor.get_state')
        assert state['editor_mode'] == 'edit', ('An unrelated Play or Simulate session is active', state)
        original_theme = rpc.Call('editor.theme')
        native = NativeInput(session['pid'], report)
        native.Foreground()
        original_search = FindName(rpc, 'WorldOutlineSearch').get('input_text', '')
        report['obsolete_manual_ui'] = AssertRemovedManualUi(rpc, native, methods)
        if args.verify_report:
            previous = json.loads(args.verify_report.read_text(encoding='utf-8-sig'))
            assert Path(previous['project']).resolve() == project and previous['status'] == 'PASS', 'Invalid first-run report'
            report['reopened'] = VerifyReopened(rpc, native, args.output, project, previous)
            report['scene'], report['fixtures'] = previous['scene'], previous['fixtures']
            report['mode'] = 'Read-only content verification after parent-owned Editor restart'
        else:
            scene = rpc.Call('asset.inspect', dict(asset_guid=state['scene_guid']))
            report['scene'] = dict(asset_guid=scene['asset_guid'], asset_path=scene['path'])
            ProjectFile(project, scene['path'])
            fixtures = CreateFixtures(rpc, args.prefix)
            report['fixtures'] = fixtures
            for preset in ('Light', 'Dark'):
                report['gui'][preset] = RunTheme(rpc, native, args.output, project, report['scene'], fixtures, args.prefix, preset)
                if preset == 'Light':
                    report['source_io_failures'] = SourceIoFailures(rpc, project, fixtures, report['gui'][preset])
            report['mode'] = 'Actual RPC authoring and native WorldOutline/typed Inspector picker input'
        assert Fingerprint(profiles) == profiles_before, 'Inspector authoring changed unrelated BuildProfiles.json'
        report['profiles_unchanged'] = True
        report['visual_review'] = 'PENDING_PARENT_REVIEW'
        report['status'] = 'PASS'
    except Exception:
        report['failure'] = traceback.format_exc()
        raise
    finally:
        errors = []
        if native and original_search is not None:
            try:
                native.TypeText(FindName(rpc, 'WorldOutlineSearch')['rect'], original_search)
            except Exception as error:
                errors.append(repr(error))
        if original_theme:
            try:
                rpc.Call('editor.theme', dict(style_path=original_theme['style_path'], ui_path=original_theme['ui_path'], preset=original_theme['preset']))
            except Exception as error:
                errors.append(repr(error))
        if native:
            try:
                native.Restore()
            except Exception as error:
                errors.append(repr(error))
        if errors:
            report['status'], report['restore_errors'] = 'FAIL', errors
        SaveJson(args.output / 'result.json', report)
        if errors:
            raise RuntimeError(f'Native/theme restoration failed: {errors}')
    print(json.dumps(dict(status=report['status'], scene=report['scene'], visual_review=report['visual_review']), indent=2))


if __name__ == '__main__':
    Main()
