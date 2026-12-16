"""Read-only The Shed Analyze acceptance: independent bpy reference, real plugin rows and native tree input."""
import argparse
from collections import Counter
import json
import math
import os
from pathlib import Path
import sys
import time
import uuid

import runner as lifecycle
from control_window_native import ControlNativeInput
sys.path.insert(0, str(lifecycle.ROOT / 'Test'))
import BlenderLinkPerformance as performance
from WidgetAuthoringEditorAcceptance import RpcClient, AllElements, Capture
from windows_debug_output import start_editor


def Main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--source', type=Path, default=Path('I:/Downloads/the_shed/the_shed.blend'))
    parser.add_argument('--blender', type=Path, default=Path('D:/blender5.0/blender.exe'))
    parser.add_argument('--editor', type=Path, default=Path('F:/AiluEngine/artifacts/out/editor/bin/x64/debug/Editor.exe'))
    parser.add_argument('--expected-report', type=Path, help='Final headless material_bake_analysis.json for independent-process stability comparison.')
    args = parser.parse_args()
    output, source = args.output.resolve(), args.source.resolve()
    if output.exists() or not output.is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        parser.error('Fresh F: artifact directory required')
    for path in (source, args.blender, args.editor):
        if not path.is_file():
            parser.error('Missing input: ' + str(path))
    expected_report = expected_manifest = None
    if args.expected_report:
        if not args.expected_report.is_file():
            parser.error('Missing expected headless report: ' + str(args.expected_report))
        expected_report = json.loads(args.expected_report.read_text(encoding='utf-8'))
        if Path(expected_report['summary']['header']['source_path']).resolve() != source:
            parser.error('Expected report belongs to a different source path')
        manifest_path = args.expected_report.with_name('run.json')
        if not manifest_path.is_file():
            parser.error('Expected report requires its successful run.json provenance')
        expected_manifest = json.loads(manifest_path.read_text(encoding='utf-8'))
        if expected_manifest.get('status') != 'PASS' or expected_manifest.get('reports_valid') is not True:
            parser.error('Expected headless report has no valid successful receipt')
    lifecycle.acquire_run_lock(output)
    editor = blender = native = rpc = None
    backups, logs = {}, []
    actor = output / 'actor'
    report = {'status': 'FAIL', 'scope': 'Original The Shed read-only Analyze; no Sync, bake, geometry/pixel export or asset import.',
              'checks': [], 'captures': [], 'owned_pids': []}
    source_hash = lifecycle.sha256(source)

    def Write(name, value):
        (output / name).write_text(json.dumps(value, ensure_ascii=False, indent=2), encoding='utf-8')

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
            for process, name in ((editor, 'Editor'), (blender, 'Blender')):
                if process is not None and process.poll() is not None:
                    raise RuntimeError(name + ' exited while waiting for ' + label)
            time.sleep(.1)
        raise TimeoutError(label)

    def Check(name, condition, **details):
        report['checks'].append({'name': name, 'passed': bool(condition), **details})
        if not condition:
            raise AssertionError(name)

    def Command(op):
        token = uuid.uuid4().hex
        path = actor / 'command.json'
        temporary = path.with_suffix('.writing')
        temporary.write_text(json.dumps({'token': token, 'op': op}), encoding='utf-8')
        temporary.replace(path)
        return Wait(lambda: Read(actor / ('ack_' + token + '.json')), op)

    def Chrome():
        return rpc.Call('editor.chrome')

    def Element(name=None, text=None, contains=None, popup=False):
        for value in reversed(AllElements(Chrome(), popup)):
            if name is not None and value.get('name') == name or text is not None and value.get('text') == text:
                return value
            if contains is not None and contains in value.get('text', ''):
                return value
        return None

    def Find(**selector):
        return Wait(lambda: Element(**selector), 'UI element ' + str(selector), 8)

    def Status():
        return rpc.Call('blender_link.status')

    def SummaryEquals(actual, expected):
        for key, value in expected.items():
            observed = actual.get(key)
            if key == 'identity_amplification_ratio' and isinstance(value, float):
                # RapidJSON's decimal round trip may differ by one ULP from Python's JSON decoder.
                # This derived ratio is the sole serialization allowance; every count, enum and other field remains exact.
                if (isinstance(observed, bool) or not isinstance(observed, (int, float)) or not math.isfinite(observed) or
                        abs(observed - value) > 2 * math.ulp(value)):
                    return False
            elif observed != value:
                return False
        return True

    def RevealPanel(name, scroll_name, row_index=None):
        for _ in range(20):
            target, scroll = Find(name=name), Find(name=scroll_name)
            rect, viewport = target['rect'], scroll['rect']
            center = rect[1] + (36 + row_index * 24 if row_index is not None else min(rect[3] * .5, 24))
            if viewport[1] + 3 <= center <= viewport[1] + viewport[3] - 3:
                return target
            # A fixed 480px wheel step can cross an entire narrow viewport and oscillate forever.
            # Aim for its center, cap each native step, then inspect the newly arranged geometry again.
            distance = viewport[1] + viewport[3] * .5 - center
            delta = int(max(-240, min(240, distance)))
            if abs(delta) < 40:
                delta = 40 if distance > 0 else -40
            report.setdefault('reveal_scroll_observations', []).append(
                {'target': name, 'scroll': scroll_name, 'target_center': center, 'viewport': viewport, 'native_wheel_delta': delta})
            native.Wheel([viewport[0] + 1, viewport[1] + 8, 2, 16], delta)
        raise AssertionError('Could not reveal native panel control: ' + name)

    def StructuredAnalysis(status, wire):
        revision = status['analysis_revision']
        responses = {mode: rpc.Call('blender_link.analysis_summary', {'analysis_revision': revision, 'mode': mode})
                     for mode in ('full', 'preview')}
        actor_snapshot = Wait(lambda: Read(actor / 'material_bake_analysis.json'), 'same structured actor snapshot')
        for mode, response in responses.items():
            actual = response['summary']
            wanted = actor_snapshot['summary']['modes'][mode]
            Check('structured_' + mode + '_summary_equals_same_wire_snapshot', SummaryEquals(actual, wanted) and
                  actual['opportunities'] == [value for value in actor_snapshot['summary']['opportunities'] if value['mode'] == mode])
            if expected_report:
                wanted = expected_report['summary']['modes'][mode]
                expected_opportunities = [value for value in expected_report['summary']['opportunities'] if value['mode'] == mode]
                Check('independent_process_repeat_' + mode + '_counts_and_opportunities_stable',
                      SummaryEquals(actual, wanted) and actual['opportunities'] == expected_opportunities)
        report['serialization_comparison'] = {'identity_amplification_ratio': 'absolute error <= 2 * math.ulp(expected)',
                                              'all_other_summary_and_opportunity_fields': 'exact'}
        Check('timing_without_verified_correlation_is_unavailable', all(value['summary']['timing']['status'] == 'unavailable' and
              value['summary']['actual_bake_seconds'] is None for value in responses.values()))
        opportunities = responses['full']['summary']['opportunities']
        # The native table shows its first six rows without scrolling its own body; select real affected work in this visible range.
        index, opportunity = next((index, value) for index, value in enumerate(opportunities[:6]) if value['affected_material_count'] > 0)
        code = opportunity['code']
        materials = rpc.Call('blender_link.query_materials', {'analysis_revision': revision, 'mode': 'full', 'opportunity': code,
                             'sort_by': 'bake_identity_count', 'descending': True, 'offset': 0, 'limit': 256})
        Check('opportunity_filter_matches_affected_source_material_count', materials['total_count'] == opportunity['affected_material_count'] and
              bool(materials['materials']))
        selected = materials['materials'][0]
        detail = rpc.Call('blender_link.inspect_material', {'analysis_revision': revision, 'mode': 'full', 'material_id': selected['id']})
        Check('opportunity_material_inspection_has_actual_conditions_and_remaining_blockers',
              code in detail['material']['modes']['full']['opportunities'] and any(value['code'] == code and value['mode'] == 'full'
              for value in detail['material'].get('opportunity_details', [])))
        if expected_report:
            expected_materials = {(value['name'], value['library']) for value in expected_report['materials']
                                  if code in value['modes']['full']['opportunities']}
            actual_materials = {(value['name'], value['library']) for value in materials['materials']}
            Check('opportunity_material_filter_matches_headless_report', actual_materials == expected_materials)
            expected_material = next(value for value in expected_report['materials'] if
                                     (value['name'], value['library']) == (selected['name'], selected['library']))
            Check('selected_material_mode_summary_and_opportunity_details_stable',
                  detail['material']['modes'] == expected_material['modes'] and
                  detail['material']['opportunity_details'] == expected_material['opportunity_details'])
        Write('structured_analysis.json', {'summary': responses, 'opportunity_filter': materials, 'material_detail': detail})
        if args.expected_report:
            report['expected_report'] = {'path': str(args.expected_report.resolve()), 'sha256': lifecycle.sha256(args.expected_report),
                                         'scope': 'Separate native Analyze versus final headless Analyze: static statistics and opportunity results; durations are independent.'}
        for preset in ('Dark', 'Light'):
            rpc.Call('editor.theme', {'preset': preset})
            native.Click(Find(name='BlenderLink.OverviewTab')['rect'])
            table = RevealPanel('BlenderLink.OpportunityTable', 'BlenderLink.OverviewScroll', index)
            time.sleep(.3)
            report['captures'].append(Capture(rpc, output, 'opportunity_overview_' + preset.lower()))
            x, y, width, unused_height = table['rect']
            if preset == 'Dark':
                native.Click([x + 4, y + 24 + index * 24, max(1, width - 8), 24])
            else:
                # Re-selecting an unchanged UITable row intentionally emits no new selection event.
                # The first theme proved the opportunity click; the second reopens its actual filtered view.
                native.Click(Find(name='BlenderLink.MaterialsTab')['rect'])
            Wait(lambda: code in (Element(name='BlenderLink.MaterialFilterStatus') or {}).get('text', ''), 'native opportunity applies material filter')
            material_table = RevealPanel('BlenderLink.Materials', 'BlenderLink.MaterialScroll', 0)
            x, y, width, unused_height = material_table['rect']
            native.Click([x + 4, y + 24, max(1, width - 8), 24])
            Wait(lambda: selected['name'] in (Element(name='BlenderLink.MaterialDetails') or {}).get('text', ''), 'actual selected opportunity material details')
            RevealPanel('BlenderLink.MaterialDetails', 'BlenderLink.MaterialScroll')
            report['captures'].append(Capture(rpc, output, 'opportunity_material_' + preset.lower()))
            RevealPanel('BlenderLink.Channels', 'BlenderLink.MaterialScroll', 0)
            report['captures'].append(Capture(rpc, output, 'opportunity_channels_' + preset.lower()))
        Check('native_opportunity_table_filters_materials_and_displays_details_in_both_themes', True, opportunity=code, material=selected['name'])
        report['visual_review'] = 'NOT EVALUATED: window captures require separate actual image inspection; capture completion is transport evidence only.'

    def SettleTree(tree):
        names = {obj['name'] for obj in objects}
        previous, stable = None, 0
        for _ in range(40):
            current = {e['text']: e['rect'][1] for e in AllElements(Chrome()) if e.get('text') in names and
                       tree[1] <= e['rect'][1] < tree[1] + tree[3]}
            if current and previous is not None and current.keys() == previous.keys() and max(abs(current[k] - previous[k]) for k in current) < .01:
                stable += 1
                if stable >= 2:
                    return
            else:
                stable = 0
            previous = current
            time.sleep(.15)
        raise TimeoutError('Native TreeView smooth scrolling did not settle')

    def RevealRoot(name):
        tree = Find(name='BlenderLink.AnalysisTree')['rect']
        native.Wheel(tree, 100000)
        SettleTree(tree)
        target_index = next(i for i, obj in enumerate(objects) if obj['name'] == name)
        if target_index > 5:
            native.Wheel(tree, -120 * int((target_index - 3) * 26 / 120))
            SettleTree(tree)
        previous = None
        for _ in range(90):
            elements = AllElements(Chrome())
            visible = [x for x in elements if x.get('text') == name and tree[1] <= x['rect'][1] < tree[1] + tree[3] - 15]
            if visible:
                return visible[-1]
            texts = tuple(x.get('text') for x in elements if tree[1] <= x['rect'][1] < tree[1] + tree[3])
            if texts == previous:
                break
            previous = texts
            visible_indices = [i for i, obj in enumerate(objects) if any(e.get('text') == obj['name'] and
                               tree[1] <= e['rect'][1] < tree[1] + tree[3] for e in elements)]
            native.Wheel(tree, 240 if visible_indices and target_index < min(visible_indices) else -240)
            SettleTree(tree)
        raise AssertionError('Actual tree did not reveal root: ' + name)

    try:
        lifecycle.reject_existing_interactive_processes()
        output.mkdir(parents=True)
        actor.mkdir()
        temporary = output / 'tmp'
        temporary.mkdir()
        shared = list(lifecycle.SHARED_STATE) + [lifecycle.ROOT / 'Engine/Res/Materials/M_Default.alasset',
                                               lifecycle.ROOT / 'Engine/Res/Materials/StandardPBR.alasset']
        backups = {path: path.read_bytes() if path.exists() else None for path in shared}
        project = performance.create_project(lifecycle.DEFAULT_TEMPLATE, output / 'project')
        report['source'] = {'path': str(source), 'bytes': source.stat().st_size, 'sha256_before': source_hash}
        report['binaries'] = {str(path.resolve()): lifecycle.sha256(path) for path in
            (args.editor, args.editor.parent / 'Engine_d.dll', lifecycle.ROOT / 'Plugins/BlenderLiveLink/bin/debug/AiluBlenderLiveLink.dll', args.blender)}
        report['addon_sources'] = {path.name: lifecycle.sha256(path) for path in (lifecycle.ROOT / 'Tools/Blender/ailu_live_link').glob('*.py')}
        if expected_manifest:
            expected_addon = {Path(key).name: value for key, value in expected_manifest['code_hashes'].items()}
            Check('headless_and_native_source_bytes_and_addon_versions_match',
                  expected_manifest['source_sha256_before'] == source_hash and report['addon_sources'] == expected_addon)
        port = lifecycle.find_free_port()
        env = dict(os.environ, TEMP=str(temporary), TMP=str(temporary), PYTHONDONTWRITEBYTECODE='1',
                   AILU_BLENDER_LIVE_LINK_PORT=str(port), AILU_BLENDER_DIAGNOSTICS_DIR=str(output / 'diagnostics'))
        log = (output / 'editor_stdout.log').open('wb')
        logs.append(log)
        editor = start_editor([str(args.editor), str(project), '--automation-grant=safe_write,external_effect'],
                              lifecycle.ROOT, log, env, output / 'engine_debug.log')
        report['owned_pids'].append(editor.pid)
        Wait(lambda: lifecycle.has_editor_session(project.parent, editor.pid), 'owned Editor session', 120)
        rpc = RpcClient(Read(project.parent / '.ailu/editor_session.json'), output, caller='TheShedAnalyzeAcceptance')
        Wait(lambda: Status().get('state') == 'disconnected', 'disconnected plugin')
        native = ControlNativeInput(editor.pid, report)
        native.Foreground()
        native.Click(Find(text='Menu')['rect'])
        native.Move(Find(text='Window', popup=True)['rect'])
        native.Move(Find(text='Plugins', popup=True)['rect'])
        native.Click(Find(text='BlenderLink', popup=True)['rect'])
        Find(name='BlenderLink.Analyze')
        initial_entities = rpc.Call('scene.query_entities', {'offset': 0, 'limit': 128})
        database = project.parent / 'Library/AssetDatabase.json'
        database_before = database.read_bytes()
        assets_before = sorted(str(path.relative_to(project.parent / 'Assets')) for path in (project.parent / 'Assets').rglob('*') if path.is_file())
        log = (output / 'blender.log').open('wb')
        logs.append(log)
        blender = lifecycle.start_hidden([str(args.blender), '--factory-startup', '--background', '--disable-autoexec', str(source),
            '--python-exit-code', '1', '--python', str(Path(__file__).with_name('shed_control_actor.py')),
            '--', str(actor), str(lifecycle.ROOT), str(port)], lifecycle.ROOT, log, env)
        report['owned_pids'].append(blender.pid)
        Wait(lambda: Read(actor / 'ready.json'), 'independent source reference and connected add-on', 180)
        Wait(lambda: Status().get('connected') and Status().get('control_supported'), 'manual-control handshake')
        Wait(lambda: (Element(name='BlenderLink.Analyze') or {}).get('enabled'), 'enabled Analyze')
        report['connected_status'] = Status()
        Check('connection_remains_idle_without_export', report['connected_status']['state'] == 'idle')
        before = Command('snapshot')
        start = time.monotonic()
        native.Click(Find(name='BlenderLink.Analyze')['rect'])

        def Completed():
            state = Status()
            if state['state'] == 'failed':
                raise AssertionError('Real Analyze failed: ' + state.get('error', ''))
            return state if state['state'] == 'ready' else None

        status = Wait(Completed, 'The Shed complete Engine analysis', 90)
        report['analyze_to_engine_ready_seconds'] = time.monotonic() - start
        report['analysis_status'] = status
        wire = Wait(lambda: (lambda value: value if value and (value.get('end') or {}).get('status') == 'completed' else None)(
                    Read(actor / 'analysis_wire.json')), 'actual complete analysis wire snapshot')
        after = Command('snapshot')
        Write('before.json', before)
        Write('after.json', after)
        StructuredAnalysis(status, wire)
        rows, offset = [], 0
        while True:
            page = rpc.Call('blender_link.analysis', {'analysis_revision': status['analysis_revision'], 'offset': offset, 'limit': 1024})
            Check('page_' + str(offset) + '_revision_offset', page['analysis_revision'] == status['analysis_revision'] and
                  page['next_offset'] == offset + len(page['rows']))
            rows.extend(page['rows'])
            offset = page['next_offset']
            if not page['has_more']:
                break
        Write('engine_rows.json', rows)
        objects = wire['objects']
        expected, bake_counts, material_ids, image_keys = [], Counter(), set(), set()
        material_routes, source_images, texture_kinds = {}, {}, Counter()

        def Row(kind, name, parent=0, **fields):
            value = dict(id=len(expected) + 1, parent_id=parent, kind=kind, name=name, details='', bake_status='', reason='', path='')
            value.update(fields)
            expected.append(value)
            return value['id']

        for obj in objects:
            mesh_id = Row('mesh', obj['name'], object_id=obj['id'], details='Mesh: ' + obj['mesh_name'] + '; instances: ' + str(obj['instance_count']))
            for mat in obj['materials']:
                material_ids.add(mat['id'])
                bake_counts[mat['bake_status']] += 1
                material_routes.setdefault(mat['bake_status'], set()).add(mat['id'])
                mat_id = Row('material', mat['name'], mesh_id, material_id=mat['id'], details='Slot ' + str(mat['slot']),
                             bake_status=mat['bake_status'], reason=mat['reason'])
                for tex in mat['textures']:
                    texture_kinds[tex['kind']] += 1
                    details = tex['kind'] + '; ' + tex['usage']
                    if 'exists' in tex:
                        details += '; exists' if tex['exists'] else '; missing'
                    elif tex['kind'] == 'planned':
                        details += '; not generated'
                    Row('texture', tex['name'], mat_id, details=details, path=tex['path'])
                    if tex['kind'] == 'source':
                        image_keys.add((tex['name'], tex['path']))
                        source_images[(tex['name'], tex['path'])] = tex
        mismatches = [{'index': i, 'expected': a, 'actual': b} for i, (a, b) in enumerate(zip(expected, rows)) if a != b]
        Write('tree_mismatches.json', mismatches)
        Check('all_engine_tree_rows_equal_actual_wire_with_correct_parents', len(rows) == len(expected) == status['row_count'] and not mismatches,
              rows=len(rows), mismatches=len(mismatches))
        Check('all_mesh_material_texture_and_bake_counts_match', status['mesh_count'] == len(objects) and
              status['material_count'] == sum(len(o['materials']) for o in objects) and status['bake_count'] == bake_counts['bake'] and
              status['texture_count'] == sum(len(m['textures']) for o in objects for m in o['materials']))
        report['counts'] = dict(meshes=len(objects), material_slot_rows=status['material_count'], unique_material_ids=len(material_ids - {''}),
                                texture_reference_rows=status['texture_count'], unique_source_images=len(image_keys), bake_status=dict(bake_counts),
                                unique_materials_per_route={key: len(value - {''}) for key, value in material_routes.items()},
                                texture_kinds=dict(texture_kinds), unique_missing_source_paths=sum(t.get('exists') is False for t in source_images.values()))
        Write('source_images.json', list(source_images.values()))
        report['wire_metrics'] = {key: wire.get(key) for key in ('seconds', 'bytes', 'chunks')}
        native.Click(Find(name='BlenderLink.SceneTab')['rect'])
        Wait(lambda: Element(contains='Analysis ready - ' + str(len(rows)) + ' rows'), 'Editor finished paging actual tree', 30)
        # Full RPC tree is checked above; native input samples both real material routes and a real source path.
        for route in ('bake', 'direct'):
            target = next((o for o in objects if any(m['bake_status'] == route and any(t['kind'] == 'source' and t['path']
                           for t in m['textures']) for m in o['materials'])), None)
            if target is None:
                raise AssertionError('No actual textured source material for UI sample ' + route)
            root_row = RevealRoot(target['name'])
            native.Click(root_row['rect'])
            material = next(m for m in target['materials'] if m['bake_status'] == route and any(t['kind'] == 'source' and t['path']
                            for t in m['textures']))
            label = material['name'] + '  [' + route.capitalize() + ']'
            native.Click(Find(text=label)['rect'])
            tex = next((t for t in material['textures'] if t['kind'] == 'source' and t['path']), None)
            if tex is not None:
                native.Click(Find(text=tex['name'])['rect'])
                Find(contains='Path: ' + tex['path'])
            Check('native_' + route + '_badge_mesh_material_texture_tree', True, mesh=target['name'], material=material['name'])
            for preset in ('Dark', 'Light'):
                rpc.Call('editor.theme', {'preset': preset})
                time.sleep(.3)
                report['captures'].append(Capture(rpc, output, route + '_' + preset.lower()))
            native.Click(RevealRoot(target['name'])['rect'])
        Check('editor_asset_database_and_files_unchanged', database.read_bytes() == database_before and assets_before ==
              sorted(str(path.relative_to(project.parent / 'Assets')) for path in (project.parent / 'Assets').rglob('*') if path.is_file()))
        Check('editor_scene_entities_unchanged', rpc.Call('scene.query_entities', {'offset': 0, 'limit': 128}) == initial_entities)
        Command('quit')
        blender.wait(timeout=45)
        actor_result = Read(actor / 'result.json')
        report['actor_result'] = actor_result
        Check('independent_source_oracle_and_side_effect_guards_pass', blender.returncode == 0 and actor_result['status'] == 'PASS')
        Check('source_texture_and_library_dependency_hashes_unchanged', actor_result.get('dependencies_unchanged') is True)
        report['status'] = 'PASS'
    except Exception as error:
        report['error'] = repr(error)
        if rpc is not None:
            try:
                report['captures'].append(Capture(rpc, output, 'failure'))
                Write('failure_chrome.json', Chrome())
            except Exception as capture_error:
                report['failure_capture_error'] = repr(capture_error)
    finally:
        errors = []
        if blender is not None and blender.poll() is None and (actor / 'ready.json').exists():
            try:
                Command('quit')
                blender.wait(timeout=45)
                report['actor_result'] = Read(actor / 'result.json')
            except Exception as error:
                errors.append('Blender graceful close: ' + repr(error))
        if native is not None:
            try:
                native.Restore()
            except Exception as error:
                errors.append('Native restore: ' + repr(error))
        lifecycle.stop_owned(blender)
        try:
            lifecycle.close_owned_editor(editor)
        except Exception as error:
            errors.append('Editor close: ' + repr(error))
        for log in logs:
            log.close()
        external = lifecycle.active_interactive_processes()
        conflict = any(p['ProcessName'].lower() == 'editor' and p['Id'] not in report['owned_pids'] for p in external)
        restoration = []
        for path, data in backups.items():
            try:
                if conflict:
                    raise RuntimeError('External Editor appeared; do not overwrite its shared state')
                if data is None:
                    path.unlink(missing_ok=True)
                else:
                    path.write_bytes(data)
                restoration.append({'path': str(path), 'restored': path.read_bytes() == data if data is not None else not path.exists()})
            except Exception as error:
                errors.append(str(path) + ': ' + repr(error))
        final_hash = lifecycle.sha256(source)
        report.update(source_sha256_after=final_hash, source_unchanged=final_hash == source_hash, restoration=restoration, cleanup_errors=errors,
                      owned_processes_exited=all(p is None or p.poll() is not None for p in (editor, blender)),
                      exit_codes={'Editor': editor.returncode if editor else None, 'Blender': blender.returncode if blender else None})
        if errors or not report['source_unchanged'] or not report['owned_processes_exited'] or editor is not None and editor.returncode != 0:
            report['status'] = 'FAIL'
        if output.exists():
            Write('summary.json', report)
            Write('restoration.json', {'source_unchanged': report['source_unchanged'], 'files': restoration, 'errors': errors})
            Write('assertions.json', report['checks'])
            Write('failures.json', [c for c in report['checks'] if not c['passed']] + ([{'error': report['error']}] if 'error' in report else []))
        lifecycle.release_run_lock()
    print(json.dumps({'status': report['status'], 'checks': len(report['checks']), 'error': report.get('error'), 'output': str(output)}))
    return 0 if report['status'] == 'PASS' else 1


if __name__ == '__main__':
    raise SystemExit(Main())
