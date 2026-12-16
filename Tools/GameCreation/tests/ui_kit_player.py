"""Cook M5 park and drive its real Player UI with targeted native keyboard messages."""
from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import subprocess
import time
import traceback

from gameplay_kit_player import BackgroundKeys
from PlayerDeliverySmoke import Fingerprint, Inventory, PlayerRun, RejectLinks, SaveJson
from ProjectTemplatePlayerMatrix import Invoke


def StageSuite(repo, output, player_bin, build_tool):
    if (player_bin / 'RuntimeSuite.json').is_file():
        return player_bin
    out_roots = [p for p in build_tool.parents if p.name.lower() == 'out']
    assert len(out_roots) == 1
    suite_tool = out_roots[0] / 'tools/runtime-suite/x64/debug/AiluRuntimeSuite.exe'
    assert Fingerprint(suite_tool.parent / 'Engine_d.dll') == Fingerprint(player_bin / 'Engine_d.dll')
    output.mkdir()
    database = output / 'fixture-project.json'
    SaveJson(database, {'assets': [{'guid': 'c5b9c9e1-21a2-4c3e-9bb5-cb4d1be9a0c1',
                                   'path': 'project://Scenes/minimal_scene.almap', 'type': 'Ailu::SceneManagement::Scene'}]})
    parent = output / 'package'
    values = dict(package_parent=parent, package_directory=parent / 'debug', configuration='Debug',
                  player_file=player_bin / 'Player.exe', player_name='Player.exe',
                  engine_file=player_bin / 'Engine_d.dll', engine_name='Engine_d.dll',
                  dxc_directory=player_bin, pix_file=player_bin / 'WinPixEventRuntime.dll',
                  fbx_file=player_bin / 'libfbxsdk.dll', player_config=repo / 'Player/player.package.json',
                  engine_config=repo / 'Editor/EngineConfig.json', project_database=database,
                  scene_file=repo / 'Player/RuntimeFixtures/minimal_scene.almap',
                  interop_directory=repo / 'Engine/Inc/Render', engine_resources=repo / 'Engine/Res', suite_tool=suite_tool)
    inputs = output / 'suite-input.cmake'
    lines = []
    for name, value in values.items():
        value = value.as_posix() if isinstance(value, Path) else value
        assert ']==]' not in value
        lines.append(f'set({name} [==[{value}]==])')
    inputs.write_text('\n'.join(lines) + '\n', encoding='utf-8')
    with (output / 'stage.stdout.log').open('wb') as stdout, (output / 'stage.stderr.log').open('wb') as stderr:
        result = subprocess.run(['cmake', '-Dsuite_input=' + inputs.as_posix(), '-P',
                                 str(repo / 'Scripts/cmake/StagePlayerSuite.cmake')], stdout=stdout, stderr=stderr,
                                creationflags=subprocess.CREATE_NO_WINDOW, timeout=600)
    assert result.returncode == 0
    return parent / 'debug'


@contextmanager
def HideSources(project, report):
    root = Path('F:/AiluEngine/TestArtifacts/game-creation-toolkit/m5').resolve(strict=True)
    project = project.resolve(strict=True)
    assert project.is_relative_to(root) and project != root
    RejectLinks(project)
    retained = []
    try:
        for name in ('Assets', 'Library', 'Config'):
            source, destination = project / name, project / (name + '.m5-hidden')
            assert source.is_dir() and not destination.exists()
            fingerprint = Inventory(source)
            source.rename(destination)
            retained.append((source, destination, fingerprint))
        report['source_isolation'] = [str(item[0]) for item in retained]
        yield [item[0] for item in retained]
    finally:
        failures = []
        for source, destination, fingerprint in reversed(retained):
            try:
                assert not source.exists()
                destination.rename(source)
                assert Inventory(source) == fingerprint
            except Exception:
                failures.append(traceback.format_exc())
        report['source_restored'] = len(retained) == 3 and not failures
        if failures:
            raise RuntimeError(('Source restoration failed', failures))


