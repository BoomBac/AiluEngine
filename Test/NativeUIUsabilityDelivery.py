"""S3 M3 real AiluBuild Cook and official Player delivery acceptance.

Run only through native-ui's Desktop wrapper. Inputs are a completed MCP E2E report and its saved cook-source
project. A fresh private project copy receives BuildProfiles changes; only task-artifact Assets directories are
briefly renamed for source isolation and restored byte for byte. No Engine/main checkout source is hidden.
"""
import argparse
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
import traceback
import uuid

sys.dont_write_bytecode = True
from PlayerDeliverySmoke import PlayerRun, ReadJson, SaveJson, Fingerprint, Inventory, RejectLinks, CleanEnvironment


kReadyLog = 'M3_UI_PLAYER_READY items=10 typed_values=PASS copied_templates=PASS'


def TaskPath(path, root, exists=False):
    path = Path(path).absolute()
    RejectLinks(path)
    path = path.resolve(strict=exists)
    assert path != root and path.is_relative_to(root), ('Path is outside this task artifact root', path)
    RejectLinks(path)
    return path


def Invoke(tool, arguments, output, name, timeout):
    report_path = output / (name + '-report.json')
    command = [str(tool), *map(str, arguments), '--report', str(report_path), '--events=jsonl']
    with (output / (name + '.stdout.jsonl')).open('wb') as stdout, (output / (name + '.stderr.log')).open('wb') as stderr:
        child = subprocess.Popen(command, cwd=output, stdout=stdout, stderr=stderr, env=CleanEnvironment(),
                                 creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            code = child.wait(timeout=timeout)
        except BaseException:
            if child.poll() is None:
                child.kill()  # Exact owned CLI process; never a global compiler/Player/Editor scan.
            child.wait(timeout=10)
            raise
    receipt = dict(command=command, pid=child.pid, exit_code=code, report=str(report_path))
    SaveJson(output / (name + '-receipt.json'), receipt)
    assert code == 0 and report_path.is_file(), receipt
    report = ReadJson(report_path)
    assert report['success'] is True and report['exitCode'] == 0, report
    return report


def CheckClosure(graph, manifest, required, startup):
    nodes = {item['guid']: item for item in graph['nodes']}
    assets = {item['guid']: item for item in manifest['assets']}
    assert manifest['startupSceneGuid'] == startup['asset_guid']
    assert startup['asset_guid'] in assets and assets[startup['asset_guid']]['logicalPath'] == startup['asset_path']
    roles = {item['role'] for item in required}
    assert {'hud', 'row', 'menu', 'texture', 'script'} <= roles, roles
    checks = []
    for expected in required:
        guid, uri = expected['asset_guid'], expected['asset_path']
        assert guid in nodes and nodes[guid]['path'] == uri and nodes[guid]['packageRequired'], expected
        assert guid in assets and assets[guid]['logicalPath'] == uri and assets[guid]['size'] > 0, expected
        if expected['role'] in ('hud', 'row', 'menu'):
            assert assets[guid]['type'].endswith('WidgetAsset'), assets[guid]
        if expected['role'] == 'script':
            assert nodes[guid]['resourceReferenceMode'] == 'closed', nodes[guid]
        checks.append(dict(role=expected['role'], asset_guid=guid, asset_path=uri, payload=assets[guid]['payload'],
                           format=assets[guid]['format'], graph_package_required=True))
    widgets = [nodes[item['asset_guid']] for item in required if item['role'] in ('hud', 'row', 'menu')]
    brush_edges = []
    for texture in (item for item in required if item['role'] in ('texture', 'brush')):
        references = [dict(owner=owner['guid'], **reference) for owner in widgets for reference in owner['references']
                      if reference['guid'] == texture['asset_guid']]
        assert references, ('Required brush/texture must have a real serialized Widget dependency edge', texture)
        brush_edges.extend(references)
    return dict(result='PASS', required_assets=checks, serialized_brush_edges=brush_edges, startup_scene=startup,
                note='row/menu are explicit supplemental profile roots; script resourceReferenceMode must independently remain closed')


def HideSources(paths, artifact_root, report, output):
    records = []
    for selected in dict.fromkeys(Path(path).absolute() for path in paths):
        source = TaskPath(selected, artifact_root)
        assert source.name == 'Assets' and source.parent != artifact_root, source
        hidden = TaskPath(source.with_name('Assets.delivery-hidden-' + uuid.uuid4().hex), artifact_root)
        assert hidden.parent == source.parent and not hidden.exists(), hidden
        if source.exists():
            assert source.is_dir(), source
        before = Inventory(source) if source.exists() else None
        record = dict(source=str(source), hidden=str(hidden), existed=before is not None, before=before, moved=False, restored=False)
        records.append(record)
        report['source_isolation'] = records
        SaveJson(output / 'report.json', report)
        if before is not None:
            assert source.is_dir() and hidden.parent.resolve() == source.parent.resolve()
            source.rename(hidden)  # Both resolved absolute paths were checked inside the exact task artifact root above.
            record['moved'] = True
        assert not source.exists(), source
    return records


def RestoreSources(records, artifact_root, report, output):
    errors = []
    for record in reversed(records):
        try:
            source = TaskPath(record['source'], artifact_root)
            hidden = TaskPath(record['hidden'], artifact_root)
            assert source.name == 'Assets' and hidden.parent == source.parent
            if record['existed']:
                # Filesystem state is authoritative if interruption happened between rename and receipt update.
                if not source.exists() and hidden.is_dir():
                    hidden.rename(source)
                else:
                    assert source.is_dir() and not hidden.exists(), (source, hidden)
                assert Inventory(source) == record['before'], ('Restored Assets differ', source)
            else:
                assert not source.exists() and not hidden.exists(), source
            record['restored'] = True
        except Exception:
            errors.append(traceback.format_exc())
    report['source_restoration'] = dict(result='PASS' if not errors else 'FAIL', errors=errors)
    if errors:
        report['result'] = 'FAIL'
    SaveJson(output / 'report.json', report)
    assert not errors, errors


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--manifest', type=Path, required=True)
    parser.add_argument('--e2e-report', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--build-tool', type=Path)
    parser.add_argument('--reuse-cook-report', type=Path, help='Reuse exact prior successful Cook stages; actual Player always runs afresh')
    parser.add_argument('--desktop-module', action='append', default=[], type=Path, help='Exact observed desktop extension; PlayerRun records its hash')
    parser.add_argument('--suite', type=Path, help='Official task package_player directory containing Player.exe and RuntimeSuite.json')
    parser.add_argument('--cli-timeout', type=float, default=1800)
    args = parser.parse_args()
    assert 0 < args.cli_timeout <= 3600
    manifest = ReadJson(args.manifest)
    assert manifest['task'] == 'native-ui'
    artifact_root = Path(manifest['tests']).resolve(strict=True)
    assert Path(os.environ['TEMP']).resolve() == artifact_root / 'temp', 'Run under native-ui Desktop wrapper'
    output = TaskPath(args.output, artifact_root)
    assert not output.exists(), 'Use a fresh delivery output'
    evidence_path = TaskPath(args.e2e_report, artifact_root, exists=True)
    evidence = ReadJson(evidence_path)
    assert evidence['result'] == 'PASS' and evidence['runtime_restored'] is True, evidence_path
    for label in ('authoring', 'reopen-runtime'):
        phase = evidence['phases'][label]
        assert phase['result'] == 'PASS' and phase['exit_code'] == 0 and not phase.get('forced_exit', False), (label, phase)
    assert evidence['cook_source_provenance']['result'] == 'PASS' and evidence['cook_source_provenance']['original_main_restored']
    source_file = TaskPath(evidence['cook_source_project'], artifact_root, exists=True)
    assert source_file.suffix.lower() == '.ailuproject'
    source_root = source_file.parent
    original_project = TaskPath(manifest['project'], artifact_root, exists=True)
    assert Path(evidence['project']).resolve() == original_project, 'E2E report must identify this task project'
    source_before = Inventory(source_root)
    worktree = Path(manifest['worktree']).resolve(strict=True)
    tool = (args.build_tool or Path(manifest['binaries']) / 'out/test/bin/x64/debug/AiluBuild.exe').resolve(strict=True)
    assert tool.is_relative_to(Path(manifest['binaries']).resolve()), 'Use only this task AiluBuild'
    suite = (args.suite or Path(manifest['player']) / 'out/player/package/x64/debug').resolve(strict=True)
    assert suite.is_relative_to(Path(manifest['player']).resolve()), 'Use only this task official Player suite'
    player = (suite / 'Player.exe').resolve(strict=True)
    suite_record = ReadJson(suite / 'RuntimeSuite.json')
    assert (suite / suite_record['player']).resolve() == player and player.read_bytes()[:2] == b'MZ', 'An actual official Player PE is required'
    official_engine = (suite / suite_record['engine']).resolve(strict=True)
    assert official_engine.is_relative_to(suite) and (suite / 'EngineConfig.json').is_file()
    output.mkdir(parents=True)
    reports = output / 'reports'
    reports.mkdir()
    clone = output / 'cook-source'
    report = dict(result='FAIL', scope='S3 M3 real AiluBuild Cook plus actual official Player; approved_glue', visual_acceptance='NOT_RUN',
                  e2e_report=str(evidence_path), e2e_report_sha256=Fingerprint(evidence_path), source_project=str(source_file),
                  build_tool=str(tool), build_tool_sha256=Fingerprint(tool), official_player=str(player), official_player_sha256=Fingerprint(player),
                  official_suite_id=suite_record['suiteId'], official_suite_sha256=Fingerprint(suite / 'RuntimeSuite.json'),
                  official_engine=str(official_engine), official_engine_sha256=Fingerprint(official_engine),
                  original_project=str(original_project), commands={})
    hidden, run = [], None
    try:
        shutil.copytree(source_root, clone, copy_function=shutil.copy2)
        assert Inventory(clone) == source_before, 'Fresh cook-source copy must preserve all source bytes'
        project = clone / source_file.name
        profile_name = evidence['build_profile']
        assert profile_name == 'windows_development'
        profile_path = clone / 'Config/BuildProfiles.json'
        profiles = ReadJson(profile_path)
        profile = profiles['profiles'][profile_name]
        original_profile = json.loads(json.dumps(profile))
        startup = evidence['startup_scene']
        assert startup['asset_path'].startswith('project://')
        scene_blob = (clone / 'Assets' / startup['asset_path'].removeprefix('project://')).resolve(strict=True)
        assert scene_blob.is_relative_to((clone / 'Assets').resolve()) and scene_blob.suffix.lower() == '.almap'
        assert ReadJson(scene_blob)['_header']['_guid'] == startup['asset_guid']
        assert Fingerprint(scene_blob) == evidence['cook_source_provenance']['fixture_scene_sha256']
        report['exact_saved_scene'] = dict(path=str(scene_blob), sha256=Fingerprint(scene_blob), asset_guid=startup['asset_guid'], rewritten=False)
        profile['scenes'] = [startup['asset_path']]
        profile['startupSceneOverride'] = startup['asset_path']
        required_roots = [item['asset_path'] for item in evidence['required_assets'] if item['role'] in ('row', 'menu')]
        profile['additionalAssets'] = list(dict.fromkeys([*profile['additionalAssets'], *required_roots]))
        profile['dynamicReferencePolicy'] = 'strict'
        SaveJson(profile_path, profiles)
        report['copied_profile'] = dict(path=str(profile_path), original=original_profile, applied=profile, sha256=Fingerprint(profile_path))
        package = clone / 'Build/M3Delivery'
        assert package.resolve().is_relative_to((clone / 'Build').resolve()) and not package.exists()
        if args.reuse_cook_report:
            prior_path = TaskPath(args.reuse_cook_report, artifact_root, exists=True)
            prior = ReadJson(prior_path)
            for key in ('e2e_report_sha256', 'build_tool_sha256', 'official_player_sha256', 'official_suite_sha256', 'official_engine_sha256'):
                assert prior[key] == report[key], ('Cook reuse input changed', key)
            assert prior['source_restoration']['result'] == 'PASS' and prior['input_cook_source_unchanged']
            assert prior['exact_saved_scene']['sha256'] == report['exact_saved_scene']['sha256']
            assert prior['copied_profile']['applied'] == profile
            for name in ('collect', 'build', 'verify'):
                assert prior['commands'][name]['success'] and prior['commands'][name]['exitCode'] == 0
            assert prior['closure']['result'] == 'PASS'
            prior_package = TaskPath(prior['package'], artifact_root, exists=True)
            recorded = ReadJson(prior_path.parent / 'actual-player/inventory.json')
            assert Inventory(prior_package) == recorded['inventory'], 'Cook package changed since prior independently verified run'
            shutil.copytree(prior_package, package, copy_function=shutil.copy2)
            assert Inventory(package) == recorded['inventory']
            graph = ReadJson(TaskPath(prior['commands']['collect']['graphReport'], artifact_root, exists=True))
            launch = ReadJson(package / 'player.json')
            package_manifest = ReadJson(package / launch['manifest'])
            report['closure'] = CheckClosure(graph, package_manifest, evidence['required_assets'], startup)
            assert package_manifest['runtimeSuiteId'] == suite_record['suiteId']
            report['commands'] = prior['commands']
            report['cook_reuse'] = dict(report=str(prior_path), sha256=Fingerprint(prior_path), original_package=str(prior_package),
                                       package_inventory=recorded['inventory'], scope='exact successful Cook only; fresh copied package and actual Player')
        else:
            common = ['--project', project, '--profile', profile_name, '--engine-root', worktree / 'Engine/Res',
                      '--player', player, '--engine-config', suite / 'EngineConfig.json', '--no-build-player']
            collected = Invoke(tool, ['collect', *common, '--output', clone / 'Build/Collect'], reports, 'collect', args.cli_timeout)
            graph_path = TaskPath(collected['graphReport'], artifact_root, exists=True)
            graph = ReadJson(graph_path)
            dependency = ReadJson(TaskPath(collected['dependencyReport'], artifact_root, exists=True))
            assert dependency['success'] and not any(item['severity'] == 'error' for item in dependency['diagnostics'])
            built = Invoke(tool, ['build', *common, '--output', package, '--rebuild-assets'], reports, 'build', args.cli_timeout)
            assert Path(built['package']).resolve() == package.resolve(), built
            assert all(any(stage['name'] == name and stage['success'] for stage in built['stages']) for name in ('Collect', 'Cook', 'Stage'))
            verified = Invoke(tool, ['verify', '--package', package], reports, 'verify', args.cli_timeout)
            assert verified['verification']['success'] and verified['verification']['runtime'] == 'not_run', verified
            launch = ReadJson(package / 'player.json')
            package_manifest = ReadJson(package / launch['manifest'])
            report['closure'] = CheckClosure(graph, package_manifest, evidence['required_assets'], startup)
            assert package_manifest['runtimeSuiteId'] == suite_record['suiteId']
            report['commands'] = dict(collect=collected, build=built, verify=verified)
        report['package'] = str(package)
        SaveJson(output / 'report.json', report)
        hidden = HideSources([clone / 'Assets', source_root / 'Assets', original_project / 'Assets'], artifact_root, report, output)
        unavailable = [record['source'] for record in hidden]
        run = PlayerRun(package, output / 'actual-player', tool, startup['asset_path'], unavailable_source_roots=unavailable,
                        desktop_modules=args.desktop_module)
        run.PrepareRun()
        run.Initialize()
        run.CheckScriptLog(kReadyLog, timeout=30)
        snapshot = run.Snapshot()
        assert snapshot['scene_uri'] == startup['asset_path'] and snapshot['scene_guid'] == startup['asset_guid'] and snapshot['playing']
        assert any(item['tag'] == 'MainCamera' for item in snapshot['entities']), snapshot
        deadline = time.monotonic() + 15
        ready = None
        while time.monotonic() < deadline:
            events = run.Events()
            for event in events:
                if event['type'] == 'S3M3State':
                    state = json.loads(event['payload'])
                    if state['label'] == 'ready':
                        ready = state
                        break
            if ready:
                break
            assert run.process.poll() is None, run.process.returncode
            time.sleep(0.1)
        assert ready and math.isclose(ready['health'], 0.75, abs_tol=0.001) and math.isclose(ready['slider'], 0.35, abs_tol=0.001), ready
        assert ready['checked'] is True and ready['blocking'] is False, ready
        capture = run.Capture('m3-ui-ready')
        report['player'] = dict(result='PASS', pid=run.pid, readiness_log=kReadyLog, snapshot=snapshot, ready_state=ready,
                                events=run.Events(), capture=capture, source_assets_unavailable=unavailable)
        run.Close()
        run.Cleanup()  # Must execute while source roots are still unavailable.
        report['player']['normal_exit'] = True
        report['player']['exit_code'] = run.process.returncode
        report['runtime_checks_passed'] = True
    except Exception:
        report['error'] = traceback.format_exc()
        raise
    finally:
        try:
            if run is not None:
                report['player_cleanup'] = run.Cleanup()
        finally:
            RestoreSources(hidden or report.get('source_isolation', []), artifact_root, report, output)
            report['input_cook_source_unchanged'] = Inventory(source_root) == source_before
            if not report['input_cook_source_unchanged']:
                report['result'] = 'FAIL'
                SaveJson(output / 'report.json', report)
                raise AssertionError('Input cook-source was changed outside reversible Assets isolation')
            SaveJson(output / 'report.json', report)
    assert report.get('runtime_checks_passed') and report['source_restoration']['result'] == 'PASS'
    report['result'] = 'PASS'
    SaveJson(output / 'report.json', report)
    print(json.dumps(dict(result=report['result'], package=report['package'], player_exit=report['player']['exit_code'])))


if __name__ == '__main__':
    Main()
