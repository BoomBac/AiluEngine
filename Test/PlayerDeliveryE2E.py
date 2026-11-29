"""Ordinary foreground-window acceptance for the frozen Neon Survivor package; no fixed-step or gameplay mutation commands."""

import sys
sys.dont_write_bytecode = True  # Acceptance imports must not create checkout-local caches.

import argparse
import ctypes
import math
import re
import time
import traceback
from contextlib import contextmanager
from pathlib import Path

from PlayerDeliverySmoke import Fingerprint, Inventory, PlayerRun, ReadJson, RejectLinks, SaveJson
from WidgetAuthoringEditorAcceptance import NativeInput


@contextmanager
def HiddenSources(project, record):
    project = Path(project).resolve(strict=True)
    artifacts = Path('F:/AiluEngine/TestArtifacts').resolve(strict=True)
    assert project.is_relative_to(artifacts) and project != artifacts, 'Hide only the explicitly selected private test project'
    RejectLinks(project)
    retained = []
    try:
        for name in ('Assets', 'Library', 'Config'):
            source = project / name
            destination = project / (name + '.m5-hidden')
            assert source.resolve().parent == project and destination.resolve().parent == project, 'Source isolation escaped the private project'
            assert source.is_dir() and not destination.exists(), ('Source isolation requires fresh owned paths', source)
            RejectLinks(source)
            fingerprint = Inventory(source)
            source.rename(destination)
            retained.append((source, destination, fingerprint))
        record['source_isolation'] = dict(project=str(project), roots=[str(item[0]) for item in retained], unavailable=True)
        yield [item[0] for item in retained]
    finally:
        restored = []
        for source, destination, fingerprint in reversed(retained):
            assert destination.resolve().parent == project and source.resolve().parent == project, 'Restore path escaped the private project'
            assert not source.exists() and destination.is_dir(), ('Concurrent source change prevents safe restoration', source, destination)
            destination.rename(source)
            assert Inventory(source) == fingerprint, ('Source isolation changed content', source)
            restored.append(str(source))
        record['source_restored'] = len(restored) == 3


def BindAuthoring(run, authoring, report):
    package = run.runtime_directory.resolve(strict=True)
    manifest_path = (package / run.config['manifest']).resolve(strict=True)
    assert manifest_path.is_relative_to(package), 'Manifest escaped the private package'
    manifest = ReadJson(manifest_path)
    data_root = manifest_path.parent

    def Payload(relative):
        path = (data_root / relative).resolve(strict=True)
        assert path.is_relative_to(data_root), ('Payload escaped the package Data directory', relative)
        RejectLinks(path)
        assert path.is_file(), ('Missing packaged payload', path)
        return path

    indexed = {}
    for asset in manifest['assets']:
        assert asset['guid'] not in indexed, ('Duplicate manifest GUID', asset['guid'])
        indexed[asset['guid']] = asset
    bound = {}
    for name, expected in {**authoring['assets'], 'scene': authoring['scene']}.items():
        actual = indexed.get(expected['asset_guid'])
        assert actual and actual['logicalPath'] == expected['asset_path'], ('Authoring asset is absent or rebound in the package', name, expected, actual)
        assert actual['type'].replace('::', '.') == expected['type'], ('Packaged asset changed type', name, actual)
        document = ReadJson(Payload(actual['payload']))
        assert document['_header']['_guid'] == actual['guid'], ('Packaged document identity mismatch', name, actual)
        bound[name] = dict(guid=actual['guid'], uri=actual['logicalPath'], payload=actual['payload'])
    assert manifest['startupSceneGuid'] == authoring['scene_guid'] == authoring['scene']['asset_guid']
    assert run.config['startupScene'] == authoring['scene_uri'] == authoring['scene']['asset_path']
    script = indexed[authoring['assets']['script']['asset_guid']]
    script_path = Payload(script['payload'])
    script_document = ReadJson(script_path)
    lua_path = (script_path.parent / script_document['_file']).resolve(strict=True)
    assert lua_path.is_relative_to(data_root), 'Script source escaped the package Data directory'
    lua_relative = lua_path.relative_to(data_root).as_posix()
    assert any(item['role'] == 'sidecar' and item['path'] == lua_relative for item in script['files']), 'Lua is not the manifest script sidecar'
    Payload(lua_relative)
    lua_sha = Fingerprint(lua_path)
    assert authoring['frozen_lua_sha256'] == '0a2fb2aac8060dbe3d9d9df151422a5a9f85d815146b18a8f1b55fdb2dffa05a'
    assert lua_sha == authoring['adapted_lua_sha256'] == '9136a34612b712034c6074efe80a62dd9d22af862254e972ba9bc0d72e556a6c'
    assert authoring['viewport_layout']['mode'] == 'scale_with_screen_size'
    assert authoring['viewport_layout']['reference_resolution'] == [1280, 720]
    adaptation = authoring['adaptation']
    assert adaptation['inverse_transform_matches_frozen'] and adaptation['seed'] == 7019 and adaptation['duration_seconds'] == 90
    scene = ReadJson(Payload(indexed[authoring['scene_guid']]['payload']))
    identities = {}
    for role in ('player', 'controller'):
        expected = authoring[role]
        matches = [entity for entity in scene['_entities'] if entity['_entity_guid'] == expected['entity_guid']]
        assert len(matches) == 1 and matches[0]['_tag_component']['_name'] == expected['name'], ('Packaged actor identity mismatch', role, matches)
        identities[role] = expected['entity_guid']
    controller = next(entity for entity in scene['_entities'] if entity['_entity_guid'] == identities['controller'])
    assert controller['_script_component']['_script_asset'] == script['guid'], 'Controller is not attached to the authored script'
    player = next(entity for entity in scene['_entities'] if entity['_entity_guid'] == identities['player'])
    assert player['_sprite_renderer_component']['_sprite_guid'] == authoring['assets']['sprite_player']['asset_guid']
    binding = dict(manifest=str(manifest_path), manifest_sha256=Fingerprint(manifest_path), scene_guid=authoring['scene_guid'],
                   assets=bound, actors=identities, lua_path=str(lua_path), lua_sha256=lua_sha, persistent_guids_required=True)
    report['authoring_binding'] = binding
    return binding