def RunPark(repo, project, output, build_tool, player_suite, authored, scene_guid):
    repo, project, output = Path(repo).resolve(), Path(project).resolve(), Path(output).resolve()
    root = Path('F:/AiluEngine/TestArtifacts/game-creation-toolkit/m5').resolve(strict=True)
    assert project.is_relative_to(root) and output.is_relative_to(root) and not output.exists()
    RejectLinks(project)
    RejectLinks(output)
    output.mkdir()
    descriptor, = project.glob('*.ailuproject')
    package = project / 'Build/GameCreationM5' / output.name
    report = dict(result='FAIL', input_method='targeted native WM_KEYDOWN/WM_KEYUP navigation and submit',
                  checks={}, captures={}, visual_acceptance='NOT_RUN')
    run = keys = None

    def WaitEvent(phase, after=0, timeout=15):
        deadline = time.monotonic() + timeout
        events = []
        while time.monotonic() < deadline:
            keys.Guard()
            assert run.process.poll() is None, 'Owned Player exited'
            events = [json.loads(e['payload']) for e in run.Events() if e.get('type') == 'M5Kit' and
                      e.get('entity_guid') == authored['entities']['controller']]
            for event in events[after:]:
                if event['phase'] == phase:
                    report['events'] = events
                    return event, len(events)
            time.sleep(.08)
        report['events'] = events
        raise TimeoutError((phase, after, events[-8:]))

    try:
        suite = StageSuite(repo, output / 'standard-suite', player_suite, build_tool)
        Invoke([build_tool, 'build', '--project', descriptor, '--profile', 'windows_development', '--engine-root',
                repo / 'Engine/Res', '--player', suite / 'Player.exe', '--engine-config', suite / 'EngineConfig.json',
                '--output', package, '--report', output / 'build-report.json', '--build-id', output.name, '--no-build-player'],
               output, 'build')
        with HideSources(project, report) as hidden:
            run = PlayerRun(package, output / 'relocated-player', build_tool, expected_scene='project://Scenes/Main.almap',
                            unavailable_source_roots=hidden, graphics_mode='hidden-compat')
            try:
                run.Initialize()
                assert run.expected_scene_guid == scene_guid
                keys = BackgroundKeys(run, report)
                ready, cursor = WaitEvent('ready')
                assert ready['balance'] == 100 and ready['capacity'] == 0, ready
                report['checks']['ready'] = ready
                report['captures']['ready'] = run.Capture('ready')
                # The controller focuses Build on startup and Resume when the menu opens.
                def Tap(key):
                    keys.Key(key)
                    time.sleep(.15)
                    keys.Key(key, True)
                    time.sleep(.15)

                Tap(0x0D)
                built, cursor = WaitEvent('build', cursor)
                assert built['ok'] and built['balance'] == 75 and built['count'] == 1 and built['capacity'] == 8, built
                report['checks']['build'] = built
                Tap(0x09)
                Tap(0x0D)
                paused, cursor = WaitEvent('pause', cursor)
                assert paused['paused'], paused
                time.sleep(1.2)
                events = [json.loads(e['payload']) for e in run.Events() if e.get('type') == 'M5Kit' and
                          e.get('entity_guid') == authored['entities']['controller']]
                assert not any(e['phase'] == 'visitors' for e in events[cursor:]), events
                report['checks']['pause'] = paused
                report['captures']['pause'] = run.Capture('pause')
                Tap(0x0D)
                resumed, cursor = WaitEvent('resume', cursor)
                assert not resumed['paused'], resumed
                visitors, cursor = WaitEvent('visitors', cursor)
                assert visitors['visitors'] > resumed['visitors'], visitors
                report['checks']['resume'] = resumed
                report['checks']['visitors'] = visitors
                report['captures']['resumed'] = run.Capture('resumed')
                keys.Guard()
                run.Close()
            finally:
                if keys is not None:
                    keys.Release()
                if run is not None:
                    run.Cleanup()
                    report['player'] = run.record
        report['result'] = 'PASS'
    except BaseException:
        report['error'] = traceback.format_exc()
        raise
    finally:
        SaveJson(output / 'player-report.json', report)
    return report
