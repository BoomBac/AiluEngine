"""Isolated native Editor/Blender control-window acceptance using real mouse input and existing RPC/capture helpers."""
import argparse
import ctypes
import json
import os
from pathlib import Path
import sys
import time
import uuid

import runner as lifecycle
sys.path.insert(0, str(lifecycle.ROOT / 'Test'))
import BlenderLinkPerformance as performance
from WidgetAuthoringEditorAcceptance import RpcClient, NativeInput, AllElements, Capture
from windows_debug_output import start_editor


class ControlNativeInput(NativeInput):
    def Drag(self, start, end):
        """Use the existing SendInput ownership/foreground checks at every observed point."""
        self.Move([start[0] - .5, start[1] - .5, 1, 1])
        down = self.Input()
        down.type = 0
        down.payload.mi.dwFlags = 0x0002
        self.Send([down])
        # SendInput queues the press. Let the Editor arm capture while the pointer is still in its 5px outer resize band.
        time.sleep(.2)
        try:
            for step in range(1, 9):
                point = [start[axis] + (end[axis] - start[axis]) * step / 8 for axis in range(2)]
                self.Move([point[0] - .5, point[1] - .5, 1, 1])
        finally:
            up = self.Input()
            up.type = 0
            up.payload.mi.dwFlags = 0x0004
            self.Send([up])
        self.report['native_input']['trace'].append(dict(action='drag', start=start, end=end))
        time.sleep(.3)

    def RequireForeground(self):
        actual = self.user32.GetForegroundWindow()
        # Native popup creation can briefly leave GetForegroundWindow null between mouse down/up.
        for _ in range(10):
            if actual:
                break
            time.sleep(.05)
            actual = self.user32.GetForegroundWindow()
        if not actual:
            from ctypes import wintypes
            point = wintypes.POINT()
            if self.user32.GetCursorPos(ctypes.byref(point)):
                hit = self.user32.WindowFromPoint(point)
                owner = wintypes.DWORD()
                self.user32.GetWindowThreadProcessId(hit, ctypes.byref(owner))
                if owner.value == self.pid:
                    # This suite sends mouse events only. A null active window is safe when the native hit target is the owned Editor.
                    self.report['native_input']['null_foreground_owned_hit_count'] = self.report['native_input'].get('null_foreground_owned_hit_count', 0) + 1
                    return
        if actual != self.handle:
            from ctypes import wintypes
            owner = wintypes.DWORD()
            self.user32.GetWindowThreadProcessId(actual, ctypes.byref(owner))
            title = ctypes.create_unicode_buffer(1024)
            self.user32.GetWindowTextW(actual, title, len(title))
            self.report['native_input']['foreground_loss'] = {'handle': actual, 'pid': owner.value, 'title': title.value}
        super().RequireForeground()


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--analyzer', action='store_true', help='Exercise the native Analyzer views with 259 materials and 282 references.')
    parser.add_argument('--analyzer-tail', action='store_true', help='Run only layout/capture/lifecycle and original Sync regression after fresh Analyze.')
    parser.add_argument('--prior-evidence', type=Path, help='Previous summary.json whose passing primary Analyzer checks are reused by the tail run.')
    args = parser.parse_args()
    output = args.output.resolve()
    if args.analyzer_tail:
        args.analyzer = True
        if args.prior_evidence is None:
            parser.error('--analyzer-tail requires --prior-evidence pointing to the previous preserved summary.json')
    if output.exists() or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        parser.error('Fresh F: output required')
    editor = blender = native = None
    logs = []
    snapshots = {}
    report = {'status': 'FAIL', 'checks': [], 'owned_pids': [], 'captures': [],
              'scope': 'Real native menu/buttons/TreeView and source add-on; explicit small no-bake Sync only.'}
    if args.analyzer_tail:
        prior = json.loads(args.prior_evidence.read_text(encoding='utf-8'))
        passing = [value['name'] for value in prior.get('checks', []) if value.get('passed')]
        if len(passing) < 16 or any(not value.get('passed') for value in prior.get('checks', [])):
            parser.error('Prior evidence must preserve at least the 16 passing primary Analyzer checks with no failed assertion')
        report['scope'] = 'Analyzer tail: fresh isolated Analyze, resize/capture/lifecycle and original small Sync; prior primary interaction evidence is referenced separately.'
        report['prior_evidence'] = {'path': str(args.prior_evidence.resolve()), 'sha256': lifecycle.sha256(args.prior_evidence),
                                    'status': prior.get('status'), 'failure': prior.get('error'), 'passing_checks': passing,
                                    'binaries': prior.get('binaries', {}), 'addon_sources': prior.get('addon_sources', {})}
    rpc = None
    actor = output / 'actor'
    lifecycle.acquire_run_lock(output)

    def Read(path):
        try:
            return json.loads(path.read_text(encoding='utf-8-sig'))
        except (FileNotFoundError, PermissionError, json.JSONDecodeError):
            return None

    def Wait(predicate, label, timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            value = predicate()
            if value:
                return value
            if editor is not None and editor.poll() is not None:
                raise RuntimeError('Owned Editor exited while waiting for ' + label)
            if blender is not None and blender.poll() is not None:
                raise RuntimeError('Owned Blender exited while waiting for ' + label)
            time.sleep(.1)
        raise TimeoutError(label)

    def Check(name, condition, **details):
        report['checks'].append({'name': name, 'passed': bool(condition), **details})
        if not condition:
            raise AssertionError(name)

    def Chrome():
        return rpc.Call('editor.chrome')

    def Element(name=None, text=None, contains=None, popup=False):
        for value in reversed(AllElements(Chrome(), popup)):
            if name is not None and value.get('name') == name or text is not None and value.get('text') == text:
                return value
            if contains is not None and contains in value.get('text', ''):
                return value
        return None

    def Find(**values):
        return Wait(lambda: Element(**values), 'arranged native element ' + str(values))

    def Command(op):
        token = uuid.uuid4().hex
        path = actor / 'command.json'
        temporary = path.with_suffix('.writing')
        temporary.write_text(json.dumps({'token': token, 'op': op}), encoding='utf-8')
        temporary.replace(path)
        return Wait(lambda: Read(actor / ('ack_' + token + '.json')), 'fixture command ' + op)

    def Control():
        return rpc.Call('blender_link.status')

    def ForegroundAndOpen():
        try:
            native.Foreground()
        except AssertionError as error:
            if str(error) != 'Native Editor foreground activation failed':
                raise
            # A real Alt key round trip releases Windows' foreground lock; retain every normal hit/foreground assertion.
            batch = (native.Input * 2)()
            for index, flags in enumerate((0, 0x0002)):
                batch[index].type = 1
                batch[index].payload.ki.wVk = 0x12
                batch[index].payload.ki.dwFlags = flags
            report['native_input']['foreground_alt_retry'] = True
            if native.user32.SendInput(2, batch, ctypes.sizeof(native.Input)) != 2:
                raise RuntimeError('Native foreground Alt retry rejected') from error
            native.Foreground()
        native.Click(Find(text='Menu')['rect'])
        native.Move(Find(text='Window', popup=True)['rect'])
        native.Move(Find(text='Plugins', popup=True)['rect'])
        native.Click(Find(text='BlenderLink', popup=True)['rect'])

    def ExpandAndScroll():
        native.Click(Find(name='BlenderLink.SceneTab')['rect'])
        native.Click(Find(text='Control Bake Mesh')['rect'])
        bake = Find(contains='Control Needs Bake  [Bake]')
        native.Click(bake['rect'])
        source_texture = Find(text='Control source image')
        native.Click(source_texture['rect'])
        Find(contains='Path: ' + str(actor / 'source.png'))
        Check('native_tree_expands_bake_material_and_real_texture_path', True)
        native.Click(Find(text='Control Direct Mesh')['rect'])
        Find(contains='Control Direct  [Direct]')
        tree = Find(name='BlenderLink.AnalysisTree')
        prefixes = ('Control Extra Mesh', 'Control Page Reference') if args.analyzer else ('Control Extra Mesh',)
        visible_before = {value.get('text') for value in AllElements(Chrome()) if value.get('text', '').startswith(prefixes)}
        native.Wheel(tree['rect'], -720)
        visible_after = {value.get('text') for value in AllElements(Chrome()) if value.get('text', '').startswith(prefixes)}
        Check('native_tree_scroll_changes_virtualized_rows', visible_after != visible_before and bool(visible_after))
        native.Wheel(tree['rect'], 2400)
        Find(text='Control Bake Mesh')

    def SelectDropdown(name, text):
        target = Reveal(name) if name in {'BlenderLink.RouteFilter', 'BlenderLink.ReasonFilter',
                                          'BlenderLink.MaterialSort', 'BlenderLink.IdentityFilter'} else Find(name=name)
        native.Click(target['rect'])
        native.Click(Find(text=text, popup=True)['rect'])

    def Reveal(name, table_row=False):
        for _ in range(18):
            target = Find(name=name)
            scroll = Find(name='BlenderLink.MaterialScroll')
            rect, viewport = target['rect'], scroll['rect']
            center = rect[1] + (36 if table_row else min(rect[3] * .5, 24))
            if viewport[1] + 3 <= center <= viewport[1] + viewport[3] - 3:
                return target
            delta = -480 if center > viewport[1] + viewport[3] else 480
            # Use the ScrollView's left padding, outside its self-scrolling UITable children.
            native.Wheel([viewport[0] + 1, viewport[1] + 8, 2, 16], delta)
        raise AssertionError('Could not reveal native material control: ' + name)

    def TableFirst(name, scroll=False):
        table = Reveal(name, table_row=True) if scroll else Find(name=name)
        x, y, width, unused_height = table['rect']
        # UITableElement header=24px and this window's explicit row height=24px; rows self-paint, not Text children.
        native.Click([x + 4, y + 24, max(1, width - 8), 24])

    def TextOf(name):
        return (Element(name=name) or {}).get('text', '')

    def Page(name, first, last, total):
        expected = f'{first}-{last} / {total}'
        return Wait(lambda: Element(name=name) if TextOf(name) == expected else None, 'native page ' + expected)

    def AnalyzeAgain():
        previous = Control()['analysis_revision']
        native.Click(Find(name='BlenderLink.Analyze')['rect'])
        return Wait(lambda: (lambda state: state if state.get('state') == 'ready' and state.get('analysis_revision') != previous else None)(Control()),
                    'new completed Analyze revision')

    def Dock():
        values = [node for node in Chrome().get('dock_nodes', []) if node.get('title') == 'BlenderLink' and
                  node.get('type') == 2 and node.get('parent_id') == 4294967295 and int(node.get('native_handle', 0)) == native.handle]
        if len(values) != 1:
            raise AssertionError('Analyzer is not an observed standalone dock leaf')
        return values[0]

    def ResizeDock(width, height):
        for axis, requested in ((2, width), (3, height)):
            node = Dock()
            x, y, current_width, current_height = node['rect']
            if abs(node['rect'][axis] - requested) <= 2:
                continue
            # These are the real outer zones defined by DockWindow::HoverEdge; use a single edge to avoid corner overlap.
            start = [x + current_width + 2, y + current_height * .5] if axis == 2 else [x + current_width * .5, y + current_height + 2]
            end = [x + width + 2, start[1]] if axis == 2 else [start[0], y + height + 2]
            native.Drag(start, end)
            after = Wait(lambda: (lambda value: value if abs(value['rect'][axis] - requested) <= 2 else None)(Dock()),
                         f'native dock resize axis {axis} to {requested}', 8)
            report.setdefault('resize_observations', []).append({'before': node['rect'], 'after': after['rect'], 'start': start, 'end': end})
        return Dock()

    def AnalyzerInteractions(status, reference):
        total = reference['analyzer']['source_material_count']
        baseline = Command('snapshot')
        if not args.analyzer_tail:
            Check('analyzer_defaults_to_real_overview', Element(name='BlenderLink.OverviewMetrics') is not None and
                  Element(name='BlenderLink.Materials') is None and str(total) in TextOf('BlenderLink.OverviewMetrics'))
            report['captures'].append(Capture(rpc, output, 'analyzer_default_overview'))
            mode_before = (status.get('sync_mode'), status.get('sync_mode_state'))
            for mode, caption in (('preview', 'Analysis: Quick Preview'), ('full', 'Analysis: Full Transfer')):
                SelectDropdown('BlenderLink.AnalysisMode', caption)
                Wait(lambda: ('Quick Preview' if mode == 'preview' else 'Full Transfer') in TextOf('BlenderLink.OverviewRoutes'),
                     'mode-specific overview ' + mode)
            after_modes = Command('snapshot')
            current = Control()
            Check('analysis_mode_switch_is_read_only_and_does_not_reanalyze', current['analysis_revision'] == status['analysis_revision'] and
                  (current.get('sync_mode'), current.get('sync_mode_state')) == mode_before and
                  after_modes['analysis_calls'] == baseline['analysis_calls'] and after_modes['full_sync_calls'] == 0)
            TableFirst('BlenderLink.BakeReasons')
            Wait(lambda: 'reason:' in TextOf('BlenderLink.MaterialFilterStatus'), 'reason row applies Materials filter')
            TableFirst('BlenderLink.Materials', scroll=True)
            Wait(lambda: 'Control Needs Bake' in TextOf('BlenderLink.MaterialDetails'), 'selected material structured details')
            Check('native_reason_filter_opens_material_channels_and_evidence', Element(name='BlenderLink.Channels') is not None and
                  'MIX_OPERATION' in TextOf('BlenderLink.ReasonEvidence'))
            report['captures'].append(Capture(rpc, output, 'analyzer_reason_material'))
            TableFirst('BlenderLink.MaterialReferences', scroll=True)
            native.Click(Reveal('BlenderLink.ShowInScene')['rect'])
            Wait(lambda: 'Control Needs Bake' in TextOf('BlenderLink.SceneDetails'), 'reference jumps into real Scene row')
            Check('native_reference_to_scene_and_tree_material_backlink', Find(name='BlenderLink.InspectSceneMaterial')['enabled'])
            native.Click(Find(name='BlenderLink.InspectSceneMaterial')['rect'])
            Wait(lambda: 'Control Needs Bake' in TextOf('BlenderLink.MaterialDetails'), 'Scene material backlink')

            native.Click(Reveal('BlenderLink.ResetFilters')['rect'])
            Page('BlenderLink.MaterialPage', 1, 256, total)
            native.TypeText(Reveal('BlenderLink.MaterialSearch')['rect'], 'No matching analyzer fixture material')
            native.Key(0x0D)
            native.Key(0x0D, True)
            Wait(lambda: 'No matching materials' in TextOf('BlenderLink.MaterialFilterStatus'), 'explicit empty filter state')
            Check('native_no_matches_has_reset_and_no_next_page', not Find(name='BlenderLink.MaterialNext')['enabled'])
            report['captures'].append(Capture(rpc, output, 'analyzer_no_matches'))
            native.Click(Reveal('BlenderLink.ResetFilters')['rect'])
            Page('BlenderLink.MaterialPage', 1, 256, total)
            native.TypeText(Reveal('BlenderLink.MaterialSearch')['rect'], 'Control Page Material 256')
            native.Key(0x0D)
            native.Key(0x0D, True)
            Page('BlenderLink.MaterialPage', 1, 1, 1)
            TableFirst('BlenderLink.Materials', scroll=True)
            Wait(lambda: 'Control Page Material 256' in TextOf('BlenderLink.MaterialDetails'), 'native material search selection')
            Check('native_search_uses_current_snapshot_material', True)
            native.Click(Reveal('BlenderLink.ResetFilters')['rect'])
            SelectDropdown('BlenderLink.RouteFilter', 'Bake')
            Page('BlenderLink.MaterialPage', 1, 1, 1)
            Check('native_route_filter_limits_baked_materials', 'Control Needs Bake' in TextOf('BlenderLink.MaterialDetails'))
            SelectDropdown('BlenderLink.RouteFilter', 'Direct')
            Page('BlenderLink.MaterialPage', 1, 256, total - 1)
            SelectDropdown('BlenderLink.MaterialSort', 'Name A-Z')
            Page('BlenderLink.MaterialPage', 1, 256, total - 1)
            native.Click(Reveal('BlenderLink.MaterialNext')['rect'])
            Page('BlenderLink.MaterialPage', 257, total - 1, total - 1)
            native.Click(Reveal('BlenderLink.MaterialPrev')['rect'])
            Page('BlenderLink.MaterialPage', 1, 256, total - 1)
            Check('native_material_sort_and_256_row_pagination', True)

            native.Click(Reveal('BlenderLink.ResetFilters')['rect'])
            native.TypeText(Reveal('BlenderLink.MaterialSearch')['rect'], 'Control Direct')
            native.Key(0x0D)
            native.Key(0x0D, True)
            Page('BlenderLink.MaterialPage', 1, 1, 1)
            TableFirst('BlenderLink.Materials', scroll=True)
            Wait(lambda: 'Control Direct' in TextOf('BlenderLink.MaterialDetails'), 'direct material reference inspection')
            ref_total = reference['analyzer']['direct_reference_count']
            Page('BlenderLink.ReferencePage', 1, 256, ref_total)
            native.Click(Reveal('BlenderLink.ReferenceNext')['rect'])
            Page('BlenderLink.ReferencePage', 257, ref_total, ref_total)
            TableFirst('BlenderLink.MaterialReferences', scroll=True)
            native.Click(Reveal('BlenderLink.ShowInScene')['rect'])
            Wait(lambda: 'Control Direct' in TextOf('BlenderLink.SceneDetails'), 'paged reference Scene jump')
            Check('native_reference_pagination_and_scene_jump', Find(name='BlenderLink.InspectSceneMaterial')['enabled'])

        # Capture real arranged layouts; image review is a separate gate performed by the coordinating agent.
        geometry = {}
        for size_name, width, height in (('narrow', 520, 620), ('wide', 850, 800)):
            ResizeDock(width, height)
            for preset in ('Dark', 'Light'):
                rpc.Call('editor.theme', {'preset': preset})
                Wait(lambda: rpc.Call('editor.theme').get('preset') == preset, 'Analyzer live theme ' + preset)
                native.Click(Find(name='BlenderLink.OverviewTab')['rect'])
                Find(name='BlenderLink.OverviewMetrics')
                time.sleep(.35)
                geometry[(size_name, preset)] = {name: Find(name=name)['rect'] for name in
                    ('BlenderLink.Analyze', 'BlenderLink.Sync', 'BlenderLink.OverviewTab', 'BlenderLink.AnalysisMode')}
                report['captures'].append(Capture(rpc, output, f'analyzer_{preset.lower()}_{size_name}_overview'))
                native.Click(Find(name='BlenderLink.MaterialsTab')['rect'])
                native.Click(Reveal('BlenderLink.ResetFilters')['rect'])
                Page('BlenderLink.MaterialPage', 1, 256, total)
                Reveal('BlenderLink.MaterialSearch')
                report['captures'].append(Capture(rpc, output, f'analyzer_{preset.lower()}_{size_name}_materials'))
                if size_name == 'wide':
                    native.TypeText(Reveal('BlenderLink.MaterialSearch')['rect'], 'Control Needs Bake')
                    native.Key(0x0D)
                    native.Key(0x0D, True)
                    Page('BlenderLink.MaterialPage', 1, 1, 1)
                    TableFirst('BlenderLink.Materials', scroll=True)
                    Wait(lambda: 'Control Needs Bake' in TextOf('BlenderLink.MaterialDetails'), 'wide baked material details')
                    Reveal('BlenderLink.Channels', table_row=True)
                    report['captures'].append(Capture(rpc, output, f'analyzer_{preset.lower()}_wide_channels'))
                    Reveal('BlenderLink.ReasonEvidence')
                    report['captures'].append(Capture(rpc, output, f'analyzer_{preset.lower()}_wide_reasons'))
                    Reveal('BlenderLink.MaterialReferences', table_row=True)
                    Reveal('BlenderLink.ShowInScene')
                    report['captures'].append(Capture(rpc, output, f'analyzer_{preset.lower()}_wide_references'))
            Check('analyzer_theme_geometry_' + size_name, geometry[(size_name, 'Dark')] == geometry[(size_name, 'Light')],
                  dark=geometry[(size_name, 'Dark')], light=geometry[(size_name, 'Light')])
        report['visual_review'] = 'NOT EVALUATED: native captures require actual image inspection; capture completion is transport evidence only.'
        ResizeDock(520, 620)

        # Closing and reopening the core dock cannot issue new external Blender work.
        title = next(widget for widget in Chrome()['widgets'] if widget['name'] == 'BlenderLink_title')
        close_buttons = [value for value in title['elements'] if value.get('style_id') == 'Editor.IconButton' and value['rect'][2] > 0]
        native.Click(max(close_buttons, key=lambda value: value['rect'][0])['rect'])
        Wait(lambda: Element(name='BlenderLink.Analyze') is None, 'closed Analyzer dock')
        ForegroundAndOpen()
        native.Click(Find(name='BlenderLink.OverviewTab')['rect'])
        Wait(lambda: str(total) in TextOf('BlenderLink.OverviewMetrics'), 'reopened current snapshot')
        Check('native_close_reopen_preserves_snapshot_owner_without_new_work', Command('snapshot')['analysis_calls'] == baseline['analysis_calls'])

        Command('legacy_analysis')
        legacy = AnalyzeAgain()
        Wait(lambda: Element(name='BlenderLink.AnalysisTree') is not None, 'legacy tree fallback')
        Check('legacy_reply_keeps_scene_and_disables_new_views', not legacy.get('detailed_analysis_supported') and
              not Find(name='BlenderLink.MaterialsTab')['enabled'] and not Find(name='BlenderLink.OverviewTab')['enabled'])
        Command('modern_analysis')
        modern = AnalyzeAgain()
        Wait(lambda: (Element(name='BlenderLink.OverviewTab') or {}).get('enabled'), 'restored detailed view controls')
        native.Click(Find(name='BlenderLink.OverviewTab')['rect'])
        Wait(lambda: modern.get('detailed_analysis_supported') and str(total) in TextOf('BlenderLink.OverviewMetrics'), 'restored detailed snapshot')
        Command('disconnect')
        Wait(lambda: not Control()['connected'] and not (Element(name='BlenderLink.Analyze') or {}).get('enabled'), 'disconnect clears current UI')
        Check('native_disconnect_invalidates_detailed_snapshot', not Control().get('detailed_analysis_supported'))
        Command('reconnect')
        Wait(lambda: Control().get('connected') and (Element(name='BlenderLink.Analyze') or {}).get('enabled'), 'reconnect idle controls')
        fresh = AnalyzeAgain()
        Check('native_reconnect_requires_new_analysis_revision', fresh['analysis_revision'] != modern['analysis_revision'] and
              Command('snapshot')['full_sync_calls'] == 0)
        return fresh

    def Cleanup():
        cleanup_errors = []
        if native is not None:
            try:
                native.Restore()
            except Exception as error:
                cleanup_errors.append('native input restoration: ' + repr(error))
        lifecycle.stop_owned(blender)
        try:
            lifecycle.close_owned_editor(editor)
        except Exception as error:
            cleanup_errors.append('Editor close: ' + repr(error))
        for log in logs:
            log.close()
        restored = []
        external = lifecycle.active_interactive_processes()
        conflict = any(item['ProcessName'].lower() == 'editor' and item['Id'] not in report['owned_pids'] for item in external)
        for path, data in snapshots.items():
            try:
                if conflict:
                    raise RuntimeError('External Editor appeared; shared state preserved')
                if data is None:
                    path.unlink(missing_ok=True)
                else:
                    path.write_bytes(data)
                restored.append({'path': str(path), 'restored': path.read_bytes() == data if data is not None else not path.exists()})
            except Exception as error:
                cleanup_errors.append(str(path) + ': ' + repr(error))
        report.update(restoration=restored, cleanup_errors=cleanup_errors,
                      owned_processes_exited=all(p is None or p.poll() is not None for p in (editor, blender)),
                      exit_codes={'Editor': editor.returncode if editor else None, 'Blender': blender.returncode if blender else None})
        if cleanup_errors or not report['owned_processes_exited'] or editor is not None and editor.returncode != 0:
            report['status'] = 'FAIL'
        if output.exists():
            (output / 'summary.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
        lifecycle.release_run_lock()

    try:
        lifecycle.reject_existing_interactive_processes()
        output.mkdir(parents=True)
        actor.mkdir()
        temporary = output / 'tmp'
        temporary.mkdir()
        shared = list(lifecycle.SHARED_STATE) + [lifecycle.ROOT / 'Engine/Res/Materials/M_Default.alasset',
                                               lifecycle.ROOT / 'Engine/Res/Materials/StandardPBR.alasset']
        snapshots = {path: path.read_bytes() if path.exists() else None for path in shared}
        project = performance.create_project(lifecycle.DEFAULT_TEMPLATE, output / 'project')
        executable = Path('F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe')
        report['binaries'] = {str(path): lifecycle.sha256(path) for path in
            (executable, executable.parent / 'Engine_d.dll', lifecycle.ROOT / 'Plugins/BlenderLiveLink/bin/debug/AiluBlenderLiveLink.dll')}
        report['addon_sources'] = {path.name: lifecycle.sha256(path) for path in (lifecycle.ROOT / 'Tools/Blender/ailu_live_link').glob('*.py')}
        if args.analyzer_tail:
            Check('tail_reuses_same_binary_and_addon_evidence', report['binaries'] == report['prior_evidence']['binaries'] and
                  report['addon_sources'] == report['prior_evidence']['addon_sources'])
        port = lifecycle.find_free_port()
        env = dict(os.environ, TEMP=str(temporary), TMP=str(temporary), PYTHONDONTWRITEBYTECODE='1',
                   AILU_BLENDER_LIVE_LINK_PORT=str(port), AILU_BLENDER_DIAGNOSTICS_DIR=str(output / 'diagnostics'))
        log = (output / 'editor_stdout.log').open('wb')
        logs.append(log)
        editor = start_editor([str(executable), str(project), '--automation-grant=safe_write,destructive_write,external_effect'],
                              lifecycle.ROOT, log, env, output / 'engine_debug.log')
        report['owned_pids'].append(editor.pid)
        Wait(lambda: lifecycle.has_editor_session(project.parent, editor.pid), 'owned Editor session', 120)
        session = Read(project.parent / '.ailu/editor_session.json')
        rpc = RpcClient(session, output, caller='BlenderLinkControlWindowAcceptance')
        Wait(lambda: Control().get('state') == 'disconnected', 'loaded plugin disconnected status')
        native = ControlNativeInput(editor.pid, report)
        ForegroundAndOpen()
        analyze = Find(name='BlenderLink.Analyze')
        sync = Find(name='BlenderLink.Sync')
        Check('real_dock_disconnected_buttons_disabled', not analyze['enabled'] and not sync['enabled'])
        report['captures'].append(Capture(rpc, output, 'disconnected'))

        log = (output / 'blender.log').open('wb')
        logs.append(log)
        fixture_command = ['D:/blender5.0/blender.exe', '--factory-startup', '--background', '--python-exit-code', '1',
            '--python', str(Path(__file__).with_name('control_window_fixture.py')), '--', str(actor), str(lifecycle.ROOT), str(port)]
        if args.analyzer:
            fixture_command.append('--analyzer')
        blender = lifecycle.start_hidden(fixture_command,
            lifecycle.ROOT, log, env)
        report['owned_pids'].append(blender.pid)
        Wait(lambda: Read(actor / 'fixture_ready.json'), 'owned source add-on fixture')
        Wait(lambda: Control().get('connected') and Control().get('control_supported'), 'manual-control handshake')
        Wait(lambda: (Element(name='BlenderLink.Analyze') or {}).get('enabled'), 'enabled native Analyze')
        time.sleep(.5)
        before = Command('snapshot')
        Check('connected_session_does_not_auto_sync', before['full_sync_calls'] == before['bake_calls'] == 0)
        database = project.parent / 'Library/AssetDatabase.json'
        before_database = database.read_bytes()
        native.Click(Find(name='BlenderLink.Analyze')['rect'])
        status = Wait(lambda: (lambda state: state if state.get('state') == 'ready' else None)(Control()), 'complete native Analyze')
        reference = Read(actor / 'reference.json')
        Check('analysis_counts_actual_source_meshes', status['mesh_count'] == len(reference['meshes']))
        after = Command('snapshot')
        Check('analyze_has_no_bake_fullsync_guid_or_asset_writes', after['bake_calls'] == after['full_sync_calls'] == 0 and
              after['guids'] == before['guids'] and after['material_guids'] == before['material_guids'] and
              after['scene_guid'] == before['scene_guid'] and database.read_bytes() == before_database)
        revision = status['analysis_revision']
        summary = rpc.Call('blender_link.analysis_summary', {'analysis_revision': revision, 'mode': 'full'})
        material_page = rpc.Call('blender_link.query_materials', {'analysis_revision': revision, 'mode': 'full', 'offset': 0, 'limit': 256})
        expected_material_count = reference.get('analyzer', {}).get('source_material_count', 2)
        Check('structured_snapshot_available_through_real_automation', status.get('detailed_analysis_supported') and
              summary['summary']['source_material_count'] == material_page['total_count'] == expected_material_count and
              summary['summary']['unique_bake_identity_count'] == 1)
        baked = next(value for value in material_page['materials'] if value['route'] == 'bake')
        details = rpc.Call('blender_link.inspect_material', {'analysis_revision': revision, 'mode': 'full', 'material_id': baked['id']})
        references = rpc.Call('blender_link.query_material_references', {'analysis_revision': revision, 'mode': 'full',
                              'material_id': baked['id'], 'offset': 0, 'limit': 256})
        preview = rpc.Call('blender_link.analysis_summary', {'analysis_revision': revision, 'mode': 'preview'})
        Check('detailed_channels_references_scene_row_and_preview_semantics', bool(details['material']['diagnostic']['channels']) and
              references['total_count'] == 1 and references['bindings'][0]['scene_row_id'] > 0 and
              preview['summary']['unique_bake_identity_count'] == 0 and Command('snapshot')['bake_calls'] == 0)
        (output / 'analyzer_api.json').write_text(json.dumps({'summary': summary, 'materials': material_page, 'detail': details,
            'references': references, 'preview': preview}, indent=2), encoding='utf-8')
        if args.analyzer:
            status = AnalyzerInteractions(status, reference)
            after_ui = Command('snapshot')
            Check('analyzer_ui_queries_and_navigation_preserve_source_and_assets',
                  after_ui['bake_calls'] == after_ui['full_sync_calls'] == 0 and after_ui['guids'] == before['guids'] and
                  after_ui['material_guids'] == before['material_guids'] and after_ui['scene_guid'] == before['scene_guid'] and
                  database.read_bytes() == before_database)
        ExpandAndScroll()
        theme_geometry = {}
        for preset in ('Dark', 'Light'):
            rpc.Call('editor.theme', {'preset': preset})
            Wait(lambda: rpc.Call('editor.theme').get('preset') == preset, 'live theme ' + preset)
            time.sleep(.3)
            theme_geometry[preset] = {name: Find(name=name)['rect'] for name in
                                     ('BlenderLink.Analyze', 'BlenderLink.Sync', 'BlenderLink.AnalysisTree')}
            report['captures'].append(Capture(rpc, output, preset.lower() + '_analysis'))
        Check('light_dark_share_control_geometry', theme_geometry['Dark'] == theme_geometry['Light'], geometry=theme_geometry)

        Command('allow_sync')
        native.Click(Find(name='BlenderLink.Sync')['rect'])
        Wait(lambda: (lambda value: value if 'End applied successfully' in value.get('message', '') else None)(Control()),
             'actual Engine-applied FullSyncEnd', 60)
        Check('explicit_sync_starts_one_real_fullsync', Command('snapshot')['full_sync_calls'] == 1)
        entities = rpc.Call('scene.query_entities', {'offset': 0, 'limit': 128})
        Check('explicit_sync_imports_real_source_objects', any(item['name'] == 'Control Direct Mesh' for item in entities['items']))
        direct = next(item for item in entities['items'] if item['name'] == 'Control Direct Mesh')
        inspect_args = {'entity_guid': direct['entity_guid'], 'include_components': False}
        before_position = rpc.Call('scene.inspect_entity', inspect_args)['world_transform']['position']
        Command('move')
        changed = Wait(lambda: (lambda value: value if abs(value['world_transform']['position'][0] - before_position[0] - 1) < .001 else None)(
            rpc.Call('scene.inspect_entity', inspect_args)), 'Engine-applied real incremental transform')
        Check('incremental_transform_applied_in_engine', True, before=before_position, after=changed['world_transform']['position'])
        Check('sync_enables_incremental_without_another_fullsync', Command('snapshot')['full_sync_calls'] == 1)
        Command('quit')
        blender.wait(timeout=10)
        Check('source_actor_clean_exit_without_bake', blender.returncode == 0 and Read(actor / 'fixture_result.json')['bake_calls'] == 0)
        Wait(lambda: not Control()['connected'], 'real disconnect status')
        rpc.Call('plugin.unload', {'plugin_id': 'com.ailu.blender_livelink'})
        Wait(lambda: not (Element(name='BlenderLink.Analyze') or {}).get('enabled'), 'unloaded dock disables actions')
        Find(contains='plugin is not loaded')
        report['captures'].append(Capture(rpc, output, 'plugin_unloaded'))
        rpc.Call('plugin.load', {'plugin_id': 'com.ailu.blender_livelink'})
        Wait(lambda: Control()['state'] == 'disconnected', 'reload restores disconnected control service')
        Check('plugin_unload_reload_keeps_core_window_safe', True)
        report['status'] = 'PASS'
    except Exception as error:
        report['error'] = repr(error)
        if rpc is not None:
            try:
                report['captures'].append(Capture(rpc, output, 'failure'))
                (output / 'failure_chrome.json').write_text(json.dumps(Chrome(), indent=2), encoding='utf-8')
            except Exception as capture_error:
                report['failure_capture_error'] = repr(capture_error)
    finally:
        Cleanup()
    print(json.dumps({'status': report['status'], 'checks': len(report['checks']), 'error': report.get('error'), 'output': str(output)}))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