def CheckClosedLogs(run, report):
    prefixes = ('Lua Error [', 'RunFile failed', 'LoadComponentInstance failed', 'hot reload failed', 'Lua script must return a table')
    paths = set()
    for directory in (run.cwd, run.probe):
        assert directory.resolve().is_relative_to(run.root.resolve()), ('Log directory escaped this fresh run', directory)
        RejectLinks(directory)
        for path in directory.rglob('*'):
            RejectLinks(path)
            if path.is_file() and (path.suffix.lower() == '.log' or path.name == 'FileAppender_log.txt'):
                paths.add(path)
    logs, matches, ready = [], [], False
    for path in sorted(paths):
        text = path.read_text(encoding='utf-8-sig', errors='replace')
        logs.append(dict(path=str(path), size=path.stat().st_size, sha256=Fingerprint(path)))
        ready = ready or 'NEON_READY: menu, native UI, input and sprite simulation initialized' in text
        for number, line in enumerate(text.splitlines(), 1):
            for prefix in prefixes:
                if prefix.casefold() in line.casefold():
                    matches.append(dict(path=str(path), line=number, prefix=prefix, message=line[:1000]))
    report['closed_script_logs'] = dict(logs=logs, matches=matches, ready=ready, prefixes=list(prefixes))
    assert logs and ready, 'Fresh closed-run logs must exist and retain NEON_READY'
    assert not matches, ('ScriptSystem errors in this Player run', matches)


def State(snapshot, binding):
    entities = snapshot['entities']
    assert snapshot['scene_guid'] == binding['scene_guid'], ('Runtime scene identity differs from the authored package', snapshot['scene_guid'], binding)
    actors = {}
    for role, identity in binding['actors'].items():
        matches = [entity for entity in entities if (entity.get('guid') or entity.get('entity_guid')) == identity]
        observed = [dict(guid=entity.get('guid'), name=entity['name']) for entity in entities
                    if entity['name'] == 'Player' or entity['name'].startswith('NeonController [')]
        assert len(matches) == 1, ('Runtime persistent actor GUID differs from authoring; inspect clone identity before acceptance', role, identity, observed)
        actors[role] = matches[0]
    controller, player = actors['controller'], actors['player']
    assert player['name'] == 'Player' and controller['name'].startswith('NeonController ['), ('Runtime actor roles changed', actors)
    match = re.search(r'\[(\w+)\] time=([\d.]+) hp=(-?[\d.]+) level=(\d+) kills=(\d+) xp=(\d+)', controller['name'])
    assert match, ('Missing frozen-game controller telemetry', controller)
    return dict(mode=match[1], time=float(match[2]), hp=float(match[3]), level=int(match[4]), kills=int(match[5]), xp=int(match[6]),
                position=player['position'], controller_name=controller['name'], frame=snapshot['engine_frame'],
                sample=snapshot['sequence'], steady_ms=snapshot['steady_ms'], timestamp_unix_ms=snapshot['timestamp_unix_ms'], entities=entities)


def Poses(snapshot):
    result = {}
    for entity in snapshot['entities']:
        guid = entity.get('guid') or entity.get('entity_guid')
        identity = ('guid', guid) if guid else ('runtime_entity', entity.get('entity_id'))
        assert identity[1] and identity not in result, ('Snapshot entities need unique identities within this process', entity)
        result[identity] = (entity['position'], entity['scale'])
    return result


class OrdinaryInput:
    def __init__(self, run, report, binding):
        self.run, self.report = run, report
        self.binding = binding
        self.native = NativeInput(run.pid, report)
        assert int(self.native.handle) == int(run.window_handle), 'Native input must address the HWND bound to the validated Player frame'
        self.native.Foreground(resize=False)
        self.keys = set()
        self.taken_over = False
        self.samples = []
        self.checks = {}
        self.captures = {}
        self._last_frame = -1
        self._last_progress = time.monotonic()
        self._last_dash = -100.0
        rect = NativeInputRect(self.native)
        self.report['input_contract'] = dict(api='SendInput', ordinary_window=True, initial_client=rect,
                                             fixed_step_injection=False, gameplay_mutation=False)

    def Foreground(self):
        try:
            self.native.RequireForeground()
        except AssertionError:
            self.taken_over = True
            raise RuntimeError('Player lost foreground: stop ordinary input immediately; do not reacquire or substitute injected gameplay actions')

    def Check(self, name, condition, evidence=None):
        self.checks[name] = dict(passed=bool(condition), evidence=evidence)
        self.report['checks'] = self.checks
        assert condition, (name, evidence)

    def Observe(self, label=None):
        self.Foreground()
        snapshot = self.run.Snapshot()
        state = State(snapshot, self.binding)
        if state['frame'] != self._last_frame:
            self._last_frame, self._last_progress = state['frame'], time.monotonic()
        assert time.monotonic() - self._last_progress < 10, 'Player observation stopped advancing'
        self.samples.append({key: value for key, value in state.items() if key != 'entities'})
        if label:
            SaveJson(self.run.root / 'snapshots' / (label + '.json'), snapshot)
            print(label, state['controller_name'], flush=True)
        return snapshot, state

    def Wait(self, predicate, timeout, label):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            snapshot, state = self.Observe()
            if predicate(state):
                SaveJson(self.run.root / 'snapshots' / (label + '.json'), snapshot)
                print(label, state['controller_name'], flush=True)
                return snapshot, state
            time.sleep(0.08)
        raise TimeoutError('Ordinary input checkpoint timed out: ' + label)

    def Fresh(self, after_sample, not_before_ms, label):
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            snapshot, state = self.Observe()
            age_ms = time.time() * 1000 - state['timestamp_unix_ms']
            if state['sample'] > after_sample and state['timestamp_unix_ms'] >= not_before_ms and 0 <= age_ms <= 100:
                SaveJson(self.run.root / 'snapshots' / (label + '.json'), snapshot)
                return snapshot, state
            time.sleep(0.02)
        raise TimeoutError('No fresh Player snapshot for ' + label)

    def Dash(self):
        _, previous = self.Observe()
        self.Hold({ord('W')})
        _, before = self.Fresh(previous['sample'], time.time() * 1000, 'dash_before')
        assert before['mode'] == 'playing' and before['level'] == 1, ('Dash proof must precede any upgrade', before)
        count = self.EventCount('dash')
        candidates = []
        self.report['dash_window'] = dict(before={key: value for key, value in before.items() if key != 'entities'}, candidates=candidates)
        self.Tap(0x20)
        deadline, last_sample, passed = time.monotonic() + 2, before['sample'], False
        try:
            while time.monotonic() < deadline:
                snapshot, after = self.Observe()
                if after['sample'] <= last_sample:
                    time.sleep(0.02)
                    continue
                last_sample = after['sample']
                game_delta = after['time'] - before['time']
                steady_delta = (after['steady_ms'] - before['steady_ms']) / 1000
                distance = after['position'][1] - before['position'][1]
                excess = distance - 4.8 * game_delta
                candidate = dict(sample=after['sample'], frame=after['frame'], steady_delta=steady_delta, game_delta=game_delta,
                                 distance=distance, walking_excess=excess, dash_events=self.EventCount('dash') - count,
                                 state={key: value for key, value in after.items() if key != 'entities'})
                candidates.append(candidate)
                SaveJson(self.run.root / 'snapshots' / ('dash_candidate_' + str(after['sample']) + '.json'), snapshot)
                if steady_delta > 0.6 or game_delta > 0.6:
                    break
                passed = (0 < steady_delta <= 0.6 and 0 < game_delta <= 0.6 and after['mode'] == 'playing'
                          and after['level'] == 1 and distance > 2 and excess > 1.0 and candidate['dash_events'] > 0)
                if passed:
                    break
        finally:
            self.Hold(set())
        self.Check('dash', passed, self.report['dash_window'])

    def Hold(self, desired):
        desired = set(desired)
        self.Foreground()
        for key in sorted(self.keys - desired):
            self.native.Key(key, True)
            self.keys.remove(key)
        for key in sorted(desired - self.keys):
            self.native.Key(key)
            self.keys.add(key)
        self.report['native_input']['trace'].append(dict(action='held_keys', keys=sorted(self.keys), monotonic=time.monotonic()))

    def Tap(self, key):
        assert key not in self.keys
        self.Foreground()
        self.native.Key(key)
        self.keys.add(key)
        try:
            self.native.Key(key, True)
            self.keys.remove(key)
        finally:
            self.report['native_input']['trace'].append(dict(action='tap', key=key, monotonic=time.monotonic()))

    def MoveToward(self, state, target):
        x, y = state['position'][:2]
        dx, dy = target[0] - x, target[1] - y
        length = max(0.01, math.hypot(dx, dy))
        keys = set()
        if abs(dx) / length > 0.30:
            keys.add(ord('D') if dx > 0 else ord('A'))
        if abs(dy) / length > 0.30:
            keys.add(ord('W') if dy > 0 else ord('S'))
        if keys != self.keys:
            self.Hold(keys)

    def EventCount(self, name):
        return sum(event.get('type') == name for event in self.run.Events())

    def Capture(self, label):
        self.Foreground()
        capture = self.run.Capture(label)
        self.captures[label] = capture
        self.report['captures'] = self.captures
        self.Observe(label)
        return capture

    def Freeze(self, mode, label):
        self.Hold(set())
        time.sleep(0.6)
        self.Capture(label)
        _, latest = self.Observe()
        before, a = self.Fresh(latest['sample'], time.time() * 1000, label + '_before')
        assert a['mode'] == mode, a
        # Normal frames continue. No gameplay.step or state-changing RPC is available in this process.
        self.Hold({ord('D')})
        deadline = time.monotonic() + 1.2
        while time.monotonic() < deadline:
            self.Foreground()
            time.sleep(0.08)
        self.Hold(set())
        released_ms = time.time() * 1000
        after, b = self.Wait(lambda state: state['frame'] > a['frame'] and state['timestamp_unix_ms'] >= released_ms, 5, label + '_after')
        self.Check(label + '_freezes_time_and_entities', b['mode'] == mode and a['time'] == b['time'] and Poses(before) == Poses(after),
                   dict(before_frame=a['frame'], after_frame=b['frame'], before_time=a['time'], after_time=b['time'],
                        released_unix_ms=released_ms, after_timestamp_unix_ms=b['timestamp_unix_ms'], entities=len(before['entities'])))

    def Choose(self, state, survival):
        match = re.search(r'options=([\d,]+)', state['controller_name'])
        assert match, state
        options = [int(value) for value in match[1].split(',')]
        priorities = ({7: 10, 2: 9, 1: 8, 4: 7, 8: 6, 3: 5, 5: 4, 6: 3} if survival
                      else {6: 10, 3: 9, 5: 8, 2: 4, 1: 3, 7: 2, 4: 1, 8: 0})
        if survival and state['hp'] < 50:
            priorities.update({4: 20, 8: 19})
        choice = max(range(len(options)), key=lambda index: priorities[options[index]])
        self.report.setdefault('upgrade_choices', []).append(dict(survival=survival, options=options, chosen=options[choice],
                                                                 game_time=state['time'], priorities=priorities))
        self.Hold(set())
        self.Tap(ord('1') + choice)
        return self.Wait(lambda current: current['mode'] == 'playing', 8, 'upgrade_selected_' + str(len(self.samples)))

    def Restart(self, label):
        self.Hold(set())
        count = self.EventCount('run_start')
        original_pid = self.run.pid
        self.Tap(0x0D)
        _, state = self.Wait(lambda current: current['mode'] == 'playing', 8, label)
        self.Check(label, self.run.pid == original_pid and state['time'] < 1.5 and state['hp'] == 100 and self.EventCount('run_start') > count,
                   dict(pid=self.run.pid, state={key: value for key, value in state.items() if key != 'entities'}))
        self.Capture(label)

    def Actions(self):
        _, menu = self.Observe('initial_menu')
        self.Check('menu', menu['mode'] == 'menu')
        self.Capture('menu')
        self.Restart('start_from_menu')
        _, before = self.Observe('move_before')
        self.Hold({ord('D')})
        _, moved = self.Wait(lambda state: state['position'][0] > before['position'][0] + 1.0, 6, 'move_after')
        self.Hold(set())
        self.Check('move_right', moved['position'][0] > before['position'][0] + 1.0)
        self.Capture('movement')
        self.Dash()
        self.Tap(0x1B)
        self.Wait(lambda state: state['mode'] == 'paused', 8, 'paused')
        self.Freeze('paused', 'pause')
        self.Tap(0x1B)
        self.Wait(lambda state: state['mode'] == 'playing', 8, 'resumed')
        self.Check('pause_resume', True)
        self.SeekUpgrade()

    def SeekUpgrade(self):
        deadline = time.monotonic() + 100
        while time.monotonic() < deadline:
            _, state = self.Observe()
            if state['mode'] == 'upgrade':
                self.Freeze('upgrade', 'upgrade')
                count = self.EventCount('upgrade')
                self.Choose(state, True)
                self.Check('upgrade_choice_resumes', self.EventCount('upgrade') > count)
                return
            assert state['mode'] == 'playing', ('Unexpected terminal state while seeking first upgrade', state['mode'])
            targets = [entity for entity in state['entities'] if entity['name'] == 'XP']
            if not targets:
                targets = [entity for entity in state['entities'] if entity['name'] in ('Chaser', 'Bulwark')]
            if targets:
                x, y = state['position'][:2]
                target = min(targets, key=lambda entity: math.dist(entity['position'][:2], (x, y)))
                self.MoveToward(state, target['position'])
            time.sleep(0.12)
        raise TimeoutError('Ordinary input did not reach an upgrade')

    def Outcomes(self):
        deadline = time.monotonic() + 480
        completed = set()
        rounds = []
        self.report['rounds'] = rounds
        baseline = {name: self.EventCount(name) for name in ('victory', 'defeat')}
        last_report = -10.0
        while time.monotonic() < deadline:
            _, state = self.Observe()
            if state['mode'] in ('won', 'lost'):
                self.Hold(set())
                outcome = 'victory' if state['mode'] == 'won' else 'defeat'
                valid = state['time'] == 90 if outcome == 'victory' else state['hp'] <= 0
                fresh_event = self.EventCount(outcome) > baseline[outcome]
                assert valid and fresh_event, ('Terminal state lacks its current-round health/time and event proof', state, outcome)
                first = outcome not in completed
                label = outcome if first else 'extra_' + outcome + '_' + str(len(rounds) + 1)
                check = 'ninety_second_victory' if outcome == 'victory' else 'defeat'
                if first:
                    self.Check(check, True, dict(game_time=state['time'], hp=state['hp'], pid=self.run.pid, seed=7019))
                self.Capture(label)
                rounds.append(dict(outcome=outcome, time=state['time'], hp=state['hp'], pid=self.run.pid, capture=label))
                completed.add(outcome)
                restart = 'same_process_restart_after_' + (outcome if first else label)
                self.Restart(restart)
                if completed == {'victory', 'defeat'}:
                    return
                assert len(rounds) < 4, ('Ordinary-input round budget exhausted before both outcomes', rounds)
                baseline = {name: self.EventCount(name) for name in ('victory', 'defeat')}
                last_report = -10.0
                continue
            pursuing_victory = 'victory' not in completed
            if state['mode'] == 'upgrade':
                self.Choose(state, pursuing_victory)
                continue
            assert state['mode'] == 'playing', ('Unexpected round state', state['mode'])
            enemies = [entity for entity in state['entities'] if entity['name'] in ('Chaser', 'Bulwark')]
            gems = [entity for entity in state['entities'] if entity['name'] == 'XP']
            tanks = [enemy for enemy in enemies if enemy['name'] == 'Bulwark']
            targets = ((gems or enemies) if state['level'] < 2 else (enemies or gems)) if pursuing_victory else (tanks or enemies)
            if targets:
                target = min(targets, key=lambda entity: math.dist(entity['position'][:2], state['position'][:2]))
                self.MoveToward(state, target['position'])
            else:
                self.Hold(set())
            if pursuing_victory and state['hp'] < 50:
                closest = min((math.dist(entity['position'][:2], state['position'][:2]) for entity in enemies), default=999)
                if closest < 2.4 and time.monotonic() - self._last_dash > 2.6:
                    self.Tap(0x20)
                    self._last_dash = time.monotonic()
            if state['time'] - last_report >= 10:
                print('seeking_' + ('victory' if pursuing_victory else 'defeat'), state['controller_name'], flush=True)
                last_report = state['time']
            time.sleep(0.12)
        raise TimeoutError('Ordinary input did not complete both genuine terminal outcomes and restarts')

    def Finish(self):
        if self.keys and not self.taken_over:
            self.Hold(set())
        self.report['samples'] = self.samples
        self.report['checks'] = self.checks
        self.report['captures'] = self.captures


def NativeInputRect(native):
    from ctypes import wintypes
    rect = wintypes.RECT()
    assert native.user32.GetClientRect(native.handle, ctypes.byref(rect))
    return [rect.right, rect.bottom]


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--verify-tool', type=Path, required=True)
    parser.add_argument('--authoring-report', type=Path, required=True)
    parser.add_argument('--source-project', type=Path, required=True)
    parser.add_argument('--desktop-module', action='append', default=[], type=Path)
    args = parser.parse_args()
    authoring = ReadJson(args.authoring_report)
    assert authoring['status'] == 'PASS' and authoring['variant'] == 'normal' and authoring['profiles_empty'] and authoring['root_frozen']
    assert Path(authoring['project']).resolve() == args.source_project.resolve(), 'Authoring evidence belongs to another project'
    report = dict(status='FAIL', scope='Normal Player configuration and real-time foreground SendInput only', seed=7019,
                  authoring_report=str(args.authoring_report.resolve()), visual_review='PENDING_PARENT_REVIEW')
    run = driver = None
    try:
        with HiddenSources(args.source_project, report) as hidden:
            run = PlayerRun(args.package, args.output, args.verify_tool, authoring['scene_uri'], hidden, desktop_modules=args.desktop_module)
            try:
                run.PrepareRun()
                binding = BindAuthoring(run, authoring, report)
                report['first_frame'] = run.Initialize()
                run.CheckScriptLog('NEON_READY: menu, native UI, input and sprite simulation initialized')
                driver = OrdinaryInput(run, report, binding)
                expected = ReadJson(Path(args.package) / 'player.json')
                driver.Check('normal_resolution', NativeInputRect(driver.native) == [expected['windowWidth'], expected['windowHeight']])
                driver.Actions()
                driver.Outcomes()
                driver.Finish()
                run.Close()
                CheckClosedLogs(run, report)
                report['process'] = run.record
                report['status'] = 'PASS'
            finally:
                if driver:
                    try:
                        driver.Finish()
                    except Exception:
                        report['status'] = 'FAIL'
                        report['input_cleanup_failure'] = traceback.format_exc()
                    if not driver.taken_over and run.process.poll() is None:
                        driver.native.Restore()
                run.Cleanup()
                report['process'] = run.record
    except Exception:
        report['status'] = 'FAIL'
        report['failure'] = traceback.format_exc()
        raise
    finally:
        if args.output.is_dir():
            SaveJson(args.output / 'e2e-report.json', report)
    assert report['status'] == 'PASS' and report['source_restored']
    print('PASS: ordinary Player input, pause/upgrade freeze, defeat/restart and 90-second victory/restart', flush=True)


if __name__ == '__main__':
    Main()
